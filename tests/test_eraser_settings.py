"""The one vector eraser's settings (InkSettings::erase, the header's Erase, Line, Crossings and Ends): Lines, Fills or
Both; the Touched Part, the Whole Line or To Crossings; ends Round or Eraser Edge (narrowed and slid off the eraser).
The shelf's Stroke Eraser, Fill Eraser and Vector Trimmer are presets of it, each keeping its own changes; it cuts every
drawing picked in the Layers editor.

The header and the live size circle need the window (checked on a private copy).

Run with:  OpenAnimate --background --python tests/test_eraser_settings.py
"""

import oanim

wm = oanim.wm
ops = oanim.ops
pixel = 2.0 / oanim.data.document.height


def fresh():
    ops.layer.new()
    return oanim.data.layers.active


def rows(points, pressure=1.0):
    return ";".join("%r,%r,%r,%r" % (x, y, pressure, 0.008 * i) for i, (x, y) in enumerate(points))


def stroke(points):
    return ops.draw.stroke(samples=rows(points), pixel=pixel)


def along(ax, ay, bx, by, count=40):
    return [(ax + (bx - ax) * i / (count - 1), ay + (by - ay) * i / (count - 1)) for i in range(count)]


def straight(layer, y=0.0, width=0.1):
    """A line along x at `y` from -0.8 to 0.8, a point every 0.08, `width` wide."""
    layer.add_curve([(-0.8 + 0.08 * i, y) for i in range(21)], fill=False)
    layer.set_shape_style(layer.shape_count - 1, line_width=width, line=(0.0, 0.0, 0.0, 1.0))


def eraser(preset="Stroke Eraser", size=0.06, **erase):
    ops.draw.preset_load(name=preset)
    ops.draw.preset_reset(name=preset)
    wm.set_draw(fill_size=size, use_pressure=False, stabilization=0.0, **erase)


def drawn_inside(layer, reach=0.055):
    """Whether any outline still shows (a segment not hidden) within `reach` of x = 0."""
    hidden = set(layer.hidden_edges)
    for c in range(layer.curve_count):
        pts = layer.curve_points(c)
        for i in range(len(pts)):
            a, b = layer.points[pts[i]], layer.points[pts[(i + 1) % len(pts)]]
            if (c, i) not in hidden and abs(a[0]) < reach and abs(b[0]) < reach:
                return True
    return False


def filled(layer):
    return any(layer.shape_contains(i, (0.0, 0.0)) for i in range(layer.shape_count))


# --- Presets keep their own -------------------------------------------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
oanim.data.document.frame_current = 0
ops.wm.tool_draw(mode="STROKE_ERASER")
for name, what, line in (("Stroke Eraser", "LINES", "TOUCHED"), ("Fill Eraser", "FILLS", "TOUCHED"),
                         ("Vector Trimmer", "LINES", "TO_CROSSINGS")):
    ops.draw.preset_load(name=name)
    s = wm.draw_settings()
    assert (s["erase"], s["erase_line"], s["erase_ends"]) == (what, line, "ROUND"), (name, s["erase"], s["erase_line"])
ops.draw.preset_load(name="Stroke Eraser")
wm.set_draw(erase="BOTH", erase_ends="ERASER_EDGE")
ops.draw.preset_load(name="Fill Eraser")
assert wm.draw_settings()["erase"] == "FILLS", "the Fill Eraser as it was"
ops.draw.preset_load(name="Stroke Eraser")
s = wm.draw_settings()
assert (s["erase"], s["erase_ends"]) == ("BOTH", "ERASER_EDGE"), "the Stroke Eraser kept its changes"
try:
    wm.set_draw(erase="SOME")
    raise AssertionError("a name not one of them")
except ValueError:
    pass
ops.draw.preset_reset(name="Stroke Eraser")
assert wm.draw_settings()["erase"] == "LINES"

# --- Lines, Fills or Both ---------------------------------------------------------------------------------------------
for what in ("LINES", "FILLS", "BOTH"):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    layer = fresh()
    assert layer.add_primitive("BOX", [(-0.6, -0.15), (0.6, 0.15)], fill=True)
    layer.set_shape_style(0, line_width=0.02, line=(0.0, 0.0, 0.0, 1.0))
    eraser(size=0.1, erase=what)
    assert stroke(along(0.0, -0.4, 0.0, 0.4)) == {"FINISHED"}, what
    # Lines: the outline gone where the eraser went (hidden where the fill needs it). Fills: the fill cut, its outline
    # going round the cut. Both: neither left there.
    assert drawn_inside(layer) == (what == "FILLS"), (what, "the outline", layer.hidden_edges)
    assert filled(layer) == (what == "LINES"), (what, "the fill")
    names, _ = wm.undo_history()
    assert names[-1] == ("Erase Fill" if what == "FILLS" else "Erase Line"), (what, names[-1])

# --- Touched Part and Whole Line ---------------------------------------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
oanim.data.document.frame_current = 0
layer = fresh()
straight(layer, 0.0, 0.02)
straight(layer, 0.3, 0.02)
eraser(erase_line="WHOLE")
assert stroke(along(0.0, -0.1, 0.0, 0.1)) == {"FINISHED"}
assert layer.curve_count == 1 and all(abs(p[1] - 0.3) < 1e-6 for p in layer.points), "the touched line went whole"
eraser(erase_line="TOUCHED")
assert stroke(along(0.0, 0.2, 0.0, 0.4)) == {"FINISHED"}
assert layer.curve_count == 2, "only the touched part"

