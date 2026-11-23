#include "dfs/storage/file_catalog.hpp"
#include "dfs/storage/chunk_store.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {
class FileCatalogTest : public ::testing::Test {
protected:
    void SetUp() override {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root_ = std::filesystem::temp_directory_path() /
                ("dfs-catalog-test-" + std::to_string(stamp));
        std::filesystem::create_directories(root_);
    }

    void TearDown() override {
        std::error_code ignored;
        std::filesystem::remove_all(root_, ignored);
    }

    void write_file(const std::filesystem::path& path, const std::vector<char>& bytes) {
        std::ofstream output(path, std::ios::binary);
        ASSERT_TRUE(output);
        if (!bytes.empty()) {
            output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
        ASSERT_TRUE(output);
    }

    static std::vector<char> read_file(const std::filesystem::path& path) {
        std::ifstream input(path, std::ios::binary);
        return std::vector<char>(std::istreambuf_iterator<char>(input),
                                 std::istreambuf_iterator<char>());
    }

    std::filesystem::path root_;
};
} // namespace

TEST_F(FileCatalogTest, PersistsListsInspectsAndDownloadsAcrossInstances) {
    const auto source = root_ / "source.bin";
    const std::vector<char> original{'c', 'a', 't', 'a', 'l', 'o', 'g'};
    write_file(source, original);

    const auto uploaded = dfs::FileCatalog(root_ / "store").upload(source, "alpha-1");
    ASSERT_TRUE(uploaded) << uploaded.error();

    const dfs::FileCatalog reopened(root_ / "store");
    const auto listed = reopened.list();
    ASSERT_TRUE(listed) << listed.error();
    ASSERT_EQ(listed.value().size(), 1U);
    EXPECT_EQ(listed.value().front().file_id, "alpha-1");

    const auto inspected = reopened.inspect("alpha-1");
    ASSERT_TRUE(inspected) << inspected.error();
    EXPECT_EQ(inspected.value().sha256, uploaded.value().sha256);
    EXPECT_EQ(inspected.value().total_size_bytes, original.size());

    const auto destination = root_ / "restored.bin";
    const auto downloaded = reopened.download("alpha-1", destination);
    ASSERT_TRUE(downloaded) << downloaded.error();
    EXPECT_EQ(read_file(destination), original);
}

TEST_F(FileCatalogTest, ListsFilesInStableOrderAndIgnoresDeletionTombstones) {
    const auto source = root_ / "source.bin";
    write_file(source, std::vector<char>{'x'});
    dfs::FileCatalog catalog(root_ / "store");
    ASSERT_TRUE(catalog.upload(source, "zeta"));
    ASSERT_TRUE(catalog.upload(source, "alpha"));

    const auto tombstone = root_ / "store" / "manifests" / "zeta.manifest.deleting";
    std::filesystem::rename(
        root_ / "store" / "manifests" / "zeta.manifest", tombstone);

    const auto listed = catalog.list();
    ASSERT_TRUE(listed) << listed.error();
    ASSERT_EQ(listed.value().size(), 1U);
    EXPECT_EQ(listed.value().front().file_id, "alpha");
}

TEST_F(FileCatalogTest, RejectsUnsafeAndDuplicateIds) {
    const auto source = root_ / "source.bin";
    write_file(source, std::vector<char>{'x'});
    dfs::FileCatalog catalog(root_ / "store");

    EXPECT_FALSE(catalog.upload(source, "../escape"));
    ASSERT_TRUE(catalog.upload(source, "safe-id"));
    const auto duplicate = catalog.upload(source, "safe-id");
    ASSERT_FALSE(duplicate);
    EXPECT_NE(duplicate.error().find("already exists"), std::string::npos);
    EXPECT_FALSE(catalog.inspect("../escape"));
    EXPECT_FALSE(std::filesystem::exists(root_ / "escape.manifest"));
}

TEST_F(FileCatalogTest, RejectsSymbolicLinksForCatalogMetadataPaths) {
    const auto source = root_ / "source.bin";
    write_file(source, std::vector<char>{'x'});
    dfs::FileCatalog catalog(root_ / "store");
    ASSERT_TRUE(catalog.upload(source, "real-file"));

    const auto manifests = root_ / "store" / "manifests";
    const auto alias = manifests / "alias.manifest";
    std::filesystem::create_symlink(manifests / "real-file.manifest", alias);

    const auto listed = catalog.list();
    ASSERT_TRUE(listed) << listed.error();
    ASSERT_EQ(listed.value().size(), 1U);
    EXPECT_EQ(listed.value().front().file_id, "real-file");
    const auto inspected = catalog.inspect("alias");
    ASSERT_FALSE(inspected);
    EXPECT_NE(inspected.error().find("symbolic link"), std::string::npos);
    const auto deleted = catalog.remove_file("alias");
    ASSERT_FALSE(deleted);
    EXPECT_NE(deleted.error().find("symbolic link"), std::string::npos);
    EXPECT_TRUE(std::filesystem::is_symlink(alias));
}

TEST_F(FileCatalogTest, DeleteHidesManifestAndRemovesChunksIdempotently) {
    const auto source = root_ / "large-source.bin";
    std::vector<char> original(dfs::kMaxChunkSizeBytes + 91U, 'q');
    write_file(source, original);
    dfs::FileCatalog catalog(root_ / "store");

    const auto uploaded = catalog.upload(source, "delete-me");
    ASSERT_TRUE(uploaded) << uploaded.error();
    ASSERT_EQ(uploaded.value().chunks.size(), 2U);
    dfs::ChunkStore chunks(root_ / "store" / "chunks");
    for (const auto& reference : uploaded.value().chunks) {
        ASSERT_TRUE(chunks.get(reference.chunk_id));
    }

    ASSERT_TRUE(catalog.remove_file("delete-me"));
    EXPECT_FALSE(catalog.inspect("delete-me"));
    for (const auto& reference : uploaded.value().chunks) {
        EXPECT_FALSE(chunks.get(reference.chunk_id));
    }
    EXPECT_FALSE(std::filesystem::exists(
        root_ / "store" / "manifests" / "delete-me.manifest.deleting"));
    EXPECT_TRUE(catalog.remove_file("delete-me"));
}

TEST_F(FileCatalogTest, ResumesChunkCleanupFromDeletionTombstone) {
    const auto source = root_ / "large-source.bin";
    write_file(source, std::vector<char>(dfs::kMaxChunkSizeBytes + 17U, 'r'));
    dfs::FileCatalog catalog(root_ / "store");

    const auto uploaded = catalog.upload(source, "resume-delete");
    ASSERT_TRUE(uploaded) << uploaded.error();
    const auto manifest_path = root_ / "store" / "manifests" / "resume-delete.manifest";
    const auto tombstone_path = root_ / "store" / "manifests" /
                                "resume-delete.manifest.deleting";
    std::filesystem::rename(manifest_path, tombstone_path);
    ASSERT_TRUE(dfs::ChunkStore(root_ / "store" / "chunks").remove(
        uploaded.value().chunks.front().chunk_id));

    const auto listed = catalog.list();
    ASSERT_TRUE(listed) << listed.error();
    EXPECT_TRUE(listed.value().empty());

    const auto resumed = catalog.remove_file("resume-delete");
    ASSERT_TRUE(resumed) << resumed.error();
    EXPECT_FALSE(std::filesystem::exists(tombstone_path));
    for (const auto& reference : uploaded.value().chunks) {
        EXPECT_FALSE(dfs::ChunkStore(root_ / "store" / "chunks").get(reference.chunk_id));
    }
}
