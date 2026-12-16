"""Periodic trail bed. Distances/heights are metres; palette values are sRGB.

The same surface is sampled under the objects, on the editable Blender bed,
and at each projection sample. No bitmap noise or non-periodic edge repair.
"""
import numpy as np

METRES = 3.8
SIZE = 512
AA = 4
SEED = 70381


def ease(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def linear(rgb):
    return np.where(rgb <= .04045, rgb / 12.92, ((rgb + .055) / 1.055) ** 2.4)


def srgb(rgb):
    return np.where(rgb <= .0031308, rgb * 12.92, 1.055 * np.maximum(rgb, 0) ** (1 / 2.4) - .055)


class Earth:
    def __init__(self):
        self.tables = {}

    def noise(self, key, nx, ny, u, v):
        """Smooth signed lattice field, periodic in both coordinates, incl. warps."""
        ident = (key, nx, ny)
        if ident not in self.tables:
            rng = np.random.Generator(np.random.PCG64([SEED, key, nx, ny]))
            self.tables[ident] = rng.uniform(-1, 1, (ny, nx)).astype('f4')
        a = self.tables[ident]
        x, y = u * nx, v * ny
        i, j = np.floor(x).astype('i4'), np.floor(y).astype('i4')
        x, y = (x - i).astype('f4'), (y - j).astype('f4')
        x, y = x*x*(3-2*x), y*y*(3-2*y)
        i1, j1 = (i+1) % nx, (j+1) % ny
        i, j = i % nx, j % ny
        lo = a[j, i] + x * (a[j, i1] - a[j, i])
        hi = a[j1, i] + x * (a[j1, i1] - a[j1, i])
        return lo + y * (hi - lo)

    def zones(self, u, v):
        n = self.noise
        u, v = np.mod(u, 1), np.mod(v, 1)
        # The two catchments wander separately; no rectangular shoulder stripes.
        s = u + .021 * n(1, 5, 8, u, v)
        t = v + .019 * n(2, 6, 7, u, v)
        d = np.minimum(u, 1-u) + .024 * n(3, 3, 7, s, t)
        verge = 1 - ease(.16, .39, d)
        shoulder = ease(.073, .155, d) * (1 - ease(.29, .365, d))
        wash = .63 * n(4, 11, 8, s, t) + .37 * n(5, 19, 24, s, t)
        pocket = ease(-.06, .49, wash)
        return s, t, verge, shoulder, pocket

    def sample(self, u, v):
        """Height, soil reflectance and roughness. u and v can be sparse grids."""
        n = self.noise
        s, t, verge, shoulder, pocket = self.zones(u, v)
        loose = .15 + .39 * verge + .46 * pocket * shoulder
        clay = n(6, 13, 16, s, t)
        s = s + .009 * n(7, 21, 25, s, t)
        t = t + .008 * n(8, 23, 17, s, t)
        silt = n(9, 51, 39, s, t)
        crumb = .66 * n(10, 111, 103, s, t) + .34 * n(11, 199, 213, s, t)
        # Worn-in lengthwise striae break up into short lenses, not ruts.
        drag = ease(.24, .78, n(12, 124, 41, s, t)) * ease(-.35, .62, silt)
        sand = n(13, 316, 283, s, t)
        husk = ease(.15, .67, -crumb - .19 * sand) * (.4 + .6 * loose)
        dune = .0038 * clay + .0017 * silt * (.8 + loose)
        height = (dune + (.0013 + .0018 * loose) * crumb + .00072 * sand
                  - .0014 * husk - .00085 * drag + .0018 * verge)
        # Close, warm value families: burnished umber, buff silt, cool leaf mould.
        # Most value energy is in broken crumbs, not in the large-scale modulation.
        tone = (.023 * clay + .024 * silt + (.030 + .019 * loose) * crumb
                + .018 * sand - .046 * husk + .022 * drag * (1 - verge))
        rgb = np.stack((.493 - .058 * verge + tone + .009 * silt,
                        .365 - .040 * verge + .94 * tone + .004 * silt,
                        .256 - .018 * verge + .79 * tone - .003 * silt), axis=-1)
        rough = .826 + .068 * loose - .031 * drag + .024 * silt + .017 * crumb
        return height.astype('f4'), rgb.astype('f4'), rough.astype('f4')
