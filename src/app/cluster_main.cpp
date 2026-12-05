// dfs_cluster_cli: file-level client for a cluster of dfs_rpc_node processes.
//
// Cluster config file format (one directive per line, '#' starts a comment):
//   metadata ./cluster-metadata
//   replication_factor 3
//   node node-a 127.0.0.1 7411
//   node node-b 127.0.0.1 7412
#include "dfs/service/distributed_file_service.hpp"

#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {
struct ClusterConfig {
    std::filesystem::path metadata_root;
    std::size_t replication_factor{};
    std::vector<dfs::StorageNodeEndpoint> nodes;
};

void usage() {
    std::cerr << "Usage:\n"
              << "  dfs_cluster_cli CONFIG upload FILE_ID SOURCE\n"
              << "  dfs_cluster_cli CONFIG download FILE_ID DESTINATION\n"
              << "  dfs_cluster_cli CONFIG list\n"
              << "  dfs_cluster_cli CONFIG inspect FILE_ID\n"
              << "  dfs_cluster_cli CONFIG audit FILE_ID\n"
              << "  dfs_cluster_cli CONFIG repair FILE_ID\n";
}

bool parse_unsigned(const std::string& text, unsigned& value) {
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size();
}

dfs::Result<ClusterConfig> load_config(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) return dfs::Result<ClusterConfig>::failure("cannot open cluster config " + path.string());
    ClusterConfig config;
    std::string line;
    int line_number = 0;
    while (std::getline(input, line)) {
        ++line_number;
        const auto comment = line.find('#');
        if (comment != std::string::npos) line.erase(comment);
        std::istringstream fields(line);
        std::string directive;
        if (!(fields >> directive)) continue;
        const auto bad = [&](const std::string& why) {
            return dfs::Result<ClusterConfig>::failure(
                path.string() + ":" + std::to_string(line_number) + ": " + why);
        };
        std::string a, b, c, extra;
        if (directive == "metadata") {
            if (!(fields >> a) || (fields >> extra)) return bad("expected: metadata PATH");
            // Relative paths are resolved against the config file's directory.
            config.metadata_root = path.parent_path() / a;
        } else if (directive == "replication_factor") {
            unsigned factor = 0U;
            if (!(fields >> a) || (fields >> extra) || !parse_unsigned(a, factor) || factor == 0U)
                return bad("expected: replication_factor POSITIVE_INTEGER");
            config.replication_factor = factor;
        } else if (directive == "node") {
            unsigned port = 0U;
            if (!(fields >> a >> b >> c) || (fields >> extra) || !parse_unsigned(c, port) ||
                port == 0U || port > 65535U)
                return bad("expected: node NODE_ID HOST PORT");
            config.nodes.push_back({a, b, static_cast<std::uint16_t>(port)});
        } else {
            return bad("unknown directive '" + directive + "'");
        }
    }
    if (config.metadata_root.empty()) return dfs::Result<ClusterConfig>::failure("cluster config has no 'metadata' line");
    if (config.replication_factor == 0U) return dfs::Result<ClusterConfig>::failure("cluster config has no 'replication_factor' line");
    if (config.nodes.empty()) return dfs::Result<ClusterConfig>::failure("cluster config has no 'node' lines");
    return dfs::Result<ClusterConfig>::success(std::move(config));
}

const char* health_name(dfs::ReplicaHealth health) {
    switch (health) {
        case dfs::ReplicaHealth::healthy: return "healthy";
        case dfs::ReplicaHealth::missing: return "missing";
        case dfs::ReplicaHealth::unavailable: return "unavailable";
        case dfs::ReplicaHealth::corrupt: return "corrupt";
        case dfs::ReplicaHealth::repair_failed: return "repair-failed";
    }
    return "unknown";
}

int print_reports(const std::vector<dfs::ReplicaRepairReport>& reports) {
    bool all_complete = true;
    for (const auto& report : reports) {
        all_complete = all_complete && report.complete();
        std::cout << "chunk " << report.chunk_id.substr(0, 12) << "... complete="
                  << (report.complete() ? "yes" : "no") << '\n';
        for (const auto& observation : report.observations)
            std::cout << "  " << observation.node_id << " " << health_name(observation.health)
                      << ": " << observation.detail << '\n';
        for (const auto& id : report.repaired_node_ids) std::cout << "  repaired " << id << '\n';
        for (const auto& id : report.unresolved_node_ids) std::cout << "  unresolved " << id << '\n';
    }
    std::cout << (all_complete ? "all chunks fully replicated" : "some chunks are under-replicated") << '\n';
    return all_complete ? 0 : 1;
}
} // namespace

int main(int argc, char* argv[]) {
    if (argc < 3) { usage(); return 2; }
    const auto config = load_config(argv[1]);
    if (!config) { std::cerr << config.error() << '\n'; return 2; }
    const dfs::DistributedFileService service(
        config.value().nodes, config.value().replication_factor, config.value().metadata_root);
    const std::string command(argv[2]);

    if (command == "list" && argc == 3) {
        const auto files = service.list_files();
        if (!files) { std::cerr << files.error() << '\n'; return 1; }
        for (const auto& id : files.value()) std::cout << id << '\n';
        return 0;
    }
    if (argc < 4) { usage(); return 2; }
    const std::string file_id(argv[3]);

    if (command == "upload" && argc == 5) {
        const auto manifest = service.upload(argv[4], file_id);
        if (!manifest) { std::cerr << manifest.error() << '\n'; return 1; }
        std::cout << "uploaded " << file_id << " bytes=" << manifest.value().total_size_bytes
                  << " chunks=" << manifest.value().chunks.size()
                  << " replication_factor=" << config.value().replication_factor << '\n';
        return 0;
    }
    if (command == "download" && argc == 5) {
        const auto restored = service.download(file_id, argv[4]);
        if (!restored) { std::cerr << restored.error() << '\n'; return 1; }
        std::cout << "downloaded " << file_id << " to " << argv[4] << " (SHA-256 verified)\n";
        return 0;
    }
    if (command == "inspect" && argc == 4) {
        const auto manifest = service.metadata(file_id);
        if (!manifest) { std::cerr << manifest.error() << '\n'; return 1; }
        const auto& m = manifest.value();
        std::cout << "file " << m.file_id << " bytes=" << m.total_size_bytes << " sha256=" << m.sha256 << '\n';
        for (const auto& chunk : m.chunks)
            std::cout << "  " << chunk.sequence << " " << chunk.chunk_id << " bytes=" << chunk.size_bytes << '\n';
        return 0;
    }
    if ((command == "audit" || command == "repair") && argc == 4) {
        const auto reports = command == "audit" ? service.audit_file(file_id) : service.repair_file(file_id);
        if (!reports) { std::cerr << reports.error() << '\n'; return 1; }
        return print_reports(reports.value());
    }
    usage();
    return 2;
}
