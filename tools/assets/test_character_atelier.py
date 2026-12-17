"""Fast geometry/texture contract checks. No VRM download, OpenGL or bpy required."""
from pathlib import Path
import unittest

import numpy as np

import anime
import rig


class AtelierTests(unittest.TestCase):
    def test_proportions_anchor_feet_and_head(self):
        out = anime._Out('proportion-test')
        out.pivots = np.zeros((len(rig.PARTS), 3))
        out.pivots[rig.PART['hips'], 1] = .85
        out.pivots[rig.PART['upperarm_L'], 1] = 1.27
        y = np.array([0, .4, .85, 1., 1.27, 1.6])
        p = np.column_stack([0*y, y, 0*y]); n = np.tile([.6, .8, 0.], (len(y), 1))
        out.leg_line(p, 0., .039, n)
        np.testing.assert_allclose(p[[0, 2, 4, 5], 1], [0., .889, 1.27, 1.6])
        self.assertTrue((np.diff(p[:, 1]) > 0).all())
        np.testing.assert_allclose(np.linalg.norm(n, axis=1), 1.)

    def test_strand_uv_and_part_contract(self):
        y = np.linspace(1.45, 1.12, 14)
        path = np.column_stack([.04*(y-y[0]), y, np.full_like(y, -.15)])
        labels = np.repeat([20, 21, 22], [5, 5, 4])
        p, n, uv, ix, part = anime.swept_tail(path, .045, labels)
        self.assertEqual(ix.size % 3, 0)
        self.assertGreaterEqual(ix.min(), 0); self.assertLess(ix.max(), len(p))
        self.assertEqual(len(part), len(p)); self.assertEqual(set(part), set(labels))
        np.testing.assert_allclose(np.linalg.norm(n, axis=1), 1.)
        self.assertTrue(np.isfinite(uv).all())
        self.assertGreater(uv[:, 1].max() - uv[:, 1].min(), .7)

    def test_iris_value_structure(self):
        # Samples in unit-eye coordinates, independent of source atlas layout.
        # Preserve an upper-lid shadow, a bright lower crescent, a dark rim
        # and a narrower slit pupil than the ordinary round one.
        x = np.array([0., 0., 0., 0., .22])
        y = np.array([0., -.72, .68, .98, 0.])
        colors = np.array([.45, .57, .32]), np.array([.24, .31, .15])
        normal = anime._iris_paint(x, y, *colors, 'round').mean(axis=1)
        slit = anime._iris_paint(x, y, *colors, 'slit').mean(axis=1)
        self.assertGreater(normal[2], 1.5 * normal[1])
        self.assertGreater(normal[2], 2 * normal[3])
        self.assertGreater(normal[1], 2 * normal[0])
        self.assertGreater(slit[4], 2 * normal[4])

    def test_mara_portrait_eyes(self):
        # The registration warp acts on the expressed face, not the eyeballs
        # alone. Surface points shared by skin and whites must stay coincident.
        from PIL import Image
        eye = np.array([[-.042, 1.443, .060], [.042, 1.443, .060]])
        a, b = eye.copy(), eye.copy()
        anime._mara_face({'mat': 'Face_00_SKIN'}, a)
        anime._mara_face({'mat': 'EyeWhite_00_EYE'}, b)
        np.testing.assert_allclose(a, b)
        self.assertAlmostEqual(a[1, 0]-a[0, 0], .074)
        # Both moving painted glints must survive the 512px atlas. Check them
        # against the centre pupil rather than assuming white on a dark eye.
        img = np.asarray(anime._mara_iris(Image.new('RGB', (512, 512)), anime.RECIPES['mara']['eyes']))
        def sample(x, y):
            return img[int(512*(.5095+.246*y)), int(512*(.74815+.1085*x))].mean()
        self.assertGreater(sample(-.26, -.24), sample(0, 0)+100)
        self.assertGreater(sample(.43, .30), sample(0, 0)+100)

    def test_strands_use_spare_atlas_space(self):
        from PIL import Image
        from wardrobe import strand_paint as strands
        iris = anime._mara_iris(Image.new('RGB', (1024, 512)), anime.RECIPES['mara']['eyes'])
        painted = strands.paint(iris)
        # Include the Lanczos downsample used by _Out.layer. Both eye islands
        # start below .263; even their neighbouring texels must stay identical.
        def packed(im):
            return np.asarray(im.resize((512, 512), Image.Resampling.LANCZOS))
        a, b = packed(iris), packed(painted)
        np.testing.assert_array_equal(a[128:], b[128:])
        np.testing.assert_array_equal(b, packed(strands.paint(iris)))
        t = np.array([[0., 0.], [.5, .5], [1., 1.]])
        for part in ['crown', 'bang00', 'bang17', 'temple05', 'pony04', 'gather05', 'wisp_crown']:
            v = strands.strand_uv(part,t)[:, 1]
            self.assertTrue((np.diff(v) > 0).all())
            self.assertTrue(v.min() > 0 and v.max() < strands.BAND_END-.02)
        # Directional fibres, not pixel grain: more change across than along.
        green = b[20:92, :, 1].astype(float)
        self.assertGreater(np.abs(np.diff(green,axis=1)).mean(), 1.5*np.abs(np.diff(green,axis=0)).mean())

    def test_copper_lock_material_and_cut(self):
        from wardrobe import strand_paint as s
        from common import Layer
        layer = Layer('test', np.ones((512,512,3)), np.ones((512,512)))
        s.apply_surface(layer)
        self.assertGreater(layer.normal[:96,:,0].std(), .04)
        self.assertLess(layer.alpha[:96].min(), .80)
        self.assertTrue(np.all(layer.normal[128:]==0) and np.all(layer.alpha[128:]==1))
        with np.load(Path(__file__).with_name('wardrobe')/'mara.npz') as bake:
            pieces = {key[10:-2]:bake[key] for key in bake if key.startswith('head_hair_') and key.endswith('_v')}
            for prefix,n in [('bang',18),('temple',6),('pony',5)]:
                self.assertEqual(sum(d.startswith(prefix) for d in pieces), n)
            bangs = np.concatenate([p for d,p in pieces.items() if d.startswith('bang')])
            # At the left eye the feather edge may graze the upper lash; the
            # other iris should stay open. Compare the actual two orbital bands.
            left = bangs[(bangs[:,0]<-.018)&(bangs[:,0]>-.058),1].min()
            right = bangs[(bangs[:,0]>.018)&(bangs[:,0]<.058),1].min()
            self.assertGreater(left, 1.456); self.assertGreater(right, 1.469)
            self.assertGreater(right-left, .007)
            for d,p in pieces.items():
                uv = p[:,6:8]; self.assertEqual(uv[:,1].min(), 0); self.assertEqual(uv[:,1].max(), 1)
                mapped = s.strand_uv(d,uv); self.assertTrue(np.all((mapped[:,1]>0)&(mapped[:,1]<s.BAND_END)))
                tint, rough, ink = s.lock_material(d,uv)
                self.assertEqual(tint.shape, (len(p),3)); self.assertTrue(0<=ink<1 and 0<rough<1)
                if d.startswith('pony'):
                    self.assertLess(p[:,1].min(), 1.22)
                    self.assertGreater(p[uv[:,1]>.9,0].mean(), .17)

    def test_baked_mesh_layout(self):
        for name in ('mara', 'hobb', 'rook'):
            with self.subTest(name=name), np.load(Path(__file__).with_name('wardrobe') / (name+'.npz')) as data:
                for key in data:
                    if not key.endswith('_v'):
                        continue
                    v, i = data[key], data[key[:-2]+'_i']
                    self.assertEqual(v.shape[1], 9)  # xyz, normal, uv, baked AO
                    self.assertEqual(i.size % 3, 0); self.assertLess(i.max(), len(v))
                    self.assertTrue(np.isfinite(v).all())
                    np.testing.assert_allclose(np.linalg.norm(v[:, 3:6], axis=1), 1., atol=1e-5)
                    self.assertTrue((v[:, 8] > 0).all())


if __name__ == '__main__':
    unittest.main()
