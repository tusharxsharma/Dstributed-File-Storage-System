#include "dfs/storage/file_catalog.hpp"

#include <iostream>
#include <string>

namespace {
void print_usage(std::ostream& output) {
    output << "Usage: dfsctl <data-root> <command> [arguments]\n"
              "Commands:\n"
              "  upload <source-file> <file-id>\n"
              "  list\n"
              "  inspect <file-id>\n"
              "  download <file-id> <destination-file>\n"
              "  delete <file-id>\n";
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
} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        print_usage(std::cerr);
        return 2;
    }

    dfs::FileCatalog catalog(argv[1]);
    const std::string command(argv[2]);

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
