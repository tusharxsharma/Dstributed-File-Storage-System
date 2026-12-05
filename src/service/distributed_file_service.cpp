#include "dfs/service/distributed_file_service.hpp"

#include "dfs/storage/chunk_repository.hpp"
#include "dfs/storage/file_transfer.hpp"

#include <utility>

namespace dfs {
namespace {
class ReplicatedChunkRepository final : public ChunkRepository {
public:
    explicit ReplicatedChunkRepository(const DistributedChunkService& cluster) : cluster_(cluster) {}
    [[nodiscard]] Result<void> put(
        const std::string& chunk_id, const std::vector<std::byte>& data) const override {
        const auto stored = cluster_.put_chunk(chunk_id, data);
        if (!stored) return Result<void>::failure(stored.error());
        return Result<void>::success();
    }
    [[nodiscard]] Result<std::vector<std::byte>> get(const std::string& chunk_id) const override {
        return cluster_.get_chunk(chunk_id);
    }

private:
    const DistributedChunkService& cluster_;
};
} // namespace

DistributedFileService::DistributedFileService(
    std::vector<StorageNodeEndpoint> nodes, std::size_t replication_factor,
    std::filesystem::path metadata_root)
    : chunks_(nodes, replication_factor),
      repair_(std::move(nodes), replication_factor),
      catalog_(std::move(metadata_root)) {}

Result<FileManifest> DistributedFileService::upload(
    const std::filesystem::path& source, const std::string& file_id) const {
    const auto manifest = FileTransfer::upload(source, file_id, ReplicatedChunkRepository(chunks_));
    if (!manifest) return manifest;
    const auto saved = catalog_.save(manifest.value());
    if (!saved) {
        return Result<FileManifest>::failure(
            "chunks were replicated but manifest publication failed: " + saved.error());
    }
    return manifest;
}

Result<void> DistributedFileService::download(
    const std::string& file_id, const std::filesystem::path& destination) const {
    const auto manifest = catalog_.load(file_id);
    if (!manifest) return Result<void>::failure(manifest.error());
    return FileTransfer::download(manifest.value(), ReplicatedChunkRepository(chunks_), destination);
}

Result<FileManifest> DistributedFileService::metadata(const std::string& file_id) const {
    return catalog_.load(file_id);
}

Result<std::vector<std::string>> DistributedFileService::list_files() const {
    return catalog_.list();
}

Result<std::vector<ReplicaRepairReport>> DistributedFileService::audit_file(
    const std::string& file_id) const {
    const auto manifest = catalog_.load(file_id);
    if (!manifest) return Result<std::vector<ReplicaRepairReport>>::failure(manifest.error());
    std::vector<ReplicaRepairReport> reports;
    for (const auto& chunk : manifest.value().chunks) {
        auto report = repair_.audit_chunk(chunk.chunk_id);
        if (!report) return Result<std::vector<ReplicaRepairReport>>::failure(report.error());
        reports.push_back(std::move(report.value()));
    }
    return Result<std::vector<ReplicaRepairReport>>::success(std::move(reports));
}

Result<std::vector<ReplicaRepairReport>> DistributedFileService::repair_file(
    const std::string& file_id) const {
    const auto manifest = catalog_.load(file_id);
    if (!manifest) return Result<std::vector<ReplicaRepairReport>>::failure(manifest.error());
    std::vector<ReplicaRepairReport> reports;
    for (const auto& chunk : manifest.value().chunks) {
        auto report = repair_.repair_chunk(chunk.chunk_id);
        if (!report) return Result<std::vector<ReplicaRepairReport>>::failure(report.error());
        reports.push_back(std::move(report.value()));
    }
    return Result<std::vector<ReplicaRepairReport>>::success(std::move(reports));
}

} // namespace dfs
