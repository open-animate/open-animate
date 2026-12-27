"""Taper's Starting and ending (gpu/raster_traced.cc's taper_lengths): the tapers change the settings whose
dynamics have Start and End on, each from its minimum at the line's ends; Length, Percentage, Fade and our Sizes each
taper; Starting and Ending each switch their end off without losing its length; Fade has no Starting, its Ending
switch turns the fade off, and the line keeps the minimum once the fade is done. The switches are saved.

Run with:  OpenAnimate --background --python tests/test_taper_starting_ending.py
"""

import json
import os
import tempfile

import oanim

wm, ops = oanim.wm, oanim.ops
SIZE_TAPER = json.dumps({"size": {"taper": {"min": 0.0, "max": 1.0}}})
SAMPLES = (1, 25, 50, 150, 275, 299)


def tool(k, v):
    assert ops.brush.setting_set(setting=k, value=str(v), target="TOOL") == {"FINISHED"}, (k, v)


def widths(settings):
    """The line's width in pixels at SAMPLES along a 300 pixel stroke, 20 pixels wide, with `settings`."""
    ops.wm.read_homefile(confirmed="1")
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=20 * ps, line_color=(0, 0, 0, 1))
    # The tool's brush outlives read_homefile: every taper setting back to none first.
    base = {"stabilizeWindow": 0, "antiAliasPx": 0.0, "dynamics": "{}", "taperKind": 0, "drawStartTaper": 0.0,
            "drawEndTaper": 0.0, "taperStartLength": 0.0, "taperEndLength": 0.0, "taperStartShare": 0.0,
            "taperEndShare": 0.0, "taperStartOn": True, "taperEndOn": True, "taperBySpeed": False, "taperOn": True,
            "fadeOn": False, "fadeLength": 0.0}
    for k, v in dict(base, **settings).items():
        tool(k, v)
    rows = ["%r,%r,1.0,%r" % (x * 5.0 * ps, 0.0, 0.012 * x) for x in range(61)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    return [sum(1 for y in range(-30, 31) if layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps)[3] > 0.3)
            for x in SAMPLES]


LENGTH = {"taperKind": 1, "taperStartLength": 60 / 540.0, "taperEndLength": 60 / 540.0}
full = widths({})
assert full[1:5] == [20, 20, 20, 20], full

# Nothing ticked in Affects: the lengths change nothing.
assert widths(LENGTH) == full, widths(LENGTH)

# The size ticked: each way of giving the lengths tapers both ends to a point and keeps the middle.
for name, way in [("length", LENGTH), ("percentage", {"taperKind": 2, "taperStartShare": 0.2, "taperEndShare": 0.2}),
                  ("sizes", {"taperKind": 0, "drawStartTaper": 0.1, "drawEndTaper": 0.1})]:
    w = widths(dict(way, dynamics=SIZE_TAPER))
    assert w[0] <= 4 and w[-1] <= 4 and w[1] < 20 and w[-2] < 20, (name, w)
    assert w[2:4] == [20, 20], (name, w)

# Starting off: the start full width, the end still tapered; Ending off the other way round.
w = widths(dict(LENGTH, dynamics=SIZE_TAPER, taperStartOn=False))
assert w[0] >= 18 and w[1] == 20 and w[-1] <= 4, w
w = widths(dict(LENGTH, dynamics=SIZE_TAPER, taperEndOn=False))
assert w[0] <= 4 and w[-1] >= 18 and w[-2] == 20, w

# A minimum: the ends go only so thin.
w = widths(dict(LENGTH, dynamics=json.dumps({"size": {"taper": {"min": 0.5, "max": 1.0}}})))
assert 8 <= w[0] <= 12, w

# Taper switched off: neither end tapers, their own switches on or not.
assert widths(dict(LENGTH, dynamics=SIZE_TAPER, taperOn=False)) == full, widths(dict(LENGTH, dynamics=SIZE_TAPER, taperOn=False))

