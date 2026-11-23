#include "dfs/storage/replicated_chunk_storage.hpp"

#include "dfs/common/checksum.hpp"
#include "dfs/storage/chunk_store.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <charconv>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_set>

namespace dfs {
namespace {
constexpr std::size_t kMaxResponseBytes = kMaxChunkSizeBytes + 16U * 1024U;
constexpr auto kSocketTimeout = timeval{3, 0};

bool safe_chunk_id(const std::string& id) {
    if (id.empty() || id.size() > 128U) return false;
    for (const unsigned char ch : id) {
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '-' || ch == '_')) return false;
    }
    return true;
}

Result<std::vector<StorageNode>> resolve_nodes(
    const std::vector<StorageNode>& configured, const std::vector<std::string>& ids,
    const std::string& chunk_id, std::size_t replication_factor) {
    if (ids.empty()) return PlacementPolicy{}.select_replicas(chunk_id, configured, replication_factor);
    if (ids.size() > kMaxReplicaNodeCount)
        return Result<std::vector<StorageNode>>::failure("manifest replica list exceeds its limit");
    std::vector<StorageNode> result;
    std::unordered_set<std::string> seen;
    for (const auto& id : ids) {
        if (!seen.insert(id).second)
            return Result<std::vector<StorageNode>>::failure("manifest contains duplicate replica node ids");
        const auto found = std::find_if(configured.begin(), configured.end(), [&](const auto& node) {
            return node.node_id == id;
        });
        if (found == configured.end())
            return Result<std::vector<StorageNode>>::failure("manifest replica node is not configured: " + id);
        result.push_back(*found);
    }
    return Result<std::vector<StorageNode>>::success(std::move(result));
}

struct Endpoint {
    std::string host;
    std::string port;
};

Result<Endpoint> parse_endpoint(const std::string& endpoint) {
    const auto separator = endpoint.rfind(':');
    if (separator == std::string::npos || separator == 0U || separator + 1U == endpoint.size())
        return Result<Endpoint>::failure("endpoint must use host:port syntax");
    const std::string host = endpoint.substr(0U, separator);
    const std::string port = endpoint.substr(separator + 1U);
    if (host.size() > 253U) return Result<Endpoint>::failure("endpoint host is too long");
    for (const unsigned char ch : host) {
        const bool allowed = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                             (ch >= '0' && ch <= '9') || ch == '.' || ch == '-';
        if (!allowed) return Result<Endpoint>::failure("endpoint host contains invalid characters");
    }
    unsigned number = 0U;
    const auto parsed = std::from_chars(port.data(), port.data() + port.size(), number);
    if (parsed.ec != std::errc{} || parsed.ptr != port.data() + port.size() ||
        number == 0U || number > 65535U)
        return Result<Endpoint>::failure("endpoint port must be between 1 and 65535");
    return Result<Endpoint>::success(Endpoint{host, port});
}

