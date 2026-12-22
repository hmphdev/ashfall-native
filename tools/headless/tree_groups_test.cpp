// CPU only: exercise camera movement through LOD bands, then rebuild the exact
// resident window reconstructed from the Redmi report against the old scatter choices.
#include "world.h"
#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>

using namespace ash;
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x "\n"; std::exit(1); } } while (0)

template<class T> bool same(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size()==b.size() && (a.empty() || !std::memcmp(a.data(),b.data(),a.size()*sizeof(T)));
}
size_t verts(const World& w) { return w.opaque.verts.size()+w.foliage.verts.size()+w.terrain.verts.size()+w.blades.verts.size()+w.grass.verts.size()+w.clutter.verts.size()+w.clutterCut.verts.size(); }
void walk() {
    World w; w.cx=-1; w.cz=-2; w.treeCount[0]=1;
    const float x=w.x0()+8, z=w.z0()+8; World::TreeChoices levels; levels.fill(World::TREE_UNSET);
    auto at=[&](float d){ w.selectTreeLods(x+d,z,levels); return levels[0]; };
    CHECK(at(0)==0 && at(35)==0 && at(39)==1 && at(35)==1 && at(30)==0);
    CHECK(at(70)==1 && at(77)==1 && at(79)==2 && at(73)==2 && at(69)==1);
    CHECK(at(220)==2 && at(0)==0); // crossing multiple tiers in one frame
    w.balancedBudget=true;
    auto budgetAt=[&](float d){ w.selectTreeLods(x+d,z,levels,true); return levels[0]; };
    CHECK(budgetAt(18)==0 && budgetAt(20)==1 && budgetAt(17)==1 && budgetAt(15)==0);
    CHECK(budgetAt(35)==1 && budgetAt(37)==2 && budgetAt(32)==2 && budgetAt(30)==1);
    w.detail=World::CHUNK_MID; CHECK(at(0)==1); w.detail=World::CHUNK_FAR; CHECK(at(0)==2);
    // Dither band covers the hysteresis edge in both directions; no band at the settled tiers.
    World b; b.cx=-1; b.cz=-2; b.treeCount[0]=1;
    const float bx=b.x0()+8, bz=b.z0()+8; World::TreeChoices bl; bl.fill(World::TREE_UNSET);
    World::TreeBlend mix{}; auto band=[&](float d){ b.selectTreeLods(bx+d,bz,bl,mix); return mix[0]; };
    CHECK(band(30)==0.f); CHECK(band(34)==0.f && bl[0]==0);
    CHECK(band(37)>0.f && band(37)<1.f && bl[0]==0);
    CHECK(band(39)==0.f && bl[0]==1);
    { const float w=band(34); CHECK(w<0.f && w>-1.f && bl[0]==1); }  // negative: toward the finer tier
    CHECK(band(31)==0.f && bl[0]==0);
}
void checkCells(const World& w, const MeshBuilder& mb, const std::vector<World::Cell>& cells, const World::TreeChoices& levels) {
    int selected[World::kTreeGroups]={}; size_t next=0;
    for (auto& c:cells) {
        CHECK(c.first==next && c.count>0 && c.count%3==0 && (size_t)c.first+c.count<=mb.idx.size()); next+=c.count;
        if (c.treeGroup<0) continue;
        CHECK(c.treeGroup<World::kTreeGroups && c.treeTier>=w.finestTreeTier() && c.treeTier<=World::TREE_FAR);
        if (levels[c.treeGroup]==c.treeTier) selected[c.treeGroup]++;
        CHECK(c.lo.x<=c.hi.x && c.lo.y<=c.hi.y && c.lo.z<=c.hi.z);
        for (uint32_t k=c.first;k<c.first+c.count;++k) {
            CHECK(mb.idx[k]<mb.verts.size()); const Vertex& v=mb.verts[mb.idx[k]];
            CHECK(v.px>=c.lo.x && v.px<=c.hi.x && v.py>=c.lo.y && v.py<=c.hi.y && v.pz>=c.lo.z && v.pz<=c.hi.z);
        }
    }
    CHECK(next==mb.idx.size());
    for (int i=0;i<World::kTreeGroups;++i) CHECK(selected[i]==(w.treeCount[i]?1:0));
}
int main(int argc,char** argv) {
    CHECK(argc==2); walk(); AssetSource::setDirectory(argv[1]); TexturePak t; MeshPak m;
    CHECK(t.load("textures.pak")); for (auto file:{"tree_textures.pak","pine_sprig.pak","rock_forest_textures.pak","forest_frond.pak"}) CHECK(t.append(file));
    for (auto file:{"meshes.pak","tree_meshes.pak","rock_forest_meshes.pak","fir_lod.pak","regions.pak","forest_ferns.pak","forest_grass.pak"}) CHECK(m.load(file,t,true));
    CHECK(m.loadRigs("rig.json")); CHECK(m.prepareTreeLods(t));
    // Every drawn corner in each optimised template is byte-for-byte identical, including UV, wind and colour.
    for (auto& [name,parts]:m.treeParts) {
        const auto* src=m.find(name); CHECK(src); size_t count[2]={};
        for (uint32_t i:src->idx) { auto& v=src->verts[i]; bool cut=t.layers[v.layer].cutout; auto& b=cut?parts.leaves:parts.bark;
            CHECK(count[cut]<b.idx.size()); CHECK(!std::memcmp(&v,&b.verts[b.idx[count[cut]++]],sizeof(v))); }
        CHECK(count[0]==parts.bark.idx.size() && count[1]==parts.leaves.idx.size());
    }
    auto fir0=m.index.at("fir_mid_0"), fir1=m.index.at("fir_mid_1"); WorldGen g(12345);
    size_t oldVerts=0, newVerts=0, oldTris=0,newTris=0; unsigned counts[3]={};
    for (int z=-57;z<=-48;++z) for (int x=-131;x<=-122;++x) {
        const float dx=std::max({x*kChunk+8071,0.f,-8071-(x+1)*kChunk});
        const float dz=std::max({z*kChunk+3324,0.f,-3324-(z+1)*kChunk}); const float d=std::hypot(dx,dz);
        const int l=d<40?World::CHUNK_FULL:(d<80 || (x==-128 && z==-51))?World::CHUNK_MID:World::CHUNK_FAR;
        decltype(m.treeParts) cache; cache.swap(m.treeParts); m.index.erase("fir_mid_0");m.index.erase("fir_mid_1");
        World before; before.build(g,x,z,l,t,m); m.treeParts.swap(cache);m.index["fir_mid_0"]=fir0;m.index["fir_mid_1"]=fir1;
        World after; after.build(g,x,z,l,t,m);
        CHECK(same(before.circles,after.circles) && same(before.boxes,after.boxes));
        CHECK(same(before.grass.verts,after.grass.verts) && same(before.blades.verts,after.blades.verts));
        CHECK(same(before.clutter.verts,after.clutter.verts) && same(before.clutterCut.verts,after.clutterCut.verts));
        CHECK(same(before.terrain.verts,after.terrain.verts) && same(before.decals.verts,after.decals.verts));
        World::TreeChoices levels;levels.fill(World::TREE_UNSET);after.selectTreeLods(-8071,-3324,levels);
        counts[2]+=after.staticFarTrees;
        for(int i=0;i<World::kTreeGroups;++i) if(after.treeCount[i]) counts[levels[i]]+=after.treeCount[i];
        checkCells(after,after.opaque,after.opaqueCells,levels);checkCells(after,after.foliage,after.foliageCells,levels);
        oldVerts+=verts(before); newVerts+=verts(after);oldTris+=(before.opaque.idx.size()+before.foliage.idx.size())/3;
        for(auto* cells:{&after.opaqueCells,&after.foliageCells}) for(auto& c:*cells)
            if(c.treeGroup<0 || c.treeTier==levels[c.treeGroup]) newTris+=c.count/3;
    }
    std::cout<<"100 chunks: resident verts "<<oldVerts<<" -> "<<newVerts<<"; selectable opaque + canopy tris "<<oldTris<<" -> "<<newTris<<"; pine/oak/fir full/mid/far "<<counts[0]<<"/"<<counts[1]<<"/"<<counts[2]<<"\n";
    CHECK(newTris<oldTris && newVerts<oldVerts && counts[0] && counts[1] && counts[2]);
    std::cout<<"PASS: hysteresis, variant triangle bytes, group selection/bounds, terrain and gameplay colliders\n";
}
