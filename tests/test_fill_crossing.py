"""An outline crossing itself fills as it is, not up to a straight line between its ends: two lines of a thin shape bent
across each other (a mouth's closed lip line under a mesh) filled a wedge as big as the mouth, flickering as they crossed.
A background run draws nothing, so this reads the area the fill's triangles cover (oanim.wm.fill_covers). In a window: a
see-through fill whose outline winds round some place twice is no darker there.

Run with:  OpenAnimate --background --python tests/test_fill_crossing.py (and in a window, over remote control)
"""

import math

import oanim
from oanim import _oanim

covers = oanim.wm.fill_covers


def close(a, b, eps=1e-3):
    return abs(a - b) < eps


# Outlines that don't cross fill as ever.
assert close(covers([(0, 0), (2, 0), (2, 2), (0, 2)]), 4.0)
assert close(covers([(0, 2), (2, 2), (2, 0), (0, 0)]), 4.0), "either way round"
assert close(covers([(0, 0), (2, 0), (2, 1), (1, 1), (1, 2), (0, 2)]), 3.0), "with a notch in it"
assert close(covers([(0, 0), (1, 0), (2, 0)]), 0.0), "with no area"

# A figure of eight: both its loops, nothing else.
assert close(covers([(0, 0), (2, 2), (2, 0), (0, 2)]), 2.0), covers([(0, 0), (2, 2), (2, 0), (0, 2)])

# Two lines from corner to corner, a hair apart, arched together and crossing in the middle, as a thin shape's are when a
# mesh bends it. Earcut alone filled this about 80 times too much (0.02).
N, GAP = 24, 0.0002
arch = [0.3 * math.sin(math.pi * i / N) for i in range(N + 1)]
apart = [GAP * math.sin(2.0 * math.pi * i / N) for i in range(N + 1)]
outline = ([(i / N, arch[i] + apart[i]) for i in range(N + 1)] +
           [(i / N, arch[i] - apart[i]) for i in range(N - 1, 0, -1)])
between = sum(2.0 * abs(d) / N for d in apart)
assert close(covers(outline), between, 0.05 * between), ("filled far past the shape", covers(outline), between)

# --- See-through, drawn: one evenness all over (a loop inside a loop wound the same way; an outline crossing itself often)
W, H, ZOOM = 480, 360, 100.0
if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
    print("crossing fills: no GL, the pictures skipped")
else:
    twice = [((1 + 2 * math.cos(t)) * math.cos(t) * .5 - .5, (1 + 2 * math.cos(t)) * math.sin(t) * .5)
             for t in (2 * math.pi * i / 40 for i in range(40))]
    star = [(1.2 * math.sin(4 * math.pi * i / 5), 1.2 * math.cos(4 * math.pi * i / 5)) for i in range(5)]
    ops, layers = oanim.ops, oanim.data.layers
    for name, points, middle in (("a loop in a loop", twice, (0.0, 0.0)), ("a star", star, (0.0, 0.0)),
                                 ("a square", [(-1, -1), (1, -1), (1, 1), (-1, 1)], (0.0, 0.0))):
        assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
        assert ops.layer.new() == {"FINISHED"}
        art = layers.active
        art.add_curve(points, closed=True, fill=True)
        art.set_shape_style(0, fill=(0.2, 0.4, 0.8, 0.4), has_outline=False)
        for how in ({}, {"solid": True}, {"final": True}):
            shot, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, touch=True, **how)
            at = lambda x, y: tuple(shot[(int(H / 2 + y * ZOOM) * W + int(W / 2 + x * ZOOM)) * 4:][:4])
            page, there = at(-2.2, -1.7), at(*middle)
            tones = {}
            for i in range(0, len(shot), 4):
                tones[shot[i:i + 4]] = tones.get(shot[i:i + 4], 0) + 1
            wide = [tuple(t) for t, n in tones.items() if n > 300]
            assert there != page and sorted(wide) == sorted([page, there]), (name, how, "tones", wide)
print("crossing fills: all good")
