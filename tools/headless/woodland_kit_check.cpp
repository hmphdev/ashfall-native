// Two runs: engine with the actual library, then the same binary with it absent. No GL.
#include "world.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <tuple>
using namespace ash;
#define CHECK(e) do {if(!(e)){std::fprintf(stderr,"%d: %s\n",__LINE__,#e);return 1;}}while(0)
int main(int argc,char**argv){
 CHECK(argc==3 || (argc==4 && !std::strcmp(argv[3],"budget"))); const bool budget=argc==4; bool kit=!std::strcmp(argv[2],"kit");AssetSource::setDirectory(argv[1]);TexturePak t;MeshPak m;CHECK(t.load("textures.pak"));
 const int forest=t.find("ground_forest"), grass=t.find("ground_grass"), dirt=t.find("path_dirt");
 CHECK(forest>=0 && grass>=0 && dirt>=0);
 for(auto n:{"tree_textures","pine_sprig","rock_forest_textures","forest_frond","oak_sprays","study_cover_tex","study_tree_imp_tex"})CHECK(t.append(std::string(n)+".pak"));
 for(auto n:{"meshes","tree_meshes","rock_forest_meshes","oak_crowns","pine_boughs","fir_lod","forest_ferns","forest_grass","regions","study_cover","study_tree_imp_mesh"})CHECK(m.load(std::string(n)+".pak",t,true));
 if(kit)CHECK(t.append("woodland_kit_tex.pak") && m.load("woodland_kit.pak",t,true));
 CHECK(m.prepareTreeLods(t));WorldGen g(12345);unsigned counts[3]={},cards=0;
 unsigned forestVerts=0,grassVerts=0,path=0,blades=0,ferns=0,oak=0,pine=0;
 // A card's atlas layer and UV survive placement. Use a corner from each real
 // template to distinguish all nine props, including the ones that share a layer.
 auto cardKey=[](const Vertex& v){return std::make_tuple(v.layer,v.u,v.v);};
 std::set<std::tuple<uint8_t,float,float>> missingProps;
 if(kit) for(int i=0;i<9;++i){
   const auto* card=m.find("kit_imp_"+std::to_string(i));
   CHECK(card && card->idx.size()==12);
   CHECK(missingProps.insert(cardKey(card->verts.at(card->idx.front()))).second);
 }
 auto hits=[&](const MeshBuilder& mesh, const char* name) { unsigned n=0; int l=t.find(name); for(auto j:mesh.idx)n+=mesh.verts[j].layer==l; return n; };
 for(int detail:{World::CHUNK_FULL,World::CHUNK_MID,World::CHUNK_FAR}) for(int z=-54;z<=-52;++z) for(int x=-127;x<=-125;++x){
   World w;w.build(g,x,z,detail,t,m,budget);uint64_t hash=14695981039346656037ULL;auto bit=[&](float f){uint32_t u;std::memcpy(&u,&f,4);hash^=u;hash*=1099511628211ULL;};
   for(const auto& a:w.circles){bit(a.x);bit(a.z);bit(a.r);}for(const auto& b:w.boxes){bit(b.minX);bit(b.maxX);bit(b.minZ);bit(b.maxZ);}
   // Sample the Trail stop itself: neighbouring biomes can use these same layers.
   if(detail==World::CHUNK_FULL && w.owns(-8056.481f,-3331.590f)){
     for(const auto& v:w.terrain.verts){
       int weights[4]={v.a,v.rough,v.emis,std::max(0,255-int(v.a)-int(v.rough)-int(v.emis))};
       for(int k=0;k<4;++k) if(weights[k]>4 && (w.terrainLayers[k]==forest || w.terrainLayers[k]==grass)){
         CHECK(w.terrainTile[k]==2.6f);
         if(w.terrainLayers[k]==forest) ++forestVerts; else ++grassVerts;
       }
     }
     for(auto j:w.decals.idx){
       const auto& v=w.decals.verts[j];
       if(v.layer==t.find("stone_wall")) continue; // the chunk also contains a paved street
       CHECK(v.layer==dirt);
       CHECK(std::abs(v.u-v.px/2.4f)<.001f && std::abs(v.v-v.pz/2.4f)<.001f);
       ++path;
     }
   }
   if(detail==World::CHUNK_FULL && kit){
     blades+=w.blades.idx.size(); ferns+=hits(w.grass,"forest_frond");
     oak+=hits(w.foliage,"trail_oak_spray"); pine+=hits(w.foliage,"pine_sprig");
   }
   std::printf("LAYOUT %d %d %d %zu %zu %016llx\n",x,z,detail,w.circles.size(),w.boxes.size(),(unsigned long long)hash);
   auto scan=[&](const auto& cells,const MeshBuilder& mesh){for(const auto& c:cells) if(c.kitTier>=0){
      for(int k=0;k<3;++k){float d=(k==0?0.f:k==1?(c.kitLow?12.f:22.f):46.f);if(c.showsKit(c.coverX+d,c.coverZ)!=(k==c.kitTier))return false;}
      counts[c.kitTier]+=c.count/3;
      if(c.kitTier==2){
        if(!kit || c.count%12)return false;
        for(unsigned j=c.first;j<c.first+c.count;++j){
          const auto& v=mesh.verts[mesh.idx[j]];
          if(v.layer!=t.find("woodland_imp_0") && v.layer!=t.find("woodland_imp_1"))return false;
          if(detail==World::CHUNK_FULL) missingProps.erase(cardKey(v));
        }
      }
   }return true;};CHECK(scan(w.clutterCells,w.clutter));CHECK(scan(w.clutterCutCells,w.clutterCut));CHECK(scan(w.grassCells,w.grass));
   if(kit && detail==World::CHUNK_FAR)for(auto j:w.foliage.idx){int l=w.foliage.verts[j].layer;if(l==t.find("woodland_imp_0")||l==t.find("woodland_imp_1"))++cards;}
 }
 std::printf("FOREST_LAYERS weighted ground_forest/ground_grass vertices at 2.6 m: %u/%u; path_dirt indices %u\n",forestVerts,grassVerts,path);
 CHECK(forestVerts && grassVerts && path);
 if(kit){
   CHECK(missingProps.empty());
   std::printf("All 9 kit props placed; blades, fern, oak spray, pine sprig indices %u/%u/%u/%u\n",blades,ferns,oak,pine);
   CHECK(blades && ferns && oak && pine);
   CHECK(counts[0]>counts[1] && counts[1]>counts[2] && counts[2] && cards);
 }
 std::printf("KITTIERS cached triangles full/mid/card %u/%u/%u; static far indices %u\n",counts[0],counts[1],counts[2],cards);
}