# Fade Out: from full at the start to the minimum (20%: 4 pixels), kept to the end; switched off, no fade.
FADE = {"fadeOn": True, "fadeLength": 120 / 540.0, "dynamics": json.dumps({"size": {"taper": {"min": 0.2, "max": 1.0}}})}
w = widths(FADE)
assert w[0] >= 18 and w[3] <= 6 and w[-1] == w[-2] and 2 <= w[-1] <= 6, w
assert widths(dict(FADE, fadeOn=False)) == full, widths(dict(FADE, fadeOn=False))
# The tapers' switches leave it be; and with the Taper switch off it still fades (it has its own).
assert widths(dict(FADE, taperStartOn=False, taperEndOn=False)) == w
assert widths(dict(FADE, taperOn=False)) == w
# With an end taper too, the two multiplied: a fade twice the line's length is only half done at its end (12 of 20
# pixels, straight), and the end taper takes that on down to the minimum.
LONG = dict(FADE, fadeLength=600 / 540.0)
long_fade = widths(LONG)
assert 10 <= long_fade[-1] <= 14, long_fade
both = widths(dict(LONG, taperKind=1, taperEndLength=60 / 540.0))
assert both[-1] <= 6 and both[:3] == long_fade[:3], (both, long_fade)

# --- Live: the end tapers as the line is drawn, reaching back from the pen ------------------------------------------
ops.wm.read_homefile(confirmed="1")
assert ops.layer.new() == {"FINISHED"}
doc = oanim.data.document
pixel = 2.0 / doc.height
wm.set_draw(line_width=20 * pixel, line_color=(0, 0, 0, 1))
for k, v in {"stabilizeWindow": 0, "antiAliasPx": 0.0, "dynamics": SIZE_TAPER, "taperKind": 1, "drawStartTaper": 0.0,
             "drawEndTaper": 0.0, "taperStartLength": 40 / 540.0, "taperEndLength": 40 / 540.0, "taperStartOn": True,
             "taperEndOn": True, "taperBySpeed": False, "fadeOn": False}.items():
    tool(k, v)
rows = [(-0.5 + i * 6 * pixel, 0.0, 1.0, i * 0.01) for i in range(80)]


def sizes(upto, grow=False):
    return [d[3] for d in oanim._oanim.draw_live_dabs(rows, pixel, upto, grow)]


mid = sizes(60)
assert mid[-1] < 0.3 * max(mid), ("drawn, not lifted, the end already tapered", mid[-1], max(mid))
# Each step laid on from the last (as the viewport lays it) comes to what laying it whole does.
for n in range(10, 80, 7):
    assert [round(x, 6) for x in sizes(n, grow=True)] == [round(x, 6) for x in sizes(n)], n
# And only the end taper's pieces are laid again as the line grows, not the whole line.
sizes(20, grow=True)
before = oanim._oanim.traced_line_counts()["pieces"]
for n in range(21, 80):
    sizes(n, grow=True)
laid = oanim._oanim.traced_line_counts()["pieces"] - before
assert laid < 0.4 * sum(range(21, 80)), ("laid on from the end taper", laid, sum(range(21, 80)))
tool("taperEndOn", False)
mid = sizes(60)
assert mid[-1] > 0.7 * max(mid), ("Ending off: the end full width", mid[-1], max(mid))

# The switches are saved with the brush and opened again.
ops.wm.read_homefile(confirmed="1")
assert ops.layer.new() == {"FINISHED"}
for k, v in {"taperStartOn": False, "taperEndOn": True, "taperKind": 1}.items():
    tool(k, v)
vector = oanim.data.layers.active
ps = 1.0 / 540.0
assert ops.draw.stroke(samples=";".join("%r,%r,1.0,%r" % (x * 0.01, 0.0, 0.01 * x) for x in range(20)),
                       pixel=ps) == {"FINISHED"}
assert vector.shape_brush(0)["taperStartOn"] is False
path = os.path.join(tempfile.mkdtemp(prefix="oanim_taper_"), "taper.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
b = oanim.data.layers.active.shape_brush(0) if oanim.data.layers.active.type == "VECTOR" else \
    [l for l in oanim.data.layers if l.type == "VECTOR"][0].shape_brush(0)
assert b["taperStartOn"] is False and b["taperEndOn"] is True and b["taperKind"] == 1, b
print("taper starting and ending: ok")
