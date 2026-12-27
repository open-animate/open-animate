"""Which pixels a Stretched line's slices take, along its sides and where one meets the next (gpu/raster_traced.cc's
tip_sample and slice_reach, the brush shader's traced_tip and traced_line_dabs' quads). A row of pixels is in the line
or not as a whole, by its upper edge; a column of an upright line counts half where only half its taps are in. The
pixel a join runs through shows the next slice's start, as does one the line reaches by its upper side only. All the
same on a line so narrow that each slice is a whole copy, and the line still reaches its end. Painted on the CPU, and in
a window drawn by the GPU too.

Run with:  OpenAnimate --background --python tests/test_ribbon_edges.py
"""

import math
import pathlib
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
W, H = 128, 128


def png_grey(width, height, value):
    rows = b"".join(b"\0" + bytes(value(x, y) for x in range(width)) for y in range(height))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_ribbon_edges_"))
(library / "Brush Shapes").mkdir()
(library / "Brush Shapes" / "Solid.png").write_bytes(png_grey(16, 16, lambda x, y: 0))
# A copy half as long as the line is wide, its first quarter empty.
(library / "Brush Shapes" / "Gap.png").write_bytes(png_grey(64, 32, lambda x, y: 255 if y < 8 else 0))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}

BRUSH = {"dynamics": "{}", "falloff": 0, "antiAliasPx": 1.0, "flow": 1.0, "jitter": 0.0, "roundness": 1.0,
         "rendering": 1, "blend": 0, "taperOn": 0, "fadeOn": 0, "shapeDynamics": 0, "colorDynamics": 0,
         "scattering": 0, "ribbon": 1, "stretchLength": 1.0, "stretchFit": 0, "tipColor": 0, "minWidthPx": 0.0,
         "grain": 0, "tipAngle": 0.0}


