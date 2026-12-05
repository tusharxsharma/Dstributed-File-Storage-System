#include "dfs/service/storage_node.hpp"

#include "dfs/common/checksum.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {
class StorageNodeTest : public ::testing::Test {
protected:
    void SetUp() override {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root_ = std::filesystem::temp_directory_path() /
                ("dfs-node-test-" + std::to_string(stamp));
    }
    void TearDown() override {
        std::error_code ignored;
        std::filesystem::remove_all(root_, ignored);
    }
    std::filesystem::path root_;

    static std::vector<std::byte> payload(const std::string& value) {
        std::vector<std::byte> bytes(value.size());
        for (std::size_t i = 0; i < value.size(); ++i) {
            bytes[i] = static_cast<std::byte>(static_cast<unsigned char>(value[i]));
        }
        return bytes;
    }
    static std::string id_of(const std::string& value) { return dfs::Checksum::sha256(payload(value)); }
};
} // namespace

TEST_F(StorageNodeTest, InitializesPersistsIdentityAndRejectsDifferentNodeId) {
    dfs::StorageNode first({"node-a", root_, 64U});
    ASSERT_TRUE(first.initialize());
    const auto status = first.status();
    ASSERT_TRUE(status) << status.error();
    EXPECT_EQ(status.value().node_id, "node-a");
    EXPECT_EQ(status.value().capacity_bytes, 64U);
    EXPECT_EQ(status.value().used_bytes, 0U);
    EXPECT_EQ(status.value().available_bytes, 64U);
    EXPECT_EQ(status.value().chunk_count, 0U);

    dfs::StorageNode same({"node-a", root_, 128U});
    EXPECT_TRUE(same.initialize());
    dfs::StorageNode different({"node-b", root_, 128U});
    EXPECT_FALSE(different.initialize());
}

TEST_F(StorageNodeTest, PutGetCapacityAndIdempotentRewrite) {
    dfs::StorageNode node({"node-a", root_, 5U});
    ASSERT_TRUE(node.initialize());
    ASSERT_TRUE(node.put_chunk(id_of("abc"), payload("abc")));
    auto status = node.status();
    ASSERT_TRUE(status) << status.error();
    EXPECT_EQ(status.value().used_bytes, 3U);
    EXPECT_EQ(status.value().chunk_count, 1U);

    // Same content, same ID: deduplicated, no extra space used.
    ASSERT_TRUE(node.put_chunk(id_of("abc"), payload("abc")));
    status = node.status();
    ASSERT_TRUE(status) << status.error();
    EXPECT_EQ(status.value().used_bytes, 3U);
    EXPECT_EQ(status.value().chunk_count, 1U);

    EXPECT_FALSE(node.put_chunk(id_of("xyz"), payload("xyz")));  // 3 + 3 > 5
    const auto retrieved = node.get_chunk(id_of("abc"));
    ASSERT_TRUE(retrieved) << retrieved.error();
    EXPECT_EQ(retrieved.value(), payload("abc"));
}

TEST_F(StorageNodeTest, RejectsIdThatIsNotThePayloadHash) {
    dfs::StorageNode node({"node-a", root_, 64U});
    ASSERT_TRUE(node.initialize());
    EXPECT_FALSE(node.put_chunk("chunk-1", payload("abc")));
    EXPECT_FALSE(node.put_chunk(id_of("abc"), payload("abd")));
}

TEST_F(StorageNodeTest, RejectsUnsafeIdsAndOversizedPayloads) {
    dfs::StorageNode node({"node-a", root_, 8U});
    ASSERT_TRUE(node.initialize());
    EXPECT_FALSE(node.put_chunk("../escape", payload("x")));
    std::vector<std::byte> oversized(dfs::kMaxChunkSizeBytes + 1U);
    EXPECT_FALSE(node.put_chunk(dfs::Checksum::sha256(oversized), oversized));
    EXPECT_FALSE(node.get_chunk("../escape"));
}

TEST_F(StorageNodeTest, CorruptExistingChunkIsDetectedAndReplacedByVerifiedPut) {
    dfs::StorageNode node({"node-a", root_, 64U});
    ASSERT_TRUE(node.initialize());
    const auto id = id_of("original");
    ASSERT_TRUE(node.put_chunk(id, payload("original")));
    const auto path = root_ / "chunks" / (id + ".chunk");
    {
        std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
        ASSERT_TRUE(file);
        file.seekp(71);
        file.put('X');
    }
    EXPECT_FALSE(node.get_chunk(id));
    ASSERT_TRUE(node.put_chunk(id, payload("original")));
    const auto repaired = node.get_chunk(id);
    ASSERT_TRUE(repaired) << repaired.error();
    EXPECT_EQ(repaired.value(), payload("original"));
}

TEST_F(StorageNodeTest, SharedRootQuotaIsSerializedAcrossInstances) {
    dfs::StorageNode first({"node-a", root_, 8U});
    dfs::StorageNode second({"node-a", root_, 8U});
    ASSERT_TRUE(first.initialize());
    ASSERT_TRUE(second.initialize());
    std::atomic_int successes{0};
    std::thread one([&] { if (first.put_chunk(id_of("12345"), payload("12345"))) ++successes; });
    std::thread two([&] { if (second.put_chunk(id_of("67890"), payload("67890"))) ++successes; });
    one.join();
    two.join();
    EXPECT_EQ(successes.load(), 1);
    const auto status = first.status();
    ASSERT_TRUE(status) << status.error();
    EXPECT_EQ(status.value().used_bytes, 5U);
    EXPECT_EQ(status.value().chunk_count, 1U);
}

TEST_F(StorageNodeTest, MissingChunkAndUninitializedNodeReturnErrors) {
    dfs::StorageNode node({"node-a", root_, 64U});
    EXPECT_FALSE(node.status());
    EXPECT_FALSE(node.get_chunk(id_of("absent")));
    ASSERT_TRUE(node.initialize());
    EXPECT_FALSE(node.get_chunk(id_of("absent")));
}
