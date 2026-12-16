// Exercise real submitted tree ranges on both sides of the former clearing edge.
#include "world.h"
#include "trail_study.h"
#include <cstdio>
#include <cstdlib>
using namespace ash;
#define CHECK(x) do { if(!(x)){std::fprintf(stderr,"%d: %s\n",__LINE__,#x);return 1;} } while(0)
int main(int argc,char** argv) {
    CHECK(argc==2);AssetSource::setDirectory(argv[1]);TexturePak t;MeshPak m;CHECK(t.load("textures.pak"));
    for(auto f:{"tree_textures","trail_textures","pine_sprig","rock_forest_textures","forest_frond","forest_floor","oak_sprays","study_cover_tex","study_tree_imp_tex","woodland_kit_tex"})CHECK(t.append(std::string(f)+".pak"));
    for(auto f:{"meshes","tree_meshes","rock_forest_meshes","oak_crowns","pine_boughs","fir_lod","forest_ferns","forest_grass","regions","study_cover","study_tree_imp_mesh","woodland_kit"})CHECK(m.load(std::string(f)+".pak",t,true));
    CHECK(m.prepareTreeLods(t));WorldGen g(12345);
    constexpr float x=-8070.242f,z=-3272.325f; // clumped oak left of the horse; the next oak has sprays already
    CHECK(trailStudy::weight(12345,x,z)<=.15f && trailStudy::oakStand(12345,x,z));
    CHECK(!trailStudy::oakStand(12346,x,z) && !trailStudy::oakStand(12345,x+600,z));
    const int leaf=t.find("trail_oak_spray"),legacy=t.find("anime_leaf_clump"),imp=t.find("study_tree_imp");
    CHECK(leaf>=0 && legacy>=0 && imp>=0);
    auto isOakCard=[&](const Vertex& v){if(v.layer!=imp)return false;for(const char* id:{"imp_af_oak_0","imp_af_oak_1"})for(const auto& sample:m.find(id)->verts)if(sample.u==v.u && sample.v==v.v)return true;return false;};
    unsigned full=0,mid=0,groupFar=0,staticFar=0;
    for(int lod:{World::CHUNK_FULL,World::CHUNK_MID,World::CHUNK_FAR})for(int cz:{-52,-51})for(int cx:{-127,-126}) {
        World w;w.build(g,cx,cz,lod,t,m);
        for(const auto& c:w.foliageCells)for(unsigned j=c.first;j<c.first+c.count;++j){
            const Vertex& v=w.foliage.verts[w.foliage.idx[j]];
            if(c.treeGroup>=0){
                CHECK(v.layer!=legacy);
                if(v.layer==leaf){ CHECK(c.treeTier!=World::TREE_FAR); (c.treeTier==World::TREE_FULL?full:mid)++; }
                if(isOakCard(v)){CHECK(c.treeTier==World::TREE_FAR);++groupFar;}
            } else if(lod==World::CHUNK_FAR && isOakCard(v))++staticFar;
        }
    }
    CHECK(full && mid && groupFar && staticFar);
    std::printf("Oak crown indices in sightline test: full %u, mid %u, grouped impostor %u, static impostor %u; no legacy clumps in grouped ranges.\n",full,mid,groupFar,staticFar);
}