class Socket {
public:
    explicit Socket(int value = -1) : value_(value) {}
    ~Socket() { if (value_ >= 0) ::close(value_); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    Socket(Socket&& other) noexcept : value_(other.value_) { other.value_ = -1; }
    Socket& operator=(Socket&& other) noexcept {
        if (this != &other) {
            if (value_ >= 0) ::close(value_);
            value_ = other.value_;
            other.value_ = -1;
        }
        return *this;
    }
    [[nodiscard]] int get() const noexcept { return value_; }
private:
    int value_;
};

bool send_all(int socket, std::string_view bytes) {
    std::size_t offset = 0U;
    while (offset < bytes.size()) {
        const auto count = ::send(socket, bytes.data() + offset, bytes.size() - offset, MSG_NOSIGNAL);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return false;
        offset += static_cast<std::size_t>(count);
    }
    return true;
}

bool connect_with_timeout(int socket, const sockaddr* address, socklen_t address_length) {
    const int original_flags = ::fcntl(socket, F_GETFL, 0);
    if (original_flags < 0 || ::fcntl(socket, F_SETFL, original_flags | O_NONBLOCK) != 0)
        return false;
    bool connected = false;
    const int result = ::connect(socket, address, address_length);
    if (result == 0) {
        connected = true;
    } else if (errno == EINPROGRESS) {
        pollfd descriptor{socket, POLLOUT, 0};
        const int ready = ::poll(&descriptor, 1, 3000);
        if (ready > 0 && (descriptor.revents & POLLOUT) != 0) {
            int error = 0;
            socklen_t error_size = sizeof(error);
            connected = ::getsockopt(socket, SOL_SOCKET, SO_ERROR, &error, &error_size) == 0 &&
                        error == 0;
        }
    }
    (void)::fcntl(socket, F_SETFL, original_flags);
    return connected;
}

struct HttpResponse {
    int status = 0;
    std::string body;
};

Result<HttpResponse> request(const StorageNode& node, std::string_view method,
                             const std::string& chunk_id,
                             std::string_view body = {}) {
    const auto endpoint = parse_endpoint(node.endpoint);
    if (!endpoint) return Result<HttpResponse>::failure(endpoint.error());

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* addresses = nullptr;
    const int lookup = ::getaddrinfo(endpoint.value().host.c_str(),
                                     endpoint.value().port.c_str(), &hints, &addresses);
    if (lookup != 0)
        return Result<HttpResponse>::failure(std::string("resolve node endpoint: ") +
                                              ::gai_strerror(lookup));

    Socket connected;
    std::string connect_error = "unable to connect to node";
    for (auto* address = addresses; address != nullptr; address = address->ai_next) {
        Socket candidate(::socket(address->ai_family, address->ai_socktype, address->ai_protocol));
        if (candidate.get() < 0) continue;
        (void)::setsockopt(candidate.get(), SOL_SOCKET, SO_RCVTIMEO,
                           &kSocketTimeout, sizeof(kSocketTimeout));
        (void)::setsockopt(candidate.get(), SOL_SOCKET, SO_SNDTIMEO,
                           &kSocketTimeout, sizeof(kSocketTimeout));
        if (connect_with_timeout(candidate.get(), address->ai_addr,
                                 static_cast<socklen_t>(address->ai_addrlen))) {
            connected = std::move(candidate);
            break;
        }
        connect_error = "connect to node failed";
    }
    ::freeaddrinfo(addresses);
    if (connected.get() < 0) return Result<HttpResponse>::failure(connect_error);

    const std::string route = chunk_id.empty() && method == "GET"
        ? "/healthz" : "/v1/chunks/" + chunk_id;
    std::string headers = std::string(method) + " " + route +
        " HTTP/1.1\r\nHost: " + endpoint.value().host + "\r\nConnection: close\r\n";
    if (method == "PUT") headers += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    headers += "\r\n";
    if (!send_all(connected.get(), headers) || !send_all(connected.get(), body))
        return Result<HttpResponse>::failure("send request to node failed");

    std::string response;
    char buffer[8192];
    while (true) {
        const auto count = ::recv(connected.get(), buffer, sizeof(buffer), 0);
        if (count == 0) break;
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) return Result<HttpResponse>::failure("receive node response failed or timed out");
        response.append(buffer, static_cast<std::size_t>(count));
        if (response.size() > kMaxResponseBytes)
            return Result<HttpResponse>::failure("node response exceeds the configured size limit");
    }

    const auto header_end = response.find("\r\n\r\n");
    if (header_end == std::string::npos)
        return Result<HttpResponse>::failure("node returned a malformed HTTP response");
    const auto line_end = response.find("\r\n");
    if (line_end == std::string::npos || line_end > header_end)
        return Result<HttpResponse>::failure("node response has no status line");
    std::istringstream status_line(response.substr(0U, line_end));
    std::string version;
    HttpResponse parsed_response;
    if (!(status_line >> version >> parsed_response.status) || version != "HTTP/1.1")
        return Result<HttpResponse>::failure("node returned an invalid HTTP status line");
    parsed_response.body.assign(response.data() + header_end + 4U,
                                response.size() - header_end - 4U);
    return Result<HttpResponse>::success(std::move(parsed_response));
}

} // namespace

