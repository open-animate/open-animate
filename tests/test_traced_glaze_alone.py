"""A Traced line's glaze never takes a pixel down: a stamp moves the line toward its cap only where the line is fainter
than that (raster_traced.cc's paint_stamp). The GPU's glaze blend takes every stamp toward its cap, so the renderer
lays on their own, reading the line so far, the stamps whose cap is under that of an earlier stamp they overlap
(scene_renderer.cc's glaze_stamps_alone and Draw::glaze_exact): an end fading out by pressure, or a fainter part of a
line crossing a stronger one. Background runs have no GL, so this checks the choice; the shader was checked against
the CPU painter by a render of a private test drawing's lines. Where the GPU has the fragment shader interlock, all the
stamps go in one draw (Program::BrushOrdered), checked against these runs in a private copy by
tools/render_check/glaze_check.py; here, only that the switch is there and finds no GPU.

Run with:  OpenAnimate --background --python tests/test_traced_glaze_alone.py
"""

import math
import random

import _oanim


def along(caps, step=2.0, half=5.0, y=0.0, x0=0.0):
    return [(x0 + i * step, y, half, c) for i, c in enumerate(caps)]


# Even or rising caps: the blend is exact, nothing laid alone.
assert _oanim.glaze_stamps_alone(along([0.5] * 20)) == []
assert _oanim.glaze_stamps_alone(along([0.1 + 0.02 * i for i in range(20)])) == []

# An end fading out: every stamp whose cap falls under one before it that it overlaps.
fade = along([0.5] * 10 + [0.5 - 0.04 * i for i in range(1, 11)])
alone = _oanim.glaze_stamps_alone(fade)
assert alone == [False] * 10 + [True] * 10, alone

# A fainter stamp far from the stronger ones is laid with the rest.
far = along([0.5] * 5) + [(500.0, 0.0, 5.0, 0.2)]
assert _oanim.glaze_stamps_alone(far) == [], _oanim.glaze_stamps_alone(far)

# A line crossing itself: across at 0.5, then back down through it at 0.3. Only the stamps over the first pass.
across = along([0.5] * 30, step=2.0)
down = [(30.0, 40.0 - 4.0 * i, 3.0, 0.3) for i in range(21)]
alone = _oanim.glaze_stamps_alone(across + down)
# (Stamps overlap where their squares' corner circles do.)
over = [abs(y) < (5.0 + 3.0) * math.sqrt(2.0) for (_, y, _, _) in down]
assert alone == [False] * 30 + over, alone
assert any(over) and not all(over)

# Long lines of many stamps, as Watery ink's (Opacity Jitter: most fainter than one before): the same choice as
# comparing each stamp with every one before it (found through a grid of squares, since that took hundreds of
# milliseconds a redraw), stamps of every size, some far bigger than the rest, crossing back over themselves.
rng = random.Random(7)


def alone_by_hand(stamps):
    eps = 1.0 / 4096.0
    out, most = [], -1.0
    for k, (x, y, h, cap) in enumerate(stamps):
        maybe = cap < most - eps
        most = max(most, cap)
        out.append(maybe and any(c > cap + eps and math.hypot(x - xj, y - yj) < (h + hj) * math.sqrt(2.0)
                                 for (xj, yj, hj, c) in stamps[:k]))
    return out if any(out) else []


for case in range(12):
    stamps, x, y = [], rng.uniform(-50, 50), rng.uniform(-50, 50)
    for i in range(rng.choice([40, 300, 900])):
        x += rng.uniform(-3.0, 4.0)
        y += rng.uniform(-3.0, 3.0)
        h = rng.choice([0.5, 2.0, 6.0]) * rng.uniform(0.5, 1.5) * (12.0 if rng.random() < 0.02 else 1.0)
        stamps.append((round(x, 3), round(y, 3), round(h, 3), round(rng.uniform(0.1, 0.9), 4)))
    want = alone_by_hand(stamps)
    got = _oanim.glaze_stamps_alone(stamps)
    assert got == want, (case, [i for i in range(len(stamps)) if (got or [False] * len(stamps))[i] != (want or [False] * len(stamps))[i]][:10])
    assert case > 0 or any(want), "some laid alone"

# The one draw: on unless switched off, and never found without a GPU.
assert _oanim.glaze_ordered() == (True, False), _oanim.glaze_ordered()
assert _oanim.glaze_ordered(False) == (False, False)
assert _oanim.glaze_ordered(True) == (True, False)

print("test_traced_glaze_alone: OK")
