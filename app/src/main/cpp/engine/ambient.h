// Ambient life: the small things that make a place feel inhabited. Flocks circling overhead, a hawk
// riding the thermals, bats at dusk, butterflies over the grass, dragonflies on the water, leaves
// coming down in the woods, pollen and dust motes in the air, spindrift on the snow, dust devils on
// the sand and fish jumping in the lakes.
//
// Everything is procedural and cheap: creatures are a handful of flat triangles each (wings flap by
// moving the tips), drifting specks are points. One extra draw call for the triangles; the points go
// into the existing particle batch. Insects and birds hide from the rain.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "math.h"
#include "renderer.h"

namespace ash {

struct World;

// Sound cues raised by the creatures, picked up by Engine::updateAudio.
struct AmbientEvents {
    int plops = 0;            // fish leaving or hitting the water
    float plopGain = 0, plopPan = 0.5f;
    int cries = 0;            // a raptor's scream, a crow's caw or a night call
    int cryKind = 0;          // 0 hawk, 1 crow, 7 owl, 8 frog, 9 bat
    float cryGain = 0, cryPan = 0.5f;
};

class AmbientLife {
public:
    void build(const World& w, const std::string& biome, uint32_t seed);
    // Appends this frame's specks to `points` and creature triangles (three vertices each) to `tris`.
    // `carcasses` are world-space sites where circling crows gather and soaring raptors may stoop.
    void update(float dt, float t, Vec3 cam, float camYaw, const World& w, float rain, float night,
                std::vector<PointVertex>& points, std::vector<LineVertex>& tris, AmbientEvents& ev,
                const std::vector<Vec3>* carcasses = nullptr);

private:
    enum class Fly { Circle, Soar, Dart, Bat };
    struct Bird {
        Fly kind = Fly::Circle;
        Vec3 centre, from, to;
        float radius = 10, speed = 0.5f, phase = 0, height = 12, span = 0.2f, flap = 9, rank = 0;
        float t = 0, dur = 2, rest = 0;  // darting birds: flight progress and perch time
        float stoopT = -1;               // soaring raptors: stoop dive progress (-1 = normal soaring)
        Vec3 stoopTarget{0, 0, 0};
        uint8_t r = 30, g = 30, b = 34;
    };
    struct Bug {  // butterflies and dragonflies
        Vec3 home, p, prev;
        float phase = 0, span = 0.05f, rank = 0, hover = 0;
        float retry = 0;  // seconds until it looks for a new home again (none found nearby last time)
        bool dragonfly = false;
        uint8_t r = 255, g = 255, b = 255;
    };
    struct Leaf { Vec3 p, axis; float spin = 0, angle = 0, size = 0.05f, ground = -1, sway = 0; uint8_t r, g, b; };
    struct Speck { Vec3 p; float phase = 0, size = 0.02f; };
    struct Fish { Vec3 a; float yaw = 0, t = -1, len = 0.25f; };
    struct Devil { Vec3 p, v; float t = -1, life = 12; };

    std::string biome_;
    Rng rng_{99};
    std::vector<Bird> birds_;
    std::vector<Bug> bugs_;
    std::vector<Leaf> leaves_;
    std::vector<Speck> pollen_, motes_, drift_;
    Fish fish_;
    float fishTimer_ = 4, cryTimer_ = 20;
    Devil devil_;
    float devilTimer_ = 15;
    struct Ring { Vec3 p; float t = -1; };
    Ring rings_[4];
    int ringNext_ = 0;
    float fishChance_ = 0, leafRate_ = 0, nightChance_ = 0;
    bool wetGround_ = false, hasTrees_ = false;
    uint8_t pollenR_ = 255, pollenG_ = 255, pollenB_ = 240;
    Vec3 leafLo_{0.3f, 0.5f, 0.2f}, leafHi_{0.9f, 0.6f, 0.2f};
    Vec3 tint_{1, 1, 1};
    float nightTimer_ = 6.f;  // seconds until the next night call

    void tri(std::vector<LineVertex>& out, Vec3 a, Vec3 b, Vec3 c, uint8_t r, uint8_t g, uint8_t bl, uint8_t al);
    void drawBird(std::vector<LineVertex>& out, Vec3 p, Vec3 fwd, float span, float flapAngle, const Bird& b);
    bool findWater(const World& w, Vec3 cam, float rMin, float rMax, Vec3& out);
    bool findNearGround(const World& w, Vec3 cam, float rMin, float rMax, Vec3& out);
};

}  // namespace ash
