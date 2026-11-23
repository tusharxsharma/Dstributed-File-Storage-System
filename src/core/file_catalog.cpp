#include "dfs/storage/file_catalog.hpp"

#include "dfs/storage/chunk_store.hpp"
#include "dfs/storage/manifest_store.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace dfs {
namespace {
constexpr std::size_t kCatalogStripeCount = 257U;

bool valid_file_id(const std::string& file_id) {
    if (file_id.empty() || file_id.size() > 100U) return false;
    for (const unsigned char ch : file_id) {
        const bool allowed = (ch >= 'a' && ch <= 'z') ||
                             (ch >= 'A' && ch <= 'Z') ||
                             (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
        if (!allowed) return false;
    }
    return true;
}

std::mutex& catalog_mutex(const std::filesystem::path& root) {
    static std::array<std::mutex, kCatalogStripeCount> stripes;
    std::error_code error;
    auto key_path = std::filesystem::absolute(root, error);
    if (error) key_path = root;
    const auto key = key_path.lexically_normal().generic_string();
    const auto stripe = std::hash<std::string>{}(key) % stripes.size();
    return stripes[stripe];
}

std::filesystem::path manifest_path(const std::filesystem::path& root,
                                    const std::string& file_id) {
    return root / "manifests" / (file_id + ".manifest");
}

std::filesystem::path deleting_path(const std::filesystem::path& root,
                                    const std::string& file_id) {
    return root / "manifests" / (file_id + ".manifest.deleting");
}

Result<bool> path_exists(const std::filesystem::path& path) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error == std::errc::no_such_file_or_directory)
        return Result<bool>::success(false);
    if (error) return Result<bool>::failure("inspect catalog path: " + error.message());
    if (std::filesystem::is_symlink(status))
        return Result<bool>::failure("catalog metadata path must not be a symbolic link");
    return Result<bool>::success(std::filesystem::exists(status));
}

} // namespace

FileCatalog::FileCatalog(std::filesystem::path root)
    : root_(std::move(root)), chunks_root_(root_ / "chunks"),
      manifests_root_(root_ / "manifests"),
      chunk_storage_(std::make_shared<ChunkStore>(chunks_root_)) {}

FileCatalog::FileCatalog(std::filesystem::path root,
                         std::shared_ptr<const ChunkStorage> chunk_storage)
    : root_(std::move(root)), chunks_root_(root_ / "chunks"),
      manifests_root_(root_ / "manifests"), chunk_storage_(std::move(chunk_storage)) {
    if (!chunk_storage_) throw std::invalid_argument("chunk storage must not be null");
}

Result<FileManifest> FileCatalog::upload(
    const std::filesystem::path& source, const std::string& file_id) {
    if (!valid_file_id(file_id))
        return Result<FileManifest>::failure(
            "file id must contain 1 to 100 safe filename characters");
    std::lock_guard lock(catalog_mutex(root_));

    const auto existing = path_exists(manifest_path(root_, file_id));
    if (!existing) return Result<FileManifest>::failure(existing.error());
    const auto deleting = path_exists(deleting_path(root_, file_id));
    if (!deleting) return Result<FileManifest>::failure(deleting.error());
    if (existing.value())
        return Result<FileManifest>::failure("file id already exists; delete it before uploading again");
    if (deleting.value())
        return Result<FileManifest>::failure("file deletion is pending; retry delete before uploading");

    auto uploaded = FileTransfer::upload(source, file_id, *chunk_storage_);
    if (!uploaded) return uploaded;

    const ManifestStore store(manifest_path(root_, file_id));
    const auto saved = store.save(uploaded.value());
    if (!saved) return Result<FileManifest>::failure(saved.error());
    return uploaded;
}

