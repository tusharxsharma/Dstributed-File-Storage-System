#include "dfs/storage/file_catalog.hpp"
#include "dfs/storage/chunk_store.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace {
volatile std::sig_atomic_t stop_requested = 0;
volatile std::sig_atomic_t listening_socket = -1;

struct NodeMetrics {
    std::uint64_t http_requests_total{};
    std::uint64_t http_responses_total{};
    std::uint64_t http_errors_total{};
    std::uint64_t chunk_put_requests_total{};
    std::uint64_t chunk_get_requests_total{};
    std::uint64_t chunk_delete_requests_total{};
};

NodeMetrics node_metrics;

void request_stop(int) {
    stop_requested = 1;
    const auto socket = static_cast<int>(listening_socket);
    if (socket >= 0) {
        listening_socket = -1;
        ::close(socket);
    }
}

bool parse_port(std::string_view text, std::uint16_t& port) {
    if (text.empty()) return false;
    unsigned value = 0;
    for (const char ch : text) {
        if (ch < '0' || ch > '9') return false;
        value = value * 10U + static_cast<unsigned>(ch - '0');
        if (value > 65535U) return false;
    }
    if (value == 0U) return false;
    port = static_cast<std::uint16_t>(value);
    return true;
}

bool send_all(int socket, std::string_view data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const auto result = ::send(socket, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (result <= 0) return false;
        sent += static_cast<std::size_t>(result);
    }
    return true;
}

void respond(int client, int status, std::string_view reason,
             std::string_view body, std::string_view content_type = "application/json") {
    ++node_metrics.http_responses_total;
    if (status >= 400) ++node_metrics.http_errors_total;
    const std::string response = "HTTP/1.1 " + std::to_string(status) + " " +
        std::string(reason) + "\r\nContent-Type: " + std::string(content_type) + "\r\n" +
        "Content-Length: " + std::to_string(body.size()) +
        "\r\nConnection: close\r\n\r\n" + std::string(body);
    (void)send_all(client, response);
}

struct HttpRequest {
    std::string method;
    std::string target;
    std::string body;
    std::size_t content_length = 0U;
};

bool parse_content_length(std::string_view text, std::size_t& value) {
    if (text.empty()) return false;
    std::size_t parsed = 0U;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) return false;
    value = parsed;
    return true;
}

bool read_request(int client, HttpRequest& request) {
    constexpr std::size_t kMaxHeaderBytes = 8192U;
    constexpr std::size_t kMaxRequestBytes = dfs::kMaxChunkSizeBytes + kMaxHeaderBytes;
    std::string raw;
    char buffer[4096];
    auto header_end = std::string::npos;
    while ((header_end = raw.find("\r\n\r\n")) == std::string::npos) {
        if (raw.size() >= kMaxHeaderBytes) return false;
        const auto count = ::recv(client, buffer, sizeof(buffer), 0);
        if (count <= 0) return false;
        raw.append(buffer, static_cast<std::size_t>(count));
    }
    if (header_end > kMaxHeaderBytes) return false;

    std::istringstream headers(raw.substr(0U, header_end));
    std::string request_line;
    if (!std::getline(headers, request_line)) return false;
    if (!request_line.empty() && request_line.back() == '\r') request_line.pop_back();
    std::istringstream first_line(request_line);
    std::string version;
    if (!(first_line >> request.method >> request.target >> version) ||
        (version != "HTTP/1.1" && version != "HTTP/1.0")) return false;

    bool saw_length = false;
    std::string header;
    while (std::getline(headers, header)) {
        if (!header.empty() && header.back() == '\r') header.pop_back();
        const auto colon = header.find(':');
        if (colon == std::string::npos) return false;
        std::string name = header.substr(0U, colon);
        for (char& ch : name) {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        }
        if (name == "content-length") {
            if (saw_length) return false;
            saw_length = true;
            auto value = std::string_view(header).substr(colon + 1U);
            while (!value.empty() && value.front() == ' ') value.remove_prefix(1U);
            while (!value.empty() && value.back() == ' ') value.remove_suffix(1U);
            if (!parse_content_length(value, request.content_length)) return false;
        }
    }
    if (request.method == "PUT" && !saw_length) return false;
    if (request.method != "PUT" && request.content_length != 0U) return false;
    if (request.content_length > dfs::kMaxChunkSizeBytes ||
        header_end + 4U + request.content_length > kMaxRequestBytes) return false;

    const auto body_start = header_end + 4U;
    raw.erase(0U, body_start);
    while (raw.size() < request.content_length) {
        const auto count = ::recv(client, buffer, sizeof(buffer), 0);
        if (count <= 0) return false;
        raw.append(buffer, static_cast<std::size_t>(count));
        if (raw.size() > request.content_length) return false;
    }
    request.body.assign(raw.data(), request.content_length);
    return true;
}

