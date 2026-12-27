"""Traced lines on vector layers (gpu/traced_line.hh): a stroke drawn with a Traced brush becomes an ordinary line whose
points with handles are the Traced engine's path exactly (a point on each sample, the smooth curve through them as
its handles, nothing refitted), each point keeping what the pen did there.
At every redraw the line is stamped again by the raster engine's rules on its setup line, so on the setup frame its
stamps are the same stroke's on a raster layer, and carried onto the line as shown: keys move them, and they hold still
from frame to frame. A new point takes the pen's data shown where it goes. The live line and the finished one agree.

Run with:  OpenAnimate --background --python tests/test_traced_vector.py
"""

import json
import math
import os
import tempfile

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
FIELDS = ("x", "y", "rx", "ry", "angle", "cap", "amount", "r", "g", "b", "depth", "image", "flips")


def close(a, b, tolerance=1e-4):
    return abs(a - b) <= tolerance


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def settings(width_px, color, ps, **extra):
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    wm.set_draw(line_width=width_px * ps, line_color=color)
    base = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 2.5, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
            "stabilizeWindow": 0, "stabilizeSettle": 0, "stabilizeBySpeed": 0, "sharpenCorners": 0,
            "postCorrection": 0,
            # The stamps carried from the setup line, as these checks were written for (the default fills in:
            # tests/test_stamp_animation.py).
            "animMiddle": 0}
    base.update(extra)
    for k, v in base.items():
        tool(k, v)


def fresh_doc():
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    return doc


def rows_of(samples, ps):
    """Samples (x, y in the document's pixels, pressure, seconds, tilt x, tilt y)."""
    return ";".join("%r,%r,%r,%r,%r,%r" % (x * ps, y * ps, p, t, tx, ty) for x, y, p, t, tx, ty in samples)


def draw(samples, ps):
    return ops.draw.stroke(samples=rows_of(samples, ps), pixel=ps)


def raster_stamps():
    got, _seed = _oanim.raster_traced_stamps()
    return [dict(zip(FIELDS, s)) for s in got]


def line_stamps(layer, index=0):
    d = _oanim.traced_line_stamps(layer.id, index)
    d["stamps"] = [dict(zip(FIELDS, s)) for s in d["stamps"]]
    return d


def same_stamps(a, b, tolerance=2e-3, what=""):
    assert len(a) == len(b), (what, len(a), len(b))
    for i, (s, t) in enumerate(zip(a, b)):
        for k in ("x", "y", "rx", "ry", "angle", "cap", "amount"):
            assert close(s[k], t[k], tolerance), (what, i, k, s[k], t[k])


# A curve with the pen's pressure and tilt changing along it, one sample every 12 ms (past the 10 ms a move waits).
SAMPLES = []
for i in range(40):
    u = i / 39.0
    SAMPLES.append((10.0 + 5.0 * i, 40.0 * math.sin(u * 3.0), 0.3 + 0.6 * u, 0.012 * i, 30.0 * u, 10.0))

# --- On the setup frame: the same stamps as the stroke on a raster layer ----------------------------------------------
doc = fresh_doc()
ps = 2.0 / doc.height
assert ops.layer.new_raster() == {"FINISHED"}
raster = oanim.data.layers.active
ops.raster.match_camera()
assert close(raster.raster_info["pixel_size"], ps, 1e-9), (raster.raster_info["pixel_size"], ps)
dyn = json.dumps({"size": {"pressure": {"min": 0.2, "max": 1.0}}, "opacity": {"tilt": {"min": 0.5, "max": 1.0}}})
settings(16.0, (0.1, 0.2, 0.8, 0.75), ps, dynamics=dyn)
assert draw(SAMPLES, ps) == {"FINISHED"}
want = raster_stamps()
assert len(want) > 50, len(want)

assert ops.layer.new() == {"FINISHED"}
vector = oanim.data.layers.active
# (Continuous Spraying only keeps every point of the path here; without it: tests/test_traced_fewer_points.py.)
settings(16.0, (0.1, 0.2, 0.8, 0.75), ps, dynamics=dyn, continuousSpray=1)
assert draw(SAMPLES, ps) == {"FINISHED"}
got = line_stamps(vector)
same_stamps(got["stamps"], want, what="vector against raster")
# The stamps as laid go onto the line unmoved on the setup frame, in layer units, the cap times the line's opacity, each
# at its own size: the brush shader makes the Round tip's edge as the engine does (renders compared: under one level of
# 255 apart on average).
assert vector.shape_brush(0)["name"] == "Round (built-in)", "the Ink pen draws with the Round tip"
dabs = got["dabs"]
assert len(dabs) == len(want), (len(dabs), len(want))
assert any(s["rx"] == s["ry"] for s in got["stamps"]), "some stamps round"
# A Round stamp's square is grown by the outer half of its anti-aliased edge (centred on its edge, never wider than
# the stamp's narrower diameter) and a pixel more.
px = vector.shape_brush(0)["antiAliasPx"]
for d, s in zip(dabs, want):
    grow = 0.5 * min(px, 2.0 * min(s["rx"], s["ry"])) + 1.0 if px > 0 else 0.0
    assert close(d[0], s["x"] * ps, 1e-5) and close(d[1], s["y"] * ps, 1e-5), (d, s)
    assert close(d[2], (s["rx"] + grow) * ps, 1e-6) and close(d[3], (s["ry"] + grow) * ps, 1e-6), (d, s, grow)
    assert close(d[6], s["rx"], 1e-4) and close(d[7], s["ry"], 1e-4), (d, s)
    assert close(d[4], s["cap"] * 0.75, 1e-4) and close(d[5], s["amount"], 1e-5), (d, s)
    # Each carries its stamp's half sizes in the engine's pixels, so the shader makes its edge from the stamp's own
    # shape: a round stamp exactly round (its quad, rounded to floats far from the middle, is a hair off square on
    # screen, which read as squashed drew some small round stamps as rectangles, beads that changed with the zoom).