Result<std::vector<FileManifest>> FileCatalog::list() const {
    std::lock_guard lock(catalog_mutex(root_));
    std::error_code error;
    if (!std::filesystem::exists(manifests_root_, error)) {
        if (error) return Result<std::vector<FileManifest>>::failure(
            "inspect manifests directory: " + error.message());
        return Result<std::vector<FileManifest>>::success({});
    }

    std::vector<FileManifest> manifests;
    std::filesystem::directory_iterator iterator(manifests_root_, error);
    if (error) return Result<std::vector<FileManifest>>::failure(
        "scan manifests directory: " + error.message());
    const std::filesystem::directory_iterator end;
    while (iterator != end) {
        const auto candidate = iterator->path();
        const auto status = iterator->symlink_status(error);
        if (error) return Result<std::vector<FileManifest>>::failure(
            "inspect manifest entry: " + error.message());
        if (std::filesystem::is_regular_file(status) && candidate.extension() == ".manifest") {
            const auto loaded = ManifestStore(candidate).load();
            if (!loaded) return Result<std::vector<FileManifest>>::failure(
                "load manifest " + candidate.filename().string() + ": " + loaded.error());
            if (candidate.stem().string() != loaded.value().file_id)
                return Result<std::vector<FileManifest>>::failure(
                    "manifest file name does not match its file id");
            manifests.push_back(loaded.value());
        }
        iterator.increment(error);
        if (error) return Result<std::vector<FileManifest>>::failure(
            "scan manifests directory: " + error.message());
    }

    std::sort(manifests.begin(), manifests.end(), [](const auto& left, const auto& right) {
        return left.file_id < right.file_id;
    });
    return Result<std::vector<FileManifest>>::success(std::move(manifests));
}

Result<FileManifest> FileCatalog::inspect(const std::string& file_id) const {
    if (!valid_file_id(file_id))
        return Result<FileManifest>::failure("file id must contain 1 to 100 safe filename characters");
    std::lock_guard lock(catalog_mutex(root_));
    const auto exists = path_exists(manifest_path(root_, file_id));
    if (!exists) return Result<FileManifest>::failure(exists.error());
    if (!exists.value()) return Result<FileManifest>::failure("manifest does not exist");
    return ManifestStore(manifest_path(root_, file_id)).load();
}

Result<void> FileCatalog::download(
    const std::string& file_id, const std::filesystem::path& destination) const {
    if (!valid_file_id(file_id))
        return Result<void>::failure("file id must contain 1 to 100 safe filename characters");
    std::lock_guard lock(catalog_mutex(root_));
    const auto path = manifest_path(root_, file_id);
    const auto exists = path_exists(path);
    if (!exists) return Result<void>::failure(exists.error());
    if (!exists.value()) return Result<void>::failure("manifest does not exist");
    const auto loaded = ManifestStore(path).load();
    if (!loaded) return Result<void>::failure(loaded.error());
    return FileTransfer::download(loaded.value(), *chunk_storage_, destination);
}

Result<void> FileCatalog::remove_file(const std::string& file_id) {
    if (!valid_file_id(file_id))
        return Result<void>::failure("file id must contain 1 to 100 safe filename characters");
    std::lock_guard lock(catalog_mutex(root_));

    const auto original_path = manifest_path(root_, file_id);
    const auto tombstone_path = deleting_path(root_, file_id);
    const auto original_exists = path_exists(original_path);
    if (!original_exists) return Result<void>::failure(original_exists.error());
    const auto tombstone_exists = path_exists(tombstone_path);
    if (!tombstone_exists) return Result<void>::failure(tombstone_exists.error());
    if (!original_exists.value() && !tombstone_exists.value()) return Result<void>::success();
    if (original_exists.value() && tombstone_exists.value())
        return Result<void>::failure("both manifest and deletion tombstone exist");

    if (original_exists.value()) {
        const auto manifest = ManifestStore(original_path).load();
        if (!manifest) return Result<void>::failure(manifest.error());
        std::error_code error;
        std::filesystem::rename(original_path, tombstone_path, error);
        if (error) return Result<void>::failure("hide manifest before delete: " + error.message());
    }

    const auto tombstone = ManifestStore(tombstone_path).load();
    if (!tombstone) return Result<void>::failure(
        "load deletion tombstone: " + tombstone.error());
    if (tombstone.value().file_id != file_id)
        return Result<void>::failure("deletion tombstone file id does not match its name");

    for (const auto& reference : tombstone.value().chunks) {
        const auto removed = chunk_storage_->remove_chunk(
            reference.chunk_id, reference.replica_node_ids);
        if (!removed) return Result<void>::failure(
            "delete chunk " + reference.chunk_id + ": " + removed.error());
    }

    std::error_code error;
    std::filesystem::remove(tombstone_path, error);
    if (error) return Result<void>::failure("remove deletion tombstone: " + error.message());
    return Result<void>::success();
}

} // namespace dfs
