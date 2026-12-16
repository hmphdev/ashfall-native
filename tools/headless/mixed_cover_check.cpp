// Run with each revision's actual asset root, not substitute meshes. For study
// builds the output proves that we emit the image LODs, not just load the packs.
#include "world.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
using namespace ash;
#define CHECK(e) do { if (!(e)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#e); std::exit(1); } } while(0)

int main(int argc,char** argv) {
    CHECK(argc==3); const bool mix=!std::strcmp(argv[2],"mixed");
    AssetSource::setDirectory(argv[1]); TexturePak t; MeshPak m;
    CHECK(t.load("textures.pak"));
    for(auto file:{"tree_textures.pak","trail_textures.pak","pine_sprig.pak","rock_forest_textures.pak","forest_frond.pak","forest_floor.pak","oak_sprays.pak"}) CHECK(t.append(file));
    if(mix) CHECK(t.append("study_cover_tex.pak") && t.append("study_tree_imp_tex.pak"));
    for(auto file:{"meshes.pak","tree_meshes.pak","rock_forest_meshes.pak","oak_crowns.pak","pine_boughs.pak","fir_lod.pak","forest_ferns.pak","forest_grass.pak","regions.pak"}) CHECK(m.load(file,t,true));
    if(mix) CHECK(m.load("study_cover.pak",t,true) && m.load("study_tree_imp_mesh.pak",t,true));
    CHECK(m.prepareTreeLods(t)); WorldGen g(12345);
    int tLayer=t.find("study_tree_imp"),cLayer=t.find("study_cover_imp");
    unsigned cards=0,mid=0,groupedTrees=0,staticTrees=0, selectedAtDistance=0;
    for(int lod:{World::CHUNK_FULL,World::CHUNK_MID,World::CHUNK_FAR}) for(int z=-53;z<=-52;++z) for(int x=-127;x<=-126;++x) {
        World w; w.build(g,x,z,lod,t,m);
        uint64_t h=14695981039346656037ULL; auto bits=[&](float f){uint32_t u; std::memcpy(&u,&f,4); h^=u; h*=1099511628211ULL;};
        for(const auto& c:w.circles){bits(c.x);bits(c.z);bits(c.r);} for(const auto& b:w.boxes){bits(b.minX);bits(b.maxX);bits(b.minZ);bits(b.maxZ);}
        unsigned trees=w.staticFarTrees;for(auto n:w.treeCount)trees+=n;
        std::printf("LAYOUT %d %d %d %zu %zu %u %016llx\n",x,z,lod,w.circles.size(),w.boxes.size(),trees,(unsigned long long)h);
        // One mid mesh and one proxy per root in a study cell: both must have
        // the same selection centre even though the bounds of the cards differ.
#ifdef CHECK_MIXED_CELLS
        if(mix){
            std::array<unsigned,16> near{},far{};
            auto scan=[&](const std::vector<World::Cell>& cells,const MeshBuilder& dst){for(auto& c:cells)if(c.coverTier>=0){
                int ix=int((c.coverX-w.x0())/16),iz=int((c.coverZ-w.z0())/16); CHECK(ix>=0 && ix<4 && iz>=0 && iz<4);
                if(c.coverTier==1){far[iz*4+ix]++; cards+=c.count/3;CHECK(c.count%12==0);for(unsigned i=c.first;i<c.first+c.count;++i)CHECK(dst.verts[dst.idx[i]].layer==cLayer);}
                else {near[iz*4+ix]++;mid+=c.count/3;}
            }};scan(w.grassCells,w.grass);scan(w.bladeCells,w.blades);
            for(int i=0;i<16;++i)CHECK((near[i]>0)==(far[i]>0));
            World::TreeChoices distant; distant.fill(World::TREE_UNSET);
            w.selectTreeLods(-8056.48f,-3245.59f,distant);  // the actual distance camera
            for(const auto& c:w.foliageCells)for(unsigned i=c.first;i<c.first+c.count;++i) if(w.foliage.verts[w.foliage.idx[i]].layer==tLayer){
                if(lod==World::CHUNK_FAR){++staticTrees;} else {CHECK(c.treeTier==World::TREE_FAR && c.treeGroup>=0);++groupedTrees;
                    if(distant[c.treeGroup]==World::TREE_FAR) ++selectedAtDistance;}
            }
        }
#endif
    }
    if(mix){CHECK(cards && mid && staticTrees && groupedTrees && selectedAtDistance);std::printf("TIERS mid triangles %u, plant impostor triangles %u, grouped tree impostor indices %u, static tree impostor indices %u, far-camera selected indices %u\n",mid,cards,groupedTrees,staticTrees,selectedAtDistance);}
}
