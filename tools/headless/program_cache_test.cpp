// CPU-only test of the two real cache readers with a stand-in for GLES.
// Link program_cache.cpp and assets.cpp; no driver, context or shipped assets required.
#include "../../app/src/main/cpp/engine/assets.h"
#include "../../app/src/main/cpp/engine/cache_dir.h"
#include "../../app/src/main/cpp/engine/program_cache.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(e) do { if (!(e)) { std::fprintf(stderr,"line %d: %s\n", __LINE__, #e); std::exit(1); } } while (false)
namespace {
GLenum format = 0x8740;
const char payload[] = "test program", packed[] = "ship program";
static_assert(sizeof(payload) == sizeof(packed));
const char* driver = "test driver v1";
GLenum error = GL_NO_ERROR;
bool supported = true, reject = false, binaryError = false, priming = false;
int probes = 0, uploads = 0, deletes = 0, packedUploads = 0;
}
extern "C" {
GLenum GL_APIENTRY glGetError() { const auto e = error; error = GL_NO_ERROR; return e; }
const GLubyte* GL_APIENTRY glGetString(GLenum name) {
    const char* s = driver;
    if (!s) switch (name) {
        case GL_VENDOR: s = "Qualcomm"; break;
        case GL_RENDERER: s = "Adreno (TM) 610"; break;
        case GL_VERSION: s = "OpenGL ES 3.2 V@0502.0 (GIT@d4cfdf3, Ic907de5ed0, 1601055299) (Date:09/25/20)"; break;
        case GL_SHADING_LANGUAGE_VERSION: s = "OpenGL ES GLSL ES 3.20"; break;
        default: CHECK(false);
    }
    return reinterpret_cast<const GLubyte*>(s);
}
void GL_APIENTRY glGetIntegerv(GLenum e, GLint* p) {
    ++probes;
    CHECK(e == GL_NUM_PROGRAM_BINARY_FORMATS || e == GL_PROGRAM_BINARY_FORMATS);
    *p = e == GL_NUM_PROGRAM_BINARY_FORMATS ? int(supported) : format;
}
GLuint GL_APIENTRY glCreateProgram() { return 2; }
void GL_APIENTRY glDeleteProgram(GLuint p) { CHECK(p == 2); ++deletes; }
void GL_APIENTRY glProgramParameteri(GLuint, GLenum e, GLint v) { CHECK(e == GL_PROGRAM_BINARY_RETRIEVABLE_HINT && v == GL_TRUE); }
void GL_APIENTRY glGetProgramiv(GLuint, GLenum e, GLint* p) {
    CHECK(e == GL_LINK_STATUS || e == GL_PROGRAM_BINARY_LENGTH);
    *p = e == GL_LINK_STATUS ? int(!reject) : sizeof(payload);
}
void GL_APIENTRY glGetProgramBinary(GLuint, GLsizei n, GLsizei* wrote, GLenum* fmt, void* data) {
    CHECK(n >= int(sizeof(payload))); *wrote = sizeof(payload); *fmt = format;
    std::memcpy(data, priming ? packed : payload, sizeof(payload));
}
void GL_APIENTRY glProgramBinary(GLuint, GLenum fmt, const void* data, GLsizei n) {
    CHECK(fmt == format && n == int(sizeof(payload)));
    if (!std::memcmp(data, packed, n)) ++packedUploads;
    else CHECK(!std::memcmp(data, payload, n));
    ++uploads; if (binaryError) error = GL_INVALID_OPERATION;
}
}
namespace {
using Bytes = std::vector<uint8_t>;
void writeFile(const std::string& path, const Bytes& bytes) {
    FILE* f = std::fopen(path.c_str(), "wb"); CHECK(f);
    CHECK(std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size() && !std::fclose(f));
}

void packTest(const std::string& dir, const std::string& local) {
    driver = nullptr;  // exact packed fingerprint
    supported = true;
    ash::AssetSource::setDirectory(dir);
    const std::string path = dir + "/gles-programs-e7f62ed6845acd7a.pak";
    uint64_t key;
    // Wrap one real AGPB record in an AGPK index. This test also runs without Python.
    Bytes pack{'A','G','P','K'};
    auto append = [&](const auto& value) {
        const auto* p = reinterpret_cast<const uint8_t*>(&value);
        pack.insert(pack.end(), p, p + sizeof(value));
    };
    {
        ash::ProgramCache c;
        key = c.key("vertex", "fragment");
        priming = true; c.store("lit-0", key, 1); priming = false;
        Bytes record; CHECK(ash::AssetSource::read("gles-programs/lit-0", record));
        CHECK(record.size() == 32 + sizeof(packed) && !unlink(local.c_str()));
        append(uint32_t{1}); append(uint64_t{0xe7f62ed6845acd7aULL});
        append(uint32_t{1}); append(uint32_t{56 + sizeof(packed)});
        pack.insert(pack.end(), record.begin() + 8, record.begin() + 24);  // key, checksum
        append(uint64_t{56});
        pack.insert(pack.end(), record.begin() + 24, record.end());  // format, bytes, payload
    }
    // Each damaged pack is a separate launch: a process never re-reads its asset.
    for (size_t byte : {size_t(8), size_t(16), size_t(40), size_t(52), pack.size() - 1}) {
        Bytes bad = pack; bad[byte] ^= 0x80;  // fingerprint, count, offset, length, payload
        writeFile(path, bad);
        pid_t pid = fork(); CHECK(pid >= 0);
        if (pid == 0) {
            ash::ProgramCache c;
            const int before = uploads;
            CHECK(!c.load("lit-0", key) && uploads == before);
            _exit(0);
        }
        int status; CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
    writeFile(path, pack);
    {
        ash::ProgramCache c;
        CHECK(c.load("lit-0", key) && packedUploads == 1);
        CHECK(!unlink(path.c_str()));
    }
    {
        ash::ProgramCache c;  // second batch uses retained bytes
        CHECK(c.load("lit-0", key) && packedUploads == 2);
        CHECK(!c.load("lit-0", c.key("changed", "fragment")));
        binaryError = true;  // even LINK_STATUS=true must not mask a GL error
        CHECK(!c.load("lit-0", key) && glGetError() == GL_NO_ERROR);
        binaryError = false;
        reject = true; CHECK(!c.load("lit-0", key)); reject = false;
        c.store("lit-0", key, 1);  // GLSL fallback can still populate the local slot
        CHECK(c.load("lit-0", key) && packedUploads == 4);  // local wins
        CHECK(truncate(local.c_str(), 8) == 0);
        CHECK(c.load("lit-0", key) && packedUploads == 5);  // damaged local -> pack
    }
    format = 0x789a;
    { ash::ProgramCache c; CHECK(c.enabled() && !c.load("lit-0", key) && packedUploads == 5); }
}
}  // namespace

int main() {
    { ash::ProgramCache disabled; CHECK(!disabled.enabled() && probes == 0); }
    char dir[] = "/tmp/ashfall-program-test-XXXXXX";
    CHECK(mkdtemp(dir)); ash::setCacheDirectory(dir);
    const std::string bank = std::string(dir) + "/gles-programs", path = bank + "/lit-0";
    uint64_t key = 0;
    {
        ash::ProgramCache c; CHECK(c.enabled());
        key = c.key("vertex", "fragment"); CHECK(!c.load("lit-0", key));
        CHECK(c.requestBinary(1)); c.store("lit-0", key, 1);
    }
    {
        ash::ProgramCache c; CHECK(c.load("lit-0", key) == 2);
        CHECK(!c.load("lit-0", c.key("vertex", "other fragment")) && uploads == 1);
        reject = true; CHECK(!c.load("lit-0", key) && deletes == 1 && glGetError() == GL_NO_ERROR);
        reject = false;
        FILE* f = std::fopen(path.c_str(), "r+b"); CHECK(f && !std::fseek(f, -1, SEEK_END));
        CHECK(std::fputc(42, f) == 42 && !std::fclose(f));
        CHECK(!c.load("lit-0", key) && uploads == 2);  // checksum rejected without a driver call
        c.store("lit-0", key, 1); CHECK(c.load("lit-0", key) == 2);
        CHECK(truncate(path.c_str(), 8) == 0 && !c.load("lit-0", key));
        c.store("lit-0", key, 1);
    }
    driver = "test driver v2";
    { ash::ProgramCache c; CHECK(c.enabled() && c.key("vertex", "fragment") != key && !c.load("lit-0", c.key("vertex", "fragment"))); }
    supported = false;
    { ash::ProgramCache c; CHECK(!c.enabled()); }
    packTest(dir, path);
    CHECK(!unlink(path.c_str()) && !rmdir(bank.c_str()) && !rmdir(dir));
    std::puts("program cache PASS");
}
