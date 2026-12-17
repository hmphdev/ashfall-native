"""Seat authored VRM cloth on nearby, like-facing triangles of the posed skin (metres)."""
import numpy as np
from scipy.spatial import cKDTree


def _unit(v):
    return v / np.maximum(np.linalg.norm(v, axis=1, keepdims=True), 1e-20)


def _dot(a, b):
    return np.einsum('ij,ij->i', a, b)


def _faces(p, tri):
    return np.cross(p[tri[:, 1]] - p[tri[:, 0]], p[tri[:, 2]] - p[tri[:, 0]])


class SkinSurface:
    def __init__(self, p, n, tri, parts):
        a, b, c = p[tri].transpose(1, 0, 2)
        self.a, self.ab, self.ac = a, b - a, c - a
        normal = _unit(np.cross(self.ab, self.ac))
        self.normal = np.where((_dot(normal, n[tri].sum(1)) < 0)[:, None], -normal, normal)
        self.parts = parts[tri]
        center = (a + b + c) / 3
        self.tree = cKDTree(center)
        self.radius = np.linalg.norm(p[tri] - center[:, None], axis=2).max(1)

    def gap(self, p, n, part, reach=.055, inside=.010):
        """Signed distance along the cloth normal; NaN across a hole, glancing/back face or wrong limb.
        The centroid tree only culls candidates; even a hit in the middle of a large face is exact."""
        gap = np.full(len(p), np.inf)
        for start in range(0, len(p), 256):
            rows = self.tree.query_ball_point(p[start:start + 256], reach + self.radius.max())
            v = np.repeat(np.arange(start, start + len(rows)), [len(row) for row in rows])
            if not len(v):
                continue
            f = np.concatenate(rows).astype(np.intp)
            axis = n[v]
            align = _dot(axis, self.normal[f])
            ok = (align > .45) & (self.parts[f] == part[v, None]).any(1)
            v, f, axis = v[ok], f[ok], axis[ok]
            # Moller-Trumbore on the short segment p - t*n. Slightly negative t is
            # real penetration: lift the fabric towards daylight, not further into skin.
            ab, ac = self.ab[f], self.ac[f]
            h = np.cross(-axis, ac)
            det = _dot(ab, h)
            s = p[v] - self.a[f]
            q = np.cross(s, ab)
            inv = 1 / np.where(abs(det) > 1e-14, det, np.inf)
            u, w, t = _dot(s, h) * inv, _dot(-axis, q) * inv, _dot(ac, q) * inv
            ok = (inv != 0) & (u >= -1e-8) & (w >= -1e-8) & (u + w <= 1 + 1e-8) & (t >= -inside) & (t < reach)
            np.minimum.at(gap, v[ok], t[ok])
        gap[~np.isfinite(gap)] = np.nan
        return gap


def seat(p, n, tri, part, pull, skin):
    """Change positions and transport split shading normals in place, without welding the output.
    A coincident UV split moves as one; a hard crease or actual cut edge stays pinned."""
    if not len(tri):
        return
    used = np.unique(tri)
    _, first, inv = np.unique(p[used].round(6), axis=0, return_index=True, return_inverse=True)
    inv = inv.ravel()
    ids = used[first]
    welded = inv[np.searchsorted(used, tri)]
    edges = np.sort(np.vstack([welded[:, [0, 1]], welded[:, [1, 2]], welded[:, [2, 0]]]), axis=1)
    edges, count = np.unique(edges, axis=0, return_counts=True)
    fixed = np.zeros(len(ids), bool)
    fixed[edges[count != 2]] = True
    fixed[inv[(_dot(n[used], n[ids][inv]) < .94) | (part[used] != part[ids][inv])]] = True
    active = np.flatnonzero((pull[ids] > 0) & ~fixed)
    gap = skin.gap(p[ids[active]], n[ids[active]], part[ids[active]])
    active, gap = active[np.isfinite(gap)], gap[np.isfinite(gap)]
    if not len(active):
        return
    # Keep 5 mm loft plus some of the authored ease. Release at large gaps: don't
    # force a flared panel into contact. A small outward correction is allowed inside.
    t = np.clip((gap - .028) / (.055 - .028), 0, 1)
    travel = np.clip((gap - .005) * pull[ids[active]] * (1 - t*t*(3 - 2*t)), -.014, .018)
    delta = np.zeros_like(p[ids]); delta[active] = -travel[:, None] * n[ids[active]]
    before = p[used].copy()
    ix = np.searchsorted(used, tri)
    f0 = _faces(before, ix)
    s0 = _dot(f0, n[tri].sum(1))
    # Turn the artist's normal by the change of tangent plane, rather than replacing
    # it with a faceted normal. Accumulate over split UVs for consistent cel shading.
    def field(f):
        total = np.zeros_like(delta)
        for corner in welded.T:
            np.add.at(total, corner, np.where((s0 < 0)[:, None], -f, f))
        return _unit(total)

    a = field(f0)
    for attempt in range(9):
        after = before + delta[inv]
        f1 = _faces(after, ix)
        b = field(f1)
        axis = np.cross(a, b)[inv]
        turn = np.cross(axis, n[used])
        normals = _unit(n[used] + turn + np.cross(axis, turn) / np.maximum(1 + _dot(a, b)[inv, None], 1e-6))
        bad = (_dot(f0, f1) < .32 * _dot(f0, f0)) | (s0 * _dot(f1, normals[ix].sum(1)) < 0)
        if not bad.any():
            p[used], n[used] = after, normals
            return
        # A bad face can depend on its one-ring for shading. Back off locally; on
        # a pathological island leave the original shell intact, never rewind it.
        adjacent = np.isin(welded, welded[bad]).any(1)
        delta[np.unique(welded[adjacent])] *= .5 if attempt < 5 else 0
