#include "dfs/storage/chunk_store.hpp"
#include "dfs/storage/detail/path_mutex.hpp"

#include "dfs/common/checksum.hpp"

#include <atomic>
#include <cstdint>
#include <fstream>
#include <limits>
#include <system_error>

namespace dfs {
namespace {
constexpr char kMagic[] = "DFSCHN1";
constexpr std::size_t kHeaderSize = (sizeof(kMagic) - 1U) + 64U;
std::atomic_uint64_t g_temp_sequence{0};
}

ChunkStore::ChunkStore(std::filesystem::path root) : root_(std::move(root)) {}

Result<std::filesystem::path> ChunkStore::path_for(const std::string& chunk_id) const {
    if (chunk_id.empty() || chunk_id.size() > 128U) {
        return Result<std::filesystem::path>::failure("chunk id must contain 1 to 128 characters");
    }
    for (const unsigned char ch : chunk_id) {
        const bool allowed = (ch >= 'a' && ch <= 'z') ||
                             (ch >= 'A' && ch <= 'Z') ||
                             (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
        if (!allowed) {
            return Result<std::filesystem::path>::failure("chunk id contains invalid characters");
        }
    }
    return Result<std::filesystem::path>::success(root_ / (chunk_id + ".chunk"));
}

Result<ChunkInfo> ChunkStore::put(const std::string& chunk_id,
                                  const std::vector<std::byte>& data) const {
    const auto destination = path_for(chunk_id);
    if (!destination) return Result<ChunkInfo>::failure(destination.error());
    if (data.size() > kMaxChunkSizeBytes) {
        return Result<ChunkInfo>::failure("chunk exceeds the 4 MiB size limit");
    }

    // Lock by destination, not by object instance, so stores sharing a root
    // serialize publication of the same chunk within this process.
    std::lock_guard lock(detail::path_mutex(destination.value()));

    try {
        std::filesystem::create_directories(root_);
        const std::string digest = Checksum::sha256(data);
        const auto suffix = g_temp_sequence.fetch_add(1, std::memory_order_relaxed);
        const std::filesystem::path temporary =
            destination.value().string() + ".tmp." + std::to_string(suffix);

        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output) return Result<ChunkInfo>::failure("unable to open temporary chunk file");

            output.write(kMagic, static_cast<std::streamsize>(sizeof(kMagic) - 1U));
            output.write(digest.data(), static_cast<std::streamsize>(digest.size()));
            if (!data.empty()) {
                output.write(reinterpret_cast<const char*>(data.data()),
                             static_cast<std::streamsize>(data.size()));
            }
            output.flush();
            if (!output) {
                output.close();
                std::filesystem::remove(temporary);
                return Result<ChunkInfo>::failure("failed while writing chunk data");
            }
        }

        std::error_code error;
        std::filesystem::rename(temporary, destination.value(), error);
        if (error) {
            std::filesystem::remove(temporary);
            return Result<ChunkInfo>::failure("unable to commit chunk: " + error.message());
        }

        return Result<ChunkInfo>::success(
            ChunkInfo{chunk_id, destination.value(), data.size(), digest});
    } catch (const std::exception& error) {
        return Result<ChunkInfo>::failure(error.what());
    }
}

Result<std::vector<std::byte>> ChunkStore::get(const std::string& chunk_id) const {
    const auto source = path_for(chunk_id);
    if (!source) return Result<std::vector<std::byte>>::failure(source.error());

    std::lock_guard lock(detail::path_mutex(source.value()));

    try {
        std::ifstream input(source.value(), std::ios::binary);
        if (!input) return Result<std::vector<std::byte>>::failure("chunk not found or unreadable");

        char magic[sizeof(kMagic) - 1U]{};
        char stored_digest[64]{};
        input.read(magic, static_cast<std::streamsize>(sizeof(magic)));
        input.read(stored_digest, static_cast<std::streamsize>(sizeof(stored_digest)));
        if (!input || std::string(magic, sizeof(magic)) != std::string(kMagic, sizeof(magic))) {
            return Result<std::vector<std::byte>>::failure("invalid chunk header");
        }

        input.seekg(0, std::ios::end);
        const std::streamoff end = input.tellg();
        if (end < static_cast<std::streamoff>(kHeaderSize)) {
            return Result<std::vector<std::byte>>::failure("truncated chunk file");
        }
        const auto payload_size = static_cast<std::uintmax_t>(
            end - static_cast<std::streamoff>(kHeaderSize));
        if (payload_size > kMaxChunkSizeBytes) {
            return Result<std::vector<std::byte>>::failure("stored chunk exceeds the 4 MiB size limit");
        }

        std::vector<std::byte> data(static_cast<std::size_t>(payload_size));
        input.seekg(static_cast<std::streamoff>(kHeaderSize), std::ios::beg);
        if (!data.empty()) {
            input.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
        }
        if (!input && !data.empty()) {
            return Result<std::vector<std::byte>>::failure("failed while reading chunk payload");
        }

        if (Checksum::sha256(data) != std::string(stored_digest, sizeof(stored_digest))) {
            return Result<std::vector<std::byte>>::failure("chunk checksum mismatch");
        }
        return Result<std::vector<std::byte>>::success(std::move(data));
    } catch (const std::exception& error) {
        return Result<std::vector<std::byte>>::failure(error.what());
    }
}

Result<void> ChunkStore::remove(const std::string& chunk_id) const {
    const auto destination = path_for(chunk_id);
    if (!destination) return Result<void>::failure(destination.error());
    std::lock_guard lock(detail::path_mutex(destination.value()));
    try {
        std::error_code error;
        (void)std::filesystem::remove(destination.value(), error);
        if (error) return Result<void>::failure("unable to remove chunk: " + error.message());
        return Result<void>::success();
    } catch (const std::exception& error) {
        return Result<void>::failure(error.what());
    }
}

Result<ChunkWriteMetadata> ChunkStore::put_chunk(
    const std::string& chunk_id, const std::vector<std::byte>& data) const {
    const auto stored = put(chunk_id, data);
    if (!stored) return Result<ChunkWriteMetadata>::failure(stored.error());
    return Result<ChunkWriteMetadata>::success(ChunkWriteMetadata{stored.value().sha256, {}});
}

} // namespace dfs
