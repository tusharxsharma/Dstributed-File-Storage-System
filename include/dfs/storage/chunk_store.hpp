#pragma once

#include "dfs/common/result.hpp"
#include "dfs/storage/chunk_storage.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace dfs {

struct ChunkInfo {
    std::string id;
    std::filesystem::path path;
    std::size_t size_bytes{};
    std::string sha256;
};

class ChunkStore : public ChunkStorage {
public:
    explicit ChunkStore(std::filesystem::path root);

    // Persists one bounded-size chunk through a temporary file and rename.
    [[nodiscard]] Result<ChunkInfo> put(const std::string& chunk_id,
                                        const std::vector<std::byte>& data) const;

    // Reads a chunk and verifies its SHA-256 digest before returning it.
    [[nodiscard]] Result<std::vector<std::byte>> get(const std::string& chunk_id) const;

    // Removes one chunk. Removing a missing chunk is an idempotent success.
    [[nodiscard]] Result<void> remove(const std::string& chunk_id) const;

    [[nodiscard]] Result<ChunkWriteMetadata> put_chunk(
        const std::string& chunk_id, const std::vector<std::byte>& data) const override;
    [[nodiscard]] Result<std::vector<std::byte>> get_chunk(
        const std::string& chunk_id,
        const std::vector<std::string>& replica_node_ids = {}) const override {
        (void)replica_node_ids;
        return get(chunk_id);
    }
    [[nodiscard]] Result<void> remove_chunk(
        const std::string& chunk_id,
        const std::vector<std::string>& replica_node_ids = {}) const override {
        (void)replica_node_ids;
        return remove(chunk_id);
    }

    [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }

private:
    [[nodiscard]] Result<std::filesystem::path> path_for(const std::string& chunk_id) const;
    std::filesystem::path root_;
};

} // namespace dfs
