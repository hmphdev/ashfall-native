"""Contact checks on the real posed outfits, before height scaling or joint caps. Run with unittest."""
import unittest
from unittest.mock import patch

import numpy as np

import anime
import rig
from cloth_shell import SkinSurface


class SkinContactTest(unittest.TestCase):
    def test_triangle_support_not_nearest_vertex(self):
        # The cloth lies in the middle of a large face. The skin at its own rig part
        # supports it; a neighbouring sleeve, a hole, or a back-facing surface does not.
        pos = np.array([[-.2, -.2, 0.], [.2, -.2, 0.], [0., .2, 0.]])
        normal = np.tile([0., 0., 1.], (3, 1))
        part = np.full(3, rig.PART['torso'])
        skin = SkinSurface(pos, normal, np.array([[0, 1, 2]]), part)
        points = np.array([[0., 0., .025], [0., 0., .025], [.17, .17, .025]])
        labels = np.array([rig.PART['torso'], rig.PART['upperarm_L'], rig.PART['torso']])
        gap = skin.gap(points, normal, labels)
        self.assertAlmostEqual(gap[0], .025)
        self.assertTrue(np.isnan(gap[1:]).all())
        self.assertTrue(np.isnan(skin.gap(points, -normal, labels)).all())


class GarmentFitTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        gen = anime.Generator()
        with patch.object(anime._Out, 'finish', lambda out, height, waist_lift=0.: out):
            cls.models = {name: gen.build(name, anime.RECIPES[name])
                          for name in ('ysolde', 'lyra', 'tobin', 'soldier_1')}

    def garment(self, out, color):
        # Procedural clothes use baked swatch colours, not a specific position in the draw list.
        return [it for it in out.items if np.allclose(it['C'][0], anime.hex2(color))]

    def check_ring(self, out, ring, center, maximum):
        # Sample both vertices and edge midpoints: endpoints alone can miss a cut through the body.
        pts = np.concatenate([ring, (ring[1:] + ring[:-1]) * .5])
        d = pts - center
        a = np.arctan2(d[:, 0], d[:, 2])
        r = out.worn.radial(center, a, pts[:, 1], .25, np.nan)
        gap = np.hypot(d[:, 0], d[:, 2]) - r
        self.assertTrue(np.isfinite(gap).all())
        self.assertLess(gap[:len(ring)].max(), maximum)
        # Cloth bridges a hollow between two supporting points instead of sinking into it.
        self.assertLess(np.quantile(gap, .95), maximum)
        self.assertGreater(np.median(gap), .001)
        self.assertGreater(np.quantile(gap, .05), -.002)

    def test_trim_between_rows(self):
        # A buckle can fit completely between garment rows. The four corner rays by
        # themselves would all miss it. Raising only the actual host panel keeps it covered.
        pos = np.array([[-.01, -.01, .012], [.01, -.01, .012], [0., .01, .012]])
        surface = anime.WornSurface([(pos, [0, 1, 2], np.ones(3, dtype=int))])
        panel = np.array([[[-.04, .04, .004], [.04, .04, .004]],
                          [[-.04, -.04, .004], [.04, -.04, .004]]])
        xy = panel[..., :2].copy()
        surface.clear_panel(panel, np.zeros(3), sign=1)
        self.assertGreater(panel[..., 2].min(), pos[:, 2].max())
        np.testing.assert_array_equal(panel[..., :2], xy)

    def test_skirt_and_scarf(self):
        out, recipe = self.models['ysolde'], anime.RECIPES['ysolde']
        skirt, = self.garment(out, recipe['skirt'][2])
        top = skirt['P'][:, 1].max()
        waist = skirt['P'][np.isclose(skirt['P'][:, 1], top)]
        self.check_ring(out, waist, out.pivots[rig.PART['hips']], .008)
        self.assertTrue(np.all(skirt['part'][np.isclose(skirt['P'][:, 1], top)] == rig.PART['hips']))
        self.assertGreater(np.ptp(skirt['P'][:, 0]), np.ptp(waist[:, 0]) * 1.7, 'skirt hem lost its flare')
        wrap, ribbon = self.garment(out, recipe['scarf'])
        root = ribbon['P'][ribbon['part'] == rig.PART['torso']]
        self.assertGreater(len(root), 0)
        self.assertLess(np.min(np.linalg.norm(root[:, None] - wrap['P'], axis=2)), .003)
        self.assertEqual(len(np.unique(ribbon['part'])), 4, 'pinned root plus three free links')

    def test_cape_and_collar(self):
        lyra = self.models['lyra']
        cape, = self.garment(lyra, anime.RECIPES['lyra']['cloak'][0])
        top = cape['P'][:, 1].max()
        self.check_ring(lyra, cape['P'][np.isclose(cape['P'][:, 1], top)], lyra.pivots[rig.PART['head']], .012)
        tobin = self.models['tobin']
        collar = self.garment(tobin, anime.RECIPES['tobin']['shirt'])[-1]
        tie, = self.garment(tobin, anime.RECIPES['tobin']['tie'])
        root = tie['P'][np.isclose(tie['P'][:, 1], tie['P'][:, 1].max())]
        self.assertLess(np.min(np.linalg.norm(root[:, None] - collar['P'], axis=2)), .003)

    def test_tabard(self):
        out = self.models['soldier_1']
        front, back, left, right = self.garment(out, anime.RECIPES['soldier_1']['tabard'][0])
        for strap in (left, right):
            for panel in (front, back):
                # Strap and panel share an edge (including its binding) on each shoulder.
                d = np.linalg.norm(strap['P'][:, None] - panel['P'], axis=2)
                a, b = np.where(d < 1e-7)
                self.assertGreaterEqual(len(a), 2)
                np.testing.assert_array_equal(strap['part'][a], panel['part'][b])
        for panel, sign in ((front, 1), (back, -1)):
            p = panel['P']
            chest = p[(p[:, 1] > out.pivots[0, 1] + .07) & (p[:, 1] < out.pivots[2, 1] - .07)]
            self.assertGreater(len(chest), 20)
            gaps = [sign * (z - out.pivots[0, 2]) - out.worn.reach((x, y, out.pivots[0, 2]), (0, 0, sign), .25, np.nan)
                    for x, y, z in chest]
            self.assertTrue(np.isfinite(gaps).all())
            self.assertGreater(min(gaps), .001)
            self.assertLess(np.median(gaps), .009)
            self.assertLess(max(gaps), .022, 'panel should only bridge outward over trim')
            self.assertEqual(len(np.unique(panel['part'][p[:, 1] < out.pivots[0, 1]])), 2)


if __name__ == '__main__':
    unittest.main()