ReplicatedChunkStorage::ReplicatedChunkStorage(
    std::vector<StorageNode> nodes, std::size_t replication_factor)
    : nodes_(std::move(nodes)), replication_factor_(replication_factor) {
    const auto checked = PlacementPolicy{}.select_replicas(
        "configuration-check", nodes_, replication_factor_);
    if (!checked) throw std::invalid_argument(checked.error());
}

Result<ChunkWriteMetadata> ReplicatedChunkStorage::put_chunk(
    const std::string& chunk_id, const std::vector<std::byte>& data) const {
    if (!safe_chunk_id(chunk_id))
        return Result<ChunkWriteMetadata>::failure("chunk id contains unsafe filename characters");
    if (data.size() > kMaxChunkSizeBytes)
        return Result<ChunkWriteMetadata>::failure("chunk exceeds the 4 MiB limit");
    std::vector<StorageNode> healthy_nodes;
    std::vector<std::string> unavailable_nodes;
    for (const auto& node : nodes_) {
        const auto health = request(node, "GET", "");
        if (health && health.value().status == 200 &&
            health.value().body.find("\"status\":\"ok\"") != std::string::npos) {
            healthy_nodes.push_back(node);
        } else {
            unavailable_nodes.push_back(node.node_id);
        }
    }
    if (healthy_nodes.size() < replication_factor_) {
        std::string message = "insufficient healthy nodes for replication factor " +
            std::to_string(replication_factor_) + " (healthy: " +
            std::to_string(healthy_nodes.size()) + ")";
        if (!unavailable_nodes.empty()) {
            message += "; unavailable:";
            for (const auto& id : unavailable_nodes) message += " " + id;
        }
        return Result<ChunkWriteMetadata>::failure(std::move(message));
    }
    const auto selected = PlacementPolicy{}.select_replicas(
        chunk_id, healthy_nodes, replication_factor_);
    if (!selected) return Result<ChunkWriteMetadata>::failure(selected.error());
    const char* payload = data.empty() ? "" : reinterpret_cast<const char*>(data.data());
    const std::string_view bytes(payload, data.size());
    for (const auto& node : selected.value()) {
        const auto stored = request(node, "PUT", chunk_id, bytes);
        if (!stored || stored.value().status != 201)
            return Result<ChunkWriteMetadata>::failure("replica write failed on " + node.node_id +
                (stored ? " (HTTP " + std::to_string(stored.value().status) + ")" :
                          ": " + stored.error()));
    }
    std::vector<std::string> node_ids;
    for (const auto& node : selected.value()) node_ids.push_back(node.node_id);
    return Result<ChunkWriteMetadata>::success({Checksum::sha256(data), std::move(node_ids)});
}

Result<std::vector<std::byte>> ReplicatedChunkStorage::get_chunk(
    const std::string& chunk_id, const std::vector<std::string>& replica_node_ids) const {
    if (!safe_chunk_id(chunk_id))
        return Result<std::vector<std::byte>>::failure("chunk id contains unsafe filename characters");
    const auto selected = resolve_nodes(nodes_, replica_node_ids, chunk_id, replication_factor_);
    if (!selected) return Result<std::vector<std::byte>>::failure(selected.error());
    std::string failures;
    for (const auto& node : selected.value()) {
        const auto loaded = request(node, "GET", chunk_id);
        if (loaded && loaded.value().status == 200) {
            std::vector<std::byte> data(loaded.value().body.size());
            for (std::size_t i = 0; i < data.size(); ++i)
                data[i] = static_cast<std::byte>(static_cast<unsigned char>(loaded.value().body[i]));
            return Result<std::vector<std::byte>>::success(std::move(data));
        }
        if (!failures.empty()) failures += "; ";
        failures += node.node_id + (loaded ? " returned HTTP " +
            std::to_string(loaded.value().status) : " failed: " + loaded.error());
    }
    return Result<std::vector<std::byte>>::failure("all selected replicas failed: " + failures);
}

