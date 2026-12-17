"""Mara-only fit of David Onizaki's CC BY 4.0 female base. See ATTRIBUTION.md."""
from copy import copy
from functools import lru_cache
from pathlib import Path

import numpy as np
from PIL import Image


# One replacement layer rather than adding a material to the mobile texture array.
# Source UVs enter top-left oriented. Extrude edge rows across the gutter so
# the foot/leg paint doesn't bleed into the chin and eyes in the near mips.
FACE_ROWS = (2, 378)
BODY_ROWS = (386, 510)


def atlas_uv(uv, head):
    u = np.clip(np.asarray(uv, float), 0, 1).copy()
    lo,hi = FACE_ROWS if head else BODY_ROWS
    u[:,1] = (lo+.5 + u[:,1]*(hi-lo-1))/512.
    return u


def fitted_base(v):
    from .body_fit import primitive
    from .head_fit import head_primitives
    src = next(p for p in v.prims if p['mat'].startswith('Body'))
    skin = primitive(v,src)
    head = head_primitives(v, skin)
    skin['uv'], skin['tex'] = atlas_uv(skin['uv'], False), 9
    for pr in head:
        pr['uv'] = atlas_uv(pr['uv'], True)
    # The sample remains a pose/wardrobe donor only. No duplicate face or body
    # triangles can survive, and building a second character cannot mutate it.
    fitted = copy(v)
    fitted.prims = [skin if p is src else p for p in v.prims if p['mesh']!='Face'] + head
    return fitted


@lru_cache(maxsize=4)
def portrait_texture(skin, eyes):
    # The original face, lashes, lip line, pupils and eye lights share one
    # atlas. Preserve their precise UV registration and painted shading. Keep
    # Mara's eyes wine-coloured and tint only the warm skin mids, not whites.
    base = Image.open(Path(__file__).with_name('Character_Face.png')).convert('RGB')
    rgb = np.array(base.resize((1024,1024),Image.Resampling.LANCZOS),np.float32)/255
    r,g,b = np.moveaxis(rgb,-1,0)
    color = np.frombuffer(bytes.fromhex(skin.lstrip('#')),np.uint8)/255
    w = (np.clip((r-.49)/.28,0,1)*np.clip((r-b-.025)/.09,0,1)*np.clip((g-.36)/.25,0,1))[...,None]
    rgb = rgb*(1-w)+np.clip(rgb*color/([235/255,218/255,198/255]),0,1)*w
    iris = (b-r>.032)&(b>g)&(np.arange(1024)[:,None]>.76*1024)&(np.arange(1024)[None,:]<.23*1024)
    top,low = (np.frombuffer(bytes.fromhex(c.lstrip('#')),np.uint8)/255 for c in eyes)
    # The source iris island is rotated (its painted high-V edge is the
    # lower lid). Repaint a single wine pupil and crescent on the actual iris;
    # preserve the model's separate catchlight surfaces rather than painting
    # a second set of rings and sparkles underneath them.
    from anime import _iris_paint
    yy,xx = np.ogrid[:1024,:1024]
    x = ((xx+.5)/1024-.0795)/.0715
    y = (1-(yy+.5)/1024-.09)/.085
    core = iris & ((xx+.5)/1024 < .151) & ((yy+.5)/1024 > .824)
    rgb[core] = np.clip(_iris_paint(x,y,top,low,'round'),0,1)[core]
    rgb[iris & ~core] = [.97,.86,.85]
    face = Image.fromarray(np.rint(rgb*255).astype(np.uint8))
    body = Image.open(Path(__file__).with_name('Character_Body.png')).convert('RGB')
    def strip(im, rows, body_paint=False):
        lo,hi = rows
        a = np.asarray(im.resize((512,hi-lo), Image.Resampling.LANCZOS),float)
        if body_paint:
            a = np.clip(a*(255*color/np.array([235,218,198])),0,255)
        return np.rint(a).astype(np.uint8)
    f,b = strip(face,FACE_ROWS),strip(body,BODY_ROWS,True)
    return Image.fromarray(np.concatenate([np.repeat(f[:1],2,axis=0),f,np.repeat(f[-1:],4,axis=0),
                                           np.repeat(b[:1],4,axis=0),b,np.repeat(b[-1:],2,axis=0)]))