# --- To Crossings, its own drawing's or every shown layer's -----------------------------------------------------------
for across in (False, True):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    other = fresh()
    other.add_curve([(0.2, -0.5), (0.2, 0.5)], fill=False)
    other.set_shape_style(0, line_width=0.02, line=(0.0, 0.0, 0.0, 1.0))
    layer = fresh()
    straight(layer, 0.0, 0.02)
    layer.add_curve([(-0.2, -0.5), (-0.2, 0.5)], fill=False)
    layer.set_shape_style(1, line_width=0.02, line=(0.0, 0.0, 0.0, 1.0))
    eraser(erase_line="TO_CROSSINGS", erase_crossings_all_layers=across)
    assert stroke(along(0.4, -0.05, 0.4, 0.05, 5)) == {"FINISHED"}
    ends = sorted(max(layer.points[p][0] for p in layer.curve_points(c)) for c in range(layer.curve_count))
    horizontal = [c for c in range(layer.curve_count)
                  if max(abs(layer.points[p][1]) for p in layer.curve_points(c)) < 0.01]
    spans = sorted((min(layer.points[p][0] for p in layer.curve_points(c)),
                    max(layer.points[p][0] for p in layer.curve_points(c))) for c in horizontal)
    # Cut to the other layer's line at 0.2 with All Layers; to its own at -0.2 with This Layer.
    reach = 0.2 if across else -0.2
    assert len(spans) == 1 and abs(spans[0][1] - reach) < 0.02, (across, spans)
    assert other.curve_count == 1, "the other layer's line is only a crossing"
    names, _ = wm.undo_history()
    assert names[-1] == "Trim Line", names[-1]

# --- Ends: Round, or Eraser Edge ---------------------------------------------------------------------------------------
cut = {}
for ends in ("ROUND", "ERASER_EDGE"):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    layer = fresh()
    straight(layer, 0.0, 0.1)
    eraser(size=0.06, erase_ends=ends)
    assert stroke(along(0.0, -0.3, 0.0, 0.3)) == {"FINISHED"}
    assert layer.curve_count == 2, (ends, layer.curve_count)
    radii = layer.radii
    # Each piece's end next to the eraser: where it is and how wide.
    near = []
    for c in range(layer.curve_count):
        pts = layer.curve_points(c)
        end = min(pts, key=lambda p: abs(layer.points[p][0]))
        near.append((abs(layer.points[end][0]), layer.points[end][1], radii[end]))
    cut[ends] = near
    print(ends, near)
for x, y, r in cut["ROUND"]:
    assert x > 0.07 and abs(r - 1.0) < 0.02, ("round: out to the eraser's edge plus the line's half, full width", x, r)
for x, y, r in cut["ERASER_EDGE"]:
    assert 0.03 < x < 0.05 and r < 0.3 and abs(y) < 0.003, ("narrowed to a thin tip at the eraser's edge", x, y, r)

# A bite from one side: the line thins and slides away from it, nothing taken.
ops.wm.read_homefile(confirmed="1")
oanim.data.document.frame_current = 0
layer = fresh()
straight(layer, 0.0, 0.1)
eraser(size=0.06, erase_ends="ERASER_EDGE")
assert stroke(along(-0.12, 0.05, 0.12, 0.05)) == {"FINISHED"}
assert layer.curve_count == 1
points, radii = layer.points, layer.radii
middle = min(range(len(points)), key=lambda i: abs(points[i][0]))
print("bite", points[middle][:2], radii[middle])
# The widest stamp below the eraser: 0.015 down, 0.035 across of the 0.05.
assert abs(points[middle][1] + 0.015) < 0.003 and abs(radii[middle] - 0.7) < 0.05, (points[middle], radii[middle])
far = [i for i in range(len(points)) if abs(points[i][0]) > 0.35]
assert all(abs(points[i][1]) < 1e-6 and abs(radii[i] - 1.0) < 1e-6 for i in far), "the rest as it was"
ops.ed.undo()
assert all(abs(p[1]) < 1e-6 for p in layer.points), "one undo step"

# --- Every drawing picked is cut ---------------------------------------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
oanim.data.document.frame_current = 0
below = fresh()
straight(below, 0.0, 0.02)
above = fresh()
straight(above, 0.0, 0.02)
loose = fresh()
straight(loose, 0.0, 0.02)
below.selected = True
above.selected = True
loose.selected = False
oanim.data.layers.active = above
eraser()
assert stroke(along(0.0, -0.1, 0.0, 0.1)) == {"FINISHED"}
assert above.curve_count == 2 and below.curve_count == 2 and loose.curve_count == 1, \
    (above.curve_count, below.curve_count, loose.curve_count)

# --- A big eraser moved a little reaches to where the pen lifted -------------------------------------------------------
# (Shorter than a fifth of its radius it was a tap: a circle where the pen came down.) A tap is still a circle.
for moved in (0.0, 0.028):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    ops.wm.tool_draw(mode="FILL_ERASER")
    layer = fresh()
    layer.add_curve([(-0.9, -0.9), (0.9, -0.9), (0.9, 0.9), (-0.9, 0.9)], closed=True, fill=True)
    eraser("Fill Eraser", size=0.4)
    assert stroke(along(0.0, 0.0, moved, 0.0, 10)) == {"FINISHED"}
    for x, gone in ((moved + 0.194, True), (moved + 0.206, False), (-0.194, True), (-0.206, False)):
        assert any(layer.shape_contains(i, (x, 0.0)) for i in range(layer.shape_count)) != gone, (moved, x, gone)

print("eraser_settings: ok")
