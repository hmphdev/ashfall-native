"""Root-to-tip hair paint and data masks for Mara, in the spare top of her iris layer.

U crosses a lock and repeats; V follows it. Eye UVs start below V=.263.
Keep untouched texels between sampling regions so the useful mips stay independent.
"""
import numpy as np
from PIL import Image


ROOT_V, TIP_V, BAND_END = .018, .188, .21875


def _fibres(w, h):
    """Scalar fields shared by colour, microsurface and roughness (not sRGB maps)."""
    rows = round(h * BAND_END)
    u = (np.arange(w)[None, :] + .5) / w
    t = np.clip(((np.arange(rows)[:, None] + .5) / h - ROOT_V) / (TIP_V-ROOT_V), 0, 1)
    turn = 2*np.pi
    rng = np.random.default_rng(7549)
    # Soft drift, not serpentine: the visible curve should follow the actual lock.
    comb = u + .009*np.sin(turn*(.75*t-.12)) + .008*np.sin(turn*(u+.48*t))
    channels = .5 + .5*np.cos(turn*(7*comb+.14*np.sin(turn*2*comb)))
    groove, ridge = np.zeros_like(comb), np.zeros_like(comb)
    centers = np.cumsum(rng.uniform(.68, 1.48, 14)); centers /= centers[-1]
    for k, center in enumerate(centers):
        phase = rng.random()
        path = center + .006*np.sin(turn*(t*.67+phase))
        def delta(off):
            return (comb-path-off+.5) % 1. - .5
        # A readable shadow lane beside a raised warm edge. A few long strokes
        # carry the flow at portrait size; most appear only in part of a lock.
        groove += .65*np.exp(-(delta(0)/.010)**2)
        ridge += .43*np.exp(-(delta(.012)/.010)**2)
        for j, off in enumerate(rng.uniform(-.030, .031, 4)):
            curl = rng.uniform(.001,.004)*np.sin(turn*(t*rng.uniform(.65,1.1)+phase))
            ct, span = rng.uniform(.18,.84), rng.uniform(.26,.55)
            weight = .72+.28*np.sin(np.pi*t) if j==k%4 else np.exp(-((t-ct)/span)**4)
            width = rng.uniform(.0024,.0045)*(.64+.36*weight)
            d = delta(off+curl)
            groove += rng.uniform(.52,.84)*np.exp(-(d/width)**2)*weight
            ridge += rng.uniform(.49,.79)*np.exp(-((d-1.95*width)/(1.15*width))**2)*weight
    # A broken, desaturated specular ribbon across neighbouring fibres, plus a
    # weaker reflected band lower down. Not a white stripe baked over every tip.
    gloss = np.exp(-((t-.38-.035*np.sin(turn*u))/.17)**2)
    gloss += .28*np.exp(-((t-.75+.035*np.sin(turn*u))/.12)**2)
    return t, channels, np.minimum(groove,1.6), np.minimum(ridge,1.5), gloss


def paint(atlas):
    t, channels, groove, ridge, gloss = _fibres(*atlas.size)
    value = np.clip(.815 + .072*channels - .21*groove + (.105+.085*gloss)*ridge
                    + .045*gloss - .07*np.exp(-(t/.19)**2), .39, 1.)
    # Copper and rose in the channels, honey in the raised strands. The
    # vertex palette gives each lock a second, larger-scale colour grouping.
    rgb = np.stack([np.minimum(1., value*1.04+.018), value**1.08,
                    np.clip(value**1.08-.020*channels+.018*gloss, 0, 1)], axis=-1)
    img = atlas.copy(); img.paste(Image.fromarray(np.rint(255*rgb).astype(np.uint8)), (0,0))
    return img


def apply_surface(layer):
    """Use existing ETC2 alpha/EAC channels; no second layer or runtime shader."""
    h,w = layer.alpha.shape
    _, _, groove, ridge, gloss = _fibres(w,h)
    rows = len(groove)
    # Give the little crests a smooth finish; troughs diffuse the direct light.
    layer.alpha[:rows] = np.clip(.94 + .09*groove - (.15+.22*gloss)*ridge, .54, 1.)
    relief = .46*ridge - .55*groove
    cross = (np.roll(relief,-1,axis=1) - np.roll(relief,1,axis=1))*.5
    normal = np.zeros((h,w,2), dtype=np.float32)
    normal[:rows,:,0] = np.clip(-1.15*cross, -.25, .25)
    normal[:rows,:,1] = np.clip(-.46*np.gradient(relief,axis=0), -.10, .10)
    layer.normal = normal


def _kind(detail):
    return detail.rstrip('0123456789')


def strand_uv(detail, uv):
    """A fringe section spans a handful of fibres, not the entire atlas."""
    kind = _kind(detail)
    u,t = uv.T
    if kind == 'crown':
        freq, phase = 2.8, .38
    elif kind == 'wisp_crown':
        freq, phase = .065, .11
    else:
        k = int(detail[len(kind):]); phase = (k*.381966+.153)%1.
        freq = {'bang': .31, 'temple': .26, 'pony': .49, 'gather': .19}[kind]
        freq *= (.90,1.06,1.00,1.16)[k%4]
    return np.column_stack([phase + u*freq, ROOT_V + (TIP_V-ROOT_V)*t])


def lock_material(detail, uv):
    """Tint multipliers, roughness and relative ink width for the native material."""
    kind = _kind(detail)
    k = int(detail[len(kind):] or 0)
    t = uv[:,1]
    # Warm lift on selected adjacent locks; shaded sections go rose, not gray.
    families = ((1.,.98,.99), (1.,1.055,.99), (.95,.91,.94), (1.,1.02,.95), (.98,.94,.98))
    color = np.array(families[k%5]) * (1.-.075*np.exp(-(t/.19)**2))[:,None]
    if kind == 'crown': color *= [.90,.85,.89]
    # No dark stroke between every pair of nested hairs. Reserve the firmer
    # ink for the outer pony and crown; keep the lower eyelid clear of hulls.
    ink = {'crown':.56,'bang':.16,'temple':.32,'pony':.45,'gather':.13,'wisp_crown':0.}[kind]
    return color, (.54 if kind=='crown' else .48), ink
