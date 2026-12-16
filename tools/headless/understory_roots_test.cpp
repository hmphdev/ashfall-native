// Compile this same file against each revision. Substitute one point at each plant's origin
// in memory (never modify a shipping pack), then run the REAL scatter + near-ring paths.
// Counts alone are not enough: hash every accepted world XYZ, including its seating height.
#include "world.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
using namespace ash;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while(0)
struct Roots {
    std::vector<std::array<uint32_t,3>> points;
    void keep(const Vertex& v) { std::array<uint32_t,3> xyz; std::memcpy(xyz.data(), &v.px, sizeof(xyz)); points.push_back(xyz); }
    void dump(const char* name) {
        std::sort(points.begin(),points.end()); uint64_t sig=14695981039346656037ULL;
        for (const auto& p:points) for (auto q:p) { sig^=q; sig*=1099511628211ULL; }
        std::printf("ROOTS %s %zu %016llx\n",name,points.size(),(unsigned long long)sig);
    }
};
int main(int argc,char** argv) {
    const bool studyOaks=argc==4 && !std::strcmp(argv[3],"--study-oaks");
    CHECK(argc==3 || studyOaks); const bool verges=!std::strcmp(argv[2],"verges");
    bool candidate=verges || !std::strcmp(argv[2],"after"); AssetSource::setDirectory(argv[1]);
    TexturePak t; MeshPak m; CHECK(t.load("textures.pak"));
    for(auto f:{"tree_textures.pak","trail_textures.pak","pine_sprig.pak","rock_forest_textures.pak"}) CHECK(t.append(f));
    if(candidate) CHECK(t.append("forest_frond.pak") && t.append("forest_floor.pak"));
    for(auto f:{"meshes.pak","tree_meshes.pak","rock_forest_meshes.pak","fir_lod.pak","regions.pak"}) CHECK(m.load(f,t,true));
    if(candidate) CHECK(m.load("forest_ferns.pak",t,true) && m.load("forest_grass.pak",t,true));
    if (studyOaks) CHECK(t.append("oak_sprays.pak") && m.load("oak_crowns.pak",t,true));
    CHECK(m.loadRigs("rig.json") && m.prepareTreeLods(t));
    for (auto& b:biomes()) {
        bool forest=b.id=="forest"; int changed=0;
        for(auto& r:b.scatter) if(r.family=="grass_forest_" || r.family=="fern_forest_") { CHECK(forest); ++changed; }
        CHECK(changed==((forest && candidate)?2:0));
    }
    auto mark=[&](const char* family, bool fern, bool low) {
        int seen=0;
        for(auto* p:m.family(family)) {
            auto& a=m.meshes[m.index.at(p->name)]; Vertex v{}; v.ny=127; v.r=v.g=v.b=255;
            v.emis=std::strstr(family,"forest")?248:247;v.rough=low?235:234;
            v.layer=fern?t.find("anime_fern"):t.find("flat");
            a.verts={v};a.idx={0,0,0};a.cutout=fern; ++seen;
        }
        return seen;
    };
    CHECK(mark("fern_", true,false)>0 && mark("grass_",false,false)>0);
    mark("grass_far_",false,false);  // legacy forest has no separate far blades in some packs
    if(candidate) {
        CHECK(mark("fern_forest_",true,false)==3 && mark("grass_forest_",false,false)==5 && mark("grass_forest_far_",false,false)==5);
        CHECK(mark("grass_forest_low_",false,true)==5 && mark("grass_forest_low_far_",false,true)==5);
    }
    WorldGen g(12345); Roots blade,fern,ring; size_t lowCount=0,tallCount=0, shoulder=0;
    auto add=[&](const MeshBuilder& b,Roots& roots,bool grass){ for(auto& v:b.verts)
        if ((v.emis==247 || v.emis==248) && (v.rough==234 || v.rough==235)) {
            if (verges && v.emis==248) {
                float d=g.trailDistance(v.px,v.pz);
                CHECK(d >= kTrailHalfWidth-.01f);
                if (d<kTrailHalfWidth+2.f) ++shoulder;
            }
            roots.keep(v); if(grass) { if(v.rough==235) ++lowCount; else ++tallCount; }
        }
    };
    for(int z=-53;z<=-52;++z) for(int x=-127;x<=-126;++x) for(int lod:{World::CHUNK_FULL,World::CHUNK_MID,World::CHUNK_FAR}) {
        World w;w.build(g,x,z,lod,t,m);size_t b=blade.points.size(),f=fern.points.size();
        add(w.blades,blade,true); add(w.grass,fern,false);
        if(lod==World::CHUNK_FAR) CHECK(blade.points.size()==b && fern.points.size()==f);
        if(lod==World::CHUNK_MID) CHECK(fern.points.size()==f);
        unsigned trees=w.staticFarTrees; for(auto c:w.treeCount)trees+=c;
        std::printf("ROOTS chunk %d %d %d: %zu grass %zu ferns %u trees %zu circles %zu boxes\n",x,z,lod,blade.points.size()-b,fern.points.size()-f,trees,w.circles.size(),w.boxes.size());
    }
    for(auto p: {Vec2{-8071,-3324},Vec2{-8065,-3324},Vec2{-8045,-3344},Vec2{-8037,-3342},Vec2{-8011,-3372}}) {
        MeshBuilder b;buildGrassRing(g,m,p.x,p.y,12.f,g.seed(),b); size_t n=ring.points.size(); add(b,ring,true);
        std::printf("ROOTS ring %.0f %.0f %zu\n",p.x,p.y,ring.points.size()-n);
    }
    CHECK(!fern.points.empty() && !blade.points.empty() && !ring.points.empty() && tallCount && (candidate ? lowCount>0 : lowCount==0));
    if (verges) {
        CHECK(shoulder && lowCount>tallCount);
        // Recentering the near ring must not reroll the shared core or move its verge.
        Roots overlap[2]; constexpr float x=-8056.481f, z=-3331.590f;
        for(int i=0;i<2;++i) {
            MeshBuilder b; buildGrassRing(g,m,x+i*1.5f,z,12.f,g.seed(),b);
            for (const Vertex& v:b.verts) if(v.emis==248 && std::hypot(v.px-x,v.pz-z)<8.f) overlap[i].keep(v);
            std::sort(overlap[i].points.begin(),overlap[i].points.end());
        }
        CHECK(!overlap[0].points.empty() && overlap[0].points==overlap[1].points);
        std::printf("VERGES %zu shoulder markers, %zu low / %zu tall, %zu stable overlap roots\n",shoulder,lowCount,tallCount,overlap[0].points.size());
    }
    blade.dump("scatterGrass"); fern.dump("ferns"); ring.dump("nearGrass");
}
