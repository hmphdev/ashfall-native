"""Far (distant-LOD) meshes for the existing procedural rock and bush families.

Step 2 of docs/HANDOFF_WORLD_FILL.md: world.cpp drops every family that has no far mesh in
chunks past ~80 m. This module adds boulder_far_, rock_set_far_ and bush_far_ so those
families stop vanishing. Every mesh is well under 300 triangles and reuses texture layers
already in textures.pak ("boulder", "rock_set", "anime_leaf_clump" — verified from the pak),
so build() returns no new layers.

Conventions (docs/STYLE_GUIDE.md): metres, +Y up, standing on the origin, rough = 1 (matte),
rocks get the ink outline (nw = 127) and wind = 0; bushes are outline-less cutout foliage
with away-from-centre normals plus an up bias, and a wind byte rising with height.
"""
import math

import numpy as np

import common

_UP = np.array([0.0, 1.0, 0.0])

_T = (1 + 5 ** 0.5) / 2
_BASE_V = [(-1, _T, 0), (1, _T, 0), (-1, -_T, 0), (1, -_T, 0), (0, -1, _T), (0, 1, _T),
           (0, -1, -_T), (0, 1, -_T), (_T, 0, -1), (_T, 0, 1), (-_T, 0, -1), (-_T, 0, 1)]
_BASE_F = [(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9), (5, 11, 4),
           (11, 10, 2), (10, 7, 6), (7, 1, 8), (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8),
           (3, 8, 9), (4, 9, 5), (2, 4, 11), (6, 2, 10), (8, 6, 7), (9, 8, 1)]


def _unit(v):
    v = np.asarray(v, np.float64)
    n = np.linalg.norm(v, axis=-1, keepdims=True)
    return np.where(n > 1e-9, v / np.maximum(n, 1e-9), np.broadcast_to(_UP, np.shape(v)))


def icosphere(detail=0):
    """(unit verts (N,3), faces (M,3)): detail 0 = 12 verts / 20 tris, 1 = 42 verts / 80 tris."""
    verts = [np.array(v, np.float64) / math.sqrt(1 + _T * _T) for v in _BASE_V]
    faces = list(_BASE_F)
    for _ in range(detail):
        mid = {}

        def edge(a, b):
            key = (min(a, b), max(a, b))
            if key not in mid:
                mid[key] = len(verts)
                verts.append(_unit((verts[a] + verts[b]) / 2))
            return mid[key]

        nxt = []
        for a, b, c in faces:
            ab, bc, ca = edge(a, b), edge(b, c), edge(c, a)
            nxt += [(a, ab, ca), (ab, b, bc), (ca, bc, c), (ab, bc, ca)]
        faces = nxt
    return np.array(verts), np.array(faces, np.int64)


# ---------------------------------------------------------------- rocks

def _add_rock(m, seed, centre, r, squash, layer):
    """One faceted rock: detail-1 icosphere (80 tris), radially jittered and spun by a
    deterministic seed, flat per-face normals, UVs mapped into the solid texture middle."""
    rng = np.random.default_rng(seed)
    V, F = icosphere(detail=1)
    yaw = rng.uniform(0, 2 * math.pi)
    cs, sn = math.cos(yaw), math.sin(yaw)
    R = np.array([[cs, 0.0, sn], [0.0, 1.0, 0.0], [-sn, 0.0, cs]])
    V = V @ R.T
    V = V * rng.normal(1.0, 0.07, len(V))[:, None]
    P = V * (np.asarray(squash, np.float64) * r) + np.asarray(centre, np.float64)
    P[:, 1] -= P[:, 1].min()  # sit on the ground
    tris = P[F]
    n = np.cross(tris[:, 1] - tris[:, 0], tris[:, 2] - tris[:, 0])
    n = _unit(n)
    outward = tris.mean(1) - P.mean(0)  # flip any face whose normal ended up inward
    n = np.where((n * outward).sum(1)[:, None] < 0, -n, n)
    pos = tris.reshape(-1, 3)
    nrm = np.repeat(n, 3, axis=0)
    rel = pos - P.mean(0)  # planar UVs around the rock's centre
    uv = np.column_stack([0.5 + rel[:, 0] * 0.3 / max(r, 1e-6),
                          0.5 - rel[:, 1] * 0.3 / max(r, 1e-6)])
    m.add(pos, nrm, uv, np.arange(len(pos)), layer, rough=1.0, wind=0.0, outline=1.0)


def boulder_far(name, seed):
    """One ~1.2 m faceted rock, bbox matched to the near boulder (x +/-0.6, y 0..1.0, z +/-0.9)
    so the lod-boundary slope test accepts the same spots."""
    m = common.Mesh(name)
    _add_rock(m, seed, (0.0, 0.0, 0.0), 0.62, (1.0, 0.75, 1.45), "boulder")
    return m


