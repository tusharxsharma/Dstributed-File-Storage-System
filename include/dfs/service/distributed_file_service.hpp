#pragma once

#include "dfs/common/result.hpp"
#include "dfs/service/metadata_catalog.hpp"
#include "dfs/service/storage_node_rpc.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace dfs {

// File-level API over the cluster. Chunks are replicated to storage nodes over RPC;
// file manifests live in a MetadataCatalog owned by this coordinator (one metadata
// owner, in the spirit of the GFS master / HDFS NameNode, but not itself replicated).
//
// Commit order: every chunk is fully replicated first, and only then is the manifest
// published. A reader can never see a manifest whose chunks were not all written.
class DistributedFileService {
public:
    DistributedFileService(std::vector<StorageNodeEndpoint> nodes,
                           std::size_t replication_factor,
                           std::filesystem::path metadata_root);

    [[nodiscard]] Result<FileManifest> upload(
        const std::filesystem::path& source, const std::string& file_id) const;
    [[nodiscard]] Result<void> download(
        const std::string& file_id, const std::filesystem::path& destination) const;
    [[nodiscard]] Result<FileManifest> metadata(const std::string& file_id) const;
    [[nodiscard]] Result<std::vector<std::string>> list_files() const;

    // One report per chunk of the file, in manifest order.
    [[nodiscard]] Result<std::vector<ReplicaRepairReport>> audit_file(const std::string& file_id) const;
    [[nodiscard]] Result<std::vector<ReplicaRepairReport>> repair_file(const std::string& file_id) const;

private:
    DistributedChunkService chunks_;
    ReplicaRepairService repair_;
    MetadataCatalog catalog_;
};

} // namespace dfs