def pictures(name, width_px, a, b, **extra):
    """A straight line from `a` to `b` (document pixels from the middle, y up): how covered pixel (x, y), from x to x + 1
    and y to y + 1, is on the CPU, and drawn by the GPU (None without one)."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    vps = 2.0 / doc.height
    ops.layer.new()
    art = oanim.data.layers.active
    ops.draw.preset_load(name="Ink")
    art.add_curve([(a[0] * vps, a[1] * vps), (b[0] * vps, b[1] * vps)], fill=False)
    art.set_shape_style(0, line_width=width_px * vps, line=(0.0, 0.0, 0.0, 1.0))
    ops.mesh.select_all()
    for k, v in dict(BRUSH, name=name, **extra).items():
        assert ops.brush.setting_set(setting=k, value=str(v)) == {"FINISHED"}, k
    got = _oanim.render_kept(W, H, 1.0 / vps, 0.0, 0.0, fresh=True)
    _oanim.traced_line_pictures(art.id, every=True, fresh=True)
    cpu = _oanim.traced_line_pictures_image(-W // 2, -H // 2, W, H)
    out = [("CPU", lambda x, y: cpu[((y + H // 2) * W + x + W // 2) * 4 + 3] / 255.0)]
    if got is not None:
        gpu = got[0]
        out.append(("GPU", lambda x, y: gpu[((H // 2 - 1 - y) * W + x + W // 2) * 4 + 3] / 255.0))
    return out


def painted(name, width_px, a, b, want="FINISHED"):
    """The same line painted on a raster layer: how covered pixel (x, y) is."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=width_px * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    for k, v in dict(BRUSH, name=name, stabilizeWindow=0).items():
        assert ops.brush.setting_set(setting=k, value=str(v), target="TOOL") == {"FINISHED"}, k
    rows = ["%r,%r,1.0,%r" % ((a[0] + (b[0] - a[0]) * i / 20) * ps, (a[1] + (b[1] - a[1]) * i / 20) * ps, 0.01 * i)
            for i in range(21)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {want}
    return lambda x, y: (layer.raster_pixel((x + 0.5) * ps, (y + 0.5) * ps) or (0, 0, 0, 0))[3]


def check(what, name, width_px, a, b, wants, **extra):
    ways = pictures(name, width_px, a, b, **extra)
    for way, at in ways:
        bad = [(x, y, round(at(x, y), 3), want) for (x, y), want in wants.items() if abs(at(x, y) - want) > 0.02]
        assert not bad, (way, what, "(x, y, is, should be)", bad[:8])
    return len(ways) > 1


# A level line 8 wide, its middle at 0.7: from -3.3 to 4.7. Row -4 (its upper edge at -3) is in whole, though its middle
# is below the line's side; row 4 (its upper edge at 5) is out, though its middle is not.
seen = check("a level line's outer rows", "Solid", 8.0, (-40.3, 0.7), (40.4, 0.7),
             {(x, y): want for x in range(-20, 21, 5) for y, want in ((-5, 0.0), (-4, 1.0), (-3, 1.0), (3, 1.0), (4, 0.0))})
# An upright one, its middle at 0.3: from -3.7 to 4.3. Its outer columns have half their taps in, either side.
check("an upright line's outer columns", "Solid", 8.0, (0.3, 40.3), (0.3, -40.4),
      {(x, y): want for y in range(-20, 21, 5) for x, want in ((-5, 0.0), (-4, 0.5), (-3, 1.0), (3, 1.0), (4, 0.5), (5, 0.0))})
# So narrow that each slice (at most 4 pixels) is a whole copy: from -1.3 to 1.7. The picture laid along its height, and
# a quarter turned, along its width.
for angle in (0.0, 0.5 * math.pi):
    check("a line 3 pixels wide", "Solid", 3.0, (-40.3, 0.2), (40.4, 0.2),
          {(x, y): want for x in range(-20, 21) for y, want in ((-3, 0.0), (-2, 1.0), (-1, 1.0), (0, 1.0), (1, 0.0))},
          tipAngle=angle)
print("the sides of a stretched line ok")

# Copies 10 pixels long, each starting with 2.5 empty: joins at -20.2, -10.2, -0.2, 9.8 ... The pixel a join runs through
# is the next copy's empty start, though its middle is still before the join; the one before it is the last copy's end.
joins = (-21, -11, -1, 9, 19)
wants = {(x + d, 0): want for x in joins for d, want in ((-2, 1.0), (-1, 1.0), (0, 0.0), (1, 0.0), (2, 0.0), (4, 1.0))}
check("joins along a line to the right", "Gap", 20.0, (-40.2, 0.0), (45.0, 0.0), wants)
# To the left, joins at 20.2, 10.2, 0.2 ... run through pixels 20, 10, 0, whose right edges are still the copy's before.
wants = {(x - d, 0): want for x in (20, 10, 0) for d, want in ((-1, 1.0), (0, 1.0), (1, 0.0), (2, 0.0), (4, 1.0))}
wants = {(x, y): want for (x, y), want in wants.items() if x < 20}
check("joins along a line to the left", "Gap", 20.0, (40.2, 0.0), (-45.0, 0.0), wants)
# Upright, by the pixels' upper edges: upward, joins at 0.2, 10.2 ... run through rows 0, 10, the next copy's.
wants = {(0, y + d): want for y in (0, 10, 20) for d, want in ((-1, 1.0), (0, 0.0), (1, 0.0), (4, 1.0))}
check("joins along a line upward", "Gap", 20.0, (0.5, -39.8), (0.5, 45.0), wants)
# Downward, joins at -0.2, -10.2 ... run through rows -1, -11, whose upper edges are still the copy's before.
wants = {(0, y - d): want for y in (-1, -11, -21) for d, want in ((-1, 1.0), (0, 1.0), (1, 0.0), (2, 0.0), (5, 1.0))}
check("joins along a line downward", "Gap", 20.0, (0.5, 39.8), (0.5, -45.0), wants)
print("the joins of a stretched line ok")

# A line that starts on a pixel's very edge has its first pixel whichever way it runs, and none before it but going up,
# where the row it starts on the upper edge of is in too.
for way, b_end, wants in (("right", (40.0, 0.5), {(-1, 0): 0.0, (0, 0): 1.0}), ("left", (-40.0, 0.5), {(0, 0): 0.0, (-1, 0): 1.0}),
                          ("down", (0.5, -40.0), {(0, 0): 0.0, (0, -1): 1.0}), ("up", (0.5, 40.0), {(0, -2): 0.0, (0, -1): 1.0, (0, 0): 1.0})):
    check("the start of a line " + way, "Solid", 8.0, (0.0, 0.5) if b_end[1] == 0.5 else (0.5, 0.0), b_end, wants)
# The line shows whole slices only, 4 pixels each: 42 long, it ends 40 from its start, where a pixel is in
# it by its right edge as at a join.
check("the line's end", "Solid", 8.0, (-20.3, 0.5), (21.7, 0.5), {(17, 0): 1.0, (18, 0): 1.0, (19, 0): 0.0, (20, 0): 0.0})
# On a raster layer too.
at = painted("Solid", 8.0, (-20.3, 0.5), (21.7, 0.5))
got = [round(at(x, 0), 3) for x in (17, 18, 19, 20)]
assert got == [1.0, 1.0, 0.0, 0.0], ("the end of a painted line", got)
# Fitted to the line, it reaches its end: its last pixel is painted where its middle is on the line.
check("a fitted line's end", "Solid", 8.0, (-20.3, 0.5), (20.6, 0.5), {(19, 0): 1.0, (20, 0): 1.0, (21, 0): 0.0},
      stretchFit=1)
# A line shorter than a slice, and a dot, show nothing.
for x1, seen_x in ((-17.0, ()), (-14.0, range(-21, -17))):
    at = painted("Solid", 8.0, (-20.3, 0.5), (x1, 0.5), want="FINISHED" if seen_x else "CANCELLED")
    got = [x for x in range(-26, -8) if at(x, 0) > 0.0]
    assert got == list(seen_x), (x1, got)
print("the end of a stretched line ok")
print("test_ribbon_edges: OK" if seen else "test_ribbon_edges: OK (no window: the GPU part skipped)")