for d, s in zip(dabs, got["stamps"]):
    assert d[6] == s["rx"] and d[7] == s["ry"], (d, s)

# Zoomed in, a line is stamped again in the screen's pixels, as finely as it shows (a vector, not the document's pixels
# blown up: a thin line at 500% was a soft grey band), a picture tip's too (its picture read at the stamp's size on the
# screen, from the picture at its own size: shown larger pixel by pixel, a textured line was squares); at the
# document's size, within a zoom step of it, or zoomed out, in the document's own, so a render at its size is exactly as
# before.
doc_px = 2.0 / 1080
assert close(_oanim.traced_line_pixel(doc_px, doc_px), doc_px, 1e-9)
assert close(_oanim.traced_line_pixel(doc_px, doc_px * 0.95), doc_px, 1e-9), "within a zoom step"
assert close(_oanim.traced_line_pixel(doc_px, doc_px * 2.0), doc_px, 1e-9), "zoomed out"
assert close(_oanim.traced_line_pixel(doc_px, doc_px / 5.0), doc_px / 5.0, 1e-9), "zoomed in"

# Seen smaller than its own pixels by more than a zoom step (zoomed out), a line is painted in an image of them and
# shrunk onto the screen by averaging (its stamps, under a screen pixel, laid straight on it mostly missed the pixels'
# middles: a thin line came out faint and broken). Each screen pixel takes this many of the image's (0: drawn straight
# on the screen; at most 32). Seen larger, never enlarged: stamped again finer.
scale = _oanim.traced_line_image_scale
assert close(scale(0.5), 2.0, 1e-6) and close(scale(0.25), 4.0, 1e-6), "zoomed out"
assert scale(0.95) == 0.0 and scale(1.0) == 0.0 and scale(1.05) == 0.0, "within a zoom step"
assert scale(4.0) == 0.0, "zoomed in, stamped finer, not enlarged"
assert close(scale(0.001), 32.0, 1e-6), "at most 32"
# A painted picture (a line painted on the CPU, a raster layer) shown larger than its pixels by more than a zoom step is
# read a pixel at a time, each one colour, not blurred between them (a painted line's grain smoothed away).
assert not _oanim.picture_read_whole(1.0) and not _oanim.picture_read_whole(1.05)
assert _oanim.picture_read_whole(1.2) and _oanim.picture_read_whole(8.0)

# --- The line's points: the path's, exactly -----------------------------------------------------------------------
# The path runs through the stabilizer's points, unsmoothed too: the first sample, the middle of each step and the
# last sample, so 40 samples give 41 points.
pts = vector.points
assert len(pts) == 41, len(pts)
handles = vector.curve_handles(0)
order = vector.curve_points(0)
assert len(handles) == 41
raw = [(x * ps, y * ps) for x, y, *_ in SAMPLES]
place = [raw[0]] + [((a[0] + b[0]) / 2, (a[1] + b[1]) / 2) for a, b in zip(raw, raw[1:])] + [raw[-1]]
for k in range(41):
    p = pts[order[k]]
    assert close(p[0], place[k][0], 1e-6) and close(p[1], place[k][1], 1e-6), (k, p, place[k])
for k in range(1, 40):
    # Smooth through each one (its handles in line), each handle leaning toward its own side's neighbour and no
    # longer than the chord to it, so no piece loops or overshoots.
    assert handles[k][0] == "ALIGNED", (k, handles[k][0])
    p = pts[order[k]]
    for h, n in ((handles[k][1], place[k - 1]), (handles[k][2], place[k + 1])):
        hx, hy, nx, ny = h[0] - p[0], h[1] - p[1], n[0] - p[0], n[1] - p[1]
        assert hx * nx + hy * ny > 0.0, ("toward its neighbour", k)
        assert math.hypot(hx, hy) < math.hypot(nx, ny), ("shorter than its chord", k)
# Each point keeps what the pen did there: the pressure halfway between its step's two samples and the newer one's
# tilt (tilt from 0 to 1); the last point, where the pen lifted, at no pressure.
for k in (5, 20, 33):
    data = _oanim.layer_point_pen_data(vector.id, order[k])
    p_want = 0.5 * (SAMPLES[k - 1][2] + SAMPLES[k][2])
    tilt_want = math.hypot(SAMPLES[k][4], SAMPLES[k][5]) / 90.0
    assert close(data["pressure"], p_want, 1e-5), (k, data["pressure"], p_want)
    assert close(data["tilt"], tilt_want, 1e-5), (k, data["tilt"], tilt_want)
    assert data["speed"] > 0.0, data
assert close(_oanim.layer_point_pen_data(vector.id, order[40])["pressure"], 0.0, 1e-6)

