"""Check the actual source and the fitted neck seam, rather than a synthetic head."""
import unittest
from pathlib import Path
import numpy as np
import anime
from . import atlas_uv, fitted_base, portrait_texture, FACE_ROWS, BODY_ROWS


class CastTests(unittest.TestCase):
    def test_roster_uses_the_shared_fit(self):
        female = set('mara pip rook sael odile ysolde ines lyra tamsin brigid nell '
                     'bandit_1 bandit_3 cultist_1 mika yuki'.split())
        for name, r in anime.RECIPES.items():
            with self.subTest(actor=name):
                self.assertEqual(r.get('skin_base') == 'onizaki', name in female)
                self.assertEqual(r.get('base') == 'seed', name not in female)
                if name in female:
                    self.assertTrue(r.get('portrait_planes'))
                if name != 'mara':
                    self.assertFalse(r.get('strand_atlas') or r.get('face_study'))
        for name in ('pip', 'nell'):
            self.assertEqual(anime.RECIPES[name]['bust'], 0)

    def test_mask_covers_the_fitted_nose(self):
        from wardrobe.rider_cloth import front_depth
        r = anime.RECIPES['bandit_1']
        _, _, items = anime.Generator().build('bandit_1', r)
        mask, = [it for it in items if np.allclose(it['C'][0], anime.hex2(r['mask']))]
        face = next(it['P'] for it in items if it['face'])
        tip = face[face[:, 2].argmax()]
        nose = face[face[:, 2] > tip[2] - .005]
        triangles = mask['P'][mask['I'].reshape(-1, 3)]
        clearance = front_depth(triangles, nose[:, :2]) - nose[:, 2]
        self.assertGreater(clearance.min(), .002)
        self.assertLess(clearance.min(), .012)

    def test_slit_pupil_and_cheek_paint_are_independent(self):
        r = anime.RECIPES['sael']
        def texture(style, **kw):
            return np.asarray(portrait_texture(r['skin'], r['eyes'], style, brow=r['brow'], **kw))
        plain = texture('round')
        slit = texture(r['iris'])
        marked = texture(r['iris'], **r['face'])
        # A narrower pupil exposes gold on both sides, not just a new iris tint.
        for x in (.0795-.016, .0795+.016):
            u, v = (atlas_uv([[x, .91]], True)[0]*512).astype(int)
            self.assertGreater(slit[v,u].mean(), plain[v,u].mean()+40)
        np.testing.assert_array_equal(slit[300:], marked[300:])
        self.assertGreater(np.count_nonzero(slit[175:210] != marked[175:210]), 300)
        np.testing.assert_array_equal(plain[BODY_ROWS[0]:], slit[BODY_ROWS[0]:])

    def test_expressions_keep_neck_closed_and_wink_one_sided(self):
        from .rider_portrait import express
        eye = np.array([[.041, 1.455, .060], [.041, 1.433, .060]])
        points = np.vstack([eye, eye*[-1,1,1], [.02, 1.334, -.03]])
        result = points.copy()
        express(result, dict(anime.RECIPES['mika']['morph'], jaw=.32, lid_plane=.48))
        np.testing.assert_array_equal(result[-1], points[-1])
        self.assertLess(np.ptp(result[2:4,1]), .004)
        self.assertGreater(np.ptp(result[:2,1]), .019)
        result = points.copy()
        express(result, dict(anime.RECIPES['pip']['morph'], jaw=.12, lid_plane=.10))
        for offset in (0, 2):
            self.assertLess(np.ptp(result[offset:offset+2,1]), .004)


class MaraSourceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.v = anime.Generator().vrm
        cls.old = [id(p) for p in cls.v.prims]
        cls.f = fitted_base(cls.v)
        cls.body = next(p for p in cls.f.prims if p['mat'].startswith('Body'))
        cls.head = [p for p in cls.f.prims if p['mesh']=='OnizakiHead']

    def test_closed_lash_retains_ink_width(self):
        from .rider_portrait import express, shape
        detail = next(pr for pr in self.head if pr['face_detail'])
        p = shape(detail['pos'])
        lashes = detail['lashes']
        express(p, dict(anime.RECIPES['pip']['morph'], jaw=.12, lid_plane=.10), lashes)
        for side in (-1, 1):
            stroke = p[lashes & (abs(side*p[:, 0] - .046) < .003)]
            self.assertGreater(np.ptp(stroke[:, 1]), .0015)
            self.assertLess(np.ptp(stroke[:, 1]), .005)

    def test_source_triangles_and_isolation(self):
        self.assertEqual(self.old,[id(p) for p in self.v.prims])
        self.assertFalse(any(p['mesh']=='Face' for p in self.f.prims))
        with np.load(Path(__file__).with_name('base.npz'),allow_pickle=False) as a:
            def topology(tri): return sorted(tuple(t) for t in np.asarray(tri))
            for which,pieces in [('Head Skin',self.head),('Body Skin',[self.body])]:
                expected=a['source_vertex'][a['i'][a['material_name'][a['material']]==which]]
                actual=np.concatenate([p['source_vertex'][p['idx'].reshape(-1,3)] for p in pieces])
                self.assertEqual(topology(actual),topology(expected))
        for p in self.f.prims:
            if p['mat'].startswith(('Tops','Bottoms','Shoes')):
                self.assertTrue(any(p is old for old in self.v.prims))

    def test_neck_closed_when_rotated(self):
        b,h=self.body,next(p for p in self.head if not p['face_detail'])
        _,bi,hi=np.intersect1d(b['source_vertex'],h['source_vertex'],return_indices=True)
        self.assertEqual(len(bi),12)
        pose=self.v.pose([('head',anime._rot([0,1,0],34)),('neck',anime._rot([1,0,0],12))]);
        for G in [self.v.rest,pose]:
            bp,_=self.v.skin(b,G,{});hp,_=self.v.skin(h,G,{})
            np.testing.assert_allclose(bp[bi],hp[hi],atol=1.e-7)

    def test_atlas_and_hair_clearance(self):
        tex=np.asarray(portrait_texture('#ffdebf',('#99345c','#de7385')))
        self.assertEqual(tex.shape,(512,512,3))
        self.assertTrue(all(p['tex']==9 for p in self.head+[self.body]))
        self.assertTrue(np.all(self.body['uv'][:,1]>=BODY_ROWS[0]/512))
        uv=np.concatenate([p['uv'] for p in self.head]);self.assertTrue(np.all(uv[:,1]<FACE_ROWS[1]/512))
        p=np.concatenate([pr['pos'] for pr in self.head]);self.assertTrue(1.595<p[:,1].max()<1.611)
        self.assertTrue(.096<abs(p[:,0]).max()<.110)
        # Compare a known original iris pixel and skin pixel in the *repacked* texture.
        def pixel(x,y):
            uv=atlas_uv(np.array([[x/2048,y/2048]]),True)[0]
            return tex[int(512*uv[1]),int(512*uv[0])].astype(int)
        r,g,b=pixel(150,1880);self.assertGreater(r,max(g,b))
        # Dark pupil in the actual iris island, one bright catchlight in its
        # separate painted patch. Prevent the stacked rings of the first fit.
        pupil = pixel(163,1864).mean()
        light = pixel(95,1630).mean()
        self.assertLess(pupil,70); self.assertGreater(light,pupil+105)
        self.assertGreater(pixel(500,700)[0],200)

if __name__=='__main__':unittest.main()
