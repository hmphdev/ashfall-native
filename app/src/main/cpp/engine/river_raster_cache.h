#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cache_dir.h"

namespace ash::river_cache {
// App-local format: five native-endian words, then the original row-major float bits.
// The magic also rejects opposite-endian files. Never size a buffer from the file.
struct Header { uint32_t magic, version, seed, count, checksum; };
static_assert(sizeof(Header) == 20 && sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
constexpr uint32_t kSlots = 4;

inline uint32_t checksum(const Header& key, const std::vector<float>& raster) {
    uint32_t hash = 2166136261u;
    auto add = [&](const void* data, size_t bytes) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < bytes; ++i) hash = (hash ^ p[i]) * 16777619u;
    };
    add(&key, offsetof(Header, checksum));
    add(raster.data(), raster.size() * sizeof(float));
    return hash;
}

inline bool load(int root, const char* slot, const Header& key, std::vector<float>& raster) {
    const int fd = openat(root, slot, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    const size_t bytes = raster.size() * sizeof(float);
    struct stat st;
    Header disk;
    const bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
        st.st_size == static_cast<off_t>(sizeof(disk) + bytes) &&
        read(fd, &disk, sizeof(disk)) == sizeof(disk) &&
        std::memcmp(&disk, &key, offsetof(Header, checksum)) == 0 &&
        read(fd, raster.data(), bytes) == static_cast<ssize_t>(bytes) &&
        disk.checksum == checksum(key, raster);
    close(fd);
    return ok;
}

inline bool store(int root, const char* slot, Header key, const std::vector<float>& raster) {
    // Main and :woodland can publish concurrently. Only writers lock, only during publication.
    // Lock the directory inode (released on close/death), so all seeds share ONE staging name,
    // even across interrupted writes. Losing the lock just skips this best-effort write.
    if (flock(root, LOCK_EX | LOCK_NB) != 0) return false;
    constexpr char tmp[] = ".ashfall-river.tmp";
    unlinkat(root, tmp, 0);
    const int fd = openat(root, tmp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    key.checksum = checksum(key, raster);
    const size_t bytes = raster.size() * sizeof(float);
    bool ok = write(fd, &key, sizeof(key)) == sizeof(key) &&
        write(fd, raster.data(), bytes) == static_cast<ssize_t>(bytes);
    if (close(fd) != 0) ok = false;
    if (ok && renameat(root, tmp, root, slot) == 0) return true;
    unlinkat(root, tmp, 0);
    return false;
}

// On every miss, including a short read or bad checksum, sample overwrites the WHOLE raster.
// A hit needs no write permission. Neither this path nor these files are world-save state.
template<class Sample>
void loadOrSample(uint32_t seed, uint32_t version, std::vector<float>& raster, Sample sample) {
    const std::string dir = cacheDirectory();
    if (dir.empty()) { sample(); return; }
    const int root = open(dir.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY);
    const std::string slot = "ashfall-river-" + std::to_string(seed % kSlots) + ".bin";
    const Header key{0x41535256u, version, seed, static_cast<uint32_t>(raster.size()), 0};
    const char* status = "hit";
    if (root < 0 || !load(root, slot.c_str(), key, raster)) {
        sample();
        status = root >= 0 && store(root, slot.c_str(), key, raster) ? "miss (stored)" : "miss (not stored)";
    }
    if (root >= 0) close(root);
    std::fprintf(stderr, "river raster cache: %s (seed %u)\n", status, seed);
}
}  // namespace ash::river_cache
