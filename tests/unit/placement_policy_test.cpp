#include "dfs/storage/placement_policy.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace {
std::vector<dfs::StorageNode> nodes() {
    return {{"node-a", "127.0.0.1:8101"},
            {"node-b", "127.0.0.1:8102"},
            {"node-c", "127.0.0.1:8103"},
            {"node-d", "127.0.0.1:8104"}};
}
} // namespace

TEST(PlacementPolicyTest, SelectsDistinctReplicasDeterministically) {
    const dfs::PlacementPolicy policy;
    const auto healthy = nodes();
    const auto first = policy.select_replicas("file-3", healthy, 3U);
    ASSERT_TRUE(first) << first.error();
    ASSERT_EQ(first.value().size(), 3U);

    auto reversed = healthy;
    std::reverse(reversed.begin(), reversed.end());
    const auto second = policy.select_replicas("file-3", reversed, 3U);
    ASSERT_TRUE(second) << second.error();
    ASSERT_EQ(second.value().size(), first.value().size());
    for (std::size_t i = 0; i < first.value().size(); ++i)
        EXPECT_EQ(second.value()[i].node_id, first.value()[i].node_id);

    auto unique = first.value();
    std::sort(unique.begin(), unique.end(), [](const auto& left, const auto& right) {
        return left.node_id < right.node_id;
    });
    EXPECT_EQ(std::adjacent_find(unique.begin(), unique.end(), [](const auto& left,
                                                                  const auto& right) {
        return left.node_id == right.node_id;
    }), unique.end());
}

TEST(PlacementPolicyTest, SelectsAllNodesWhenReplicationFactorMatchesMembership) {
    const dfs::PlacementPolicy policy;
    const auto healthy = nodes();
    const auto selected = policy.select_replicas("chunk-1", healthy, healthy.size());
    ASSERT_TRUE(selected) << selected.error();
    ASSERT_EQ(selected.value().size(), healthy.size());
}

TEST(PlacementPolicyTest, RejectsEmptyChunkAndInvalidMembership) {
    const dfs::PlacementPolicy policy;
    EXPECT_FALSE(policy.select_replicas("", nodes(), 1U));
    EXPECT_FALSE(policy.select_replicas("chunk-1", {}, 1U));
    EXPECT_FALSE(policy.select_replicas("chunk-1", nodes(), 0U));
    EXPECT_FALSE(policy.select_replicas("chunk-1", nodes(), 5U));
    EXPECT_FALSE(policy.select_replicas("chunk-1", {{"", "127.0.0.1:1"}}, 1U));
    EXPECT_FALSE(policy.select_replicas("chunk-1", {{"node-a", ""}}, 1U));
    EXPECT_FALSE(policy.select_replicas(
        "chunk-1", {{"node-a", "127.0.0.1:1"}, {"node-a", "127.0.0.1:2"}}, 1U));
}