void handle_request(int client, const HttpRequest& request,
                    dfs::FileCatalog& catalog, const dfs::ChunkStore& chunks) {
    constexpr std::string_view kChunkPrefix = "/v1/chunks/";
    if (request.target.starts_with(kChunkPrefix)) {
        if (request.method == "PUT") ++node_metrics.chunk_put_requests_total;
        else if (request.method == "GET") ++node_metrics.chunk_get_requests_total;
        else if (request.method == "DELETE") ++node_metrics.chunk_delete_requests_total;
    }
    if (request.method == "GET" && request.target == "/metrics") {
        std::ostringstream metrics;
        metrics << "# HELP dfs_node_http_requests_total HTTP requests handled by this node.\n"
                << "# TYPE dfs_node_http_requests_total counter\n"
                << "dfs_node_http_requests_total " << node_metrics.http_requests_total << '\n'
                << "# HELP dfs_node_http_responses_total HTTP responses emitted by this node.\n"
                << "# TYPE dfs_node_http_responses_total counter\n"
                << "dfs_node_http_responses_total " << node_metrics.http_responses_total << '\n'
                << "# HELP dfs_node_http_errors_total HTTP error responses emitted by this node.\n"
                << "# TYPE dfs_node_http_errors_total counter\n"
                << "dfs_node_http_errors_total " << node_metrics.http_errors_total << '\n'
                << "# HELP dfs_node_chunk_put_requests_total Chunk PUT requests received.\n"
                << "# TYPE dfs_node_chunk_put_requests_total counter\n"
                << "dfs_node_chunk_put_requests_total " << node_metrics.chunk_put_requests_total << '\n'
                << "# HELP dfs_node_chunk_get_requests_total Chunk GET requests received.\n"
                << "# TYPE dfs_node_chunk_get_requests_total counter\n"
                << "dfs_node_chunk_get_requests_total " << node_metrics.chunk_get_requests_total << '\n'
                << "# HELP dfs_node_chunk_delete_requests_total Chunk DELETE requests received.\n"
                << "# TYPE dfs_node_chunk_delete_requests_total counter\n"
                << "dfs_node_chunk_delete_requests_total " << node_metrics.chunk_delete_requests_total << '\n';
        respond(client, 200, "OK", metrics.str(), "text/plain; version=0.0.4; charset=utf-8");
        return;
    }
    if (request.method == "GET" && request.target == "/healthz") {
        const auto state = catalog.list();
        if (state) respond(client, 200, "OK", "{\"status\":\"ok\"}\n");
        else respond(client, 503, "Service Unavailable", "{\"status\":\"unavailable\"}\n");
        return;
    }
    if (!request.target.starts_with(kChunkPrefix)) {
        respond(client, 404, "Not Found", "{\"error\":\"not found\"}\n");
        return;
    }
    const std::string chunk_id(request.target.substr(kChunkPrefix.size()));
    if (chunk_id.empty() || chunk_id.find('/') != std::string::npos ||
        chunk_id.find('?') != std::string::npos) {
        respond(client, 400, "Bad Request", "{\"error\":\"invalid chunk id\"}\n");
        return;
    }
    if (request.method == "PUT") {
        if (request.body.size() > dfs::kMaxChunkSizeBytes) {
            respond(client, 413, "Content Too Large", "{\"error\":\"chunk exceeds limit\"}\n");
            return;
        }
        std::vector<std::byte> bytes(request.body.size());
        for (std::size_t i = 0; i < request.body.size(); ++i)
            bytes[i] = static_cast<std::byte>(static_cast<unsigned char>(request.body[i]));
        const auto stored = chunks.put(chunk_id, bytes);
        if (!stored) {
            respond(client, 400, "Bad Request", "{\"error\":\"chunk rejected\"}\n");
            return;
        }
        respond(client, 201, "Created", "{\"chunk_id\":\"" + chunk_id + "\",\"size_bytes\":" +
                std::to_string(stored.value().size_bytes) + "}\n");
        return;
    }
    if (request.method == "GET") {
        const auto loaded = chunks.get(chunk_id);
        if (!loaded) {
            respond(client, 404, "Not Found", "{\"error\":\"chunk unavailable\"}\n");
            return;
        }
        const auto& bytes = loaded.value();
        const char* data = bytes.empty() ? "" : reinterpret_cast<const char*>(bytes.data());
        const std::string_view body(data, bytes.size());
        respond(client, 200, "OK", body, "application/octet-stream");
        return;
    }
    if (request.method == "DELETE") {
        const auto removed = chunks.remove(chunk_id);
        if (!removed) {
            respond(client, 400, "Bad Request", "{\"error\":\"chunk removal failed\"}\n");
            return;
        }
        respond(client, 200, "OK", "{\"deleted\":true}\n");
        return;
    }
    respond(client, 405, "Method Not Allowed", "{\"error\":\"method not allowed\"}\n");
}

