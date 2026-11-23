#pragma once

#include "dfs/storage/chunk_storage.hpp"
#include "dfs/storage/placement_policy.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace dfs {

// Sends chunk writes to every selected replica. Reads try selected replicas in
// deterministic order. This is for a trusted local network; transport has no TLS.
class ReplicatedChunkStorage final : public ChunkStorage {
public:
    ReplicatedChunkStorage(std::vector<StorageNode> nodes, std::size_t replication_factor);

    [[nodiscard]] Result<ChunkWriteMetadata> put_chunk(
        const std::string& chunk_id, const std::vector<std::byte>& data) const override;
    [[nodiscard]] Result<std::vector<std::byte>> get_chunk(
        const std::string& chunk_id,
        const std::vector<std::string>& replica_node_ids = {}) const override;
    [[nodiscard]] Result<void> remove_chunk(
        const std::string& chunk_id,
        const std::vector<std::string>& replica_node_ids = {}) const override;

private:
    std::vector<StorageNode> nodes_;
    std::size_t replication_factor_;
};

} // namespace dfs
