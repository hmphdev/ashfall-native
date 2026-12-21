#include "sword_model.h"

#include <array>
#include <iterator>

namespace ash {
namespace {

// Each painted plane gets its own normal. The duel shader reads sRGB from
// Vertex::rgb and the strength of its moving highlight from Vertex::a.
struct Facets {
    Geo g;

    void tri(Vec3 a, Vec3 b, Vec3 c, uint32_t color, float gloss, float value = 1.f) {
        const Vec3 n = normalize(cross(b - a, c - a));
        const auto first = g.addVertex(a, n, {});
        g.addVertex(b, n, {});
        g.addVertex(c, n, {});
        g.col.insert(g.col.end(), 3, hexColor(color) * value);
        g.alpha.insert(g.alpha.end(), 3, gloss);
        g.tri(first, first + 1, first + 2);
    }

    void quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, uint32_t color, float gloss,
              float value = 1.f, float second = 1.f) {
        tri(a, b, c, color, gloss, value);
        tri(a, c, d, color, gloss, value * second);
    }

    MeshBuilder finish() const {
        MeshBuilder mesh;
        mesh.add(g, Mat4::identity(), Material{});
        return mesh;
    }
};

template<size_t N> using Ring = std::array<Vec3, N>;

// Viewed from above (+Y), the ring is CCW. Its front (+Z) runs left to right.
template<size_t N>
void skin(Facets& f, const Ring<N>& lower, const Ring<N>& upper, uint32_t color, float gloss) {
    for (size_t i = 0; i < N; ++i) {
        const size_t j = (i + 1) % N;
        f.quad(lower[i], lower[j], upper[j], upper[i], color, gloss);
    }
}

template<size_t N>
void cap(Facets& f, const Ring<N>& ring, Vec3 center, bool top, uint32_t color, float gloss) {
    for (size_t i = 0; i < N; ++i) {
        const size_t j = (i + 1) % N;
        f.tri(center, ring[top ? i : j], ring[top ? j : i], color, gloss);
    }
}

void blade(Facets& f) {
    // Across one face: bright outer bevel, broad steel plane, lip, recessed
    // floor, lip, steel plane, bevel. Both faces meet at the SAME edge points.
    constexpr float x[] = {-1, -.81f, -.35f, -.22f, .22f, .35f, .81f, 1};
    constexpr float z[] = {0, .44f, 1, .62f, .62f, 1, .44f, 0};
    constexpr uint32_t paint[] = {0xc6c8c6, 0x92989c, 0x636b70, 0x565d63, 0xa5adae, 0x858c91, 0xc2c5c6};
    constexpr float shine[] = {.69f, .33f, .18f, .13f, .51f, .31f, .66f};
    // Silhouette chips alternate sides; leave stretches of quiet, straight steel.
    struct Row { float y, left, right; };
    constexpr Row rows[] = {{0,0,0}, {.15f,0,0}, {.162f,.014f,0}, {.183f,0,0},
        {.41f,0,0}, {.421f,0,.012f}, {.44f,0,0}, {.604f,0,0}, {.63f,.015f,0},
        {.635f,0,0}, {.77f,0,0}, {.785f,0,.0065f}, {.79f,0,0}, {.872f,0,0}};
    using Face = Ring<8>;
    for (int side : {1, -1}) {
        Face prev{};
        auto tri = [&](Vec3 a, Vec3 b, Vec3 c, uint32_t col, float gl, float tint = 1.f) {
            f.tri(a, side > 0 ? b : c, side > 0 ? c : b, col, gl, tint);
        };
        for (size_t r = 0; r < std::size(rows); ++r) {
            const auto [y, left, right] = rows[r];
            Face row{};
            for (int i = 0; i < 8; ++i) {
                const float u = x[i], a = std::abs(u), nick = u < 0 ? left : right;
                const float bite = nick * (a == 1 ? 1.f : a > .8f ? .36f : 0.f);
                // Short diagonals run inwards from a nick, not across the whole blade.
                const float rise = (a > .8f && a < 1.f) ? nick * .9f : 0.f;
                row[i] = {u * (.071f - .013f*y) - std::copysign(bite, u), y + rise,
                          side * z[i] * (.014f - .005f*y)};
            }
            if (r) for (int i = 0; i < 7; ++i) {
                const bool nick = i == 0 ? left > 0 : i == 6 && right > 0;
                const float v = 1.f + .009f * (int((r*7 + i*3) % 5) - 2);
                const Vec3 a = prev[i], b = prev[i+1], c = row[i+1], d = row[i];
                if ((i == 1 || i == 5) && y-rows[r-1].y > .12f) {
                    // Sparse hammered planes on the flats. An off-centre break keeps
                    // the mottling irregular without noise or painted-on scratch decals.
                    const float u = .24f + .09f * ((r+i)%5);
                    const Vec3 middle = lerp(lerp(a,b,u), lerp(d,c,u), .32f+.21f*(r%3));
                    tri(a,b,middle, paint[i],shine[i],v*.98f);
                    tri(b,c,middle, paint[i],shine[i],v*.88f);
                    tri(c,d,middle, paint[i],shine[i],v*1.05f);
                    tri(d,a,middle, paint[i],shine[i],v*.95f);
                } else {
                    tri(a,b,c, paint[i],shine[i],v);
                    tri(a,c,d, nick ? 0x657078 : paint[i],shine[i],v*.982f);
                }
            }
            if (!r) for (int i = 0; i < 7; ++i) tri({}, row[i+1], row[i], paint[i], shine[i]);
            prev = row;
        }
        // The groove stops in a little arch BELOW the point. Two long facets
        // carry the central ridge the rest of the way up, without a dark decal.
        const Vec3 crest{0, .9f, side * .0092f}, tip{0, 1, 0};
        for (int i = 0; i < 7; ++i) tri(prev[i], prev[i+1], crest, paint[i], shine[i]);
        tri(prev.front(), crest, tip, 0xc5c9c9, .68f);
        tri(crest, prev.back(), tip, 0xa5aeb3, .60f);
    }
}

void guard(Facets& f) {
    // Octagonal sections swept along X. A low centre, shallow shelves and
    // kicked-up ends; the inner shelves sit behind the open scabbard mouth.
    struct Station { float x, bottom, top, depth; };
    constexpr Station half[] = {{0,-.043f,-.003f,.031f}, {.065f,-.035f,-.005f,.024f},
        {.112f,-.028f,-.004f,.022f}, {.158f,-.013f,.017f,.019f}, {.207f,.008f,.049f,.018f}};
    constexpr float level[] = {0,0,.17f,.82f,1,1,.82f,.17f};
    constexpr float depth[] = {-.68f,.68f,1,1,.64f,-.64f,-1,-1};
    constexpr uint32_t colors[] = {0x604b38,0x94704e,0x9e794f,0xd2ac78,0xc49b66,0xb69365,0x95704c,0x836447};
    Ring<8> prev{};
    for (int k = -4; k <= 4; ++k) {
        const auto [x, bot, top, d] = half[std::abs(k)];
        const float s = k < 0 ? -1.f : 1.f;
        Ring<8> ring{};
        for (int i = 0; i < 8; ++i) {
            const float cut = std::abs(k) == 4 ? level[i] * .014f : 0.f;
            ring[i] = {s * (x-cut), lerpf(bot,top,level[i]), depth[i]*d};
        }
        if (k != -4) for (int i = 0; i < 8; ++i) {
            const int j = (i+1)%8;
            const Vec3 a=prev[i], b=ring[i], c=ring[j], d=prev[j];
            if (i == 2 || i == 6) {
                // High spots of the burnished brass, separated by softer umber planes.
                const float u = k%2 ? .71f : .32f;
                const Vec3 worn = lerp(lerp(a,b,u),lerp(d,c,u),k%2 ? .38f : .65f);
                f.tri(a,b,worn,colors[i],.26f,.88f);
                f.tri(b,c,worn,colors[i],.32f,.97f);
                f.tri(c,d,worn,colors[i],.37f,1.13f);
                f.tri(d,a,worn,colors[i],.31f,1.01f);
            } else {
                f.quad(a,b,c,d,colors[i],.38f,.97f + .015f * ((k+4)%4));
            }
        }
        if (std::abs(k) == 4) {
            const Vec3 center{s*(x-.007f), (bot+top)*.5f, 0};
            for (int i = 0; i < 8; ++i) {
                const int j=(i+1)%8;
                f.tri(center, ring[k<0 ? i : j], ring[k<0 ? j : i], 0xb28d60, .41f);
            }
        }
        prev = ring;
    }
}

// Low, peaked steel rain collar. Its central arris continues the blade's axis.
void collar(Facets& f) {
    constexpr Vec2 profile[] = {{-1,0},{-.90f,.62f},{0,1},{.90f,.62f},{1,0},{.90f,-.62f},{0,-1},{-.90f,-.62f}};
    Ring<8> foot{}, shoulder{}, rim{};
    for (int i=0; i<8; ++i) {
        const auto [x,z] = profile[i];
        const float peak = .026f + .038f*(1.f-std::abs(x));
        foot[i] = {x*.076f,-.012f,z*.023f};
        shoulder[i] = {x*.075f,peak-.003f,z*.023f};
        rim[i] = {x*.073f,peak,z*.021f};
    }
    skin(f, foot, shoulder, 0x919598, .43f);
    skin(f, shoulder, rim, 0xc3c5c2, .6f);
    cap(f, rim, {0,.064f,0}, true, 0x9ca3a6, .45f);
    cap(f, foot, {0,-.012f,0}, false, 0x75797b, .35f);
}

void grip(Facets& f) {
    constexpr int bands = 7, sides = 10;
    constexpr float low = -.288f, high = -.034f;
    constexpr uint32_t plum[] = {0x66464b,0x79565a,0x6e4e53,0x604349,0x77565b,0x6a494e,0x725156};
    // Tilt the boundaries independently so the binding looks hand-laid, not
    // like a stack of washers. Each lip and shadow crease is part of the skin.
    constexpr float slant[] = {0,.010f,.013f,-.006f,.012f,.014f,-.009f,0};
    auto ring = [&](int band, float t, float bulge) {
        Ring<sides> r{};
        for (int j=0; j<sides; ++j) {
            const float ang = (j+.5f)*2.f*PI/sides;
            const float x = -std::cos(ang), z = std::sin(ang), h = (band+t)/bands;
            const float waist = 1.f - .10f*std::sin(PI*h);
            r[j] = {x * .030f * waist * bulge,
                    lerpf(low,high,h) + x*lerpf(slant[band],slant[band+1],t),
                    z * .0225f * waist * bulge};
        }
        return r;
    };
    for (int i=0; i<bands; ++i) {
        const auto base = ring(i,0,.98f), lip = ring(i,.12f,1.075f);
        const auto face = ring(i,.27f,1.055f), end = ring(i,1,.98f);
        skin(f, base, lip, 0x442e36, .025f);
        skin(f, lip, face, 0x88646a, .055f);
        skin(f, face, end, plum[i], .03f);
        if (i==0) cap(f, base, {0,low,0}, false, 0x49343a, .02f);
        if (i==bands-1) cap(f, end, {0,high,0}, true, 0x49343a, .02f);
    }
}

void pommel(Facets& f) {
    struct Cut { float y, r, twist; uint32_t paint; };
    constexpr Cut cuts[] = {{-.377f,.008f,0,0}, {-.360f,.032f,.10f,0x796653},
        {-.337f,.045f,0,0x81694e}, {-.332f,.0455f,0,0xb69a6a},
        {-.299f,.033f,.12f,0xa98455}, {-.295f,.032f,.12f,0xcdad76},
        {-.290f,.028f,.12f,0xa18561}, {-.283f,.028f,.12f,0xa88763}};
    Ring<8> prev{};
    for (size_t k=0; k<std::size(cuts); ++k) {
        const auto [y,r,twist,col] = cuts[k];
        Ring<8> ring{};
        for (int i=0; i<8; ++i) {
            const float a = i*2.f*PI/8+twist;
            ring[i] = {-r*std::cos(a),y,r*.84f*std::sin(a)};
        }
        if (k) skin(f, prev, ring, col, .45f);
        if (!k || k+1==std::size(cuts)) cap(f, ring, {0,y,0}, k!=0, 0x8d7456, .32f);
        prev=ring;
    }
}

}  // namespace

