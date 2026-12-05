#include "dfs/service/distributed_file_service.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace {
class DistributedFileServiceTest : public ::testing::Test {
protected:
    void SetUp() override {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root_ = std::filesystem::temp_directory_path() / ("dfs-distributed-file-test-" + std::to_string(stamp));
        std::filesystem::create_directories(root_);
        for (const std::string id : {"node-a", "node-b", "node-c"}) {
            nodes_.push_back(std::make_unique<dfs::StorageNode>(
                dfs::StorageNodeConfig{id, root_ / id, 64ULL * 1024ULL * 1024ULL}));
            ASSERT_TRUE(nodes_.back()->initialize());
            servers_.push_back(std::make_unique<dfs::StorageNodeRpcServer>(*nodes_.back()));
            ASSERT_TRUE(servers_.back()->start());
            endpoints_.push_back({id, "127.0.0.1", servers_.back()->port()});
        }
    }
    void TearDown() override {
        for (auto& server : servers_) server->stop();
        std::error_code ignored;
        std::filesystem::remove_all(root_, ignored);
    }

    dfs::DistributedFileService service() const {
        return dfs::DistributedFileService(endpoints_, 2U, root_ / "metadata");
    }

    // 2.25 chunks: two full 4 MiB chunks and a partial last chunk.
    std::filesystem::path write_source(const std::string& name) const {
        const auto path = root_ / name;
        std::ofstream output(path, std::ios::binary);
        const std::size_t size = dfs::kMaxChunkSizeBytes * 2U + dfs::kMaxChunkSizeBytes / 4U;
        for (std::size_t i = 0; i < size; ++i) output.put(static_cast<char>((i * 131U) % 251U));
        return path;
    }

    static std::vector<char> read_all(const std::filesystem::path& path) {
        std::ifstream input(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    }

    void stop_node(const std::string& node_id) {
        for (std::size_t i = 0; i < endpoints_.size(); ++i)
            if (endpoints_[i].node_id == node_id) servers_[i]->stop();
    }

    std::filesystem::path root_;
    std::vector<std::unique_ptr<dfs::StorageNode>> nodes_;
    std::vector<std::unique_ptr<dfs::StorageNodeRpcServer>> servers_;
    std::vector<dfs::StorageNodeEndpoint> endpoints_;
};
} // namespace

TEST_F(DistributedFileServiceTest, UploadsAndDownloadsMultiChunkFileAcrossNodes) {
    const auto source = write_source("source.bin");
    const auto uploaded = service().upload(source, "report");
    ASSERT_TRUE(uploaded) << uploaded.error();
    EXPECT_EQ(uploaded.value().chunks.size(), 3U);

    const auto destination = root_ / "restored.bin";
    const auto restored = service().download("report", destination);
    ASSERT_TRUE(restored) << restored.error();
    EXPECT_EQ(read_all(source), read_all(destination));

    const auto files = service().list_files();
    ASSERT_TRUE(files) << files.error();
    EXPECT_EQ(files.value(), std::vector<std::string>{"report"});
}

TEST_F(DistributedFileServiceTest, DownloadSurvivesOneNodeFailure) {
    const auto source = write_source("source.bin");
    ASSERT_TRUE(service().upload(source, "report"));
    stop_node("node-b");
    const auto destination = root_ / "restored.bin";
    const auto restored = service().download("report", destination);
    ASSERT_TRUE(restored) << restored.error();
    EXPECT_EQ(read_all(source), read_all(destination));
}

TEST_F(DistributedFileServiceTest, ChunkLostOnEveryReplicaCannotBeRepairedOrDownloaded) {
    const auto source = write_source("source.bin");
    const auto uploaded = service().upload(source, "report");
    ASSERT_TRUE(uploaded) << uploaded.error();
    const auto& lost_chunk = uploaded.value().chunks[1].chunk_id;
    for (const auto& endpoint : endpoints_)
        std::filesystem::remove(root_ / endpoint.node_id / "chunks" / (lost_chunk + ".chunk"));

    const auto repaired = service().repair_file("report");
    ASSERT_TRUE(repaired) << repaired.error();
    EXPECT_TRUE(repaired.value()[0].complete());
    EXPECT_FALSE(repaired.value()[1].complete());
    EXPECT_TRUE(repaired.value()[1].source_node_id.empty());
    EXPECT_FALSE(service().download("report", root_ / "restored.bin"));
}

TEST_F(DistributedFileServiceTest, RepairCopiesFromSurvivingReplica) {
    const auto source = write_source("source.bin");
    const auto uploaded = service().upload(source, "report");
    ASSERT_TRUE(uploaded) << uploaded.error();
    const auto& chunk = uploaded.value().chunks[0].chunk_id;
    const auto targets = dfs::DistributedChunkService(endpoints_, 2U).placement(chunk);
    ASSERT_TRUE(targets);
    const auto damaged = targets.value()[0].node_id;
    ASSERT_TRUE(std::filesystem::remove(root_ / damaged / "chunks" / (chunk + ".chunk")));

    const auto before = service().audit_file("report");
    ASSERT_TRUE(before) << before.error();
    EXPECT_FALSE(before.value()[0].complete());

    const auto repaired = service().repair_file("report");
    ASSERT_TRUE(repaired) << repaired.error();
    for (const auto& report : repaired.value()) EXPECT_TRUE(report.complete());
    ASSERT_EQ(repaired.value()[0].repaired_node_ids.size(), 1U);
    EXPECT_EQ(repaired.value()[0].repaired_node_ids[0], damaged);
}

TEST_F(DistributedFileServiceTest, IdenticalFilesShareChunks) {
    const auto source = write_source("source.bin");
    ASSERT_TRUE(service().upload(source, "first"));
    std::uint64_t used_after_first = 0U;
    for (const auto& node : nodes_) used_after_first += node->status().value().used_bytes;
    ASSERT_TRUE(service().upload(source, "second"));
    std::uint64_t used_after_second = 0U;
    for (const auto& node : nodes_) used_after_second += node->status().value().used_bytes;
    EXPECT_EQ(used_after_first, used_after_second);
}

TEST_F(DistributedFileServiceTest, UnknownFileIsAnError) {
    EXPECT_FALSE(service().download("absent", root_ / "out.bin"));
    EXPECT_FALSE(service().audit_file("absent"));
}
