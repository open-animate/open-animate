"""A long line drawn fast is stamped all the way to its end, as it is drawn and once it is finished: a ten-second
scribble of Ink, tens of thousands of stamps, none of them left off and none laid out of order (the Traced engine,
traced_line_dabs in src/gpu/raster_traced.cc).

Run with:  OpenAnimate --background --python tests/test_long_line_stamps.py
"""

import math

import oanim

ops = oanim.ops

ops.wm.read_homefile(confirmed="1")
ops.layer.new()
doc = oanim.data.document
doc.frame_current = 0
ops.draw.preset_load(name="Ink")
# Unstabilized, as the line drawn was: a stabilized line ends where its lag behind the pen has got to.
assert ops.brush.setting_set(setting="stabilizeWindow", value="0", target="TOOL") == {"FINISHED"}
layer = oanim.data.layers.active
pixel = 2.0 / doc.height

# Loops across the frame, as a fast scribble goes: about 40 of them, 80 pixels round.
N = 4000
rows = []
for i in range(N):
    t = i / N
    a = i / 100 * 2 * math.pi
    rows.append((-1.2 + 2.4 * t + 0.15 * math.cos(a), 0.15 * math.sin(a), 0.4 + 0.3 * abs(math.sin(i / 70)), t * 10))
# The line's length in pixels: its stamps, about one a pixel, are about as many.
length = sum(math.hypot(b[0] - a[0], b[1] - a[1]) for a, b in zip(rows, rows[1:])) / pixel
# As it is drawn, too.
live = oanim._oanim.draw_live_dabs(rows, pixel, len(rows))
assert len(live) > 0.9 * length, ("drawn live, the whole line stamped", len(live), length)
assert math.hypot(live[-1][0] - rows[-1][0], live[-1][1] - rows[-1][1]) < 10 * pixel, "drawn live to the pen"
assert ops.draw.stroke(samples=";".join("%f,%f,%f,%f" % r for r in rows), pixel=pixel) == {"FINISHED"}

stamps = [(s[0] * pixel, s[1] * pixel) for s in oanim._oanim.traced_line_stamps(layer.id, 0, pixel)["stamps"]]
assert len(stamps) > 0.9 * length, ("a scribble this long is many stamps", len(stamps), length)
# Stamped to the end: the last stamp where the pen lifted, not partway along.
end = rows[-1]
gap = math.hypot(stamps[-1][0] - end[0], stamps[-1][1] - end[1])
assert gap < 10 * pixel, ("the line's stamps stop short of its end", gap / pixel, len(stamps))
# Laid end to end in order: each stamp right after the one before along the line, none jumping back or ahead.
jump = max(math.hypot(b[0] - a[0], b[1] - a[1]) for a, b in zip(stamps, stamps[1:]))
assert jump < 2 * pixel, ("stamps laid out of order", jump / pixel)

print("long line stamps: ok", len(stamps))
