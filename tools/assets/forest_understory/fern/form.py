"""Frond drawing coordinates shared by the engraver and the ribbon UVs.
One vertical lane per leaf, first image row = engine V0 = blade tip.
"""
from math import pi, sin

SIZE = 512
LANE = SIZE // 2
ROOT = 505
SPAN = 499
# Cross-sections from heel to tip: eight indexed vertices per frond.
STATIONS = (0.0, .30, .67, 1.0)
SLEEVE = (13., 124., 106., 14.)  # in lane texels, not metres


def axis(t, lane):
    bend = 1 if lane == 0 else -1
    return LANE * (lane + .5) + bend * (2.3 * sin(2*pi*t) + 1.8 * sin(pi*t))


def half_uv(t):
    # The mesh's UV boundary is piecewise linear, NOT an enclosing rectangle.
    for i, stop in enumerate(STATIONS[1:]):
        if t <= stop:
            f = (t - STATIONS[i]) / (stop - STATIONS[i])
            return (1-f) * SLEEVE[i] + f * SLEEVE[i+1]
    return SLEEVE[-1]


def row(t):
    return ROOT - SPAN*t


def point(t, offset, lane):
    return axis(t, lane) + offset, row(t)
