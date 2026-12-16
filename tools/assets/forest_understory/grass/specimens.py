"""Forest grasses in metres. Shared poses for the Blender near and field sheets.

Each specimen is a few offset tillers with a common lay, not a fan of identical
spikes at one point. A minority of inner leaves grow upright through the skirt.
"""
from math import cos, pi, radians, sin
from random import Random
from typing import NamedTuple


class Habit(NamedTuple):
    label: str
    height: float
    reach: float
    width: float
    lay: int       # direction of the tuft's prevailing lean, in degrees
    fan: int       # how far the tillers spread on either side of the lay
    count: int
    dry: float


TALL = (
    Habit('Soft hairgrass / hanging lip', .32, .26, .009, 24, 86, 16, .18),
    Habit('Bentgrass / combed bank', .35, .25, .011, 68, 62, 15, .25),
    Habit('Wood sedge / split tussock', .38, .26, .013, -35, 119, 16, .12),
    Habit('Shade fescue / upright heart', .34, .17, .009, 142, 108, 15, .08),
    Habit('Dry verge / swept skirt', .30, .29, .010, -90, 78, 16, .36),
)
LOW = (
    Habit('Woodrush / flattened drifts', .19, .22, .010, 12, 81, 14, .12),
    Habit('Fine fescue / under the pines', .16, .17, .008, -42, 119, 15, .18),
    Habit('Low sedge / parted ranks', .20, .23, .012, 115, 97, 15, .14),
    Habit('Soft bent / trailing bank', .18, .22, .009, -98, 70, 14, .20),
    Habit('Litter sedge / bronze ends', .18, .19, .010, 154, 100, 15, .30),
)
# Display sRGB: root, middle, tip. The engine multiplies these by the forest's
# instance tint, then shades the sRGB-squared colours in the opaque blade pass.
PAINT = (
    ((51, 57, 34), (103, 117, 67), (143, 151, 95)),
    ((49, 58, 38), (94, 114, 72), (132, 146, 99)),
    ((58, 62, 39), (116, 125, 76), (153, 157, 102)),
    ((61, 58, 37), (123, 121, 78), (164, 151, 102)),  # cured outer growth
)


def blades(habit, idx, low, far):
    """Yield (paired stations + a tip, per-blade phase), omitting secondary shoots at distance."""
    seed = 73589 + idx*1009 + 2711*low
    rng = Random(seed)
    tillers = []
    for j in range(4):
        angle = radians(habit.lay) + j*2.4 + rng.uniform(-.26,.26)
        radius = rng.uniform(.021,.073)
        tillers.append((radius*cos(angle), radius*sin(angle), radians(habit.lay + (-1,1,-.45,.55)[j]*habit.fan*.55)))
    landmarks = (0, 3, 6, 8, 13)
    for j in range(habit.count):
        if far and j not in landmarks:
            continue
        r = Random(seed + 1543*(j+1))  # exact same leaf when the others are omitted
        fx, fy, lay = tillers[j % 4]
        fx += r.uniform(-.021,.021); fy += r.uniform(-.021,.021)
        upright = j in (0, 4, 9)
        a = lay + radians(r.uniform(-habit.fan*.67, habit.fan*.67)) + (pi if j%7==5 else 0.)
        H = habit.height * (r.uniform(.96,1.11) if upright else r.uniform(.53,.98))
        reach = habit.reach * (r.uniform(.32,.62) if upright else r.uniform(.72,1.13))
        peak = r.uniform(.78,.94) if upright else r.uniform(.60,.80)
        twist, hook = r.uniform(-1.1,1.1), reach*r.uniform(-.32,.32)
        roll = r.uniform(-.60,.60)
        width = habit.width*r.uniform(.84,1.15)*(1.23 if far else 1.)
        paint = PAINT[3 if not upright and r.random()<habit.dry else r.randrange(3)]
        value, flex = r.uniform(.90,1.04), min(.86, H*2.2)
        phase = -1.0-r.random()  # UV.y: same phase on BOTH edges, and at both LODs
        if far:
            stations = (0., .40, .77) if j==0 else (0., .57)
        else:
            stations = ((0., .26, .52, .78) if j in (0,3,6) else
                        (0., .39, .73) if j in (1,4,8,13) else (0., .56))
        verts = []
        for t in (*stations, 1.):
            u = reach*t*(.13+.87*t)
            v = hook*t*t*(1.50-.50*t)
            x, y = fx+cos(a)*u-sin(a)*v, fy+sin(a)*u+cos(a)*v
            z = H*(1-(1-t/peak)**2) - .002*(1-t)
            # Narrow at the sheath, fullest low on the blade; long, fine point.
            half = .5*width*(.67+.33*sin(pi*min(t/.62,1.)))*(1-t**1.55)
            theta = a+twist*t
            bank = roll*sin(t*pi*.83)
            k = min(t/.55, 1.) if t<.55 else (t-.55)/.45
            lo, hi = (paint[0],paint[1]) if t<.55 else (paint[1],paint[2])
            for side in ((0,) if t==1. else (-1,1)):
                w = half*side
                xyz = (x-sin(theta)*w*cos(bank), y+cos(theta)*w*cos(bank), z+w*sin(bank))
                col = tuple(round((b+(e-b)*k)*value*(1+.035*side)) for b,e in zip(lo,hi))
                normal = (.16*cos(theta)-side*.06*sin(theta), .16*sin(theta)+side*.06*cos(theta), 1.)
                verts.append((xyz,col,normal,flex*t**1.65))
        yield verts, phase
