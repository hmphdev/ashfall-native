"""Offline Mara hair paint, using the existing strand_paint colour/roughness/normal atlas.

For a head/hair component only:
    tint, rough, ink, mapped_uv = material(detail, UV, bind_P, bind_N)
    C = np.clip(C * tint, 0., 1.)     # C already includes copper palette and loft AO

`detail` is the suffix after `head_hair_`. Pass the *unmapped* loft UV (N×2),
positions and smooth outward normals (N×3) from the NPZ BEFORE the rig transform.
`tint` is an N×3 RGB multiplier. `rough` and `ink` are floats for the whole batch.
Use `mapped_uv` directly, not through strand_uv a second time. Do not use for brass.
No new maps or runtime shader. The broad band is fixed object-space paint; only
Ashfall's usual view-dependent specular on the aligned surfaces moves with the view.
"""
import numpy as np

if __package__:
    from .strand_paint import ROOT_V, TIP_V
else:  # standalone geometry/material checks from the wardrobe directory
    from strand_paint import ROOT_V, TIP_V


def _ramp(x):
    x = np.clip(x, 0., 1.)
    return x*x*(3.-2.*x)


def material(detail, UV, bindP, bindN):
    kind = detail.rstrip('0123456789')
    k = int(detail[len(kind):] or 0)
    u,t = np.asarray(UV).T
    P = np.asarray(bindP)
    x,y,z = P.T
    # Coordinates shared across locks. A highlight indexed by each lock's V
    # would make steps where a short split lies on top of a longer section.
    a = np.arctan2(x-.012, z+.026)
    band_y = 1.560 + .009*np.cos(a+.16) + .006*np.cos(2*a-.32)
    halo = np.exp(-((y-band_y)/.016)**2)
    # Radial visibility of the polished face; don't paint the return side of
    # the volume with the band's full strength. This is NOT a view vector.
    radial = (P-[.009,1.482,-.026]) / np.square([.110,.131,.121])
    radial /= np.maximum(np.linalg.norm(radial,axis=1,keepdims=True),1e-9)
    outward = _ramp((np.sum(radial*bindN,axis=1)+.14)/.92)
    halo *= (.23+.77*outward)*(.86+.14*np.cos(a-.47))

    # Pick quiet, neighbouring samples of the existing fibres for the visible
    # face (u=0..0.5). Do not tile an entire stripe map around every petal.
    rough, ink = .58, .12
    base, glint = 1., 1.
    if kind == 'crown':
        start, span = .32, 1.     # whole revolution: periodic at the back seam
        base = .974-.036*_ramp((1.48-y)/.07)
        rough, ink = .60, .47
    elif kind == 'bang':
        start = (.058,.269,.414,.624,.842,.067,.274,.423)[k%8]
        span = .106 if k<8 else .078
        if k>=8:
            base, glint, rough, ink = .945, .72, .63, .05
    elif kind == 'temple':
        start, span = (.402,.627,.066)[k%3], .125
        base = (.997,.976,.944)[k%3]
        rough, ink = .59, .22
    elif kind == 'pony':
        start, span = (.608,.839,.062,.267,.414)[k%5], .16
        # One darker return behind the front fan, not five alternating swatches.
        base = (.914,.968,.943,1.005,.983)[k%5]
        halo = np.exp(-((y-1.550-.011*(x-.18)/.06)/.035)**2)*.53
        rough, ink = .57, .35
    elif kind == 'gather':
        start, span = (.602,.853,.401,.269,.610,.411)[k%6], (.32 if k==0 else .14)
        base, glint = (.91,.956,.950,.941,.961,.902)[k%6], .65
        rough, ink = .64, (.32 if k==0 else .18)
    elif kind == 'wisp_crown':
        start, span = .297, .062
        base, glint, rough, ink = 1.015, .50, .60, .10
    else:
        raise ValueError('Not a stage hair detail: '+detail)

    # Copper in middle values, a warm rose in the turned-under mass and a
    # slightly less saturated honey in the reflection. Preserve tips in shade.
    turn = (1.-outward) * _ramp((y-1.39)/.10)
    shade = base*(1.-.048*turn-.028*_ramp((t-.79)/.21))
    tint = shade[:,None]*[1.00,.934,.929] + (glint*halo)[:,None]*[.085,.126,.128]
    mapped_uv = np.column_stack((start+span*u, ROOT_V+(TIP_V-ROOT_V)*t))
    return tint, rough, ink, mapped_uv
