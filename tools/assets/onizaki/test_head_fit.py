"""Check the actual source and the fitted neck seam, rather than a synthetic head."""
import unittest
from pathlib import Path
import numpy as np
import anime
from . import atlas_uv, fitted_base, portrait_texture, FACE_ROWS, BODY_ROWS


class MaraSourceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.v = anime.Generator().vrm
        cls.old = [id(p) for p in cls.v.prims]
        cls.f = fitted_base(cls.v)
        cls.body = next(p for p in cls.f.prims if p['mat'].startswith('Body'))
        cls.head = [p for p in cls.f.prims if p['mesh']=='OnizakiHead']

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
