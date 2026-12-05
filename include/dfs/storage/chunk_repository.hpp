#pragma once

#include "dfs/common/result.hpp"
#include "dfs/storage/chunk_store.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace dfs {

// Where FileTransfer puts and gets chunks. The same chunking and verification code
// runs against a local directory (LocalChunkRepository) or a replicated cluster
// (ReplicatedChunkRepository in distributed_file_service.cpp).
class ChunkRepository {
public:
    virtual ~ChunkRepository() = default;
    [[nodiscard]] virtual Result<void> put(
        const std::string& chunk_id, const std::vector<std::byte>& data) const = 0;
    [[nodiscard]] virtual Result<std::vector<std::byte>> get(
        const std::string& chunk_id) const = 0;
};

class LocalChunkRepository final : public ChunkRepository {
public:
    explicit LocalChunkRepository(const ChunkStore& store) : store_(store) {}
    [[nodiscard]] Result<void> put(
        const std::string& chunk_id, const std::vector<std::byte>& data) const override {
        const auto saved = store_.put(chunk_id, data);
        if (!saved) return Result<void>::failure(saved.error());
        return Result<void>::success();
    }
    [[nodiscard]] Result<std::vector<std::byte>> get(const std::string& chunk_id) const override {
        return store_.get(chunk_id);
    }

private:
    const ChunkStore& store_;
};

} // namespace dfs