# The line keeps its seed and its own copy of the brush (Traced).
style_brush = vector.shape_brush(0)
assert got["seed"] != 0
assert vector.shape_brush(0) == style_brush
# The seed comes from the stroke's first sample: a line drawn straight after, from elsewhere, gets another one, as does
# one drawn the same way a moment later.
for shifted in ([(x, y + 30.0, *rest) for x, y, *rest in SAMPLES], [(x, y, p, t + 0.004, tx, ty)
                                                                   for x, y, p, t, tx, ty in SAMPLES]):
    assert draw(shifted, ps) == {"FINISHED"}
    seeds = [line_stamps(vector, k)["seed"] for k in range(2)]
    assert seeds[1] != 0 and seeds[1] != seeds[0], seeds
    ops.ed.undo()

# A redraw with nothing changed keeps the stamps it laid.
before = line_stamps(vector)
again = line_stamps(vector)
assert again["kept"] == before["kept"] + 1, (before["kept"], again["kept"])
same_stamps(again["stamps"], before["stamps"], 0.0, "kept")

# --- Carried onto the line as shown --------------------------------------------------------------------------------
setup_dabs = line_stamps(vector)["dabs"]


def settle():
    here = doc.frame_current
    doc.frame_current = here + 1
    doc.frame_current = here


doc.auto_key = True
ops.mesh.select_none()
vector.select_points(range(len(pts)))
doc.frame_current = 5
assert vector.move_points((0.1, 0.05))
settle()
moved = line_stamps(vector)
# Laid on the setup line as before; each dab moved with its piece of the line.
same_stamps(moved["stamps"], before["stamps"], 0.0, "laid on the setup line")
assert len(moved["dabs"]) == len(setup_dabs)
for d, s in zip(moved["dabs"], setup_dabs):
    assert close(d[0], s[0] + 0.1, 1e-5) and close(d[1], s[1] + 0.05, 1e-5), (d, s)
    assert close(d[2], s[2], 1e-6) and close(d[4], s[4], 1e-6)
# Holds still from frame to frame: another frame between the keys shows the same dabs as that frame does each time.
doc.frame_current = 3
a = line_stamps(vector)["dabs"]
doc.frame_current = 4
doc.frame_current = 3
assert line_stamps(vector)["dabs"] == a

# Bent: the end of the line moved on another frame carries the dabs on its last pieces; the start's stay.
doc.frame_current = 8
ops.mesh.select_none()
vector.select_points([order[-1], order[-2]])
assert vector.move_points((0.0, 0.2))
settle()
bent = line_stamps(vector)["dabs"]
doc.frame_current = 5
straight = line_stamps(vector)["dabs"]
doc.frame_current = 8
assert len(bent) == len(straight)
assert bent[0] == straight[0] or (close(bent[0][0], straight[0][0], 1e-6) and close(bent[0][1], straight[0][1], 1e-6))
assert any(abs(b[1] - s[1]) > 0.05 for b, s in zip(bent, straight)), "the end's dabs moved with it"
doc.frame_current = 0
doc.auto_key = False

# --- A new point takes the pen's data shown where it goes -----------------------------------------------------------
seg = 10
before_pts = len(vector.points)
new = vector.split_segment(0, seg, 0.5)
assert len(vector.points) == before_pts + 1
a_data = _oanim.layer_point_pen_data(vector.id, order[seg])
b_data = _oanim.layer_point_pen_data(vector.id, order[seg + 1])
n_data = _oanim.layer_point_pen_data(vector.id, new)
for key in ("pressure", "tilt", "speed"):
    lo, hi = sorted((a_data[key], b_data[key]))
    assert lo - 1e-6 <= n_data[key] <= hi + 1e-6 and (hi - lo < 1e-6 or lo < n_data[key] < hi), (key, a_data, n_data)
ops.ed.undo()

