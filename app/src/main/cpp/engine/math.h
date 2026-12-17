// Small column-major math library (matches GL / three.js conventions).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace ash {

constexpr float PI = 3.14159265358979f;

inline float clampf(float v, float lo, float hi) { return std::max(lo, std::min(hi, v)); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float smoothstep(float lo, float hi, float v) {
    float t = clampf((v - lo) / (hi - lo), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}
inline float lerpAngle(float a, float b, float t) {
    float d = std::fmod(b - a, PI * 2.f);
    if (d > PI) d -= PI * 2.f;
    if (d < -PI) d += PI * 2.f;
    return a + d * t;
}

struct Vec2 {
    float x = 0, y = 0;
    constexpr Vec2() = default;
    constexpr Vec2(float a, float b) : x(a), y(b) {}
};

struct Vec3 {
    float x = 0, y = 0, z = 0;
    constexpr Vec3() = default;
    constexpr Vec3(float a, float b, float c) : x(a), y(b), z(c) {}
    Vec3 operator+(Vec3 o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(Vec3 o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    Vec3 operator*(Vec3 o) const { return {x * o.x, y * o.y, z * o.z}; }
    Vec3 operator-() const { return {-x, -y, -z}; }
    Vec3& operator+=(Vec3 o) { x += o.x; y += o.y; z += o.z; return *this; }
    Vec3& operator*=(float s) { x *= s; y *= s; z *= s; return *this; }
};
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(Vec3 a) { return std::sqrt(dot(a, a)); }
inline Vec3 normalize(Vec3 a) {
    float l = length(a);
    return l > 1e-12f ? a * (1.f / l) : Vec3{0, 1, 0};
}
inline Vec3 lerp(Vec3 a, Vec3 b, float t) { return a + (b - a) * t; }

// sRGB hex -> components in 0..1 (still sRGB encoded).
inline Vec3 hexColor(uint32_t hex) {
    return {((hex >> 16) & 255) / 255.f, ((hex >> 8) & 255) / 255.f, (hex & 255) / 255.f};
}
inline float srgbToLinear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
inline float linearToSrgb(float c) {
    c = clampf(c, 0.f, 1.f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.f / 2.4f) - 0.055f;
}
inline Vec3 linearColor(uint32_t hex) {
    Vec3 c = hexColor(hex);
    return {srgbToLinear(c.x), srgbToLinear(c.y), srgbToLinear(c.z)};
}

struct Mat4 {
    float m[16];  // column-major: m[col*4 + row]

    static Mat4 identity() {
        Mat4 r{};
        r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.f;
        return r;
    }
    static Mat4 translation(Vec3 t) {
        Mat4 r = identity();
        r.m[12] = t.x; r.m[13] = t.y; r.m[14] = t.z;
        return r;
    }
    static Mat4 scale(Vec3 s) {
        Mat4 r = identity();
        r.m[0] = s.x; r.m[5] = s.y; r.m[10] = s.z;
        return r;
    }
    static Mat4 rotX(float a) {
        Mat4 r = identity();
        float c = std::cos(a), s = std::sin(a);
        r.m[5] = c; r.m[6] = s; r.m[9] = -s; r.m[10] = c;
        return r;
    }
    static Mat4 rotY(float a) {
        Mat4 r = identity();
        float c = std::cos(a), s = std::sin(a);
        r.m[0] = c; r.m[2] = -s; r.m[8] = s; r.m[10] = c;
        return r;
    }
    static Mat4 rotZ(float a) {
        Mat4 r = identity();
        float c = std::cos(a), s = std::sin(a);
        r.m[0] = c; r.m[1] = s; r.m[4] = -s; r.m[5] = c;
        return r;
    }
    // Rotation taking +Y onto `dir` (three.js Quaternion.setFromUnitVectors(UP, dir)).
    static Mat4 alignY(Vec3 dir) {
        dir = normalize(dir);
        Vec3 up{0, 1, 0};
        float c = dot(up, dir);
        if (c > 0.99999f) return identity();
        if (c < -0.99999f) return rotX(PI);
        Vec3 axis = normalize(cross(up, dir));
        float s = std::sqrt(1.f - c * c);
        float t = 1.f - c;
        Mat4 r = identity();
        float x = axis.x, y = axis.y, z = axis.z;
        r.m[0] = t * x * x + c;     r.m[4] = t * x * y - s * z; r.m[8]  = t * x * z + s * y;
        r.m[1] = t * x * y + s * z; r.m[5] = t * y * y + c;     r.m[9]  = t * y * z - s * x;
        r.m[2] = t * x * z - s * y; r.m[6] = t * y * z + s * x; r.m[10] = t * z * z + c;
        return r;
    }
    // three.js Object3D with rotation order 'XYZ'.
    static Mat4 trs(Vec3 pos, Vec3 euler = {}, Vec3 scl = {1, 1, 1}) {
        return translation(pos) * (rotX(euler.x) * rotY(euler.y) * rotZ(euler.z)) * scale(scl);
    }

    Mat4 operator*(const Mat4& b) const {
        Mat4 r{};
        for (int c = 0; c < 4; ++c)
            for (int rr = 0; rr < 4; ++rr) {
                float s = 0;
                for (int k = 0; k < 4; ++k) s += m[k * 4 + rr] * b.m[c * 4 + k];
                r.m[c * 4 + rr] = s;
            }
        return r;
    }
    Vec3 point(Vec3 p) const {
        return {m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12],
                m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
                m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]};
    }
    Vec3 dir(Vec3 p) const {
        return {m[0] * p.x + m[4] * p.y + m[8] * p.z,
                m[1] * p.x + m[5] * p.y + m[9] * p.z,
                m[2] * p.x + m[6] * p.y + m[10] * p.z};
    }
    // Inverse-transpose of the upper 3x3, as a column-major 3x3.
    void normalMatrix(float out[9]) const {
        float a = m[0], b = m[4], c = m[8];
        float d = m[1], e = m[5], f = m[9];
        float g = m[2], h = m[6], i = m[10];
        float A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
        float D = -(b * i - c * h), E = a * i - c * g, F = -(a * h - b * g);
        float G = b * f - c * e, H = -(a * f - c * d), I = a * e - b * d;
        float det = a * A + b * B + c * C;
        float inv = std::fabs(det) > 1e-20f ? 1.f / det : 0.f;
        // cofactor matrix / det is the inverse-transpose
        // (column-major: out[col*3 + row] = cofactor(row, col))
        out[0] = A * inv; out[1] = D * inv; out[2] = G * inv;
        out[3] = B * inv; out[4] = E * inv; out[5] = H * inv;
        out[6] = C * inv; out[7] = F * inv; out[8] = I * inv;
    }
};

inline Mat4 perspective(float fovyRad, float aspect, float n, float f) {
    Mat4 r{};
    float t = 1.f / std::tan(fovyRad * 0.5f);
    r.m[0] = t / aspect;
    r.m[5] = t;
    r.m[10] = (f + n) / (n - f);
    r.m[11] = -1.f;
    r.m[14] = 2.f * f * n / (n - f);
    return r;
}

inline Mat4 ortho(float l, float r, float b, float t, float n, float f) {
    Mat4 o = Mat4::identity();
    o.m[0] = 2.f / (r - l);
    o.m[5] = 2.f / (t - b);
    o.m[10] = -2.f / (f - n);
    o.m[12] = -(r + l) / (r - l);
    o.m[13] = -(t + b) / (t - b);
    o.m[14] = -(f + n) / (f - n);
    return o;
}

inline Mat4 lookAt(Vec3 eye, Vec3 target, Vec3 up) {
    Vec3 f = normalize(target - eye);
    Vec3 s = normalize(cross(f, up));
    Vec3 u = cross(s, f);
    Mat4 r = Mat4::identity();
    r.m[0] = s.x; r.m[4] = s.y; r.m[8] = s.z;
    r.m[1] = u.x; r.m[5] = u.y; r.m[9] = u.z;
    r.m[2] = -f.x; r.m[6] = -f.y; r.m[10] = -f.z;
    r.m[12] = -dot(s, eye);
    r.m[13] = -dot(u, eye);
    r.m[14] = dot(f, eye);
    return r;
}

// Deterministic RNG so every launch builds the same village.
struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed) : s(seed ? seed : 0x9E3779B9u) {}
    uint32_t nextU() {
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        return s;
    }
    float next() { return (nextU() >> 8) * (1.f / 16777216.f); }
    float range(float lo, float hi) { return lo + next() * (hi - lo); }
};

