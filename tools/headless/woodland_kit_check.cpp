// Two runs: engine with the actual library, then the same binary with it absent. No GL.
#include "world.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
using namespace ash;
#define CHECK(e) do {if(!(e)){std::fprintf(stderr,"%d: %s\n",__LINE__,#e);return 1;}}while(0)
int main(int argc,char**argv){
 CHECK(argc==3 || (argc==4 && !std::strcmp(argv[3],"budget"))); const bool budget=argc==4; bool kit=!std::strcmp(argv[2],"kit");AssetSource::setDirectory(argv[1]);TexturePak t;MeshPak m;CHECK(t.load("textures.pak"));
 for(auto n:{"tree_textures","trail_textures","pine_sprig","rock_forest_textures","forest_frond","forest_floor","oak_sprays","study_cover_tex","study_tree_imp_tex"})CHECK(t.append(std::string(n)+".pak"));
 for(auto n:{"meshes","tree_meshes","rock_forest_meshes","oak_crowns","pine_boughs","fir_lod","forest_ferns","forest_grass","regions","study_cover","study_tree_imp_mesh"})CHECK(m.load(std::string(n)+".pak",t,true));
 if(kit)CHECK(t.append("woodland_kit_tex.pak") && m.load("woodland_kit.pak",t,true));
 CHECK(m.prepareTreeLods(t));WorldGen g(12345);unsigned counts[3]={},cards=0;
 for(int detail:{World::CHUNK_FULL,World::CHUNK_MID,World::CHUNK_FAR}) for(int z=-54;z<=-52;++z) for(int x=-127;x<=-125;++x){
   World w;w.build(g,x,z,detail,t,m,budget);uint64_t hash=14695981039346656037ULL;auto bit=[&](float f){uint32_t u;std::memcpy(&u,&f,4);hash^=u;hash*=1099511628211ULL;};
   for(const auto& a:w.circles){bit(a.x);bit(a.z);bit(a.r);}for(const auto& b:w.boxes){bit(b.minX);bit(b.maxX);bit(b.minZ);bit(b.maxZ);}
   std::printf("LAYOUT %d %d %d %zu %zu %016llx\n",x,z,detail,w.circles.size(),w.boxes.size(),(unsigned long long)hash);
   auto scan=[&](const auto& cells,const MeshBuilder& mesh){for(const auto& c:cells) if(c.kitTier>=0){
      for(int k=0;k<3;++k){float d=(k==0?0.f:k==1?(c.kitLow?12.f:22.f):46.f);if(c.showsKit(c.coverX+d,c.coverZ)!=(k==c.kitTier))return false;}
      counts[c.kitTier]+=c.count/3;
      if(c.kitTier==2){if(c.count%12)return false;for(unsigned j=c.first;j<c.first+c.count;++j){auto layer=mesh.verts[mesh.idx[j]].layer;if(layer!=t.find("woodland_imp_0") && layer!=t.find("woodland_imp_1"))return false;}}
   }return true;};CHECK(scan(w.clutterCells,w.clutter));CHECK(scan(w.clutterCutCells,w.clutterCut));CHECK(scan(w.grassCells,w.grass));
   if(kit && detail==World::CHUNK_FAR)for(auto j:w.foliage.idx){int l=w.foliage.verts[j].layer;if(l==t.find("woodland_imp_0")||l==t.find("woodland_imp_1"))++cards;}
 }
 if(kit)CHECK(counts[0]>counts[1] && counts[1]>counts[2] && counts[2] && cards);
 std::printf("KITTIERS cached triangles full/mid/card %u/%u/%u; static far indices %u\n",counts[0],counts[1],counts[2],cards);
}