int run_node(const std::string& data_root, std::uint16_t port) {
    const int server = ::socket(AF_INET, SOCK_STREAM, 0);
    if (server < 0) {
        std::cerr << "unable to create node socket\n";
        return 1;
    }
    int reuse = 1;
    (void)::setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    if (::bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
        ::listen(server, 16) != 0) {
        std::cerr << "unable to bind node endpoint on 127.0.0.1:" << port << '\n';
        ::close(server);
        return 1;
    }

    listening_socket = server;
    std::signal(SIGINT, request_stop);
    std::signal(SIGTERM, request_stop);
    std::cout << "node ready on 127.0.0.1:" << port << " using " << data_root
              << std::endl;

    dfs::FileCatalog catalog(data_root);
    dfs::ChunkStore chunks(std::filesystem::path(data_root) / "chunks");
    while (!stop_requested) {
        const int client = ::accept(server, nullptr, nullptr);
        if (client < 0) {
            if (stop_requested) break;
            if (errno == EINTR) continue;
            std::cerr << "node endpoint accept failed\n";
            ::close(server);
            listening_socket = -1;
            return 1;
        }
        timeval timeout{2, 0};
        (void)::setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        ++node_metrics.http_requests_total;
        HttpRequest request;
        if (read_request(client, request)) handle_request(client, request, catalog, chunks);
        else respond(client, 400, "Bad Request", "{\"error\":\"malformed request\"}\n");
        ::close(client);
    }
    if (listening_socket >= 0) ::close(server);
    listening_socket = -1;
    std::cout << "node stopped" << std::endl;
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    std::uint16_t port = 8081;
    if (argc < 2 || argc > 3 || (argc == 3 && !parse_port(argv[2], port))) {
        std::cerr << "Usage: dfsnode <data-root> [port]\n"
                     "Node API binds to loopback at port 8081 by default.\n";
        return 2;
    }
    return run_node(argv[1], port);
}