Result<void> ReplicatedChunkStorage::remove_chunk(
    const std::string& chunk_id, const std::vector<std::string>& replica_node_ids) const {
    if (!safe_chunk_id(chunk_id))
        return Result<void>::failure("chunk id contains unsafe filename characters");
    const auto selected = resolve_nodes(nodes_, replica_node_ids, chunk_id, replication_factor_);
    if (!selected) return Result<void>::failure(selected.error());
    std::string failures;
    for (const auto& node : selected.value()) {
        const auto removed = request(node, "DELETE", chunk_id);
        if (removed && removed.value().status == 200) continue;
        if (!failures.empty()) failures += "; ";
        failures += node.node_id + (removed ? " returned HTTP " +
            std::to_string(removed.value().status) : " failed: " + removed.error());
    }
    if (!failures.empty()) return Result<void>::failure("replica deletion incomplete: " + failures);
    return Result<void>::success();
}

Result<void> ReplicatedChunkStorage::repair_chunk(
    const std::string& chunk_id, const std::vector<std::string>& replica_node_ids,
    std::uint64_t expected_size_bytes, const std::string& expected_sha256) const {
    if (!safe_chunk_id(chunk_id))
        return Result<void>::failure("chunk id contains unsafe filename characters");
    if (expected_size_bytes == 0U || expected_size_bytes > kMaxChunkSizeBytes)
        return Result<void>::failure("repair reference contains an invalid chunk size");
    const auto selected = resolve_nodes(nodes_, replica_node_ids, chunk_id, replication_factor_);
    if (!selected) return Result<void>::failure(selected.error());

    std::vector<std::byte> verified_source;
    std::unordered_set<std::string> healthy_replicas;
    for (const auto& node : selected.value()) {
        const auto loaded = request(node, "GET", chunk_id);
        if (!loaded || loaded.value().status != 200) continue;
        if (loaded.value().body.size() != expected_size_bytes) continue;
        std::vector<std::byte> payload(loaded.value().body.size());
        for (std::size_t index = 0; index < payload.size(); ++index)
            payload[index] = static_cast<std::byte>(
                static_cast<unsigned char>(loaded.value().body[index]));
        if (Checksum::sha256(payload) != expected_sha256) continue;
        healthy_replicas.insert(node.node_id);
        if (verified_source.empty()) verified_source = std::move(payload);
    }
    if (verified_source.empty())
        return Result<void>::failure(
            "repair found no replica matching the manifest size and checksum");

    const char* source = reinterpret_cast<const char*>(verified_source.data());
    const std::string_view bytes(source, verified_source.size());
    std::string failures;
    for (const auto& node : selected.value()) {
        if (healthy_replicas.contains(node.node_id)) continue;
        const auto health = request(node, "GET", "");
        if (!health || health.value().status != 200 ||
            health.value().body.find("\"status\":\"ok\"") == std::string::npos) {
            if (!failures.empty()) failures += "; ";
            failures += node.node_id + " is unavailable for repair";
            continue;
        }
        const auto stored = request(node, "PUT", chunk_id, bytes);
        if (!stored || stored.value().status != 201) {
            if (!failures.empty()) failures += "; ";
            failures += node.node_id + (stored ? " returned HTTP " +
                std::to_string(stored.value().status) : " failed: " + stored.error());
        }
    }
    if (!failures.empty()) return Result<void>::failure("chunk repair incomplete: " + failures);
    return Result<void>::success();
}

} // namespace dfs
