#include "dfs/storage/manifest_store.hpp"
#include "dfs/storage/detail/path_mutex.hpp"

#include "dfs/common/checksum.hpp"
#include "dfs/storage/chunk_store.hpp"

#include <array>
#include <cstdio>
#include <charconv>
#include <chrono>
#include <cerrno>
#include <string>
#include <atomic>
#include <cstdint>
#include <fstream>
#include <limits>
#include <span>
#include <string_view>
#include <system_error>
#include <utility>
#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/types.h>
#include <signal.h>
#include <unistd.h>
#endif
#include <vector>

namespace dfs {
namespace {
constexpr std::array<std::byte, 8> kMagic{
    std::byte{'D'}, std::byte{'F'}, std::byte{'S'}, std::byte{'M'},
    std::byte{'A'}, std::byte{'N'}, std::byte{'0'}, std::byte{'1'}};
constexpr std::uint16_t kFormatVersion = 2U;
constexpr std::size_t kDigestHexSize = 64U;
constexpr std::size_t kTrailerSize = kDigestHexSize;
constexpr std::size_t kMinimumEncodedSize =
    kMagic.size() + 2U + 2U + 8U + 4U + 2U + 1U + kDigestHexSize + kTrailerSize;
std::atomic_uint64_t g_temp_sequence{0};

bool valid_id(std::string_view id, std::size_t maximum) {
    if (id.empty() || id.size() > maximum) return false;
    for (const unsigned char ch : id) {
        const bool allowed = (ch >= 'a' && ch <= 'z') ||
                             (ch >= 'A' && ch <= 'Z') ||
                             (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
        if (!allowed) return false;
    }
    return true;
}

bool valid_digest(std::string_view digest) {
    if (digest.size() != kDigestHexSize) return false;
    for (const char ch : digest) {
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return false;
    }
    return true;
}

std::string expected_chunk_id(std::string_view file_id, std::uint64_t sequence) {
    return std::string(file_id) + "-" + std::to_string(sequence);
}

Result<void> validate_manifest(const FileManifest& manifest) {
    if (!valid_id(manifest.file_id, 100U))
        return Result<void>::failure("manifest contains an invalid file id");
    if (!valid_digest(manifest.sha256))
        return Result<void>::failure("manifest contains an invalid file checksum");
    if (manifest.chunks.size() > kMaxManifestChunkCount)
        return Result<void>::failure("manifest exceeds the maximum chunk count");
    if (manifest.total_size_bytes == 0U && !manifest.chunks.empty())
        return Result<void>::failure("empty file manifest must not contain chunks");
    if (manifest.total_size_bytes != 0U && manifest.chunks.empty())
        return Result<void>::failure("non-empty file manifest has no chunks");

    std::uint64_t total = 0;
    for (std::size_t index = 0; index < manifest.chunks.size(); ++index) {
        const auto& chunk = manifest.chunks[index];
        const auto sequence = static_cast<std::uint64_t>(index);
        if (chunk.sequence != sequence)
            return Result<void>::failure("manifest chunk sequence is not contiguous");
        if (!valid_id(chunk.chunk_id, 128U) ||
            chunk.chunk_id != expected_chunk_id(manifest.file_id, sequence))
            return Result<void>::failure("manifest chunk id does not match its file and sequence");
        if (chunk.size_bytes == 0U || chunk.size_bytes > kMaxChunkSizeBytes)
            return Result<void>::failure("manifest contains an invalid chunk size");
        if (!valid_digest(chunk.sha256))
            return Result<void>::failure("manifest contains an invalid chunk checksum");
        if (chunk.replica_node_ids.size() > kMaxReplicaNodeCount)
            return Result<void>::failure("manifest contains too many replica node ids");
        for (std::size_t replica = 0; replica < chunk.replica_node_ids.size(); ++replica) {
            const auto& node_id = chunk.replica_node_ids[replica];
            if (!valid_id(node_id, 100U))
                return Result<void>::failure("manifest contains an invalid replica node id");
            for (std::size_t earlier = 0; earlier < replica; ++earlier)
                if (chunk.replica_node_ids[earlier] == node_id)
                    return Result<void>::failure("manifest contains duplicate replica node ids");
        }
        if (total > std::numeric_limits<std::uint64_t>::max() - chunk.size_bytes)
            return Result<void>::failure("manifest file size overflows uint64");
        total += chunk.size_bytes;
    }
    if (total != manifest.total_size_bytes)
        return Result<void>::failure("manifest total size does not match its chunks");
    return Result<void>::success();
}

void append_integer(std::vector<std::byte>& out, std::uint64_t value, unsigned int bytes) {
    for (unsigned int shift = 0; shift < bytes * 8U; shift += 8U)
        out.push_back(static_cast<std::byte>((value >> shift) & 0xffU));
}

void append_string(std::vector<std::byte>& out, std::string_view value) {
    for (const unsigned char ch : value) out.push_back(static_cast<std::byte>(ch));
}

Result<std::vector<std::byte>> encode_manifest(const FileManifest& manifest) {
    const auto validation = validate_manifest(manifest);
    if (!validation) return Result<std::vector<std::byte>>::failure(validation.error());

    std::size_t encoded_size = kMinimumEncodedSize + manifest.file_id.size() - 1U;
    for (const auto& chunk : manifest.chunks) {
        std::size_t record_size = 8U + 2U + chunk.chunk_id.size() + 8U + kDigestHexSize + 2U;
        for (const auto& node_id : chunk.replica_node_ids) record_size += 2U + node_id.size();
        if (record_size > kMaxManifestFileSizeBytes ||
            encoded_size > kMaxManifestFileSizeBytes - record_size)
            return Result<std::vector<std::byte>>::failure(
                "encoded manifest exceeds the 64 MiB size limit");
        encoded_size += record_size;
    }

    std::vector<std::byte> encoded;
    encoded.reserve(encoded_size);
    encoded.insert(encoded.end(), kMagic.begin(), kMagic.end());
    append_integer(encoded, kFormatVersion, 2U);
    append_integer(encoded, 0U, 2U);
    append_integer(encoded, manifest.total_size_bytes, 8U);
    append_integer(encoded, manifest.chunks.size(), 4U);
    append_integer(encoded, manifest.file_id.size(), 2U);
    append_string(encoded, manifest.file_id);
    append_string(encoded, manifest.sha256);

    for (const auto& chunk : manifest.chunks) {
        append_integer(encoded, chunk.sequence, 8U);
        append_integer(encoded, chunk.chunk_id.size(), 2U);
        append_string(encoded, chunk.chunk_id);
        append_integer(encoded, chunk.size_bytes, 8U);
        append_string(encoded, chunk.sha256);
        append_integer(encoded, chunk.replica_node_ids.size(), 2U);
        for (const auto& node_id : chunk.replica_node_ids) {
            append_integer(encoded, node_id.size(), 2U);
            append_string(encoded, node_id);
        }
    }

    append_string(encoded, Checksum::sha256(
        std::span<const std::byte>(encoded.data(), encoded.size())));
    return Result<std::vector<std::byte>>::success(std::move(encoded));
}

class ByteReader {
public:
    explicit ByteReader(std::span<const std::byte> input) : input_(input) {}

    bool read_integer(std::uint64_t& value, unsigned int bytes) {
        if (remaining() < bytes) return false;
        value = 0U;
        for (unsigned int index = 0; index < bytes; ++index)
            value |= static_cast<std::uint64_t>(
                std::to_integer<unsigned char>(input_[offset_++])) << (index * 8U);
        return true;
    }

    bool read_string(std::size_t length, std::string& value) {
        if (length > remaining()) return false;
        value.assign(reinterpret_cast<const char*>(input_.data() + offset_), length);
        offset_ += length;
        return true;
    }

    std::size_t remaining() const noexcept { return input_.size() - offset_; }

private:
    std::span<const std::byte> input_;
    std::size_t offset_{0};
};

Result<FileManifest> decode_manifest(std::span<const std::byte> encoded) {
    if (encoded.size() < kMinimumEncodedSize)
        return Result<FileManifest>::failure("manifest is truncated");
    if (encoded.size() > kMaxManifestFileSizeBytes)
        return Result<FileManifest>::failure("manifest exceeds the 64 MiB size limit");

    const auto payload = encoded.first(encoded.size() - kTrailerSize);
    ByteReader reader(payload);
    for (const auto expected : kMagic) {
        std::string actual;
        if (!reader.read_string(1U, actual) ||
            static_cast<unsigned char>(actual.front()) != std::to_integer<unsigned char>(expected))
            return Result<FileManifest>::failure("invalid manifest magic header");
    }

    std::uint64_t version = 0, flags = 0, total_size = 0, chunk_count = 0, file_id_size = 0;
    if (!reader.read_integer(version, 2U) || !reader.read_integer(flags, 2U) ||
        !reader.read_integer(total_size, 8U) || !reader.read_integer(chunk_count, 4U) ||
        !reader.read_integer(file_id_size, 2U))
        return Result<FileManifest>::failure("manifest header is truncated");
    if (version != 1U && version != kFormatVersion)
        return Result<FileManifest>::failure("unsupported manifest format version");
    if (flags != 0U)
        return Result<FileManifest>::failure("manifest contains unsupported flags");
    if (chunk_count > kMaxManifestChunkCount)
        return Result<FileManifest>::failure("manifest exceeds the maximum chunk count");
    if (file_id_size == 0U || file_id_size > 100U)
        return Result<FileManifest>::failure("manifest contains an invalid file id length");

    const std::string expected_checksum(
        reinterpret_cast<const char*>(encoded.data() + payload.size()), kTrailerSize);
    if (expected_checksum != Checksum::sha256(payload))
        return Result<FileManifest>::failure("manifest checksum mismatch");

    FileManifest manifest;
    manifest.total_size_bytes = total_size;
    if (!reader.read_string(static_cast<std::size_t>(file_id_size), manifest.file_id) ||
        !reader.read_string(kDigestHexSize, manifest.sha256))
        return Result<FileManifest>::failure("manifest file metadata is truncated");

    const std::size_t minimum_chunk_record_size = 8U + 2U + 1U + 8U + kDigestHexSize +
        (version >= 2U ? 2U : 0U);
    const std::size_t kMinimumChunkRecordSize = minimum_chunk_record_size;
    if (chunk_count > reader.remaining() / kMinimumChunkRecordSize)
        return Result<FileManifest>::failure(
            "manifest chunk count exceeds the remaining record data");

    manifest.chunks.reserve(static_cast<std::size_t>(chunk_count));
    for (std::uint64_t index = 0; index < chunk_count; ++index) {
        ChunkReference chunk;
        std::uint64_t chunk_id_size = 0;
        if (!reader.read_integer(chunk.sequence, 8U) ||
            !reader.read_integer(chunk_id_size, 2U))
            return Result<FileManifest>::failure("manifest chunk record is truncated");
        if (chunk_id_size == 0U || chunk_id_size > 128U)
            return Result<FileManifest>::failure("manifest contains an invalid chunk id length");
        if (!reader.read_string(static_cast<std::size_t>(chunk_id_size), chunk.chunk_id) ||
            !reader.read_integer(chunk.size_bytes, 8U) ||
            !reader.read_string(kDigestHexSize, chunk.sha256))
            return Result<FileManifest>::failure("manifest chunk record is truncated");
        if (version >= 2U) {
            std::uint64_t replica_count = 0;
            if (!reader.read_integer(replica_count, 2U) || replica_count > kMaxReplicaNodeCount ||
                replica_count > reader.remaining() / 3U)
                return Result<FileManifest>::failure("manifest contains an invalid replica count");
            for (std::uint64_t replica = 0; replica < replica_count; ++replica) {
                std::uint64_t node_id_size = 0;
                std::string node_id;
                if (!reader.read_integer(node_id_size, 2U) || node_id_size == 0U ||
                    node_id_size > 100U || !reader.read_string(static_cast<std::size_t>(node_id_size), node_id))
                    return Result<FileManifest>::failure("manifest replica node id is truncated or invalid");
                chunk.replica_node_ids.push_back(std::move(node_id));
            }
        }
        manifest.chunks.push_back(std::move(chunk));
    }

    if (reader.remaining() != 0U)
        return Result<FileManifest>::failure("manifest contains unexpected trailing data");
    const auto validation = validate_manifest(manifest);
    if (!validation) return Result<FileManifest>::failure(validation.error());
    return Result<FileManifest>::success(std::move(manifest));
}

#if defined(__unix__) || defined(__APPLE__)
std::string errno_message(std::string_view operation) {
    return std::string(operation) + ": " + std::error_code(errno, std::generic_category()).message();
}

bool parse_temp_owner(std::string_view name, std::string_view prefix, pid_t& owner) {
    if (!name.starts_with(prefix)) return false;
    const std::string_view suffix = name.substr(prefix.size());
    const std::size_t separator = suffix.find('.');
    if (separator == std::string_view::npos || separator == 0U ||
        separator + 1U >= suffix.size()) return false;
    const std::string_view pid_text = suffix.substr(0U, separator);
    const std::string_view sequence_text = suffix.substr(separator + 1U);
    std::uint64_t pid_value = 0U;
    std::uint64_t sequence_value = 0U;
    const auto pid_parse = std::from_chars(pid_text.data(), pid_text.data() + pid_text.size(), pid_value);
    const auto sequence_parse = std::from_chars(
        sequence_text.data(), sequence_text.data() + sequence_text.size(), sequence_value);
    if (pid_parse.ec != std::errc{} || pid_parse.ptr != pid_text.data() + pid_text.size() ||
        sequence_parse.ec != std::errc{} ||
        sequence_parse.ptr != sequence_text.data() + sequence_text.size() ||
        pid_value == 0U || pid_value > static_cast<std::uint64_t>(std::numeric_limits<pid_t>::max()))
        return false;
    owner = static_cast<pid_t>(pid_value);
    return true;
}

bool process_is_alive(pid_t pid) noexcept {
    if (::kill(pid, 0) == 0) return true;
    // EPERM means the process exists but cannot be inspected. Unknown errors are
    // treated conservatively as "alive" so cleanup never guesses.
    return errno != ESRCH;
}

Result<void> write_all(int fd, std::span<const std::byte> data,
                       const ManifestStoreSyscalls& syscalls) {
    std::size_t offset = 0U;
    while (offset < data.size()) {
        const std::ptrdiff_t written = syscalls.write(fd, data.data() + offset, data.size() - offset);
        if (written < 0) {
            if (errno == EINTR) continue;
            return Result<void>::failure(errno_message("write manifest temporary file"));
        }
        if (written == 0) return Result<void>::failure("write returned zero bytes for manifest");
        const auto count = static_cast<std::size_t>(written);
        if (count > data.size() - offset)
            return Result<void>::failure("write returned an invalid byte count for manifest");
        offset += count;
    }
    return Result<void>::success();
}

class TemporaryPathCleanup {
public:
    TemporaryPathCleanup(std::filesystem::path path,
                        std::function<bool(const std::filesystem::path&, std::error_code&)> remove_path)
        : path_(std::move(path)), remove_path_(std::move(remove_path)) {}
    ~TemporaryPathCleanup() {
        if (active_) {
            std::error_code ignored;
            try { (void)remove_path_(path_, ignored); } catch (...) { }
        }
    }
    void release() noexcept { active_ = false; }
private:
    std::filesystem::path path_;
    std::function<bool(const std::filesystem::path&, std::error_code&)> remove_path_;
    bool active_{true};
};
#endif

} // namespace

std::shared_ptr<ManifestStoreSyscalls> make_default_manifest_store_syscalls() {
    auto syscalls = std::make_shared<ManifestStoreSyscalls>();
#if defined(__unix__) || defined(__APPLE__)
    syscalls->open_temp = [](const std::filesystem::path& path, int flags, int mode) {
        return ::open(path.c_str(), flags, static_cast<mode_t>(mode));
    };
    syscalls->write = [](int fd, const void* data, std::size_t size) {
        return static_cast<std::ptrdiff_t>(::write(fd, data, size));
    };
    syscalls->fsync = [](int fd) { return ::fsync(fd); };
    syscalls->close = [](int fd) { return ::close(fd); };
    syscalls->rename = [](const std::filesystem::path& from, const std::filesystem::path& to) {
        return std::rename(from.c_str(), to.c_str());
    };
    syscalls->open_directory = [](const std::filesystem::path& path, int flags) {
        return ::open(path.c_str(), flags);
    };
    syscalls->remove_path = [](const std::filesystem::path& path, std::error_code& error) {
        return std::filesystem::remove(path, error);
    };
#endif
    return syscalls;
}

ManifestStore::ManifestStore(std::filesystem::path manifest_path)
    : ManifestStore(std::move(manifest_path), make_default_manifest_store_syscalls()) {}

ManifestStore::ManifestStore(std::filesystem::path manifest_path,
                             std::shared_ptr<ManifestStoreSyscalls> syscalls)
    : path_(std::move(manifest_path)),
      syscalls_(syscalls ? std::move(syscalls) : make_default_manifest_store_syscalls()) {}

Result<void> ManifestStore::save(const FileManifest& manifest) const {
    if (path_.empty() || path_.filename().empty())
        return Result<void>::failure("manifest path must include a filename");
    const auto encoded = encode_manifest(manifest);
    if (!encoded) return Result<void>::failure(encoded.error());

    std::lock_guard lock(detail::path_mutex(path_));

    try {
        if (!path_.parent_path().empty())
            std::filesystem::create_directories(path_.parent_path());
#if defined(__unix__) || defined(__APPLE__)
        int temporary_fd = -1;
        std::filesystem::path temporary;
        for (unsigned int attempt = 0U; attempt < 64U; ++attempt) {
            const auto suffix = g_temp_sequence.fetch_add(1, std::memory_order_relaxed);
            temporary = path_.string() + ".tmp." + std::to_string(::getpid()) + "." +
                       std::to_string(suffix);
            int flags = O_WRONLY | O_CREAT | O_EXCL;
#ifdef O_CLOEXEC
            flags |= O_CLOEXEC;
#endif
            temporary_fd = syscalls_->open_temp(temporary, flags, 0600);
            if (temporary_fd >= 0) break;
            if (errno != EEXIST)
                return Result<void>::failure(errno_message("create temporary manifest file"));
        }
        if (temporary_fd < 0)
            return Result<void>::failure("unable to allocate a unique temporary manifest filename");

        TemporaryPathCleanup cleanup(temporary, syscalls_->remove_path);
        const auto written = write_all(temporary_fd, encoded.value(), *syscalls_);
        if (!written) {
            const std::string message = written.error();
            (void)syscalls_->close(temporary_fd);
            return Result<void>::failure(message);
        }
        if (syscalls_->fsync(temporary_fd) != 0) {
            const std::string message = errno_message("fsync manifest file");
            (void)syscalls_->close(temporary_fd);
            return Result<void>::failure(message);
        }
        if (syscalls_->close(temporary_fd) != 0)
            return Result<void>::failure(errno_message("close manifest file"));

        if (syscalls_->rename(temporary, path_) != 0)
            return Result<void>::failure(errno_message("publish manifest with rename"));
        cleanup.release();

        const std::filesystem::path directory =
            path_.parent_path().empty() ? std::filesystem::path(".") : path_.parent_path();
        int directory_flags = O_RDONLY;
#ifdef O_DIRECTORY
        directory_flags |= O_DIRECTORY;
#endif
#ifdef O_CLOEXEC
        directory_flags |= O_CLOEXEC;
#endif
        const int directory_fd = syscalls_->open_directory(directory, directory_flags);
        if (directory_fd < 0)
            return Result<void>::failure(
                "manifest was published, but parent directory could not be opened for sync: " +
                errno_message("open parent directory"));
        if (syscalls_->fsync(directory_fd) != 0) {
            const std::string message = errno_message("fsync parent directory");
            (void)syscalls_->close(directory_fd);
            return Result<void>::failure(
                "manifest was published, but parent-directory durability is uncertain: " + message);
        }
        (void)syscalls_->close(directory_fd);
        return Result<void>::success();
#else
        return Result<void>::failure("durable manifest save requires POSIX file APIs on this platform");
#endif
    } catch (const std::exception& error) {
        return Result<void>::failure(error.what());
    }
}

Result<std::size_t> ManifestStore::cleanup_stale_temporary_files(
    std::chrono::seconds minimum_age) const {
    if (path_.empty() || path_.filename().empty())
        return Result<std::size_t>::failure("manifest path must include a filename");
    if (minimum_age.count() < 0)
        return Result<std::size_t>::failure("minimum temporary-file age must not be negative");
    std::lock_guard lock(detail::path_mutex(path_));
#if defined(__unix__) || defined(__APPLE__)
    try {
        const std::filesystem::path directory =
            path_.parent_path().empty() ? std::filesystem::path(".") : path_.parent_path();
        std::error_code error;
        if (!std::filesystem::exists(directory, error)) {
            if (error) return Result<std::size_t>::failure("inspect manifest directory: " + error.message());
            return Result<std::size_t>::success(0U);
        }
        const std::string prefix = path_.filename().string() + ".tmp.";
        const auto cutoff = std::filesystem::file_time_type::clock::now() - minimum_age;
        std::size_t removed = 0U;
        std::filesystem::directory_iterator iterator(directory, error);
        if (error) return Result<std::size_t>::failure("scan manifest directory: " + error.message());
        const std::filesystem::directory_iterator end;
        while (iterator != end) {
            const auto candidate = iterator->path();
            const std::string name = candidate.filename().string();
            pid_t owner = 0;
            if (parse_temp_owner(name, prefix, owner)) {
                const auto status = iterator->symlink_status(error);
                if (!error && std::filesystem::is_regular_file(status)) {
                    const auto modified = std::filesystem::last_write_time(candidate, error);
                    if (!error && modified <= cutoff && !process_is_alive(owner)) {
                        if (syscalls_->remove_path(candidate, error)) {
                            ++removed;
                        } else if (error) {
                            return Result<std::size_t>::failure(
                                "remove stale manifest temporary file: " + error.message());
                        }
                    }
                }
                error.clear();
            }
            iterator.increment(error);
            if (error)
                return Result<std::size_t>::failure("scan manifest directory: " + error.message());
        }
        return Result<std::size_t>::success(removed);
    } catch (const std::exception& exception) {
        return Result<std::size_t>::failure(exception.what());
    }
#else
    return Result<std::size_t>::failure(
        "stale manifest temporary-file cleanup requires POSIX process APIs");
#endif
}

Result<FileManifest> ManifestStore::load() const {
    if (path_.empty() || path_.filename().empty())
        return Result<FileManifest>::failure("manifest path must include a filename");
    std::lock_guard lock(detail::path_mutex(path_));
    try {
        const std::uintmax_t file_size = std::filesystem::file_size(path_);
        if (file_size < kMinimumEncodedSize)
            return Result<FileManifest>::failure("manifest is truncated");
        if (file_size > kMaxManifestFileSizeBytes)
            return Result<FileManifest>::failure("manifest exceeds the 64 MiB size limit");

        std::ifstream input(path_, std::ios::binary);
        if (!input) return Result<FileManifest>::failure("manifest not found or unreadable");
        std::vector<std::byte> encoded(static_cast<std::size_t>(file_size));
        input.read(reinterpret_cast<char*>(encoded.data()),
                   static_cast<std::streamsize>(encoded.size()));
        if (input.gcount() != static_cast<std::streamsize>(encoded.size()) || input.bad())
            return Result<FileManifest>::failure("failed while reading manifest file");
        if (input.peek() != std::char_traits<char>::eof())
            return Result<FileManifest>::failure("manifest changed while being read");
        return decode_manifest(encoded);
    } catch (const std::exception& error) {
        return Result<FileManifest>::failure(error.what());
    }
}

} // namespace dfs
