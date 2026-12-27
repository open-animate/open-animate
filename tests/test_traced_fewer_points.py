"""A slow pen's samples lie much closer together than its line needs points: runs of them become one curve each
(knots_thinned in gpu/traced_stroke.cc) where the line stays within a small part of a screen pixel of where it was and the
pen's pressure along it is kept. Continuous Spraying, which lays a stamp for each of the pen's reports, keeps them all, so
its line is what the others are held to here.

Run with:  OpenAnimate --background --python tests/test_traced_fewer_points.py
"""

import math

import oanim

wm, ops = oanim.wm, oanim.ops
# How far the line may move (screen pixels), a little over what the engine allows between the places it looks at.
AWAY = 0.1


def draw(samples, zoom=1.0, spray=0, settings=()):
    """The stroke's points in screen pixels: (place, the handle in, the handle out, pressure) each."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    ps = 2.0 / doc.height / zoom
    ops.draw.preset_load(name="Ink")
    wm.set_draw(line_width=3.0 * ps, weld=False, fill=False, trim=False)
    base = {"dynamics": "{}", "stabilizeWindow": 0, "stabilizeSettle": 0, "stabilizeBySpeed": 0, "sharpenCorners": 0,
            "postCorrection": 0, "taperOn": 0, "fadeOn": 0, "continuousSpray": spray}
    base.update(settings)
    for k, v in base.items():
        assert ops.brush.setting_set(setting=k, value=str(v), target="TOOL") == {"FINISHED"}, k
    rows = ";".join("%r,%r,%r,%r" % (x * ps, y * ps, p, t) for x, y, p, t in samples)
    assert ops.draw.stroke(samples=rows, pixel=ps, live="0") == {"FINISHED"}
    layer = oanim.data.layers.active
    assert layer.shape_count == 1
    scaled = lambda v: (v[0] / ps, v[1] / ps)
    return [(scaled(layer.points[i]), scaled(h[1]), scaled(h[2]))
            for i, h in zip(layer.curve_points(0), layer.curve_handles(0))]


def dense(knots, steps=24):
    out = []
    for a, b in zip(knots, knots[1:]):
        c = (a[0], a[2], b[1], b[0])
        for n in range(steps):
            t = n / steps
            s = 1.0 - t
            w = (s * s * s, 3 * s * s * t, 3 * s * t * t, t * t * t)
            out.append(tuple(sum(w[i] * c[i][k] for i in range(4)) for k in (0, 1)))
    return out + [knots[-1][0]]


def furthest(places, line):
    """The furthest any of `places` is from `line`'s straight steps."""
    worst = 0.0
    for x, y in places:
        best = 1e9
        for (ax, ay), (bx, by) in zip(line, line[1:]):
            dx, dy = bx - ax, by - ay
            l2 = dx * dx + dy * dy
            t = min(max(((x - ax) * dx + (y - ay) * dy) / l2, 0.0), 1.0) if l2 > 0.0 else 0.0
            best = min(best, math.hypot(ax + t * dx - x, ay + t * dy - y))
        worst = max(worst, best)
    return worst


def circle(radius, count, gap=0.005, pressure=lambda u: 0.7):
    return [(radius * math.cos(2 * math.pi * i / count), radius * math.sin(2 * math.pi * i / count),
             pressure(i / count), gap * i) for i in range(count + 1)]


def held(name, samples, share, **how):
    """The line kept to within AWAY of the one with every point, both ways, with at most `share` of its points."""
    every, few = draw(samples, spray=1, **how), draw(samples, **how)
    assert len(every) > 0.9 * len(samples), (name, "Continuous Spraying keeps a point a report", len(every))
    assert len(few) <= share * len(every), (name, len(few), "points of", len(every))
    a, b = dense(every, 4), dense(few)
    off = max(furthest(a[::3], b), furthest(b[::5], a))
    assert off < AWAY, (name, "moved", off)
    assert math.dist(few[0][0], every[0][0]) < 1e-3 and math.dist(few[-1][0], every[-1][0]) < 1e-3, (name, "ends")
    print("%-22s %d points of %d, moved %.3f px at most" % (name, len(few), len(every), off))
    return every, few


slow = circle(60.0, 300)
held("a slow circle", slow, 0.25)
held("zoomed in", slow, 0.25, zoom=16.0)
held("stabilized", slow, 0.25, settings={"stabilizeWindow": 15})
wave = [(0.8 * i, 12.0 * math.sin(0.06 * i), 0.7, 0.005 * i) for i in range(300)]
held("a slow wave", wave, 0.25)

# A fast pen's samples are what its line needs: few to leave out, and the line is held to all the same.
held("a fast circle", circle(80.0, 24), 1.0)

# A pressure that swells and falls quickly keeps the points it needs; one that rises evenly needs few.
swell = circle(60.0, 300, pressure=lambda u: 0.5 + 0.4 * math.sin(40.0 * u))
even = circle(60.0, 300, pressure=lambda u: 0.2 + 0.6 * u)
_, swelling = held("a pressure that swells", swell, 0.6)
_, rising = held("a pressure that rises", even, 0.3)
assert len(swelling) > 1.5 * len(rising), (len(swelling), len(rising))

# Points already behind the pen stay where they are as the line goes on.
whole = draw(slow)
part = draw(slow[:200])
same = 0
for a, b in zip(part, whole):
    if math.dist(a[0], b[0]) > 1e-3:
        break
    same += 1
assert same >= len(part) - 8, ("points moved behind the pen", same, len(part))

print("test_traced_fewer_points OK")