MeshBuilder makeDuelSword() {
    Facets f;
    blade(f);
    collar(f);
    guard(f);
    grip(f);
    pommel(f);
    return f.finish();
}

MeshBuilder makeDuelScabbard() {
    // Open, tapered case. The dark interior is continuous to the chape, so the
    // blade vanishes inside during the draw instead of passing through an end cap.
    constexpr uint32_t hide = 0x51424a, brass = 0xa38560, lip = 0xc3a275;
    auto ring = [](float y, float x, float z) {
        return Ring<8>{{{-x,y,0},{-.84f*x,y,z},{0,y,z*1.06f},{.84f*x,y,z},
                         {x,y,0},{.84f*x,y,-z},{0,y,-z*1.06f},{-.84f*x,y,-z}}};
    };
    struct Section { float y,x,z; uint32_t paint; };
    constexpr Section outside[] = {{0,.094f,.035f,0}, {.007f,.095f,.036f,lip},
        {.031f,.094f,.035f,brass}, {.035f,.091f,.033f,0x856748},
        {.873f,.072f,.026f,hide}, {.92f,.046f,.020f,hide}, {.924f,.046f,.0205f,lip},
        {.997f,.017f,.012f,brass}, {1.022f,.007f,.007f,0x937853}};
    Facets f;
    auto mouth = ring(0,.084f,.028f), prev = ring(0,outside[0].x,outside[0].z);
    skin(f, mouth, prev, lip, .45f); // annular rim facing -Y
    for (size_t i=1; i<std::size(outside); ++i) {
        const auto [y,x,z,col] = outside[i];
        const auto next = ring(y,x,z);
        skin(f, prev, next, col, col == hide ? .035f : .4f);
        prev = next;
    }
    cap(f, prev, {0,1.022f,0}, true, brass, .4f);
    prev = mouth;
    for (const auto& s : {Section{.875f,.065f,.020f,0}, Section{1.012f,.005f,.005f,0}}) {
        const auto next = ring(s.y,s.x,s.z);
        skin(f, next, prev, 0x322b33, .01f);
        prev=next;
    }
    cap(f, prev, {0,1.012f,0}, false, 0x322b33, .01f);
    return f.finish();
}
}  // namespace ash
