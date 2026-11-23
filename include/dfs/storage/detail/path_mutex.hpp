#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <system_error>

namespace dfs::detail {

// A bounded process-wide lock table. Hash collisions only serialize unrelated
// paths; the fixed size prevents the lock registry from growing with user IDs.
inline std::mutex& path_mutex(const std::filesystem::path& path) {
    constexpr std::size_t kStripeCount = 257U;
    static std::array<std::mutex, kStripeCount> stripes;

    std::error_code error;
    auto key_path = std::filesystem::absolute(path, error);
    if (error) key_path = path;
    const std::string key = key_path.lexically_normal().generic_string();
    const std::size_t stripe = std::hash<std::string>{}(key) % stripes.size();
    return stripes[stripe];
}

} // namespace dfs::detail
