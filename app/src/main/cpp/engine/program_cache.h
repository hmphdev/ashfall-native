#pragma once
#include <cstdint>
#include <string>

#include <GLES3/gl3.h>

namespace ash {

// One link batch on the GL thread; never reuse capabilities across context recreation.
class ProgramCache {
public:
    ProgramCache();
    ~ProgramCache();
    ProgramCache(const ProgramCache&) = delete;
    ProgramCache& operator=(const ProgramCache&) = delete;

    bool enabled() const { return dir_ >= 0; }
    uint64_t key(const std::string& vs, const std::string& fs) const;
    // Try the local slot, then the immutable pack for this exact driver and source key.
    GLuint load(const std::string& slot, uint64_t key);
    bool requestBinary(GLuint program) const;
    void store(const std::string& slot, uint64_t key, GLuint program);

private:
    bool supports(GLenum format) const;
    GLuint loadLocal(const std::string& slot, uint64_t key) const;
    GLuint loadBinary(uint64_t key, uint64_t check, GLenum format, const uint8_t* data, uint32_t bytes) const;
    int dir_ = -1;
    GLint count_ = 0, formats_[32]{};
    uint64_t driver_ = 0;
    unsigned lookups_ = 0, localHits_ = 0, packHits_ = 0, writes_ = 0;
};

}  // namespace ash