# --- Saved and opened again: the same stamps ----------------------------------------------------------------------
path = os.path.join(tempfile.mkdtemp(), "traced_vector.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
kept_stamps = line_stamps(vector)
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
vector_name = vector.name
reopened = [l for l in oanim.data.layers if l.name == vector_name][0]
opened = line_stamps(reopened)
assert opened["seed"] == kept_stamps["seed"]
same_stamps(opened["stamps"], kept_stamps["stamps"], 1e-6, "saved and opened")

# --- The live line and the finished one agree ---------------------------------------------------------------------
doc = fresh_doc()
ps = 2.0 / doc.height
assert ops.layer.new() == {"FINISHED"}
line = oanim.data.layers.active
settings(12.0, (0.0, 0.0, 0.0, 1.0), ps)
live_samples = [(x * ps, y * ps, p, t) for x, y, p, t, _tx, _ty in SAMPLES]
live = _oanim.draw_live_dabs(live_samples, ps, len(live_samples))
assert live, "a Traced line paints as it is drawn"
assert ops.draw.stroke(samples=";".join("%r,%r,%r,%r" % s for s in live_samples), pixel=ps) == {"FINISHED"}
final = line_stamps(line)["dabs"]
assert len(live) == len(final), (len(live), len(final))
for a, b in zip(live, final):
    assert close(a[0], b[0], 1e-6) and close(a[1], b[1], 1e-6) and close(a[2], b[4], 1e-6), (a, b)

# --- A sharp turn: the corner keeps its handles apart -------------------------------------------------------------
doc = fresh_doc()
ps = 2.0 / doc.height
assert ops.layer.new() == {"FINISHED"}
corner = oanim.data.layers.active
settings(8.0, (0.0, 0.0, 0.0, 1.0), ps, sharpenCorners=1)
zig = [(10.0 + 6.0 * i, 0.0, 0.8, 0.012 * i, 0.0, 0.0) for i in range(10)]
zig += [(64.0, 6.0 * j, 0.8, 0.012 * (10 + j), 0.0, 0.0) for j in range(1, 10)]
assert draw(zig, ps) == {"FINISHED"}
kinds = [h[0] for h in corner.curve_handles(0)]
assert "FREE" in kinds, kinds
cpts = corner.points
corner_index = [i for i, k in enumerate(kinds) if k == "FREE"][0]
at = cpts[corner.curve_points(0)[corner_index]]
assert close(at[0], 64.0 * ps, 1e-5) and close(at[1], 0.0, 1e-5), (at, 64.0 * ps)

# --- A line keeps its pattern on every frame (Line Boil, which changed it, is gone) ---------------------------------
doc = fresh_doc()
ps = 2.0 / doc.height
assert ops.layer.new() == {"FINISHED"}
steady = oanim.data.layers.active
settings(12.0, (0.0, 0.0, 0.0, 1.0), ps, jitter=3.0)
assert draw(SAMPLES, ps) == {"FINISHED"}
drawn = line_stamps(steady)
for frame in range(5):
    doc.frame_current = frame
    d = line_stamps(steady)
    assert d["seed"] == drawn["seed"] and [t["angle"] for t in d["stamps"]] == [t["angle"] for t in drawn["stamps"]]
doc.frame_current = 0

# --- End Lines at Edge: a mask's edge ends the line, Flat straight off, Brush with the brush's taper from the cut -------
doc = fresh_doc()
ps = 2.0 / doc.height
assert ops.layer.new() == {"FINISHED"}
cut_line = oanim.data.layers.active
settings(10.0, (0.0, 0.0, 0.0, 1.0), ps, drawEndTaper=0.5)
straight = [(-200.0 + 8.0 * i, 0.0, 1.0, 0.012 * i, 0.0, 0.0) for i in range(51)]
assert draw(straight, ps) == {"FINISHED"}
uncut = line_stamps(cut_line)["dabs"]
assert ops.layer.new() == {"FINISHED"}
hole = oanim.data.layers.active
HOLE = 60.0 * ps
hole.add_curve([(-HOLE, -HOLE), (HOLE, -HOLE), (HOLE, HOLE), (-HOLE, HOLE)], closed=True, fill=True)
hole.visible = False
oanim.data.layers.active = cut_line
assert ops.mask.add(layer=str(cut_line.id), sources=hole.name, mode="SUBTRACT", end_lines="1") == {"FINISHED"}
assert not cut_line.line_shows(0.0, 0.0) and cut_line.line_shows(-150.0 * ps, 0.0)
# The edge, where the line stops showing (the hole's own outline counts too).
HOLE = next(x * 0.25 * ps for x in range(0, 800) if cut_line.line_shows(-x * 0.25 * ps, 0.0))
assert 59.0 * ps < HOLE < 100.0 * ps, HOLE / ps
assert ops.mask.set(layer=str(cut_line.id), index="0", ends="FLAT") == {"FINISHED"}
flat = line_stamps(cut_line)["dabs"]
assert flat and all(abs(d[0]) >= HOLE - 1e-6 for d in flat), "no stamp's middle inside the hole"
assert len(flat) < len(uncut) and any(abs(d[0]) < HOLE + 6.0 * ps for d in flat), "the line goes up to the edge"
# Made side by side, the stamps left out closed up after (traced_line_dabs): each stamp's middle with its corners, in
# order, and each its whole square (its last corner its own).
mids = line_stamps(cut_line)["middles"]
assert len(mids) == len(flat), (len(mids), len(flat))
assert all(close(m[0], d[0], 1e-5) and close(m[1], d[1], 1e-5) for m, d in zip(mids, flat)), "middles in order"
assert all(d[2] > 0.0 and close(d[3], d[2], 1e-3 * d[2]) for d in flat), "each stamp's whole square"
mid_uncut = [d for d in uncut if -120.0 * ps < d[0] < -60.0 * ps]
near_flat = [d for d in flat if -HOLE - 10.0 * ps < d[0] < -HOLE]
assert near_flat and all(close(d[2], mid_uncut[0][2], 1e-6) for d in near_flat), "Flat: full width at the cut"
assert ops.mask.set(layer=str(cut_line.id), index="0", ends="BRUSH", reach="0") == {"FINISHED"}
brushed = line_stamps(cut_line)["dabs"]
near = [d for d in brushed if -HOLE - 10.0 * ps < d[0] < -HOLE]
far = [d for d in brushed if -150.0 * ps < d[0] < -120.0 * ps]
assert near and far and max(d[2] for d in near) < 0.6 * far[0][2], ("tapered toward the cut", near, far[0])
# Its middle stays a radius short of the edge: the whole stamp outside the hole (its own radius, d[6] in its pixels;
# its square is grown by its anti-aliased edge's outer half).
inner = min(abs(d[0]) - d[6] * ps for d in brushed)
assert inner >= HOLE - 1e-3 * ps, ("a stamp reaches into the hole", (HOLE - inner) / ps)
assert all(not (-HOLE < d[0] < HOLE) for d in brushed)

# --- Its ends as a Fitted line's: welded to a point they end on, closed where they end at their start, trimmed --------
def fresh_line(**draw_options):
    d = fresh_doc()
    pixel = 2.0 / d.height
    assert ops.layer.new() == {"FINISHED"}
    settings(6.0, (0.0, 0.0, 0.0, 1.0), pixel)
    wm.set_draw(weld=False, fill=False, trim=False)
    wm.set_draw(**draw_options)
    return oanim.data.layers.active, pixel


def line(points, pixel):
    return draw([(x, y, 1.0, 0.012 * i, 0.0, 0.0) for i, (x, y) in enumerate(points)], pixel)


ends, ps = fresh_line(weld=True)
assert line([(-100.0 + 5.0 * i, 0.0) for i in range(21)], ps) == {"FINISHED"}
first_end = ends.curve_points(0)[-1]
assert line([(3.0, 2.0 + 5.0 * i) for i in range(21)], ps) == {"FINISHED"}
assert ends.curve_points(1)[0] == first_end, ("welded to the first line's end", ends.curve_points(1)[:2], first_end)
assert len(ends.points) == len(ends.curve_points(0)) + len(ends.curve_points(1)) - 1
ends, ps = fresh_line(weld=False)
assert line([(-100.0 + 5.0 * i, 0.0) for i in range(21)], ps) == {"FINISHED"}
assert line([(3.0, 2.0 + 5.0 * i) for i in range(21)], ps) == {"FINISHED"}
assert ends.curve_points(1)[0] != ends.curve_points(0)[-1], "without Weld, a point of its own"

ring, ps = fresh_line(fill=True)
around = [(60.0 * math.cos(2.0 * math.pi * i / 40), 60.0 * math.sin(2.0 * math.pi * i / 40)) for i in range(41)]
assert line(around, ps) == {"FINISHED"}
assert wm.draw_last()["closed"], "closed where it ends at its start"
style = ring.shape_style(0)
assert style["has_fill"] and ring.shape_contains(0, (0.0, 0.0)), style
loop = ring.curve_points(0)
assert len(loop) == 40 and len(set(loop)) == 40, (len(loop), "its last point, on its first, left out")
ring, ps = fresh_line(fill=False)
assert line(around, ps) == {"FINISHED"}
assert not wm.draw_last()["closed"] and not ring.shape_style(0)["has_fill"], "without Fill it stays open"

cross, ps = fresh_line(trim=True)
assert line([(-100.0 + 5.0 * i, 0.0) for i in range(41)], ps) == {"FINISHED"}
assert line([(1.0, 80.0 - 5.0 * i) for i in range(19)], ps) == {"FINISHED"}
down = [cross.points[p][1] / ps for p in cross.curve_points(1)]
assert min(down) > -1.0, ("the overshoot past the crossing trimmed", min(down))
cross, ps = fresh_line(trim=False)
assert line([(-100.0 + 5.0 * i, 0.0) for i in range(41)], ps) == {"FINISHED"}
assert line([(1.0, 80.0 - 5.0 * i) for i in range(19)], ps) == {"FINISHED"}
assert min(cross.points[p][1] / ps for p in cross.curve_points(1)) < -5.0, "without Trim it stays"

# --- Post Correction: lifted, the line's wobble taken out, its ends kept -------------------------------------------
wobble = [(-90.0 + 3.0 * i, 0.8 * math.sin(1.7 * i)) for i in range(61)]


def corrected(amount, raster=False, path=wobble):
    d = fresh_doc()
    pixel = 2.0 / d.height
    if raster:
        assert ops.layer.new_raster() == {"FINISHED"}
        ops.raster.match_camera()
    else:
        assert ops.layer.new() == {"FINISHED"}
    settings(6.0, (0.0, 0.0, 0.0, 1.0), pixel, postCorrection=amount, postCorrectionByView=0)
    wm.set_draw(weld=False, fill=False, trim=False)
    assert line(path, pixel) == {"FINISHED"}
    return oanim.data.layers.active, pixel


plain, ps = corrected(0)
assert len(plain.curve_points(0)) == len(wobble) + 1, len(plain.curve_points(0))  # (the stabilizer's points)
# 5: a tolerance of 2.2 pixels (0.0875 times the amount squared), here in the line's own (Match Screen Zoom off).
TOLERANCE = 0.0875 * 5 * 5
smooth, ps = corrected(5)
knots = [smooth.points[p][:2] for p in smooth.curve_points(0)]
assert len(knots) < len(wobble) // 3, ("Post Correction lets go of the wobble's points", len(knots))
# No place moved further than its tolerance from the pen's path, and its ends where the pen went down and lifted.
assert max(abs(y / ps) for _x, y in knots) <= TOLERANCE + 0.8 + 0.01, [round(y / ps, 2) for _x, y in knots]
assert close(knots[0][0] / ps, wobble[0][0], 1e-3) and close(knots[-1][0] / ps, wobble[-1][0], 1e-3), knots
# Along an arc it keeps the places the bend needs: the straight runs between the places kept stay near the arc the pen
# went round (its tolerance, the wobble, and each end's next place pulled in), where letting go of every other place
# a pass would cut across it.
bow = lambda x: 60.0 * math.sin(math.pi * (x + 90.0) / 180.0)
arc = [(x, bow(x) + y) for x, y in wobble]
bent, ps = corrected(5, path=arc)
knots = [(bent.points[p][0] / ps, bent.points[p][1] / ps) for p in bent.curve_points(0)]
assert 4 <= len(knots) < len(arc) // 3, len(knots)
dense = [(x * 0.25, bow(x * 0.25)) for x in range(-360, 361)]
runs = [min(math.hypot(ax + (bx - ax) * t - x, ay + (by - ay) * t - y) for x, y in dense)
        for (ax, ay), (bx, by) in zip(knots, knots[1:]) for t in (0.25, 0.5, 0.75)]
assert max(runs) < 6.0, [round(r, 1) for r in runs]
_layer, ps = corrected(0, raster=True)
rough = raster_stamps()
_layer, ps = corrected(5, raster=True)
calm = raster_stamps()


def turns(stamps):
    """How often the stamps' run up or down the page turns back."""
    ys = [s["y"] for s in stamps]
    steps = [b - a for a, b in zip(ys, ys[1:]) if abs(b - a) > 1e-4]
    return sum(1 for a, b in zip(steps, steps[1:]) if a * b < 0.0)


assert turns(calm) * 3 < turns(rough), ("a raster stroke painted along the corrected line", turns(calm), turns(rough))

# --- The point data: Thickness on the setup frame sizes a Traced line by its points' own size; size and flow drawn -----
thick, ps = fresh_line()
assert line([(-60.0 + 4.0 * i, 0.0) for i in range(31)], ps) == {"FINISHED"}
middle = thick.curve_points(0)[15]
radius_was = thick.radii[middle]
before = line_stamps(thick)["stamps"]
mid_x = thick.points[middle][0]
near = lambda stamps: max(s["rx"] for s in stamps if abs(s["x"] * ps - mid_x) < 3.0 * ps)
far = lambda stamps: max(s["rx"] for s in stamps if s["x"] * ps < mid_x - 30.0 * ps)
assert ops.sculpt.stroke(brush="THICKNESS", path="%r,%r" % (mid_x, 0.0), radius=6.0 * ps, strength=1.0,
                         falloff="CONSTANT") == {"FINISHED"}
data = _oanim.layer_point_pen_data(thick.id, middle)
assert data["size_scale"] > 1.05, ("Thickness grows a Traced point's own size", data["size_scale"])
assert thick.radii[middle] == radius_was, ("its radius kept", thick.radii[middle], radius_was)
after = line_stamps(thick)["stamps"]
assert near(after) > 1.05 * near(before) and close(far(after), far(before), 1e-4), (near(before), near(after))
ops.ed.undo()
assert ops.sculpt.stroke(brush="THICKNESS", path="%r,%r" % (mid_x, 0.0), radius=6.0 * ps, strength=1.0,
                         falloff="CONSTANT", invert="1") == {"FINISHED"}
assert _oanim.layer_point_pen_data(thick.id, middle)["size_scale"] < 0.95, "Invert thins it"
ops.ed.undo()
# A fixed size and flow are what they are; a scaled flow lays less paint.
_oanim.layer_point_pen_data_set(thick.id, middle, {"flow_scale": 0.5})
dimmer = line_stamps(thick)["stamps"]
at_mid = lambda stamps, k: [s[k] for s in stamps if abs(s["x"] * ps - mid_x) < 0.5 * ps]
assert at_mid(dimmer, "amount") and max(at_mid(dimmer, "amount")) < 0.75 * max(at_mid(before, "amount")), at_mid(dimmer, "amount")
_oanim.layer_point_pen_data_set(thick.id, middle, {"flow_scale": 1.0, "size_scale": 0.5, "size_fixed": True})
fixed = line_stamps(thick)["stamps"]
assert max(at_mid(fixed, "rx")) < 0.75 * max(at_mid(before, "rx")), at_mid(fixed, "rx")

# --- What lines from the Fitted engine need: each point's own opacity, Follow Pen's amount and offset, taper shapes ----
# A point's opacity caps its stamps' opacity (a Fitted line's opacity from pressure lives there).
faint, ps = fresh_line()
assert line([(-60.0 + 4.0 * i, 0.0) for i in range(31)], ps) == {"FINISHED"}
middle = faint.curve_points(0)[15]
mid_x = faint.points[middle][0]
full = line_stamps(faint)["stamps"]
_oanim.layer_point_pen_data_set(faint.id, middle, {"opacity": 0.25})
assert _oanim.layer_point_pen_data(faint.id, middle)["opacity"] == 0.25
dim = line_stamps(faint)["stamps"]
at = lambda stamps, k: [s[k] for s in stamps if abs(s["x"] * ps - mid_x) < 0.5 * ps]
# (The stamp nearest it: the cap runs linearly to the neighbours' 1, 4 pixels away.)
assert at(dim, "cap") and min(at(dim, "cap")) < 0.3 and min(at(full, "cap")) > 0.99, (at(dim, "cap"), at(full, "cap"))
far_x = lambda stamps: [s["cap"] for s in stamps if s["x"] * ps < mid_x - 30.0 * ps]
assert far_x(dim) == far_x(full), "the other points' stamps as they were"

# Follow Pen Direction turns the stamps by Amount of the pen's lean, plus Offset degrees.
def pen_angles(amount, offset):
    d = fresh_doc()
    pixel = 2.0 / d.height
    assert ops.layer.new() == {"FINISHED"}
    settings(12.0, (0.0, 0.0, 0.0, 1.0), pixel, roundness=0.3, drawFollowPen=1, drawPenAmount=amount,
             drawPenOffset=offset)
    wm.set_draw(weld=False, fill=False, trim=False)
    lean = math.radians(40.0)
    assert draw([(-60.0 + 4.0 * i, 0.0, 1.0, 0.012 * i, 0.5 * math.cos(lean), 0.5 * math.sin(lean))
                 for i in range(31)], pixel) == {"FINISHED"}
    stamps = line_stamps(oanim.data.layers.active)["stamps"]
    return [s["angle"] for s in stamps[5:-5]]


whole, half, offset = pen_angles(1.0, 0.0), pen_angles(0.5, 0.0), pen_angles(1.0, 30.0)
mean = lambda xs: sum(xs) / len(xs)
assert abs(mean(whole) - 2.0 * mean(half)) < math.radians(1.5), (mean(whole), mean(half))
assert abs(mean(offset) - mean(whole) - math.radians(30.0)) < math.radians(1.5), (mean(offset), mean(whole))


# A line with no lean (a mouse's) has no way to follow: not turned at all, its Offset neither, as the reference's mouse
# lines keep the tip's own angle.
def mouse_angles(follow):
    d = fresh_doc()
    pixel = 2.0 / d.height
    assert ops.layer.new() == {"FINISHED"}
    # (Set either way: the tool keeps the last line's settings.)
    extra = dict(drawFollowPen=1 if follow else 0, drawPenAmount=1.0, drawPenOffset=90.0)
    settings(12.0, (0.0, 0.0, 0.0, 1.0), pixel, roundness=0.3, **extra)
    wm.set_draw(weld=False, fill=False, trim=False)
    assert draw([(-60.0 + 4.0 * i, 0.0, 1.0, 0.012 * i, 0.0, 0.0) for i in range(31)], pixel) == {"FINISHED"}
    return [s["angle"] for s in line_stamps(oanim.data.layers.active)["stamps"][5:-5]]


mouse_follow, mouse_plain = mouse_angles(True), mouse_angles(False)
assert max(abs(a) for a in mouse_follow + mouse_plain) < 1e-6, ("a mouse line: no turn", mouse_follow[:3], mouse_plain[:3])

# The turn goes by the whole line: a line the pen leaned along is a pen's all the way, a sample that came upright (a
# stray reading, a touch-down's first) taking the way the pen last leaned (or first leans), so the turn never jumps.
def turn_wrap(a):
    return a - 2.0 * math.pi * math.floor((a + math.pi) / (2.0 * math.pi))


def upright_samples(where):
    lean = math.radians(40.0)
    rows = []
    for i in range(31):
        t = 30.0 if not where(i) else 0.0
        rows.append((-60.0 + 4.0 * i, 0.0, 1.0, 0.012 * i, t * math.cos(lean), t * math.sin(lean)))
    return rows


def stray_angles(where, raster):
    d = fresh_doc()
    pixel = 2.0 / d.height
    if raster:
        assert ops.layer.new_raster() == {"FINISHED"}
        pixel = oanim.data.layers.active.raster_info["pixel_size"]
    else:
        assert ops.layer.new() == {"FINISHED"}
    settings(12.0, (0.0, 0.0, 0.0, 1.0), pixel, roundness=0.3, drawFollowPen=1, drawPenAmount=1.0, drawPenOffset=90.0)
    wm.set_draw(weld=False, fill=False, trim=False)
    assert draw(upright_samples(where), pixel) == {"FINISHED"}
    stamps = raster_stamps() if raster else line_stamps(oanim.data.layers.active)["stamps"]
    return [s["angle"] for s in stamps]


for raster in (False, True):
    for name, where in (("stood up halfway", lambda i: i >= 16), ("a stray upright sample", lambda i: i == 12),
                        ("upright as it touched down", lambda i: i == 0)):
        angles = stray_angles(where, raster)
        want = math.radians(40.0) + math.radians(90.0)
        worst = max(abs(turn_wrap(a - want)) for a in angles)
        assert worst < math.radians(1.0), (name, "raster" if raster else "vector", math.degrees(worst))


# A mouse line welded onto a leaning line's end isn't turned, though its first point is the pen line's (and the pen
# line keeps its turn up to that point).
def welded_angles():
    d = fresh_doc()
    pixel = 2.0 / d.height
    assert ops.layer.new() == {"FINISHED"}
    settings(12.0, (0.0, 0.0, 0.0, 1.0), pixel, roundness=0.3, drawFollowPen=1, drawPenAmount=1.0, drawPenOffset=90.0)
    wm.set_draw(weld=True, fill=False, trim=False)
    lean = math.radians(40.0)
    pen = [(-100.0 + 5.0 * i, 0.0, 1.0, 0.012 * i, 30.0 * math.cos(lean), 30.0 * math.sin(lean)) for i in range(21)]
    assert draw(pen, pixel) == {"FINISHED"}
    assert draw([(3.0, 2.0 + 5.0 * i, 1.0, 0.012 * i, 0.0, 0.0) for i in range(21)], pixel) == {"FINISHED"}
    layer = oanim.data.layers.active
    assert layer.curve_points(1)[0] == layer.curve_points(0)[-1], "welded"
    return ([s["angle"] for s in line_stamps(layer, 0)["stamps"]], [s["angle"] for s in line_stamps(layer, 1)["stamps"]])


pen_line, mouse_line = welded_angles()
assert max(abs(turn_wrap(a)) for a in mouse_line) < 1e-6, ("a welded mouse line: no turn", mouse_line[:4])
want = math.radians(40.0) + math.radians(90.0)
assert max(abs(turn_wrap(a - want)) for a in pen_line) < math.radians(1.0), ("the pen line keeps its turn", pen_line[-4:])

# Tapers in widths take their shapes.
SHARP, SINE = 5, 9
TAPER = json.dumps({"size": {"taper": {"min": 0.0, "max": 1.0}}})


def start_radii(shape=None):
    d = fresh_doc()
    pixel = 2.0 / d.height
    assert ops.layer.new() == {"FINISHED"}
    settings(12.0, (0.0, 0.0, 0.0, 1.0), pixel, dynamics=TAPER, drawStartTaper=0.5)
    if shape is not None:
        tool("drawStartTaperShape", shape)
    wm.set_draw(weld=False, fill=False, trim=False)
    assert line([(-100.0 + 4.0 * i, 0.0) for i in range(51)], pixel) == {"FINISHED"}
    layer = oanim.data.layers.active
    return layer, [s["rx"] for s in line_stamps(layer)["stamps"]]


def start_places(shape):
    """Each stamp's place along the line and its radius."""
    layer, _ = start_radii(shape)
    return [(s["x"], s["rx"]) for s in line_stamps(layer)["stamps"]]


sine, sharp = start_places(SINE), start_places(SHARP)
# Sharp (f squared) is thinner than a sine all the way in, and the same once in the line's width: compared where the
# sine has come to half its width.
full = sine[-1][1]
x_half = min(sine, key=lambda p: abs(p[1] - 0.5 * full))[0]
at = lambda places, x: min(places, key=lambda p: abs(p[0] - x))[1]
assert at(sharp, x_half) < 0.6 * at(sine, x_half) and abs(sharp[-1][1] - full) < 1e-4, (at(sharp, x_half), x_half)
sine = [r for _, r in sine]

# Saved, a Traced brush keeps its shapes; one saved before they were (engine 1) opens drawing quarter sines.
layer, sharp = start_radii(SHARP)
folder = tempfile.mkdtemp()
path = os.path.join(folder, "shapes.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
layer = oanim.data.layers.active
assert [s["rx"] for s in line_stamps(layer)["stamps"]] == sharp, "its shape kept"
import zipfile
older = os.path.join(folder, "older.oanim")
with zipfile.ZipFile(path) as zin, zipfile.ZipFile(older, "w") as zout:
    for item in zin.infolist():
        data = zin.read(item.filename)
        if item.filename.endswith(".json"):
            text = data.decode("utf-8")
            assert text.count('"engine":6') + text.count('"engine": 6') > 0 or item.filename != "document.json", item.filename
            data = text.replace('"engine":6', '"engine":1').replace('"engine": 6', '"engine": 1').encode("utf-8")
        zout.writestr(item, data)
assert ops.wm.open_mainfile(filepath=older, confirmed="1") == {"FINISHED"}
layer = oanim.data.layers.active
assert [s["rx"] for s in line_stamps(layer)["stamps"]] == sine, "an older Traced brush's tapers as they were drawn"

# --- A tap: a dot where the pen went down, a line of no length (both its points on the tap) ---------------------------
doc = fresh_doc()
ps = 2.0 / doc.height
assert ops.layer.new() == {"FINISHED"}
dot = oanim.data.layers.active
settings(16.0, (0.0, 0.0, 0.0, 1.0), ps)
assert draw([(30.0, -20.0, 0.7, 0.0, 0.0, 0.0)], ps) == {"FINISHED"}
assert dot.shape_count == 1 and dot.point_count == 2, (dot.shape_count, dot.point_count)
for x, y, *_ in dot.points:
    assert close(x, 30.0 * ps, 1e-6) and close(y, -20.0 * ps, 1e-6), ("both ends on the tap", x, y)
stamps = line_stamps(dot)["stamps"]
assert stamps and all(close(s["x"], 30.0, 1e-3) and close(s["y"], -20.0, 1e-3) for s in stamps), stamps

# --- A small stamp's square -------------------------------------------------------------------------------------------
# The first part's stamps are all wider than its 2.5 pixel ramp. A line 3 pixels wide under 5 pixels of
# Anti-aliasing: the ramp is held to the stamp's 3 pixel diameter, so its square grows by half that and a pixel (2.5),
# not by half of 5 (3.5).
doc = fresh_doc()
ps = 2.0 / doc.height
assert ops.layer.new() == {"FINISHED"}
thin = oanim.data.layers.active
settings(3.0, (0.1, 0.2, 0.8, 1.0), ps, antiAliasPx=5.0)
assert draw([(20.0 + 4.0 * i, 10.0, 1.0, 0.012 * i, 0.0, 0.0) for i in range(12)], ps) == {"FINISHED"}
small = line_stamps(thin)
assert small["dabs"] and len(small["dabs"]) == len(small["stamps"]), (len(small["dabs"]), len(small["stamps"]))
for d, s in zip(small["dabs"], small["stamps"]):
    assert 2.0 * min(s["rx"], s["ry"]) < 4.0, ("a stamp narrower than the ramp", s)
    grow = 0.5 * min(5.0, 2.0 * min(s["rx"], s["ry"])) + 1.0
    assert close(d[2], (s["rx"] + grow) * ps, 1e-6) and close(d[3], (s["ry"] + grow) * ps, 1e-6), (d, s, grow)

print("test_traced_vector: all passed")
