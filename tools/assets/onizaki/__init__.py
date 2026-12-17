"""Cast fit of David Onizaki's CC BY 4.0 female base. See ATTRIBUTION.md."""
from copy import copy
from functools import lru_cache
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter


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
def portrait_texture(skin, eyes, iris_style='round', *, brow=None, blush=0., freckles=False,
                     scar=False, paint=None, blood=0., seed=0, body_blood=0.):
    # The original face, lashes, lip line, pupils and eye lights share one
    # atlas. Preserve their precise UV registration and painted shading. Keep
    # the recipe's eye colour and tint only the warm skin mids, not whites.
    base = Image.open(Path(__file__).with_name('Character_Face.png')).convert('RGB')
    rgb = np.array(base.resize((1024,1024),Image.Resampling.LANCZOS),np.float32)/255
    r,g,b = np.moveaxis(rgb,-1,0)
    color = np.frombuffer(bytes.fromhex(skin.lstrip('#')),np.uint8)/255
    w = (np.clip((r-.49)/.28,0,1)*np.clip((r-b-.025)/.09,0,1)*np.clip((g-.36)/.25,0,1))[...,None]
    if brow:
        # The separate eyebrow strip lies above the forehead UV island.
        brow_strip = rgb[:50, 221:548]
        ink = np.clip((218-brow_strip[..., 1:2]*255)/80, 0, 1)
        dye = np.frombuffer(bytes.fromhex(brow.lstrip('#')), np.uint8)/255
        brow_strip[:] = color*(1-ink) + dye*ink
        w[:50, 221:548] = 0
    rgb = rgb*(1-w)+np.clip(rgb*color/([235/255,218/255,198/255]),0,1)*w
    iris = (b-r>.032)&(b>g)&(np.arange(1024)[:,None]>.76*1024)&(np.arange(1024)[None,:]<.23*1024)
    top,low = (np.frombuffer(bytes.fromhex(c.lstrip('#')),np.uint8)/255 for c in eyes)
    # The source iris island is rotated (its painted high-V edge is the
    # lower lid). Repaint a single pupil and crescent on the actual iris;
    # preserve the model's separate catchlight surfaces rather than painting
    # a second set of rings and sparkles underneath them.
    from anime import _iris_paint, splatter
    yy,xx = np.ogrid[:1024,:1024]
    x = ((xx+.5)/1024-.0795)/.0715
    y = (1-(yy+.5)/1024-.09)/.085
    core = iris & ((xx+.5)/1024 < .151) & ((yy+.5)/1024 > .824)
    rgb[core] = np.clip(_iris_paint(x,y,top,low,iris_style),0,1)[core]
    rgb[iris & ~core] = [.97,.86,.85]
    face = Image.fromarray(np.rint(rgb*255).astype(np.uint8))
    # Paint in source UV space before packing. The cheekbones are at v=.50,
    # not .63 as on Twist. Keep all marks off the eyes and the other islands.
    if blush or freckles or scar or paint:
        rng = np.random.default_rng(seed)
        marks = Image.new('RGBA', face.size)
        draw = ImageDraw.Draw(marks)
        for cx in (375, 649):
            if blush:
                wash = np.exp(-((xx-cx)/62)**2-((yy-516)/22)**2)
                face.paste((211, 104, 100), (0, 0, 1024, 1024),
                           Image.fromarray((wash*82*blush).astype(np.uint8)))
            if freckles:
                for x, y in rng.normal((cx, 518), (24, 8), (17, 2)):
                    draw.ellipse((x-2, y-2, x+2, y+2), fill=(112, 62, 43, 150))
            if paint:
                for y in (507, 528):
                    draw.line((cx-35, y-5, cx+35, y+5), fill=paint+'dc', width=9)
        if scar:
            draw.line((719, 414, 668, 557), fill=(137, 57, 54, 190), width=7)
            draw.line((719, 414, 668, 557), fill=(235, 161, 142, 160), width=2)
            for y in range(462, 542, 18):
                x = 719 - .357*(y-414)
                draw.line((x-9, y-3, x+9, y+3), fill=(148, 72, 67, 175), width=3)
        face = Image.alpha_composite(face.convert('RGBA'), marks.filter(ImageFilter.GaussianBlur(.7))).convert('RGB')
    body = Image.open(Path(__file__).with_name('Character_Body.png')).convert('RGB')
    if blood:
        face = splatter(face, blood, seed, region=(.34, .28, .66, .54), scale=.48)
    if body_blood:
        # Lower legs run horizontally along the TOP of this source, not the bottom.
        body = splatter(body, body_blood*.6, 7, region=(.47, .06, .73, .15), scale=.6)
    def strip(im, rows, body_paint=False):
        lo,hi = rows
        a = np.asarray(im.resize((512,hi-lo), Image.Resampling.LANCZOS),float)
        if body_paint:
            a = np.clip(a*(255*color/np.array([235,218,198])),0,255)
        return np.rint(a).astype(np.uint8)
    f,b = strip(face,FACE_ROWS),strip(body,BODY_ROWS,True)
    return Image.fromarray(np.concatenate([np.repeat(f[:1],2,axis=0),f,np.repeat(f[-1:],4,axis=0),
                                           np.repeat(b[:1],4,axis=0),b,np.repeat(b[-1:],2,axis=0)]))