// Same hash/value-noise/fbm as the web spike, so terrain and foliage shapes match.
inline double latticeSin(double a) {
#if defined(__aarch64__)
    // Bionic's sin takes the general multiword reduction path for ordinary world
    // coordinates (millions of radians). Fold to the nearest quadrant with two
    // fused operations. Below 2^26 the integer quadrant is exact; even a rounded
    // half-way choice just selects the adjacent, equally valid quadrant.
    if (std::fabs(a) < 0x1p26) {
        double q = std::nearbyint(a * 0x1.45f306dc9c883p-1);
        double r = std::fma(q, -0x1.921fb54442d18p+0, a);
        r = std::fma(q, -0x1.1a62633145c07p-54, r);
        int quadrant = (int)q;
        double v = (quadrant & 1) ? std::cos(r) : std::sin(r);
        return (quadrant & 2) ? -v : v;
    }
#endif
    return std::sin(a);
}
inline double hash2(double x, double z) {
    double s = latticeSin(x * 127.1 + z * 311.7) * 43758.5453;
    return s - std::floor(s);
}
inline double valueNoise(double x, double z) {
    double ix = std::floor(x), iz = std::floor(z);
    double fx = x - ix, fz = z - iz;
    double u = fx * fx * (3 - 2 * fx), v = fz * fz * (3 - 2 * fz);
    // Adjacent world samples usually fall in the same lattice square. Cache its four
    // original double-precision hashes, not the interpolated value: this does not
    // quantize the terrain or substitute a different noise function for existing seeds.
    struct Corners { double a, b, c, d; };
    auto corners = [&] { return Corners{hash2(ix, iz), hash2(ix + 1, iz),
                                        hash2(ix, iz + 1), hash2(ix + 1, iz + 1)}; };
    Corners q;
    if (ix >= INT32_MIN && ix <= INT32_MAX && iz >= INT32_MIN && iz <= INT32_MAX) {
        struct Entry { uint64_t key; Corners q; };
        static thread_local Entry cache[1024]{};
        const uint32_t xk = (uint32_t)(int32_t)ix, zk = (uint32_t)(int32_t)iz;
        const uint64_t key = ((uint64_t)xk << 32) | zk;
        Entry& e = cache[(xk * 0x9e3779b1u + zk * 0x85ebca77u) >> 22];
        // The zero-filled slot is not a valid (0,0) entry.
        if (e.key != key || key == 0) { e.q = corners(); e.key = key; }
        q = e.q;
    } else {
        q = corners();  // far outside the playable area; don't narrow an unrepresentable coordinate
    }
    const auto [a, b, c, d] = q;
    return a * (1 - u) * (1 - v) + b * u * (1 - v) + c * (1 - u) * v + d * u * v;
}
inline float fbm(double x, double z) {
    double v = 0, amp = 0.5;
    for (int i = 0; i < 4; ++i) {
        v += amp * valueNoise(x, z);
        x *= 2.03; z *= 2.03; amp *= 0.5;
    }
    return (float)v;
}

}  // namespace ash
