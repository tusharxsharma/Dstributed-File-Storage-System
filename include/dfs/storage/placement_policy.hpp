#pragma once

#include "dfs/common/result.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace dfs {

struct StorageNode {
    std::string node_id;
    std::string endpoint;
};

// Deterministic rendezvous hashing over the supplied healthy-node snapshot.
// Health probing and replica writes are handled by ReplicatedChunkStorage.
class PlacementPolicy {
public:
    [[nodiscard]] Result<std::vector<StorageNode>> select_replicas(
        const std::string& chunk_id,
        const std::vector<StorageNode>& healthy_nodes,
        std::size_t replication_factor) const;
};

} // namespace dfs
