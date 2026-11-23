#pragma once

#include "dfs/common/result.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace dfs {

inline constexpr std::size_t kMaxChunkSizeBytes = 4U * 1024U * 1024U;
inline constexpr std::size_t kMaxReplicaNodeCount = 64U;

struct ChunkWriteMetadata {
    std::string sha256;
    std::vector<std::string> replica_node_ids;
};

// Transfer-facing storage contract. Implementations own the durability and
// verification behavior for one chunk; file transfer owns whole-file checks.
class ChunkStorage {
public:
    virtual ~ChunkStorage() = default;

    [[nodiscard]] virtual Result<ChunkWriteMetadata> put_chunk(
        const std::string& chunk_id, const std::vector<std::byte>& data) const = 0;
    [[nodiscard]] virtual Result<std::vector<std::byte>> get_chunk(
        const std::string& chunk_id,
        const std::vector<std::string>& replica_node_ids = {}) const = 0;
    [[nodiscard]] virtual Result<void> remove_chunk(
        const std::string& chunk_id,
        const std::vector<std::string>& replica_node_ids = {}) const = 0;
};

} // namespace dfs
