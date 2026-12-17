"""Onizaki body checks against the real intake and cached Twist VRM. No render.

    cd tools/assets && python3 -m unittest onizaki.test_body_fit
"""
import unittest

import numpy as np
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components
from scipy.spatial import cKDTree

import anime
import rig
from . import body_fit


class BodyFitTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.v = anime.Generator().vrm
        cls.d = next(p for p in cls.v.prims if p['mat'].startswith('Body'))
        cls.b = body_fit.primitive(cls.v, cls.d)
        with np.load(body_fit._BASE, allow_pickle=False) as a:
            take = np.unique(a['i'][a['material_name'][a['material']] == 'Body Skin'])
            cls.src = a['p'][take].astype(float)
            cls.group = dict(zip(a['group_name'], a['group_member'][take].T))

        ops = []
        r = anime.RECIPES['mara']
        for side, code, sign in [('left', 'L', 1), ('right', 'R', -1)]:
            sleeves = [f'J_Bip_{code}_UpperArm', f'J_Aim_{code}_TopsUpperArm', f'J_Roll_{code}_UpperArm']
            ops.extend([(side+'Shoulder', anime._rot([0, 0, 1], -sign*r['arm_down']*.22)),
                        (sleeves, anime._rot([0, 0, 1], -sign*r['arm_down']*.78) @ anime._rot([1, 0, 0], -6)),
                        (side+'LowerArm', anime._rot([0, 1, 0], -sign*(18+r['elbow'])))])
        cls.pose = cls.v.pose(ops)
        cls.posed, cls.normals = cls.v.skin(cls.b, cls.pose, {})

    def test_actual_source_topology_and_seams(self):
        b = self.b
        with np.load(body_fit._BASE, allow_pickle=False) as a:
            source = a['i'][a['material_name'][a['material']] == 'Body Skin']
            take = np.unique(source)
            np.testing.assert_array_equal(b['source_vertex'][b['idx'].reshape(-1, 3)], a['source_vertex'][source])
            np.testing.assert_array_equal(b['uv'][:, 0], a['uv'][take, 0])
            np.testing.assert_allclose(b['uv'][:, 1], 1 - a['uv'][take, 1], atol=1.e-7)
        self.assertLess(len(np.unique(b['source_vertex'])), len(take), 'lost the split UV vertices')
        self.assertEqual(len(b['pos']), len(take))
        self.assertEqual(b['tex'], 0)
        self.assertNotEqual(len(b['idx']), len(self.d['idx']))
        self.assertFalse(np.shares_memory(b['pos'], self.d['pos']))

    def test_landmarks(self):
        x, y, _ = self.src.T
        t = .837*(abs(x)-.508) - .547*(y-1.195)
        g = self.group
        rings = [(g['Arms'] & g['Hands'], 'Hand', .004),
                 (g['Arms'] & (abs(t+.234)<.013), 'LowerArm', .004),
                 (g['Torso'] & g['Arms'], 'UpperArm', .026),
                 (g['Legs'] & (abs(y-.620)<.016), 'LowerLeg', .013),
                 (g['Legs'] & g['Feet'], 'Foot', .004)]
        for side, sign in [('left', 1), ('right', -1)]:
            for m, name, tol in rings:
                joint = self.v.bones[side+name]
                for p, skel in [(self.b['pos'], self.v.rest), (self.posed, self.pose)]:
                    ring = p[m & (x*sign > 0)]
                    centre = (ring.min(0)+ring.max(0))*.5
                    self.assertLess(np.linalg.norm(centre-skel[joint][:3, 3]), tol, side+name)

    def test_curl_each_source_finger(self):
        # Identify the distal digits independently by connected component, not
        # by fitted position or assigned weights. Distinct curls must not tear
        # a finger apart or drag its neighbour into the curl.
        b, v = self.b, self.v
        _, ix, inv = np.unique(b['source_vertex'], return_index=True, return_inverse=True)
        tri = inv[b['idx'].reshape(-1, 3)]
        e = tri[:, [0, 1, 1, 2, 2, 0]].reshape(-1, 2)
        x, y, z = self.src[ix].T
        t = .837*(abs(x)-.508) - .547*(y-1.195)
        node = np.asarray(b['skin_joints'])[b['joints'][ix]]
        rest, _ = v.skin(b, v.rest, {})
        for side, sign in [('left', 1), ('right', -1)]:
            m = (t > .095) & (x*sign > .50) & (y > 1.)
            edge = e[m[e].all(1)]
            g = coo_matrix((np.ones(len(edge)), edge.T), shape=(len(ix),)*2)
            _, lab = connected_components(g, directed=False)
            digits = sorted(np.unique(lab[m]), key=lambda i: z[lab == i].mean())
            self.assertEqual(len(digits), 5)
            for k, finger in zip(digits, ('Little', 'Ring', 'Middle', 'Index', 'Thumb')):
                bone = side+finger+('Metacarpal' if finger=='Thumb' else 'Proximal')
                own = lab == k
                chain = v.subtree(v.bones[bone])
                w = (b['weights'][ix]*np.isin(node, chain)).sum(1)
                self.assertGreater(w[own].min(), .94, bone)
                moved, _ = v.skin(b, v.pose([(bone, anime._rot([0, 0, 1], -sign*40))]), {})
                d = np.linalg.norm((moved-rest)[ix], axis=1)
                self.assertGreater(np.median(d[own]), .023, bone)
                self.assertLess(d[m & ~own].max(), .0001, bone)

    def test_seated_shirt_covers_shoulders_and_chest(self):
        # Ray against posed/fitted clothing triangles. Nearest shell vertex
        # distance alone confuses a close sleeve with the chest underneath it.
        pos, n = self.posed, self.normals
        x, y, _ = self.b['pos'].T
        covered = (((abs(x)<.13) & (y>1.05) & (y<1.25)) |
                   ((abs(x)>.087) & (abs(x)<.265) & (y>1.205) & (y<1.322)))
        pr = next(p for p in self.v.prims if p['mat'].startswith('Tops'))
        cloth, cn = self.v.skin(pr, self.pose, {})
        tri = pr['idx'].reshape(-1, 3)
        out = anime._Out('onizaki_body_test')
        out.body_tree, out.body_n = cKDTree(pos), n
        out.cloth_fit(cloth, pr['part'], tri, cn)
        a, b, c = (cloth[tri[:, k]] for k in range(3))
        for axis in range(3):
            ax = [k for k in range(3) if k!=axis]
            cross = lambda u, v: u[..., 0]*v[..., 1] - u[..., 1]*v[..., 0]
            ba, ca = (b-a)[:, ax], (c-a)[:, ax]
            det = cross(ba, ca)
            valid = abs(det)>1.e-12
            for sign in (1, -1):
                points = pos[covered & (sign*n[:, axis]>.6)]
                for i in range(0, len(points), 64):
                    d = points[i:i+64, None]-a
                    u = cross(d[:, :, ax], ca)/np.where(valid, det, 1.)
                    w = cross(ba, d[:, :, ax])/np.where(valid, det, 1.)
                    hit = valid & (u>=0) & (w>=0) & (u+w<=1.)
                    ahead = sign*(u*(b-a)[:, axis] + w*(c-a)[:, axis] - d[:, :, axis])
                    self.assertTrue((hit & (ahead>=-.0005)).any(1).all(), (axis, sign))

    def test_rig_contract(self):
        b, v = self.b, self.v
        for k in ('pos', 'nrm', 'weights', 'uv', 'head_w', 'body_w'):
            self.assertTrue(np.isfinite(b[k]).all(), k)
        np.testing.assert_allclose(np.linalg.norm(b['nrm'], axis=1), 1., atol=1.e-6)
        np.testing.assert_allclose(b['weights'].sum(1), 1., atol=1.e-7)
        self.assertTrue((b['weights'] >= 0).all())
        self.assertTrue((b['joints'] >= 0).all() and (b['joints'] < len(b['skin_joints'])).all())
        np.testing.assert_array_equal(b['part'], rig.prim_parts(v, b))
        node = np.asarray(b['skin_joints'])[b['joints']]
        for key, root in [('head_w', 'head'), ('body_w', 'chest')]:
            np.testing.assert_allclose(b[key], (b['weights']*np.isin(node, v.subtree(v.bones[root]))).sum(1))
        rest, _ = v.skin(b, v.rest, {})
        self.assertLess(np.linalg.norm(rest - b['pos'], axis=1).max(), .0015)


if __name__ == '__main__':
    unittest.main()
