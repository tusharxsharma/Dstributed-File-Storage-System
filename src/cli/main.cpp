#include "dfs/storage/file_catalog.hpp"
#if defined(__unix__) || defined(__APPLE__)
#include "dfs/storage/replicated_chunk_storage.hpp"
#endif

#include <charconv>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {
void print_usage(std::ostream& output) {
    output << "Usage: dfsctl <data-root> <command> [arguments]\n"
              "Commands:\n"
              "  upload <source-file> <file-id>\n"
              "  list\n"
              "  inspect <file-id>\n"
              "  download <file-id> <destination-file>\n"
              "  delete <file-id>\n";
#if defined(__unix__) || defined(__APPLE__)
    output <<
              "  remote-upload <source-file> <file-id> <replicas> <node-id=host:port>...\n"
              "  remote-download <file-id> <destination-file> <replicas> <node-id=host:port>...\n"
              "  remote-delete <file-id> <replicas> <node-id=host:port>...\n"
              "  remote-repair <file-id> <replicas> <node-id=host:port>...\n";
#endif
    output << "  remote-list\n"
              "  remote-inspect <file-id>\n";
}

int report_error(const std::string& error) {
    std::cerr << "error: " << error << '\n';
    return 1;
}

void print_manifest(const dfs::FileManifest& manifest) {
    std::cout << "file_id: " << manifest.file_id << '\n'
              << "size_bytes: " << manifest.total_size_bytes << '\n'
              << "sha256: " << manifest.sha256 << '\n'
              << "chunks: " << manifest.chunks.size() << '\n';
}

#if defined(__unix__) || defined(__APPLE__)
bool parse_unsigned(const char* value, std::size_t& parsed) {
    const std::string text(value);
    if (text.empty()) return false;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

std::shared_ptr<const dfs::ChunkStorage> make_remote_storage(
    int argc, char** argv, int replicas_index, int nodes_begin) {
    std::size_t replicas = 0U;
    if (!parse_unsigned(argv[replicas_index], replicas)) return {};
    std::vector<dfs::StorageNode> nodes;
    for (int i = nodes_begin; i < argc; ++i) {
        const std::string spec(argv[i]);
        const auto separator = spec.find('=');
        if (separator == std::string::npos || separator == 0U || separator + 1U == spec.size())
            return {};
        nodes.push_back({spec.substr(0U, separator), spec.substr(separator + 1U)});
    }
    try {
        return std::make_shared<dfs::ReplicatedChunkStorage>(std::move(nodes), replicas);
    } catch (const std::exception&) {
        return {};
    }
}
#endif
} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        print_usage(std::cerr);
        return 2;
    }

    dfs::FileCatalog catalog(argv[1]);
    const std::string command(argv[2]);

#if defined(__unix__) || defined(__APPLE__)
    if (command == "remote-upload" && argc >= 7) {
        const auto storage = make_remote_storage(argc, argv, 5, 6);
        if (!storage) return report_error("invalid replica count or node list");
        dfs::FileCatalog remote_catalog(argv[1], storage);
        const auto uploaded = remote_catalog.upload(argv[3], argv[4]);
        if (!uploaded) return report_error(uploaded.error());
        print_manifest(uploaded.value());
        return 0;
    }
    if (command == "remote-download" && argc >= 7) {
        const auto storage = make_remote_storage(argc, argv, 5, 6);
        if (!storage) return report_error("invalid replica count or node list");
        dfs::FileCatalog remote_catalog(argv[1], storage);
        const auto downloaded = remote_catalog.download(argv[3], argv[4]);
        if (!downloaded) return report_error(downloaded.error());
        std::cout << "downloaded " << argv[3] << " from replicas to " << argv[4] << '\n';
        return 0;
    }
    if (command == "remote-delete" && argc >= 6) {
        const auto storage = make_remote_storage(argc, argv, 4, 5);
        if (!storage) return report_error("invalid replica count or node list");
        dfs::FileCatalog remote_catalog(argv[1], storage);
        const auto removed = remote_catalog.remove_file(argv[3]);
        if (!removed) return report_error(removed.error());
        std::cout << "deleted " << argv[3] << " from replicas\n";
        return 0;
    }
    if (command == "remote-repair" && argc >= 6) {
        const auto storage = make_remote_storage(argc, argv, 4, 5);
        if (!storage) return report_error("invalid replica count or node list");
        const auto replicated = std::dynamic_pointer_cast<const dfs::ReplicatedChunkStorage>(storage);
        if (!replicated) return report_error("repair requires replicated chunk storage");
        const auto manifest = catalog.inspect(argv[3]);
        if (!manifest) return report_error(manifest.error());
        for (const auto& chunk : manifest.value().chunks) {
            const auto repaired = replicated->repair_chunk(
                chunk.chunk_id, chunk.replica_node_ids, chunk.size_bytes, chunk.sha256);
            if (!repaired) return report_error(chunk.chunk_id + ": " + repaired.error());
        }
        std::cout << "verified replica set for " << argv[3] << " across "
                  << manifest.value().chunks.size() << " chunks\n";
        return 0;
    }
