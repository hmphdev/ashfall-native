// Pick the winter comparison on the machine that renders it. A village's stored
// biome/theme alone does not mean the camera next to a field is on snowy ground.
#include "structures.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
using namespace ash;

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    WorldGen gen(static_cast<uint32_t>(std::strtoul(argv[1], nullptr, 10)));
    const Vec3 spawn = gen.spawn(nullptr);
    const int snow = biomeIndex("snowfields");
    auto snowy = [&](float x, float z) {
        const Ground g = gen.ground(x, z);
        return g.mix.weight(snow) > .90f && g.river < .05f && g.h > kSeaLevel + .5f;
    };
    for (float radius : {2500.f, 5500.f, 10000.f, 16000.f}) {
        std::vector<Structure> sites;
        gen.structuresNear(spawn.x, spawn.z, radius, sites);
        auto dist = [&](const Structure& s) { return std::hypot(s.x-spawn.x, s.z-spawn.z); };
        std::sort(sites.begin(), sites.end(), [&](const Structure& a, const Structure& b) { return dist(a)<dist(b); });
        for (const auto& s : sites) {
            if (s.kind != StructureKind::VILLAGE || s.biome != snow || !snowy(s.x,s.z)) continue;
            std::vector<Piece> pieces; layoutStructure(s, gen, pieces);
            for (const auto& field : pieces) {
                if (field.type!=Piece::FIELD || (field.name!="greens" && field.name!="pumpkin") || !snowy(field.x,field.z)) continue;
                for (int i=0;i<8;++i) {
                    float a=i*PI/4, x=field.x+12.f*std::cos(a), z=field.z+12.f*std::sin(a);
                    // Prefer a view into the settlement, not looking at its back fence and empty land.
                    if ((field.x-x)*(s.x-x)+(field.z-z)*(s.z-z) <= 0) continue;
                    if (!snowy(x,z) || !snowy(x+4,z) || !snowy(x-4,z) || !snowy(x,z+4) || !snowy(x,z-4)) continue;
                    bool blocked=false;
                    for (const auto& p:pieces) {
                        if (p.type==Piece::HOUSE && std::hypot(x-p.x,z-p.z)<.5f*std::hypot(p.a,p.b)+1.5f) blocked=true;
                        if (p.type==Piece::FIELD && std::hypot(x-p.x,z-p.z)<.5f*std::hypot(p.a,p.b)+1.f) blocked=true;
                    }
                    if (blocked) continue;
                    float yaw=std::atan2(x-field.x,z-field.z);
                    // The horse comes back on teleport. Settle facing away before turning to the field.
                    std::printf("settle:%.3f:%.3f:%.5f:-0.08:0.25;village:%.3f:%.3f:%.5f:-0.08:0.25\n",
                                x-spawn.x,z-spawn.z,yaw+PI,x-spawn.x,z-spawn.z,yaw);
                    std::fprintf(stderr,"Snowfields: %s, %s, camera %.3f %.3f\n",s.name.c_str(),field.name.c_str(),x,z);
                    return 0;
                }
            }
        }
    }
    std::fprintf(stderr,"No verified winter farm for this seed\n"); return 1;
}
