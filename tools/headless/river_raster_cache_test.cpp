// From the repo root: c++ -std=c++17 -pthread tools/headless/river_raster_cache_test.cpp -o /tmp/river-test && /tmp/river-test
// Exercise the actual hit/miss boundary with four samples, no WorldGen, assets or GL.
#include "../../app/src/main/cpp/engine/river_raster_cache.h"

#include <cstdlib>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); std::exit(1); } } while (false)

int main() {
    const std::vector<float> heights{-.0f, 0x1.000002p0f, -13.75f, 0x1p-120f};
    auto run = [&](uint32_t seed, uint32_t version, bool expectHit) {
        auto expected = heights;
        expected.back() *= (seed + version);
        std::vector<float> out(expected.size(), 999.f);
        int samples = 0;
        ash::river_cache::loadOrSample(seed, version, out, [&] { ++samples; out = expected; });
        CHECK(samples == (expectHit ? 0 : 1));
        CHECK(std::memcmp(expected.data(), out.data(), out.size() * sizeof(float)) == 0);
    };
    CHECK(ash::cacheDirectory().empty());
    run(1, 1, false);
    char dir[] = "/tmp/ashfall-river-test-XXXXXX";
    CHECK(mkdtemp(dir));
    ash::setCacheDirectory(dir);
    run(1, 1, false);
    run(1, 1, true);
    const std::string slot = std::string(dir) + "/ashfall-river-1.bin";
    const int original = open(slot.c_str(), O_RDONLY);
    CHECK(original >= 0);
    run(5, 1, false);  // colliding seed: same slot, different header and payload
    struct stat oldFile, newFile;
    CHECK(fstat(original, &oldFile) == 0 && stat(slot.c_str(), &newFile) == 0);
    CHECK(oldFile.st_ino != newFile.st_ino);  // readers never see in-place updates
    CHECK(close(original) == 0);
    run(5, 1, true);
    run(5, 2, false);  // old generator version must miss, even for the same seed
    run(5, 2, true);

    // Flip one byte in each header field and in the payload, without changing length.
    for (off_t offset : {0, 4, 8, 12, 16, 20}) {
        int fd = open(slot.c_str(), O_RDWR);
        unsigned char byte;
        CHECK(fd >= 0 && pread(fd, &byte, 1, offset) == 1);
        byte ^= 1;
        CHECK(pwrite(fd, &byte, 1, offset) == 1 && close(fd) == 0);
        run(5, 2, false);
        run(5, 2, true);
    }
    for (off_t size : {newFile.st_size + 1, newFile.st_size - 1, off_t{0}}) {
        CHECK(truncate(slot.c_str(), size) == 0);
        run(5, 2, false);
    }

    // A contended/failed publish leaves the last complete slot readable. Even a crash
    // that left the bounded staging name occupied must not prevent the next replacement.
    const int root = open(dir, O_RDONLY | O_DIRECTORY);
    CHECK(root >= 0 && flock(root, LOCK_EX) == 0);
    run(1, 1, false);
    run(5, 2, true);
    CHECK(close(root) == 0);
    const std::string tmp = std::string(dir) + "/.ashfall-river.tmp";
    CHECK(close(open(tmp.c_str(), O_CREAT | O_WRONLY, 0600)) == 0);
    run(1, 1, false);
    CHECK(access(tmp.c_str(), F_OK) != 0);

    CHECK(chmod(dir, 0500) == 0);
    run(1, 1, true);
    if (access(dir, W_OK) != 0) {  // chmod does not restrict a root test runner
        run(5, 1, false);
        run(1, 1, true);
    }
    CHECK(chmod(dir, 0700) == 0);
    ash::setCacheDirectory(slot);  // not a directory; no cache access even as root
    run(1, 1, false);
    ash::setCacheDirectory("");
    run(1, 1, false);
    CHECK(unlink(slot.c_str()) == 0 && rmdir(dir) == 0);  // no other slot or temp leaked
    std::puts("river raster cache PASS");
}
