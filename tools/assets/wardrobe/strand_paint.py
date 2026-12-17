"""Mara's longitudinal hair paint. Use the unused top of her existing iris atlas.

U crosses a lock and repeats; V runs root to tip. Both eye islands start below
V=.263. Leave padded edges on the swatch and a gap to the eye UVs for filtering.
"""
import numpy as np
from PIL import Image


ROOT_V, TIP_V, BAND_END = .018, .188, .21875


def paint(atlas):
    w, h = atlas.size
    rows = round(h * BAND_END)
    u = (np.arange(w, dtype=float)[None, :] + .5) / w
    v = np.clip(((np.arange(rows)[:, None] + .5) / h - ROOT_V) / (TIP_V - ROOT_V), 0, 1)
    tau = 2*np.pi
    rng = np.random.default_rng(7549)
    # The whole tuft turns gently. Each fibre then bends relative to its
    # neighbours: not independent noise, and not parallel pinstripes.
    comb = u + .023*np.sin(tau*(.63*v - .22)) + .012*np.sin(tau*(u + .67*v))
    root = .085*np.exp(-(v/.16)**2)
    value = .84 - root + .04*np.cos(tau*(comb*5 + .14*np.sin(10*comb)))
    shine = np.zeros_like(value)
    centers = np.cumsum(rng.uniform(.6, 1.65, 15)); centers /= centers[-1]
    for center in centers:
        phase, amp, span = rng.uniform(0, 1), rng.uniform(.005, .015), rng.uniform(.50, .85)
        centerline = center + amp*np.sin(tau*(phase+v*span))
        delta = lambda off: (comb - centerline - off + .5) % 1. - .5
        # Soft occluded groove and a neighbouring raised ridge. Keep them broad
        # enough to read when the 512px layer mips down at gameplay distance.
        value -= .16*np.exp(-(delta(0)/.0085)**2)
        value += .085*np.exp(-(delta(.014)/.011)**2)
        for offset in rng.uniform(-.026, .032, 5):
            curl = rng.uniform(.001, .007)*np.sin(tau*(v*rng.uniform(.8,1.35)+phase))
            t0, life = rng.uniform(.10, .90), rng.uniform(.25, .60)
            weight = np.exp(-((v-t0)/life)**4)
            width = rng.uniform(.0015,.0035)*(.48+.52*weight)
            d = delta(offset+curl)
            value -= rng.uniform(.14,.29)*np.exp(-(d/width)**2)*weight
            shine += rng.uniform(.10,.24)*np.exp(-((d-width*1.9)/(width*.95))**2)*weight
    # The highlights travel *across* the flow in broken bands. The strand
    # shadows continue down the lock, rather than turning into white wire.
    band = np.exp(-((v-.43-.055*np.sin(tau*u))/.17)**2)
    value = np.clip(value + shine*(.58+.42*band) + .042*band, .38, 1.)
    warm = np.stack([np.minimum(1., value*1.055+.025), value, value**1.15], axis=-1)
    img = atlas.copy()
    img.paste(Image.fromarray(np.rint(255*warm).astype(np.uint8)), (0, 0))
    return img


def strand_uv(detail, uv):
    """Match stroke density to the *physical* width of each baked component."""
    u, t = uv.T
    if detail == 'curtain':
        # Loft U wraps around the turned-under lining; the visible half covers ~2 units.
        freq, phase = .53, .11
    elif detail == 'crown':
        freq, phase = .46, .58  # six units around the entire scalp
    elif detail.startswith('lock'):
        k = int(detail[4:])
        freq = .10 if 30 <= k < 40 else (.30 if 40 <= k < 44 else .46)
        phase = (k * .381966) % 1.
    else:  # wisps are narrow enough to carry one or two accents, not a miniature wig
        freq, phase = .055, .27
    return np.column_stack([u*freq + phase, ROOT_V+(TIP_V-ROOT_V)*t])
