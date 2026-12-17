#pragma once
#include <mutex>
#include <string>

namespace ash {
namespace cache_dir_detail {
inline std::mutex mutex;
inline std::string path;
}  // namespace cache_dir_detail

// Set by the host before preload or world creation. Empty disables disk caches.
inline void setCacheDirectory(const std::string& dir) {
    std::lock_guard<std::mutex> lock(cache_dir_detail::mutex);
    cache_dir_detail::path = dir;
}

inline std::string cacheDirectory() {
    std::lock_guard<std::mutex> lock(cache_dir_detail::mutex);
    return cache_dir_detail::path;
}
}  // namespace ash