#endif
    if (command == "remote-list" && argc == 3) {
        const auto manifests = catalog.list();
        if (!manifests) return report_error(manifests.error());
        if (manifests.value().empty()) {
            std::cout << "no files\n";
            return 0;
        }
        for (const auto& manifest : manifests.value()) {
            std::cout << manifest.file_id << '\t' << manifest.total_size_bytes << '\t'
                      << manifest.chunks.size() << '\n';
        }
        return 0;
    }
    if (command == "remote-inspect" && argc == 4) {
        const auto manifest = catalog.inspect(argv[3]);
        if (!manifest) return report_error(manifest.error());
        print_manifest(manifest.value());
        for (const auto& chunk : manifest.value().chunks) {
            std::cout << "chunk[" << chunk.sequence << "]: " << chunk.chunk_id << '\t'
                      << chunk.size_bytes << '\t' << chunk.sha256 << "\treplicas=";
            for (std::size_t index = 0; index < chunk.replica_node_ids.size(); ++index) {
                if (index != 0U) std::cout << ',';
                std::cout << chunk.replica_node_ids[index];
            }
            std::cout << '\n';
        }
        return 0;
    }

    if (command == "upload" && argc == 5) {
        const auto uploaded = catalog.upload(argv[3], argv[4]);
        if (!uploaded) return report_error(uploaded.error());
        print_manifest(uploaded.value());
        return 0;
    }
    if (command == "list" && argc == 3) {
        const auto manifests = catalog.list();
        if (!manifests) return report_error(manifests.error());
        if (manifests.value().empty()) {
            std::cout << "no files\n";
            return 0;
        }
        for (const auto& manifest : manifests.value()) {
            std::cout << manifest.file_id << '\t' << manifest.total_size_bytes << '\t'
                      << manifest.chunks.size() << '\n';
        }
        return 0;
    }
    if (command == "inspect" && argc == 4) {
        const auto manifest = catalog.inspect(argv[3]);
        if (!manifest) return report_error(manifest.error());
        print_manifest(manifest.value());
        for (const auto& chunk : manifest.value().chunks) {
            std::cout << "chunk[" << chunk.sequence << "]: " << chunk.chunk_id << '\t'
                      << chunk.size_bytes << '\t' << chunk.sha256 << '\n';
        }
        return 0;
    }
    if (command == "download" && argc == 5) {
        const auto downloaded = catalog.download(argv[3], argv[4]);
        if (!downloaded) return report_error(downloaded.error());
        std::cout << "downloaded " << argv[3] << " to " << argv[4] << '\n';
        return 0;
    }
    if (command == "delete" && argc == 4) {
        const auto removed = catalog.remove_file(argv[3]);
        if (!removed) return report_error(removed.error());
        std::cout << "deleted " << argv[3] << '\n';
        return 0;
    }

    print_usage(std::cerr);
    return 2;
}
