"""Mara's silhouette and garment cuts, checked on her real fitted source."""
import unittest
import numpy as np
from . import stage_suit as suit
import anime
from onizaki import fitted_base


class StageFitTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        old=fitted_base(anime.Generator().vrm); new=suit.fitted(old)
        cls.before,cls.after=[next(pr for pr in v.prims if pr['mat'].startswith('Body')) for v in (old,new)]
        for a,b in zip(old.prims,new.prims):
            if a is not cls.before: assert b is a

    def test_waist_thigh_taper(self):
        a,b=(q['pos'] for q in (self.before,self.after))
        def halfwidth(p,y): return abs(p[abs(p[:,1]-y)<.018,0]).max()
        w0,w1,h0,h1=(halfwidth(p,y) for y in [1.044,.862] for p in [a,b])
        self.assertLess(w1/h1,.91*w0/h0)
        self.assertGreater(halfwidth(b,.75),halfwidth(a,.75))
        self.assertLess(halfwidth(b,.52),halfwidth(a,.52))
        np.testing.assert_array_equal(a[a[:,1]>1.206],b[a[:,1]>1.206])
        np.testing.assert_array_equal(self.before['weights'],self.after['weights'])

    def test_no_gaps_or_overlay_in_material_partition(self):
        p=self.after['pos'];tri=self.after['idx'].reshape(-1,3);f=suit.cuts(p)
        # Sum the actual area occupied by all material pieces per triangle,
        # using the determinant of the barycentric subdivision in source space.
        n=len(tri);faces=np.arange(n*3).reshape(-1,3);coverage=np.zeros(n)
        for field in (f[:,0],f[:,1],-f):
            sel,W=suit._pieces(faces,field[tri].reshape(n*3,-1)); sub=np.linalg.det(W)
            self.assertGreater(sub.min(),-1.e-8);np.add.at(coverage,sel[:,0]//3,sub)
        np.testing.assert_allclose(coverage,1,atol=1.e-7)

    def test_covered_chest_and_separate_stockings(self):
        f=suit.cuts(np.array([[.055,1.18,.094],[0,.83,.03],[.09,.755,.04],[.09,.66,.03],[.56,1.27,-.03]]))
        self.assertTrue(np.all(f[:2,0]>0)); self.assertTrue(np.all(f[2]<0)); self.assertGreater(f[3,1],0)
        self.assertLess(f[4].max(),0)
        src=anime.RECIPES['mara'];self.assertIn(src['wardrobe'],('mara_stage','mara_rider'))
        self.assertFalse(any(src.get(k) for k in ['skirt','scarf','coat']))

if __name__=='__main__':unittest.main()