def rock_set_far(name, seed, layout):
    """2-3 rocks at small offsets; each entry is (x, z, radius, squash)."""
    m = common.Mesh(name)
    for k, (x, z, r, squash) in enumerate(layout):
        _add_rock(m, seed * 101 + k, (x, 0.0, z), r, squash, "rock_set")
    return m


# ---------------------------------------------------------------- bushes

def bush_far(name, seed):
    """A squat leaf mass ~1.4 m wide, ~1.0 m tall: one 20-tri squashed icosphere plus two
    crossed full-UV leaf cards, with bush()-style normals and wind."""
    rng = np.random.default_rng(seed)
    m = common.Mesh(name)
    r = 0.7
    C = np.array([0.0, r * 0.75, 0.0])  # squashed sphere spans y 0..1.05

    V, F = icosphere(detail=0)
    P = C + V * (r * np.array([1.0, 0.75, 1.0]))

    def leaf_normals(p):
        return _unit(_unit(p - C) + _UP * 0.1)

    def leaf_wind(p):
        return 0.08 + 0.4 * np.clip(p[:, 1] / 1.2, 0.0, 1.0)

    def leaf_shade(p):
        return 0.82 + 0.18 * np.clip(p[:, 1] / 1.05, 0.0, 1.0)

    uv = np.column_stack([0.5 + V[:, 0] * 0.16, 0.5 - V[:, 1] * 0.16])
    m.add(P, leaf_normals(P), uv, F.reshape(-1), "anime_leaf_clump",
          color=np.repeat(leaf_shade(P)[:, None], 3, 1),
          rough=1.0, wind=leaf_wind(P), outline=0.0)

    yaw = rng.uniform(0, math.pi)  # spin the crossed pair per variant
    cs, sn = math.cos(yaw), math.sin(yaw)
    half, y0, y1 = 0.68, 0.12, 1.06
    for axis in (np.array([1.0, 0.0, 0.0]), np.array([0.0, 0.0, 1.0])):
        right = axis @ np.array([[cs, 0.0, sn], [0.0, 1.0, 0.0], [-sn, 0.0, cs]]).T
        pos = np.array([-right * half + [0, y0, 0], right * half + [0, y0, 0],
                        -right * half + [0, y1, 0], right * half + [0, y1, 0]])
        uv = np.array([(0.0, 1.0), (1.0, 1.0), (0.0, 0.0), (1.0, 0.0)])  # v = 0 at the top
        m.add(pos, leaf_normals(pos), uv, np.array([0, 1, 3, 0, 3, 2]), "anime_leaf_clump",
              color=np.repeat(leaf_shade(pos)[:, None], 3, 1),
              rough=1.0, wind=leaf_wind(pos), outline=0.0)
    return m


# ---------------------------------------------------------------- build

def build():
    """(meshes, layers): far meshes for boulder / rock_set / bush; layers = [] (no new ones)."""
    meshes = [
        boulder_far("boulder_far_0", 11),
        # footprints stay inside the near family's 0.60..1.10 half-extent range
        rock_set_far("rock_set_far_0", 21,
                     [(-0.45, -0.25, 0.52, (1.0, 0.75, 0.9)),
                      (0.42, 0.30, 0.42, (1.0, 0.80, 0.95)),
                      (0.04, -0.52, 0.36, (1.05, 0.70, 1.0))]),
        rock_set_far("rock_set_far_1", 22,
                     [(0.42, 0.22, 0.52, (1.0, 0.75, 0.9)),
                      (-0.45, -0.30, 0.44, (1.05, 0.85, 0.95))]),
        bush_far("bush_far_0", 31),
        bush_far("bush_far_1", 32),
    ]
    for m in meshes:
        assert m.tris() <= 300, (m.name, m.tris())
        if m.name.startswith("rock_set"):
            assert m.tris() <= 250, (m.name, m.tris())
    return meshes, []


def main():
    meshes, layers = build()
    assert layers == []
    for m in meshes:
        lo = np.min([v["p"].min(0) for v, _ in m.parts], 0)
        hi = np.max([v["p"].max(0) for v, _ in m.parts], 0)
        print(f"mesh {m.name}: tris={m.tris()}"
              f" bbox=({lo[0]:.2f},{lo[1]:.2f},{lo[2]:.2f})..({hi[0]:.2f},{hi[1]:.2f},{hi[2]:.2f})")
        for v, _ in m.parts:
            print(f"  layer={m.layers[int(v['layer'][0])]} verts={len(v)}"
                  f" nw={sorted(set(v['n'][:, 3].tolist()))}"
                  f" wind=({v['wind'].min() / 255:.2f},{v['wind'].max() / 255:.2f})"
                  f" rough={sorted(set(v['rough'].tolist()))}")


if __name__ == "__main__":
    main()
