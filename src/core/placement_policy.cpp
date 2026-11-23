#include "dfs/storage/placement_policy.hpp"

#include "dfs/common/checksum.hpp"

#include <algorithm>
#include <span>
#include <unordered_set>
#include <utility>

namespace dfs {

Result<std::vector<StorageNode>> PlacementPolicy::select_replicas(
    const std::string& chunk_id,
    const std::vector<StorageNode>& healthy_nodes,
    std::size_t replication_factor) const {
    if (chunk_id.empty())
        return Result<std::vector<StorageNode>>::failure("chunk id must not be empty");
    if (healthy_nodes.empty())
        return Result<std::vector<StorageNode>>::failure("no healthy storage nodes are available");
    if (replication_factor == 0U || replication_factor > healthy_nodes.size())
        return Result<std::vector<StorageNode>>::failure(
            "replication factor must be between one and the healthy node count");

    struct Candidate {
        std::string score;
        const StorageNode* node;
    };
    std::vector<Candidate> candidates;
    candidates.reserve(healthy_nodes.size());
    std::unordered_set<std::string> node_ids;
    for (const auto& node : healthy_nodes) {
        if (node.node_id.empty() || node.endpoint.empty())
            return Result<std::vector<StorageNode>>::failure(
                "storage node ID and endpoint must not be empty");
        if (!node_ids.insert(node.node_id).second)
            return Result<std::vector<StorageNode>>::failure("storage node IDs must be unique");

        std::string key = node.node_id;
        key.push_back('\0');
        key.append(chunk_id);
        const auto bytes = std::as_bytes(std::span<const char>(key.data(), key.size()));
        candidates.push_back(Candidate{Checksum::sha256(bytes), &node});
    }

    std::sort(candidates.begin(), candidates.end(), [](const Candidate& left,
                                                       const Candidate& right) {
        if (left.score != right.score) return left.score > right.score;
        return left.node->node_id < right.node->node_id;
    });

    std::vector<StorageNode> selected;
    selected.reserve(replication_factor);
    for (std::size_t i = 0; i < replication_factor; ++i)
        selected.push_back(*candidates[i].node);
    return Result<std::vector<StorageNode>>::success(std::move(selected));
}

} // namespace dfs
