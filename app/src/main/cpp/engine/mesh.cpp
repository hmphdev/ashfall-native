#include "mesh.h"

#include <algorithm>

#include <unordered_map>

namespace ash {

namespace {

// Adds a triangle, flipping winding so it faces along the averaged vertex normal.
void triN(Geo& g, uint32_t a, uint32_t b, uint32_t c) {
    Vec3 fn = cross(g.p[b] - g.p[a], g.p[c] - g.p[a]);
    if (dot(fn, fn) < 1e-16f) return;  // degenerate (poles, zero-width bands)
    Vec3 vn = g.n[a] + g.n[b] + g.n[c];
    if (dot(fn, vn) < 0) std::swap(b, c);
    g.tri(a, b, c);
}

int8_t packSnorm(float v) { return (int8_t)std::lround(clampf(v, -1.f, 1.f) * 127.f); }
uint8_t packUnorm(float v) { return (uint8_t)std::lround(clampf(v, 0.f, 1.f) * 255.f); }

}  // namespace

void Geo::computeNormals() {
    n.assign(p.size(), Vec3{0, 0, 0});
    for (size_t i = 0; i + 2 < idx.size(); i += 3) {
        uint32_t a = idx[i], b = idx[i + 1], c = idx[i + 2];
        Vec3 fn = cross(p[b] - p[a], p[c] - p[a]);
        n[a] += fn; n[b] += fn; n[c] += fn;
    }
    for (auto& v : n) v = normalize(v);
}

void Geo::displace(const std::function<Vec3(Vec3)>& fn) {
    for (auto& v : p) v = fn(v);
}

void Geo::transform(const Mat4& m) {
    float nm[9];
    m.normalMatrix(nm);
    for (auto& v : p) v = m.point(v);
    for (auto& v : n)
        v = normalize({nm[0] * v.x + nm[3] * v.y + nm[6] * v.z,
                       nm[1] * v.x + nm[4] * v.y + nm[7] * v.z,
                       nm[2] * v.x + nm[5] * v.y + nm[8] * v.z});
}

namespace {
thread_local GeoDetail tlDetail = GEO_FULL;
// fewer sides for round things in GEO_SIMPLE, but never below a shape that still reads as round
int simpler(int segs, int floor) {
    if (tlDetail != GEO_SIMPLE || segs <= floor) return segs;
    return std::max(floor, (segs + 1) / 2);
}
}  // namespace

GeoDetail geoDetail() { return tlDetail; }
GeoDetailScope::GeoDetailScope(GeoDetail d) : prev(tlDetail) { tlDetail = d; }
GeoDetailScope::~GeoDetailScope() { tlDetail = prev; }

Geo geoRoundedBox(float w, float h, float d, float radius, int bandSegs) {
    Geo g;
    // A bevel this small shades the same as a single chamfer (the corner normals still round it off),
    // at a third of the triangles: 108 instead of 300 per box. Far away it isn't seen at all.
    if (radius < 0.06f) bandSegs = 1;
    if (tlDetail == GEO_SIMPLE) radius = 0.f;
    float half[3] = {w * 0.5f, h * 0.5f, d * 0.5f};
    float r = std::min(radius, std::min(half[0], std::min(half[1], half[2])) * 0.999f);
    if (r < 1e-4f) r = 0.f;
    float inner[3] = {half[0] - r, half[1] - r, half[2] - r};

    auto coords = [&](int axis) {
        std::vector<float> c;
        float hh = half[axis], in = inner[axis];
        if (r == 0.f) return std::vector<float>{-hh, hh};
        c.push_back(-hh);
        for (int k = bandSegs - 1; k >= 1; --k) c.push_back(-(in + r * k / bandSegs));
        c.push_back(-in);
        if (in > 1e-5f) c.push_back(in);
        for (int k = 1; k < bandSegs; ++k) c.push_back(in + r * k / bandSegs);
        c.push_back(hh);
        return c;
    };

    for (int a = 0; a < 3; ++a) {
        // Side faces keep V vertical so planks and shingles run the right way.
        int ua, va;
        if (a == 1) { ua = 0; va = 2; }
        else if (a == 0) { ua = 2; va = 1; }
        else { ua = 0; va = 1; }
        std::vector<float> cu = coords(ua), cv = coords(va);
        for (float s : {1.f, -1.f}) {
            uint32_t base = (uint32_t)g.p.size();
            for (size_t j = 0; j < cv.size(); ++j)
                for (size_t i = 0; i < cu.size(); ++i) {
                    float q[3];
                    q[a] = s * half[a];
                    q[ua] = cu[i];
                    q[va] = cv[j];
                    Vec3 qq{q[0], q[1], q[2]};
                    Vec3 c{clampf(q[0], -inner[0], inner[0]), clampf(q[1], -inner[1], inner[1]),
                           clampf(q[2], -inner[2], inner[2])};
                    Vec3 off = qq - c;
                    Vec3 faceN{0, 0, 0};
                    (a == 0 ? faceN.x : a == 1 ? faceN.y : faceN.z) = s;
                    Vec3 nrm = length(off) > 1e-6f ? normalize(off) : faceN;
                    Vec3 pos = r > 0 ? c + nrm * r : qq;
                    if (r > 0 && length(off) <= 1e-6f) pos = qq;
                    float u = (cu[i] + half[ua]) / (2 * half[ua]);
                    float v = (cv[j] + half[va]) / (2 * half[va]);
                    g.addVertex(pos, nrm, {u, v});
                }
            uint32_t nu = (uint32_t)cu.size();
            for (uint32_t j = 0; j + 1 < cv.size(); ++j)
                for (uint32_t i = 0; i + 1 < nu; ++i) {
                    uint32_t i0 = base + j * nu + i, i1 = i0 + 1, i2 = i0 + nu + 1, i3 = i0 + nu;
                    triN(g, i0, i1, i2);
                    triN(g, i0, i2, i3);
                }
        }
    }
    return g;
}

Geo geoBox(float w, float h, float d) { return geoRoundedBox(w, h, d, 0.f); }

Geo geoCylinder(float rTop, float rBot, float h, int radial, bool open, int heightSegs) {
    Geo g;
    radial = simpler(radial, 6);
    if (tlDetail == GEO_SIMPLE) heightSegs = 1;
    float slope = (rBot - rTop) / h;
    for (int y = 0; y <= heightSegs; ++y) {
        float v = (float)y / heightSegs;
        float radius = v * (rBot - rTop) + rTop;
        for (int x = 0; x <= radial; ++x) {
            float u = (float)x / radial;
            float th = u * PI * 2;
            float st = std::sin(th), ct = std::cos(th);
            g.addVertex({radius * st, -v * h + h / 2, radius * ct}, normalize({st, slope, ct}), {u, 1 - v});
        }
    }
    for (int y = 0; y < heightSegs; ++y)
        for (int x = 0; x < radial; ++x) {
            uint32_t a = y * (radial + 1) + x, b = (y + 1) * (radial + 1) + x;
            uint32_t c = b + 1, d = a + 1;
            triN(g, a, b, d);
            triN(g, b, c, d);
        }
    if (!open) {
        for (int top = 0; top < 2; ++top) {
            float radius = top ? rTop : rBot;
            if (radius <= 0) continue;
            float sign = top ? 1.f : -1.f;
            Vec3 nrm{0, sign, 0};
            uint32_t center = g.addVertex({0, sign * h / 2, 0}, nrm, {0.5f, 0.5f});
            uint32_t first = (uint32_t)g.p.size();
            for (int x = 0; x <= radial; ++x) {
                float th = (float)x / radial * PI * 2;
                float st = std::sin(th), ct = std::cos(th);
                g.addVertex({radius * st, sign * h / 2, radius * ct}, nrm, {st * 0.5f + 0.5f, ct * 0.5f + 0.5f});
            }
            for (int x = 0; x < radial; ++x) triN(g, center, first + x, first + x + 1);
        }
    }
    return g;
}

Geo geoSphere(float r, int wSeg, int hSeg, float phiStart, float phiLen, float thetaStart, float thetaLen) {
    Geo g;
    wSeg = simpler(wSeg, 6);
    hSeg = simpler(hSeg, 4);
    float thetaEnd = std::min(thetaStart + thetaLen, PI);
    for (int iy = 0; iy <= hSeg; ++iy) {
        float v = (float)iy / hSeg;
        for (int ix = 0; ix <= wSeg; ++ix) {
            float u = (float)ix / wSeg;
            float ph = phiStart + u * phiLen, th = thetaStart + v * thetaLen;
            Vec3 p{-r * std::cos(ph) * std::sin(th), r * std::cos(th), r * std::sin(ph) * std::sin(th)};
            g.addVertex(p, normalize(p), {u, 1 - v});
        }
    }
    for (int iy = 0; iy < hSeg; ++iy)
        for (int ix = 0; ix < wSeg; ++ix) {
            uint32_t a = iy * (wSeg + 1) + ix + 1, b = iy * (wSeg + 1) + ix;
            uint32_t c = (iy + 1) * (wSeg + 1) + ix, d = (iy + 1) * (wSeg + 1) + ix + 1;
            if (iy != 0 || thetaStart > 0) triN(g, a, b, d);
            if (iy != hSeg - 1 || thetaEnd < PI) triN(g, b, c, d);
        }
    return g;
}

Geo geoCapsule(float r, float len, int capSegs, int radial) {
    capSegs = simpler(capSegs, 2);
    radial = simpler(radial, 6);
    struct Ring { float radius, y, nr, ny; };
    std::vector<Ring> rings;
    for (int k = 0; k <= capSegs; ++k) {
        float ph = -PI / 2 + (PI / 2) * k / capSegs;
        rings.push_back({r * std::cos(ph), -len / 2 + r * std::sin(ph), std::cos(ph), std::sin(ph)});
    }
    for (int k = 0; k <= capSegs; ++k) {
        float ph = (PI / 2) * k / capSegs;
        rings.push_back({r * std::cos(ph), len / 2 + r * std::sin(ph), std::cos(ph), std::sin(ph)});
    }
    Geo g;
    for (size_t k = 0; k < rings.size(); ++k)
        for (int x = 0; x <= radial; ++x) {
            float th = (float)x / radial * PI * 2;
            float st = std::sin(th), ct = std::cos(th);
            const Ring& R = rings[k];
            g.addVertex({R.radius * st, R.y, R.radius * ct}, normalize({R.nr * st, R.ny, R.nr * ct}),
                        {(float)x / radial, (float)k / (rings.size() - 1)});
        }
    for (uint32_t k = 0; k + 1 < rings.size(); ++k)
        for (int x = 0; x < radial; ++x) {
            uint32_t a = k * (radial + 1) + x, b = a + 1, c = a + radial + 2, d = a + radial + 1;
            triN(g, a, b, c);
            triN(g, a, c, d);
        }
    return g;
}

Geo geoIcosphere(float radius, int detail) {
    const float t = (1.f + std::sqrt(5.f)) / 2.f;
    const Vec3 base[12] = {{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t},
                           {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
    const int faces[60] = {0, 11, 5, 0, 5, 1, 0, 1, 7, 0, 7, 10, 0, 10, 11, 1, 5, 9, 5, 11, 4,
                           11, 10, 2, 10, 7, 6, 7, 1, 8, 3, 9, 4, 3, 4, 2, 3, 2, 6, 3, 6, 8,
                           3, 8, 9, 4, 9, 5, 2, 4, 11, 6, 2, 10, 8, 6, 7, 9, 8, 1};
    Geo g;
    std::unordered_map<int64_t, uint32_t> lookup;
    auto vert = [&](Vec3 p) -> uint32_t {
        p = normalize(p);
        int64_t key = ((int64_t)std::lround(p.x * 10000) * 73856093LL) ^
                      ((int64_t)std::lround(p.y * 10000) * 19349663LL) ^
                      ((int64_t)std::lround(p.z * 10000) * 83492791LL);
        auto it = lookup.find(key);
        if (it != lookup.end()) return it->second;
        float u = std::atan2(p.z, p.x) / (2 * PI) + 0.5f;
        float v = std::asin(clampf(p.y, -1.f, 1.f)) / PI + 0.5f;
        uint32_t id = g.addVertex(p * radius, p, {u, v});
        lookup[key] = id;
        return id;
    };
    int cols = detail + 1;
    for (int f = 0; f < 20; ++f) {
        Vec3 a = base[faces[f * 3]], b = base[faces[f * 3 + 1]], c = base[faces[f * 3 + 2]];
        std::vector<std::vector<uint32_t>> v(cols + 1);
        for (int i = 0; i <= cols; ++i) {
            Vec3 aj = lerp(a, c, (float)i / cols), bj = lerp(b, c, (float)i / cols);
            int rows = cols - i;
            for (int j = 0; j <= rows; ++j)
                v[i].push_back(vert((j == 0 && i == cols) ? aj : lerp(aj, bj, rows ? (float)j / rows : 0.f)));
        }
        for (int i = 0; i < cols; ++i)
            for (int j = 0; j < 2 * (cols - i) - 1; ++j) {
                int k = j / 2;
                if (j % 2 == 0) triN(g, v[i][k + 1], v[i + 1][k], v[i][k]);
                else triN(g, v[i][k + 1], v[i + 1][k + 1], v[i + 1][k]);
            }
    }
    return g;
}

Geo geoTorus(float R, float tube, int radialSegs, int tubularSegs) {
    Geo g;
    radialSegs = simpler(radialSegs, 4);
    tubularSegs = simpler(tubularSegs, 8);
    for (int j = 0; j <= radialSegs; ++j)
        for (int i = 0; i <= tubularSegs; ++i) {
            float u = (float)i / tubularSegs * PI * 2, v = (float)j / radialSegs * PI * 2;
            Vec3 p{(R + tube * std::cos(v)) * std::cos(u), (R + tube * std::cos(v)) * std::sin(u), tube * std::sin(v)};
            Vec3 c{R * std::cos(u), R * std::sin(u), 0};
            g.addVertex(p, normalize(p - c), {(float)i / tubularSegs, (float)j / radialSegs});
        }
    for (int j = 1; j <= radialSegs; ++j)
        for (int i = 1; i <= tubularSegs; ++i) {
            uint32_t a = (tubularSegs + 1) * j + i - 1, b = (tubularSegs + 1) * (j - 1) + i - 1;
            uint32_t c = (tubularSegs + 1) * (j - 1) + i, d = (tubularSegs + 1) * j + i;
            triN(g, a, b, d);
            triN(g, b, c, d);
        }
    return g;
}

Geo geoLathe(const std::vector<Vec2>& pts, int segs) {
    Geo g;
    segs = simpler(segs, 6);
    size_t n = pts.size();
    for (int i = 0; i <= segs; ++i) {
        float ph = (float)i / segs * PI * 2;
        float s = std::sin(ph), c = std::cos(ph);
        for (size_t j = 0; j < n; ++j) {
            Vec2 t{pts[std::min(j + 1, n - 1)].x - pts[j ? j - 1 : 0].x,
                   pts[std::min(j + 1, n - 1)].y - pts[j ? j - 1 : 0].y};
            Vec3 nrm = normalize({t.y * s, -t.x, t.y * c});
            g.addVertex({pts[j].x * s, pts[j].y, pts[j].x * c}, nrm, {(float)i / segs, (float)j / (n - 1)});
        }
    }
    for (int i = 0; i < segs; ++i)
        for (size_t j = 0; j + 1 < n; ++j) {
            uint32_t a = i * n + j, b = a + n, c = b + 1, d = a + 1;
            triN(g, a, b, d);
            triN(g, b, c, d);
        }
    return g;
}

Geo geoDisc(float r, int segs) {
    Geo g;
    segs = simpler(segs, 6);
    uint32_t c = g.addVertex({0, 0, 0}, {0, 1, 0}, {0.5f, 0.5f});
    for (int i = 0; i <= segs; ++i) {
        float a = (float)i / segs * PI * 2;
        g.addVertex({std::cos(a) * r, 0, std::sin(a) * r}, {0, 1, 0},
                    {std::cos(a) * 0.5f + 0.5f, std::sin(a) * 0.5f + 0.5f});
    }
    for (int i = 0; i < segs; ++i) triN(g, c, c + 1 + i, c + 2 + i);
    return g;
}

void MeshBuilder::add(const Geo& g, const Mat4& xf, const Material& mat) {
    if (tlDetail == GEO_SIMPLE && !g.p.empty()) {
        // a part this small (a hinge, a sill, a nail head) is a pixel or two from mid distance
        Vec3 lo = xf.point(g.p[0]), hi = lo;
        for (const Vec3& q : g.p) {
            Vec3 w = xf.point(q);
            lo = {std::min(lo.x, w.x), std::min(lo.y, w.y), std::min(lo.z, w.z)};
            hi = {std::max(hi.x, w.x), std::max(hi.y, w.y), std::max(hi.z, w.z)};
        }
        if (std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z}) < kTinyPart) return;
    }
    float nm[9];
    xf.normalMatrix(nm);
    uint32_t base = (uint32_t)verts.size();
    Vec3 mc = hexColor(mat.color);
    uint8_t emis = mat.emissive < 0 ? 255 : (uint8_t)std::lround(clampf(mat.emissive / 4.f, 0.f, 1.f) * 254.f);
    for (size_t i = 0; i < g.p.size(); ++i) {
        Vec3 p = xf.point(g.p[i]);
        Vec3 n = g.n[i];
        n = normalize({nm[0] * n.x + nm[3] * n.y + nm[6] * n.z, nm[1] * n.x + nm[4] * n.y + nm[7] * n.z,
                       nm[2] * n.x + nm[5] * n.y + nm[8] * n.z});
        Vec3 c = g.col.empty() ? mc : mc * g.col[i];
        float alpha = g.alpha.empty() ? mat.metalness : g.alpha[i];
        float wind = g.wind.empty() ? mat.wind : g.wind[i];
        Vertex v;
        v.px = p.x; v.py = p.y; v.pz = p.z;
        v.nx = packSnorm(n.x); v.ny = packSnorm(n.y); v.nz = packSnorm(n.z); v.nw = packSnorm(mat.outline);
        v.r = packUnorm(c.x); v.g = packUnorm(c.y); v.b = packUnorm(c.z); v.a = packUnorm(alpha);
        v.u = g.uv[i].x * mat.repU;
        v.v = g.uv[i].y * mat.repV;
        v.layer = (uint8_t)mat.layer;
        v.rough = packUnorm(mat.roughness);
        v.emis = emis;
        v.wind = packUnorm(wind);
        verts.push_back(v);
    }
    for (uint32_t i : g.idx) idx.push_back(base + i);
}

void addCapsuleBetween(MeshBuilder& mb, const Mat4& parent, Vec3 a, Vec3 b, float radius,
                       const Material& m, int radial) {
    Vec3 d = b - a;
    float len = length(d);
    Geo g = geoCapsule(radius, std::max(0.01f, len - 2 * radius), 4, radial);
    mb.add(g, parent * Mat4::translation((a + b) * 0.5f) * Mat4::alignY(d), m);
}

void addBeamBetween(MeshBuilder& mb, const Mat4& parent, Vec3 a, Vec3 b, float thickness, const Material& m) {
    Vec3 d = b - a;
    Geo g = geoBox(thickness, length(d), thickness);
    mb.add(g, parent * Mat4::translation((a + b) * 0.5f) * Mat4::alignY(d), m);
}

}  // namespace ash
