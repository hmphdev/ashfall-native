"""Prepare two fixed paint carriers for Blender, not procedural per-instance surfaces.
Stone: existing CC0 ambientCG Rock046S; bark: the game's already licensed, painted oak layer.
Only their value pattern is reused. The editable pigment attribute supplies the individual colours.
"""
from pathlib import Path
import sys
import numpy as np
from PIL import Image, ImageFilter
HERE=Path(__file__).resolve().parent
sys.path[:0]=[str(HERE.parent),str(HERE.parent/'trail_tree_impostors')]
from sources import read_albedo

def prepare(out):
    if not out.exists():out.mkdir(parents=True)
    a=np.asarray(Image.open(HERE.parent/'mossy_rock/source/Rock046S_1K-JPG_Color.jpg').convert('RGB').resize((512,512),Image.Resampling.LANCZOS).filter(ImageFilter.GaussianBlur(1.1)),float)/255
    b=read_albedo(HERE.parents[2]/'app/src/main/assets/textures.pak','bark_oak',False)[:,:,:3].astype(float)/255
    for name,im,lo,hi,pow_ in [('woodland_mineral',a,.49,.72,1.16),('woodland_rind',b,.65,.87,1.05)]:
        value=im@np.array([.24,.65,.11]);black,white=np.percentile(value,[3,97]);v=lo+(hi-lo)*np.clip((value-black)/max(white-black,.001),0,1)**pow_
        rgb=np.broadcast_to(v[:,:,None],v.shape+(3,));Image.fromarray((rgb*255+.5).astype('u1')).save(out/(name+'.png'))
if __name__=='__main__':prepare(Path(sys.argv[1]))
