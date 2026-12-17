"""Grounded portrait and medieval clothing: verify against the very same base."""
import unittest
from pathlib import Path
import numpy as np
from onizaki import fitted_base, rider_portrait
from . import rider_cloth,stage_suit
import anime


class RiderTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.v=stage_suit.fitted(fitted_base(anime.Generator().vrm));cls.new=rider_portrait.fitted(cls.v)

    def test_source_topology_and_neck(self):
        for a,b in zip(self.v.prims,self.new.prims):
            if a['mesh'] != 'OnizakiHead':self.assertIs(a,b);continue
            for key in ['source_vertex','idx','weights','joints','uv']: self.assertIs(a[key],b[key])
            seam=(a['pos'][:,1]<1.348)|(a['pos'][:,2]<.014)|(a['pos'][:,1]>1.525)
            np.testing.assert_allclose(a['pos'][seam],b['pos'][seam],atol=1e-12)
            np.testing.assert_allclose(np.linalg.norm(b['nrm'],axis=1),1,atol=1e-7)
            d=np.linalg.norm(a['pos']-b['pos'],axis=1);self.assertLess(d.max(),.010)
            self.assertGreater(d.max(),.0008)

    def test_eye_registers_and_nose_profile(self):
        p=np.array([[.041,1.455,.070],[.041,1.433,.070],[0,1.410,.093],[0,1.373,.075]])
        q=rider_portrait.shape(p);self.assertLess(q[0,1]-q[1,1],.019)
        self.assertGreater(q[2,2]-p[2,2],.0045);self.assertLess(q[3,2]-p[3,2],.001)

    def test_leg_coverage_and_partition(self):
        b=next(p for p in self.new.prims if p['mat'].startswith('Body'));p=b['pos'];tri=b['idx'].reshape(-1,3);f=rider_cloth.cuts(p)
        n=len(tri);faces=np.arange(n*3).reshape(-1,3);area=np.zeros(n)
        skin=np.column_stack((-f[:,0],p[:,1]-1.0))
        for field in (f[:,0],f[:,1],skin):
            ids,W=stage_suit._pieces(faces,field[tri].reshape(n*3,-1));np.add.at(area,ids[:,0]//3,np.linalg.det(W))
        np.testing.assert_allclose(area,1,atol=1e-7)
        self.assertTrue(np.all(f[p[:,1]<.85,1]>0));self.assertEqual(anime.RECIPES['mara']['wardrobe'],'mara_rider')

    def test_outer_costume_really_changed(self):
        with np.load(Path(__file__).with_name('mara_rider.npz'),allow_pickle=False) as f:
            pieces=[k[:-2] for k in f if k.endswith('_v')]
            self.assertFalse(any(term in n.lower() for n in pieces for term in ('platform','rosette','garter','lantern','bolero','petticoat')))
            self.assertTrue(any('seatBodice' in n for n in pieces))
            for side in 'LR':
                self.assertTrue(any(n.startswith('foot'+side+'_') for n in pieces))
                self.assertTrue(any(n.startswith('forearm'+side+'_') for n in pieces))
            # The lower garment should extend well below the old miniskirt,
            # not be the former hip ruffles with a different texture.
            skirt=[f[n+'_v'][:,1] for n in pieces if (n.startswith('hips_') or n.startswith('thigh')) and n.split('_')[1] not in ('brass','leather','sole')]
            self.assertTrue(skirt);self.assertLess(min(v.min() for v in skirt),.64)
            self.assertTrue(any(n.startswith('hips_leather_') for n in pieces))

if __name__=='__main__':unittest.main()
