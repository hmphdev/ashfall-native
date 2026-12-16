"""Pack the meshes read from the saved .blend and their own texture impostors (private CI)."""
from pathlib import Path
import sys
import numpy as np
from PIL import Image

HERE=Path(__file__).resolve().parent
sys.path[:0]=[str(HERE.parent),str(HERE.parent/'trail_cover')]
import common, impostors, merge_pak


def bake(out):
    impostors.private_ci(); inp=np.load(out/'woodland.npz',allow_pickle=False)
    models=[]; layers=[]; records=[]; swatches={}
    for name in ('woodland_mineral','woodland_rind'):
        pix=np.asarray(Image.open(out/(name+'.png')).convert('RGB'),np.float32)/255
        layers.append(common.Layer(name,pix,np.full((512,512),.96,np.float32)))
        swatches[name]=np.dstack((common.srgb_to_linear(pix),np.ones((512,512),np.float32)))
    for group, ids in enumerate((range(0,6),range(6,9))):
        # Two projected orthogonal views of the *actual* near model, with padded per-view UVs.
        # Reuse the alpha-coverage-preserving packer and ETC2 channel-order verification.
        impostors.MATERIAL=f'woodland_imp_{group}'
        tiles={}
        for slot,i in enumerate(ids):
            plant=i in (3,4,5,8); near=None; counts=[]
            for level,label in enumerate(('near','mid')):
                key=f'{i}_{level}';p,n,c,idx=[inp[key+s] for s in ('p','n','rgb','i')]
                assert np.isfinite(p).all() and np.isfinite(n).all() and idx.max()<len(p)
                mesh=common.Mesh(f'kit_{label}_{i}')
                surface='woodland_mineral' if i<3 else 'woodland_rind' if i in (6,7) else 'flat'
                uv=inp[key+'uv']
                mesh.add(p,n,uv,idx,surface,color=c/255,rough=.97,wind=np.clip(p[:,1]*.26,0,.24) if plant else None)
                models.append(mesh);counts.append(len(idx)//3)
                if not level:near=mesh.merged()
            card=common.Mesh(f'kit_imp_{i}');v,idx=near
            for view in impostors.views(v['p'],slot):
                view.add_quad(card,.09 if plant else 0);tile=impostors.project(view,v,idx,swatches.get(surface))
                assert tile[...,3].max()>.75 and tile[...,3].mean()>.012,(i,view)
                tiles[view.tile_x,view.tile_y]=tile
            models.append(card);assert counts[0]>counts[1]>4,(i,counts)
            print('MODEL',i,*counts,4);records.append(f'{i} {counts[0]} {counts[1]} 4')
        atlas=impostors.CoverAtlas(tiles);layers.append(atlas)
    common.write_mesh_pak(out/'woodland_kit.pak',models);common.write_texture_pak(out/'woodland_kit_tex.pak',layers)
    # Check decoded alpha after compression, including lower mips on every used tile.
    tex=out/'woodland_kit_tex.pak'; header=merge_pak.read_texture_header(tex)
    with tex.open('rb') as f:
        for e,layer in zip(header['entries'],layers,strict=True):
            assert e['name']==layer.name
            if not layer.cutout:continue
            assert e['flags']&common.Layer.CUTOUT
            f.seek(e['ao'])
            for m in range(4):
                size=512>>m;d=128>>m; rgba=impostors.decode_albedo(f.read(size*size),size)
                for (x,y),src in layer.tiles.items():
                    mask=rgba[y*d:(y+1)*d,x*d:(x+1)*d,3]>=128
                    assert mask.any() and abs(mask.mean()-(src[...,3]>=.5).mean())<.075,(layer.name,x,y,m)
    (out/'triangles.txt').write_text('id near mid impostor\n'+'\n'.join(records)+'\n')

if __name__=='__main__':bake(Path(sys.argv[1]))
