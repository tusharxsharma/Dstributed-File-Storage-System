#pragma once

#include "dfs/common/result.hpp"
#include "dfs/storage/chunk_storage.hpp"
#include "dfs/storage/file_transfer.hpp"

#include <filesystem>
#include <memory>
#include <vector>

namespace dfs {

// Persistent local catalog for the single-node and CLI workflow. Metadata files
// live under <root>/manifests and chunks under <root>/chunks.
class FileCatalog {
public:
    explicit FileCatalog(std::filesystem::path root);
    FileCatalog(std::filesystem::path root,
                std::shared_ptr<const ChunkStorage> chunk_storage);

    // File IDs are unique within one catalog. Existing IDs must be deleted
    // before replacement; failed uploads may leave unreferenced chunks.
    [[nodiscard]] Result<FileManifest> upload(
        const std::filesystem::path& source, const std::string& file_id);

    [[nodiscard]] Result<std::vector<FileManifest>> list() const;
    [[nodiscard]] Result<FileManifest> inspect(const std::string& file_id) const;
    [[nodiscard]] Result<void> download(
        const std::string& file_id, const std::filesystem::path& destination) const;

    // Logical deletion first hides the manifest, then removes its chunks. A
    // tombstone lets a later call resume chunk cleanup after interruption.
    // Deleting an absent ID is an idempotent success.
    [[nodiscard]] Result<void> remove_file(const std::string& file_id);

    [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }

private:
    std::filesystem::path root_;
    std::filesystem::path chunks_root_;
    std::filesystem::path manifests_root_;
    std::shared_ptr<const ChunkStorage> chunk_storage_;
};

} // namespace dfs
