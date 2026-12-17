#include "program_cache.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <new>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "assets.h"
#include "cache_dir.h"
#include "platform.h"

namespace ash {
namespace {

constexpr uint32_t kMagic = 0x42504741;  // AGPB on little-endian hosts
constexpr uint32_t kVersion = 1, kMaxBytes = 2 * 1024 * 1024;
constexpr uint64_t kOffset = 14695981039346656037ULL;
struct Header {
    uint32_t magic, version;
    uint64_t key, checksum;
    uint32_t format, bytes;
};
static_assert(sizeof(Header) == 32);  // native byte order: binaries are driver-local anyway

uint64_t hash(uint64_t h, const void* data, size_t size) {
    const auto* p = static_cast<const uint8_t*>(data);
    while (size--) h = (h ^ *p++) * 1099511628211ULL;  // FNV-1a
    return h;
}

uint64_t field(uint64_t h, const void* data, uint64_t size) {
    return hash(hash(h, &size, sizeof(size)), data, size);
}

uint64_t checksum(uint64_t key, uint32_t format, const void* data, size_t size) {
    return hash(hash(key, &format, sizeof(format)), data, size);
}

// Optional driver operations can report failure by status, GL error, or both.
// Consume their errors here, not at the renderer's next texture upload / init check.
bool glOk(bool reportPrior = false) {
    bool ok = true;
    for (GLenum e; (e = glGetError()) != GL_NO_ERROR;) {
        ok = false;
        if (reportPrior) ASH_LOGE("GL error 0x%x before program cache operation", e);
    }
    return ok;
}

bool readAll(int fd, void* data, size_t size) {
    auto* p = static_cast<uint8_t*>(data);
    while (size) {
        ssize_t n = read(fd, p, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= n;
    }
    return true;
}

bool writeAll(int fd, const void* data, size_t size) {
    const auto* p = static_cast<const uint8_t*>(data);
    while (size) {
        ssize_t n = write(fd, p, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= n;
    }
    return true;
}

struct ReadFile {
    int fd;
    ~ReadFile() { if (fd >= 0) close(fd); }
};

// AGPK v1, little-endian. See tools/assets/pack_gles_programs.py. Only this exact
// four-string fingerprint has a shipped pack (Adreno 610 V@0502.0).
constexpr uint64_t kPackedDriver = 0xe7f62ed6845acd7aULL;
constexpr char kPackAsset[] = "gles-programs-e7f62ed6845acd7a.pak";
constexpr size_t kMaxPackBytes = 4 * 1024 * 1024, kMaxEntries = 64;
struct PackHeader {
    char magic[4];
    uint32_t version;
    uint64_t driver;
    uint32_t count, bytes;
};
struct Entry {
    uint64_t key, checksum, offset;
    uint32_t format, bytes;
};
static_assert(sizeof(PackHeader) == 24 && sizeof(Entry) == 32);

struct Pack {
    std::vector<uint8_t> data;
    std::vector<Entry> index;
};

Pack readPack() {
    Pack pack;
    if (!AssetSource::readOptional(kPackAsset, pack.data, kMaxPackBytes)) return {};
    PackHeader h;
    if (pack.data.size() < sizeof(h)) return {};
    std::memcpy(&h, pack.data.data(), sizeof(h));
    if (std::memcmp(h.magic, "AGPK", 4) || h.version != 1 || h.driver != kPackedDriver ||
        h.bytes != pack.data.size() || !h.count || h.count > kMaxEntries) return {};
    size_t end = sizeof(h) + h.count * sizeof(Entry);
    if (end > h.bytes) return {};
    pack.index.resize(h.count);
    std::memcpy(pack.index.data(), pack.data.data() + sizeof(h), h.count * sizeof(Entry));
    for (size_t i = 0; i < h.count; ++i) {
        const Entry& e = pack.index[i];
        end = (end + 7) & ~size_t(7);  // payloads follow index order; no aliases or gaps
        if ((i && e.key <= pack.index[i - 1].key) || e.offset != end || end > h.bytes ||
            !e.bytes || e.bytes > kMaxBytes || e.bytes > h.bytes - end) return {};
        end += e.bytes;
    }
    if (end != h.bytes) return {};
    return pack;
}

}  // namespace

ProgramCache::ProgramCache() {
    std::string path = cacheDirectory();
    if (path.empty()) return;  // no probing or disk access without an explicit host directory
    glOk(true);
    glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &count_);
    if (!glOk() || count_ <= 0 || count_ > static_cast<GLint>(std::size(formats_))) return;
    glGetIntegerv(GL_PROGRAM_BINARY_FORMATS, formats_);
    driver_ = kOffset;
    for (GLenum name : {GL_VENDOR, GL_RENDERER, GL_VERSION, GL_SHADING_LANGUAGE_VERSION}) {
        const char* s = reinterpret_cast<const char*>(glGetString(name));
        if (!s || !*s) { glOk(); return; }
        driver_ = field(driver_, s, std::strlen(s));
    }
    if (!glOk()) return;
    path += "/gles-programs";
    if (mkdir(path.c_str(), 0700) && errno != EEXIST) return;
    dir_ = open(path.c_str(), O_DIRECTORY | O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
}

ProgramCache::~ProgramCache() {
    if (dir_ >= 0) {
        close(dir_);
        ASH_LOGI("GLES program cache: %u/%u hits, %u saved (%u local, %u shipped)",
                 localHits_ + packHits_, lookups_, writes_, localHits_, packHits_);
    }
}

bool ProgramCache::supports(GLenum format) const {
    for (int i = 0; i < count_; ++i)
        if (format == static_cast<GLenum>(formats_[i])) return true;
    return false;
}

uint64_t ProgramCache::key(const std::string& vs, const std::string& fs) const {
    return field(field(driver_, vs.data(), vs.size()), fs.data(), fs.size());
}

GLuint ProgramCache::load(const std::string& slot, uint64_t key) {
    if (!enabled()) return 0;
    ++lookups_;
    if (GLuint p = loadLocal(slot, key)) { ++localHits_; return p; }
    if (driver_ != kPackedDriver) return 0;

    // Both link batches (and later contexts) share immutable bytes, never GL IDs or
    // capabilities. A missing/bad pack is also remembered for this process.
    static const Pack pack = readPack();
    auto it = std::lower_bound(pack.index.begin(), pack.index.end(), key,
                               [](const Entry& e, uint64_t k) { return e.key < k; });
    if (it == pack.index.end() || it->key != key) return 0;
    GLuint p = loadBinary(key, it->checksum, it->format, pack.data.data() + it->offset, it->bytes);
    if (p) ++packHits_;
    return p;
}

GLuint ProgramCache::loadLocal(const std::string& slot, uint64_t key) const {
    ReadFile file{openat(dir_, slot.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)};
    if (file.fd < 0) return 0;
    Header h;
    struct stat st;
    if (fstat(file.fd, &st) || !S_ISREG(st.st_mode) || !readAll(file.fd, &h, sizeof(h)) ||
        h.magic != kMagic || h.version != kVersion || h.key != key || !supports(h.format) ||
        !h.bytes || h.bytes > kMaxBytes || st.st_size != static_cast<off_t>(sizeof(h) + h.bytes)) return 0;
    std::unique_ptr<uint8_t[]> data(new (std::nothrow) uint8_t[h.bytes]);
    if (!data || !readAll(file.fd, data.get(), h.bytes)) return 0;
    return loadBinary(key, h.checksum, h.format, data.get(), h.bytes);
}

GLuint ProgramCache::loadBinary(uint64_t key, uint64_t check, GLenum format, const uint8_t* data, uint32_t bytes) const {
    if (!supports(format) || checksum(key, format, data, bytes) != check) return 0;
    glOk(true);
    GLuint p = glCreateProgram();
    GLint linked = GL_FALSE;
    if (p) {
        glProgramBinary(p, format, data, bytes);
        glGetProgramiv(p, GL_LINK_STATUS, &linked);
    }
    if (glOk() && linked == GL_TRUE) return p;
    if (p) { glDeleteProgram(p); glOk(); }
    return 0;  // compile into a fresh program, never relink the rejected binary
}

bool ProgramCache::requestBinary(GLuint program) const {
    glOk(true);
    glProgramParameteri(program, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
    return glOk();
}

void ProgramCache::store(const std::string& slot, uint64_t key, GLuint program) {
    glOk(true);
    GLint capacity = 0;
    glGetProgramiv(program, GL_PROGRAM_BINARY_LENGTH, &capacity);
    if (!glOk() || capacity <= 0 || static_cast<uint32_t>(capacity) > kMaxBytes) return;
    std::unique_ptr<uint8_t[]> data(new (std::nothrow) uint8_t[capacity]);
    if (!data) return;
    GLsizei n = 0;
    GLenum format = 0;
    glGetProgramBinary(program, capacity, &n, &format, data.get());
    if (!glOk() || n <= 0 || n > capacity || !supports(format)) return;
    const Header h{kMagic, kVersion, key, checksum(key, format, data.get(), n), format, static_cast<uint32_t>(n)};

    // One temp file even across crashes. Writers never block another launch, and readers
    // see either complete inode. No fsync: losing disposable cache data costs only a relink.
    if (flock(dir_, LOCK_EX | LOCK_NB)) return;
    constexpr char temp[] = ".pending";
    constexpr int flags = O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC;
    int fd = openat(dir_, temp, flags, 0600);
    if (fd < 0 && errno == EEXIST && unlinkat(dir_, temp, 0) == 0) // interrupted writer
        fd = openat(dir_, temp, flags, 0600);
    if (fd >= 0) {
        bool ok = writeAll(fd, &h, sizeof(h)) && writeAll(fd, data.get(), n);
        if (close(fd) == 0 && ok && renameat(dir_, temp, dir_, slot.c_str()) == 0) ++writes_;
        else unlinkat(dir_, temp, 0);
    }
    flock(dir_, LOCK_UN);
}

}  // namespace ash
