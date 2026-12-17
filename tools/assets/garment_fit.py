"""Offline tailoring helpers. Fit an outer layer to the *worn* body, not to its bones or hair."""
import numpy as np

import rig


class WornSurface:
    def __init__(self, pieces):
        # Use only triangles that actually draw. Loose straps deleted from the Seed tunic,
        # hair cards, and hands hanging next to a waist aren't support for another garment.
        triangles = []
        excluded = [v for k, v in rig.PART.items() if k.startswith(('forearm', 'hand', 'foot', 'shin'))]
        for p, idx, part in pieces:
            tri = np.asarray(idx).reshape(-1, 3)
            triangles.append(p[tri[~np.isin(part, excluded)[tri].any(1)]])
        a, b, c = np.concatenate(triangles).transpose(1, 0, 2)
        self.a, self.e1, self.e2 = a, b - a, c - a
        self.lo, self.hi = np.minimum(np.minimum(a, b), c), np.maximum(np.maximum(a, b), c)
        # A belt buckle or a sleeve ridge can sit entirely *between* two garment rows.
        # Keep triangle corners and interior samples to check for these after cutting the grid.
        self.samples = np.concatenate([a, b, c, (a + b) / 2, (a + c) / 2, (b + c) / 2, (a + b + c) / 3])

    def reach(self, origin, direction, limit, fallback):
        """Outermost hit along a unit ray segment. On an opening, keep the authored cut."""
        origin, direction = np.asarray(origin), np.asarray(direction)
        end = origin + direction * limit
        mask = ((self.hi >= np.minimum(origin, end) - 1e-8) & (self.lo <= np.maximum(origin, end) + 1e-8)).all(1)
        e1, e2 = self.e1[mask], self.e2[mask]
        h = np.cross(direction, e2)
        det = (e1 * h).sum(1)
        inv = np.divide(1., det, out=np.zeros_like(det), where=np.abs(det) > 1e-12)
        s = origin - self.a[mask]
        u = inv * (s * h).sum(1)
        q = np.cross(s, e1)
        v = inv * (direction * q).sum(1)
        t = inv * (e2 * q).sum(1)
        hits = t[(t > 0) & (t <= limit) & (u >= -1e-7) & (v >= -1e-7) & (u + v <= 1.0000001)]
        return hits.max() if len(hits) else fallback

    def clear_panel(self, grid, center, sign=0, clearance=.004):
        """Lift just the grid triangles crossed by the underlayer. For front/back pieces
        test in (x,y); for an open cape test in (azimuth,y). Preserve the tangential cut."""
        from scipy.spatial import cKDTree

        def project(p):
            d = p - center
            if sign:
                return d[..., :2], sign * d[..., 2]
            a = np.arctan2(d[..., 0], d[..., 2]) % (2 * np.pi)
            return np.stack((a * .15, d[..., 1]), -1), np.hypot(d[..., 0], d[..., 2])

        grid = np.asarray(grid)
        uv, depth = project(grid)
        xy, skin = project(self.samples)
        mask = ((xy >= uv.min(axis=(0, 1))) & (xy <= uv.max(axis=(0, 1)))).all(1)
        xy, skin = xy[mask], skin[mask]
        tree = cKDTree(xy)
        lift = np.zeros(grid.shape[:2])
        ii, jj = np.indices((grid.shape[0] - 1, grid.shape[1] - 1)).reshape(2, -1)
        for di, dj in (([0, 0, 1], [0, 1, 0]), ([0, 1, 1], [1, 1, 0])):
            rows, cols = ii[:, None] + di, jj[:, None] + dj
            corners = uv[rows, cols]
            centers = corners.mean(1)
            radii = np.linalg.norm(corners - centers[:, None], axis=2).max(1) + 1e-8
            candidates = tree.query_ball_point(centers, radii)
            for r, c, tri, hits in zip(rows, cols, corners, candidates):
                if not hits:
                    continue
                ab, ac = tri[1:] - tri[0]
                det = ab[0] * ac[1] - ab[1] * ac[0]
                if abs(det) < 1e-12:
                    continue
                x, y = (xy[hits] - tri[0]).T
                u, v = (x * ac[1] - y * ac[0]) / det, (ab[0] * y - ab[1] * x) / det
                inside = (u >= -1e-7) & (v >= -1e-7) & (u + v <= 1.0000001)
                if inside.any():
                    a, b, d = depth[r, c]
                    face = a + (b - a) * u + (d - a) * v
                    push = (skin[hits] - face)[inside].max() + clearance
                    lift[r, c] = np.maximum(lift[r, c], push)
        # Ease the correction into the next row rather than stamping a hard ridge around a buckle.
        from scipy.ndimage import maximum_filter
        lift = np.maximum(lift, .5 * maximum_filter(lift, size=3))
        if sign:
            grid[..., 2] += sign * lift
        else:
            for k in (0, 2):
                grid[..., k] += (grid[..., k] - center[k]) * lift / np.maximum(depth, 1e-8)
        return grid

    def radial(self, center, angles, ys, limit, fallback):
        dirs = np.stack([np.sin(angles), np.zeros_like(angles), np.cos(angles)], 1)
        return np.array([self.reach((center[0], y, center[2]), d, limit, r)
                         for d, y, r in zip(dirs, np.broadcast_to(ys, angles.shape),
                                            np.broadcast_to(fallback, angles.shape))])


def smoothstep(x):
    x = np.clip(x, 0, 1)
    return x * x * (3 - 2 * x)


def grid_normals(grid, loop=False):
    """Outward normals for top-to-bottom rows running around +Z toward +X (or left to right).
    A loop has a duplicate last column for UVs: both copies must have the same normal."""
    p = grid[:, :-1] if loop else grid
    across = np.roll(p, -1, axis=1) - np.roll(p, 1, axis=1) if loop else np.gradient(p, axis=1)
    n = np.cross(np.gradient(p, axis=0), across)
    n /= np.maximum(np.linalg.norm(n, axis=2, keepdims=True), 1e-12)
    return np.concatenate((n, n[:, :1]), axis=1) if loop else n
