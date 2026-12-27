"""Convert To (ops/layer_convert_ops.cc): a raster or media layer traced to a vector one (data/raster_trace.hh), and a
media or vector layer made a raster one. The layer keeps its transform, its keys and its place; Keep Original makes a
new layer instead. Undo and the ViewportActionPanel.

Run with:  OpenAnimate --background --python tests/test_layer_convert.py
A vector layer is drawn by OpenGL: background runs only check what doesn't need it. Run it in a window (a private copy,
over remote control) for the whole check.
"""

import math
import os

import _oanim
import oanim

wm, ops, layers = oanim.wm, oanim.ops, oanim.data.layers
doc = oanim.data.document
HERE = os.path.dirname(os.path.abspath(__file__)) if "__file__" in globals() else os.path.join(os.getcwd(), "tests")
MEDIA = os.path.join(HERE, "data", "media")
W, H = doc.width, doc.height
PS = 2.0 / H


class Push(oanim.types.Operator):
    idname = "test.push"
    label = "Push"

    def execute(self, context):
        layers.active.name = layers.active.name
        return {"FINISHED"}


oanim.utils.register_class(Push)


def home():
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0


def fresh():
    home()
    assert ops.layer.new_raster() == {"FINISHED"}
    layer = layers.active
    assert abs(layer.raster_info["pixel_size"] - PS) < 1e-9, layer.raster_info
    return layer


def fill(layer, x0, y0, x1, y1, color=(1.0, 0.0, 0.0, 1.0)):
    """The layer's own pixels [x0, x1) x [y0, y1), from its middle, rows up."""
    _oanim.layer_raster_fill(layer.id, x0, y0, x1, y1, *color)


def near(a, b, by=0.01):
    return all(abs(u - v) <= by for u, v in zip(a, b))


def put(layer, position=None, scale=None):
    if position:
        layer.location_x, layer.location_y = position
    if scale:
        layer.scale_x, layer.scale_y = scale


def put_at(layer):
    return (layer.location_x, layer.location_y, layer.scale_x, layer.scale_y)


def holds(layer, x, y, shape=None):
    """Whether a shape's fill covers the layer's pixel (x, y)."""
    which = range(layer.shape_count) if shape is None else [shape]
    return any(_oanim.layer_shape_contains(layer.id, s, (x + 0.5) * PS, (y + 0.5) * PS) for s in which)


def points(layer):
    return [p[:2] for p in layer.points]


def places(layer):
    return [(x / PS, y / PS) for x, y in points(layer)]


def extent(layer):
    xs, ys = zip(*places(layer))
    return min(xs), min(ys), max(xs), max(ys)


def trace(**options):
    ops.test.push()  # what was filled by hand is in no step of its own
    return ops.layer.trace_to_vector(**{k: str(v) for k, v in options.items()})


# --- Trace: a square is four corners, right on its edge. ---------------------------------------------------------------
layer = fresh()
name, lid = layer.name, layer.id
fill(layer, -40, -20, 60, 30, (0.2, 0.4, 0.6, 1.0))
assert trace() == {"FINISHED"}
layer = layers.active
assert (layer.id, layer.name, layer.type) == (lid, name, "VECTOR"), "the layer itself changes"
assert (layer.shape_count, layer.curve_count) == (1, 1)
assert near(extent(layer), (-40, -20, 60, 30), 0.6), extent(layer)
assert layer.point_count == 4, places(layer)
assert all(len([1 for p in places(layer) if near(p, c, 0.6)]) == 1 for c in [(-40, -20), (60, -20), (60, 30), (-40, 30)])
style = layer.shape_style(0)
assert style["has_fill"] and not style["has_outline"], style
assert near(style["fill"], (0.2, 0.4, 0.6, 1.0)), style["fill"]
assert ops.ed.undo() == {"FINISHED"}
assert layers.active.type == "RASTER" and layers.active.raster_pixel(0, 0)[3] > 0.99, "undone as one step"
assert ops.ed.redo() == {"FINISHED"} and layers.active.type == "VECTOR"

# --- Areas apart are shapes apart; gaps are holes; an island in a hole is a shape; colours touching are one. ----------
layer = fresh()
fill(layer, -100, -100, 100, 100, (0.1, 0.1, 0.9, 1.0))
fill(layer, -60, -60, 60, 60, (0, 0, 0, 0))
fill(layer, -20, -20, 20, 20, (0.9, 0.1, 0.1, 1.0))
fill(layer, 150, -10, 170, 10, (0.1, 0.9, 0.1, 1.0))
fill(layer, 170, -10, 180, 10, (0.9, 0.9, 0.1, 1.0))
assert trace() == {"FINISHED"}
layer = layers.active
assert (layer.shape_count, layer.curve_count) == (3, 4), (layer.shape_count, layer.curve_count)
assert holds(layer, 80, 80) and not holds(layer, 40, 40) and holds(layer, 0, 0)
assert holds(layer, 155, 0) and holds(layer, 175, 0) and not holds(layer, 120, 0)
assert near(layer.shape_style(0)["fill"], (0.1, 0.1, 0.9, 1.0)), "the biggest first, at the back"
assert near(layer.shape_style(1)["fill"], (0.9, 0.1, 0.1, 1.0)) and holds(layer, 0, 0, 1) and not holds(layer, 80, 80, 1)
assert near(layer.shape_style(2)["fill"], (0.1, 0.9, 0.1, 1.0)), "the colour most of it has"

# --- Touching only at a corner: both round it, whichever way it goes, nothing lost. ------------------------------------
for flip in (1, -1):
    layer = fresh()
    fill(layer, -50, -50 if flip > 0 else 0, 0, 0 if flip > 0 else 50)
    fill(layer, 0, 0 if flip > 0 else -50, 50, 50 if flip > 0 else 0)
    assert trace() == {"FINISHED"}
    layer = layers.active
    assert holds(layer, -25, -25 * flip) and holds(layer, 25, 25 * flip)
    assert not holds(layer, 25, -25 * flip) and not holds(layer, -25, 25 * flip)
    assert (layer.shape_count, layer.curve_count) == (1, 1), (layer.shape_count, layer.curve_count)
    assert wm.redo_last(threshold="60") == "FINISHED"
    assert (layers.active.shape_count, layers.active.curve_count) == (2, 2), "apart once their corner isn't solid"


# --- A soft edge is followed to a part of a pixel; a circle is a few smooth points. ------------------------------------
def disc(layer, cx, cy, r, color=(0.0, 0.0, 0.0)):
    for y in range(int(cy - r) - 2, int(cy + r) + 3):
        start = last = None
        for x in range(int(cx - r) - 2, int(cx + r) + 4):
            a = min(max(r + 0.5 - math.hypot(x + 0.5 - cx, y + 0.5 - cy), 0.0), 1.0)
            if a != last:
                if last:
                    fill(layer, start, y, x, y + 1, (*color, last))
                start, last = x, a


layer = fresh()
disc(layer, 3.3, 7.7, 30.0)
assert trace() == {"FINISHED"}
layer = layers.active
assert layer.shape_count == 1 and 3 <= layer.point_count <= 12, layer.point_count
for k in range(64):
    c, s = math.cos(k * math.tau / 64), math.sin(k * math.tau / 64)
    inside = _oanim.layer_shape_contains(layer.id, 0, (3.3 + 29.3 * c) * PS, (7.7 + 29.3 * s) * PS)
    outside = _oanim.layer_shape_contains(layer.id, 0, (3.3 + 30.7 * c) * PS, (7.7 + 30.7 * s) * PS)
    assert inside and not outside, k
assert all(abs(math.hypot(x - 3.3, y - 7.7) - 30.0) < 0.5 for x, y in places(layer))

layer = fresh()
fill(layer, -40, -40, 40, 40)
fill(layer, 40, -40, 41, 40, (1.0, 0.0, 0.0, 0.45))
assert trace() == {"FINISHED"}
assert abs(extent(layers.active)[2] - 40.45) < 0.15, extent(layers.active)

# Smoothness: fewer points.
counts = []
for smooth in (0, 50, 100):
    layer = fresh()
    disc(layer, 0.0, 0.0, 25.0)
    disc(layer, 40.0, 10.0, 25.0)
    disc(layer, 80.0, -10.0, 25.0)
    assert trace(smoothness=smooth) == {"FINISHED"}
    counts.append(layers.active.point_count)
assert counts[0] > counts[2] and counts[0] >= counts[1] >= counts[2], counts

# --- Threshold, Ignore Specks, and the colour's own opacity. -----------------------------------------------------------
layer = fresh()
fill(layer, 0, 0, 50, 50, (1.0, 0.0, 0.0, 0.4))
before = _oanim.banner_report()[0]
assert trace() == {"FINISHED"}
assert layers.active.type == "VECTOR" and layers.active.shape_count == 0
report = _oanim.banner_report()
assert report[0] > before and report[1] == "WARNING" and "50% solid" in report[3] and "Threshold" in report[3], report
# The panel runs it again with a lower one.
assert wm.last_operation()[0] == "layer.trace_to_vector", wm.last_operation()
assert wm.redo_last(threshold="30") == "FINISHED"
layer = layers.active
assert layer.shape_count == 1 and near(layer.shape_style(0)["fill"], (1.0, 0.0, 0.0, 0.4)), "as see-through as it was"

layer = fresh()
fill(layer, 0, 0, 100, 100)
fill(layer, 40, 40, 43, 43, (0, 0, 0, 0))
fill(layer, 150, 0, 153, 3)
assert trace() == {"FINISHED"}
assert (layers.active.shape_count, layers.active.curve_count) == (1, 1), "nine pixels are a speck"
assert wm.redo_last(specks="5") == "FINISHED"
assert (layers.active.shape_count, layers.active.curve_count) == (2, 3)

# --- Trace By Darkness: a drawing on paper, picked by itself. ----------------------------------------------------------
layer = fresh()
fill(layer, -100, -100, 100, 100, (1.0, 1.0, 1.0, 1.0))
fill(layer, -30, -10, 30, 10, (0.1, 0.0, 0.2, 1.0))
assert trace() == {"FINISHED"}
layer = layers.active
assert layer.shape_count == 1 and near(extent(layer), (-30, -10, 30, 10), 0.6), extent(layer)
assert near(layer.shape_style(0)["fill"], (0.1, 0.0, 0.2, 1.0))
assert wm.last_operation()[1]["trace_by"] == "DARKNESS", wm.last_operation()
assert wm.redo_last(trace_by="OPACITY") == "FINISHED"
assert near(extent(layers.active), (-100, -100, 100, 100), 0.6)

# --- Its transform stays, and its place in the stack; Keep Original makes a copy above, hidden beneath. ----------------
layer = fresh()
fill(layer, 10, 10, 60, 40)
put(layer, (0.3, -0.2))
layer.rotation = 30.0
put(layer, scale=(2.0, -0.5))
layer.opacity = 0.6
doc.frame_current = 12
layer.keyframe_insert("position")
doc.frame_current = 0
keys = [tuple(k) if not isinstance(k, dict) else k for k in layer.keyframes("position")]
world = [layer.to_document((x * PS, y * PS)) for x, y in ((10, 10), (60, 40))]
assert trace(keep_original=1) == {"FINISHED"}
made = layers.active
flat = [l.id for l in layers.all()]
assert made.id != layer.id and flat.index(made.id) == flat.index(layer.id) - 1, flat
assert not layer.visible and layer.type == "RASTER" and made.visible and made.name != layer.name
assert near(put_at(made)[:2], (0.3, -0.2)) and abs(made.rotation - 30.0) < 1e-3 and near(put_at(made)[2:], (2.0, -0.5))
assert abs(made.opacity - 0.6) < 1e-6 and len(made.keyframes("position")) == len(keys) > 0
assert near(extent(made), (10, 10, 60, 40), 0.6), "traced in its own space"
assert all(near(made.to_document((x * PS, y * PS)), w, 1e-4) for (x, y), w in zip(((10, 10), (60, 40)), world))

# Every picked layer, and one undo step.
layer = fresh()
fill(layer, 0, 0, 30, 30)
first = layer.id
ops.layer.new_raster()
second = layers.active
fill(second, 0, 0, 30, 30)
layer.selected = True
assert trace() == {"FINISHED"}
kinds = {l.id: l.type for l in layers.all()}
assert kinds[first] == kinds[second.id] == "VECTOR" and layers.active.id == second.id
ops.ed.undo()
kinds = {l.id: l.type for l in layers.all()}
assert kinds[first] == kinds[second.id] == "RASTER"

# Nothing painted, or locked: says so, nothing changes.
layer = fresh()
before = _oanim.banner_report()[0]
assert trace() == {"CANCELLED"} and layers.active.type == "RASTER"
assert _oanim.banner_report()[0] > before and "nothing is painted" in _oanim.banner_report()[3]
fill(layer, 0, 0, 30, 30)
layer.locked = True
assert trace() == {"CANCELLED"} and layers.active.type == "RASTER" and "locked" in _oanim.banner_report()[3]

# --- Media to Raster: the clip's own picture, untransformed; the layer's transform on top. -----------------------------
home()
assert ops.media.add(filepath=os.path.join(MEDIA, "still.png")) == {"FINISHED"}  # 40 x 20, green
layer = layers.active
lid = layer.id
put(layer, (0.25, 0.1))
layer.rotation = 45.0
put(layer, scale=(0.5, 2.0))
assert not layer.render_visible
assert ops.layer.convert_to_raster() == {"FINISHED"}
layer = layers.active
assert (layer.id, layer.type) == (lid, "RASTER") and layer.render_visible and not layer.media_clips
assert near(put_at(layer)[:2], (0.25, 0.1)) and abs(layer.rotation - 45.0) < 1e-3 and near(put_at(layer)[2:], (0.5, 2.0))
ps = layer.raster_info["pixel_size"]
assert abs(ps - 2.0 * W / H / 40) < 1e-5, ("Fit: its 40 pixels across the frame", ps)
inside, outside = layer.raster_pixel(19.5 * ps, 9.5 * ps), layer.raster_pixel(20.5 * ps, 0)
assert near(inside, (0x30 / 255, 0xC0 / 255, inside[2], 1.0), 0.02) and outside[3] == 0.0, (inside, outside)
assert layer.raster_pixel(-19.5 * ps, -9.5 * ps)[3] == 1.0 and layer.raster_pixel(0, 10.5 * ps)[3] == 0.0
ops.ed.undo()
assert layers.active.type == "MEDIA" and layers.active.media_clips and not layers.active.render_visible

# Greyscale and Tint are painted in.
home()
ops.media.add(filepath=os.path.join(MEDIA, "still.png"))
layer = layers.active
layer.media_greyscale = True
assert ops.layer.convert_to_raster() == {"FINISHED"}
r, g, b, a = layers.active.raster_pixel(0, 0)
assert abs(r - g) < 0.01 and abs(g - b) < 0.01 and a == 1.0 and 0.4 < g < 0.7, (r, g, b)

# The frame under the playhead; what is let go is said.
home()
ops.media.add(filepath=os.path.join(MEDIA, "counting.mp4"))
layer = layers.active
doc.frame_current = layer.media_clips[0]["start"] + 24
assert ops.layer.convert_to_raster() == {"FINISHED"}
r, g, b, a = layers.active.raster_pixel(0.001, 0.001)
assert abs(r * 255 - 4 * 30 * 24 / doc.fps) < 16, (r, g, b)
assert "other frames" in _oanim.banner_report()[3] and "sound" in _oanim.banner_report()[3], _oanim.banner_report()
doc.frame_current = 0
ops.media.add(filepath=os.path.join(MEDIA, "tone_then_silence.wav"))
before = _oanim.banner_report()[0]
assert ops.layer.convert_to_raster() == {"CANCELLED"} and layers.active.type == "MEDIA"
assert _oanim.banner_report()[0] > before

# An odd size: its edges where the Media layer had them, or within half a document pixel.
odd = os.path.join(os.environ.get("TEMP", "."), "oanim_convert_odd.png")
import struct
import zlib


def png(path, w, h, at):
    rows = b"".join(b"\0" + b"".join(bytes(at(x, y)) for x in range(w)) for y in range(h))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


png(odd, 5, 3, lambda x, y: (255, 0, 0, 255) if (x, y) == (0, 0) else (0, 0, 255, 255))
home()
ops.media.add(filepath=odd)
assert ops.layer.convert_to_raster() == {"FINISHED"}
layer = layers.active
side = min(2.0 * W / H / 5, 2.0 / 3)
assert abs(layer.raster_info["pixel_size"] - side / 2) < 1e-5
for x, y, want in ((-2.4, 1.4, 1.0), (-1.6, 0.6, 1.0), (-1.4, 1.4, 0.0), (-2.4, 0.4, 0.0), (2.4, -1.4, 0.0)):
    p = layer.raster_pixel(x * side, y * side)
    assert p[3] == 1.0 and abs(p[0] - want) < 0.01, (x, y, p)
assert layer.raster_pixel(2.6 * side, 0)[3] == 0.0 and layer.raster_pixel(0, 1.6 * side)[3] == 0.0

# Stretched out of shape: square pixels over the same place.
home()
ops.media.add(filepath=odd)
layers.active.media_fit = "STRETCH"
assert ops.layer.convert_to_raster() == {"FINISHED"}
layer = layers.active
half = W / H
for x, y, want in ((-half * 0.95, 0.9, 1.0), (half * 0.95, 0.9, 0.0), (-half * 0.95, -0.9, 0.0)):
    p = layer.raster_pixel(x, y)
    assert p[3] > 0.99 and abs(p[0] - want) < 0.02, (x, y, p)
assert layer.raster_pixel(half * 1.1, 0)[3] == 0.0 and layer.raster_pixel(0, 1.1)[3] == 0.0

# Media to Vector: traced at the file's own pixels, stretched or not.
picture = os.path.join(os.environ.get("TEMP", "."), "oanim_convert_square.png")
png(picture, 100, 100, lambda x, y: (200, 0, 0, 255) if 20 <= x < 60 and 10 <= y < 90 else (0, 0, 0, 0))
for fit in ("FIT", "STRETCH"):
    home()
    ops.media.add(filepath=picture)
    layers.active.media_fit = fit
    assert trace() == {"FINISHED"}
    layer = layers.active
    assert layer.type == "VECTOR" and layer.shape_count == 1 and layer.render_visible
    sx = (W / H if fit == "STRETCH" else 1.0) / 50
    xs, ys = zip(*points(layer))
    assert near((min(xs) / sx, max(xs) / sx, min(ys) * 50, max(ys) * 50), (-30, 10, -40, 40), 0.6), (fit, xs, ys)

# Thousands of specks: only the biggest are traced, and it says so.
dots = os.path.join(os.environ.get("TEMP", "."), "oanim_convert_dots.png")
png(dots, 288, 288, lambda x, y: (0, 0, 0, 255 if x % 4 < 2 and y % 4 < 2 or x < 40 and y < 40 else 0))
home()
ops.media.add(filepath=dots)
assert trace(specks=1) == {"FINISHED"}
assert layers.active.shape_count == 5000, layers.active.shape_count
assert "left out" in _oanim.banner_report()[3] and near(layers.active.shape_style(0)["fill"], (0, 0, 0, 1))
assert _oanim.layer_shape_contains(layers.active.id, 0, -1 + 20 / 144, 1 - 20 / 144), "the big one is kept"

# --- Vector to Raster. -------------------------------------------------------------------------------------------------
home()
assert ops.mesh.primitive_box_add() == {"FINISHED"}
layer = layers.active
assert layer.type == "VECTOR"
before = _oanim.banner_report()[0]
if _oanim.render_kept(16, 16, 8.0, 0.0, 0.0, True) is None:
    assert ops.layer.convert_to_raster() == {"CANCELLED"} and layers.active.type == "VECTOR"
    assert _oanim.banner_report()[0] > before and "OpenGL" in _oanim.banner_report()[3]
    print("layer_convert: ok (drawing a vector layer skipped: no OpenGL in a background run)")
else:
    def shot():
        pixels = _oanim.render_kept(W // 2, H // 2, H / 4.0, 0.0, 0.0, True)[0]
        return [pixels[(y * (W // 2) + x) * 4:][:4] for y in range(4, H // 2, 12) for x in range(4, W // 2, 12)]

    def differ(a, b):
        """How many of the places differ by more than an edge's soft pixel may."""
        return sum(max(abs(u - v) for u, v in zip(p, q)) > 40 for p, q in zip(a, b))

    layer.set_shape_style(0, has_fill=True, fill=(0.8, 0.2, 0.1, 1.0), line=(0.0, 0.1, 0.5, 1.0), line_width=0.05)
    put(layer, (0.3, -0.1))
    layer.rotation = 20.0
    put(layer, scale=(0.5, 1.5))
    layer.opacity = 0.5
    lid = layer.id
    ops.test.push()
    want = shot()
    assert sum(p[3] > 0 for p in want) > 50 and max(p[3] for p in want) in range(120, 136)
    assert ops.layer.convert_to_raster() == {"FINISHED"}
    layer = layers.active
    assert (layer.id, layer.type) == (lid, "RASTER") and not layer.modifiers and abs(layer.opacity - 0.5) < 1e-6
    assert near(put_at(layer)[:2], (0.3, -0.1)) and abs(layer.rotation - 20.0) < 1e-3 and near(put_at(layer)[2:], (0.5, 1.5))
    middle = layer.raster_pixel(0, 0)
    assert near(middle, (0.8, 0.2, 0.1, 1.0), 0.02), ("opacity isn't painted in", middle)
    assert differ(shot(), want) <= 2, "it shows as it did"
    ops.ed.undo()
    assert layers.active.type == "VECTOR", layers.active.type
    assert differ(shot(), want) == 0, differ(shot(), want)

    # As detailed as the camera sees it: scaled up, finer pixels.
    layer = layers.active
    put(layer, scale=(4.0, 4.0))
    assert ops.layer.convert_to_raster() == {"FINISHED"}
    assert abs(layers.active.raster_info["pixel_size"] - PS / 4) < PS / 40, layers.active.raster_info

    # Far off the camera, in a hidden, faded, masked group: all of it, at full strength.
    home()
    ops.mesh.primitive_circle_add()
    layer = layers.active
    layer.set_shape_style(0, has_fill=True, fill=(0.1, 0.7, 0.2, 1.0), has_outline=False)
    lid = layer.id
    assert ops.layer.group() == {"FINISHED"}
    group = [l for l in layers.all() if l.type == "GROUP"][0]
    put(group, (25.0, 9.0))
    group.opacity = 0.2
    group.visible = False
    _oanim.layer_set_active(lid)
    xs, ys = zip(*points(layers.active))
    ps = PS
    assert ops.layer.convert_to_raster() == {"FINISHED"}
    layer = layers.active
    assert layer.id == lid and near(layer.raster_pixel(0.5 * (min(xs) + max(xs)), 0.5 * (min(ys) + max(ys))),
                                    (0.1, 0.7, 0.2, 1.0), 0.02)
    for x, y, want in ((max(xs) - 3 * ps, 0, 1.0), (max(xs) + 3 * ps, 0, 0.0), (0, min(ys) + 3 * ps, 1.0),
                       (0, min(ys) - 3 * ps, 0.0)):
        assert abs(layer.raster_pixel(x, y)[3] - want) < 0.02, (x, y, layer.raster_pixel(x, y))

    # The setup drawing, whatever the frame; its points' animation is let go, its layer's isn't.
    home()
    ops.mesh.primitive_box_add()
    layer = layers.active
    layer.set_shape_style(0, has_fill=True, fill=(0.1, 0.2, 0.9, 1.0), has_outline=False)
    xs, ys = zip(*points(layer))
    doc.frame_current = 10
    put(layer, (0.5, 0.0))
    layer.keyframe_insert("position")
    ops.mesh.select_all()
    layer.set_point(0, (xs[0] - 0.5, ys[0] - 0.5))
    ops.mesh.points_keyframe()
    assert ops.layer.convert_to_raster() == {"FINISHED"}
    layer = layers.active
    assert "points' animation" in _oanim.banner_report()[3], _oanim.banner_report()
    assert near(put_at(layer)[:2], (0.5, 0.0)) and len(layer.keyframes("position")) >= 1
    assert layer.raster_pixel(min(xs) - 5 * PS, min(ys) - 5 * PS)[3] == 0.0
    assert layer.raster_pixel(min(xs) + 5 * PS, min(ys) + 5 * PS)[3] > 0.99

    # A raster layer can't mask: says so.
    home()
    ops.mesh.primitive_box_add()
    mask = layers.active.id
    ops.layer.new()
    ops.mesh.primitive_circle_add()
    shown = layers.active
    assert ops.mask.add(sources=[l.name for l in layers.all() if l.id == mask][0], mode="ADD") == {"FINISHED"}
    _oanim.layer_set_active(mask)
    assert layers.active.id == mask and layers.active.masking == [shown.name], layers.active.masking
    assert ops.layer.convert_to_raster() == {"FINISHED"}
    assert "no longer masks in " + shown.name in _oanim.banner_report()[3], _oanim.banner_report()

    # In a group that masks, too.
    home()
    ops.mesh.primitive_box_add()
    mask = layers.active.id
    assert ops.layer.group() == {"FINISHED"}
    group = layers.active.name
    ops.layer.new()
    ops.mesh.primitive_circle_add()
    shown = layers.active
    shown.name = "Through the group"
    if shown.parent:
        ops.layer.move_to_group(group="0")
    assert ops.mask.add(sources=group, mode="ADD") == {"FINISHED"}
    _oanim.layer_set_active(mask)
    for l in layers.all():
        l.selected = l.id == mask
    assert ops.layer.convert_to_raster() == {"FINISHED"}
    assert "no longer masks in " + shown.name in _oanim.banner_report()[3], _oanim.banner_report()

    # Its own Shape Masks are baked into its pixels (as on the setup frame) and go; its Alpha Masks stay live.
    home()
    ops.layer.new()
    cut = layers.active
    cut.name = "cut"
    assert cut.add_primitive("BOX", [(-5.0, -5.0), (0.0, 5.0)], fill=True)
    cut.visible = False
    ops.layer.new()
    art = layers.active
    assert art.add_primitive("BOX", [(-2.0, -2.0), (2.0, 2.0)], fill=True)
    art.set_shape_style(0, fill=(0.1, 0.7, 0.2, 1.0), has_outline=False)
    assert ops.mask.add(sources="cut", mode="ADD") == {"FINISHED"}
    assert ops.mask.add(sources="cut", mode="ADD", kind="ALPHA") == {"FINISHED"}
    assert [m["kind"] for m in art.masks] == ["SHAPE", "ALPHA"], art.masks
    shown_before = _oanim.banner_report()[0]
    assert ops.layer.convert_to_raster() == {"FINISHED"}
    art = layers.active
    assert art.type == "RASTER" and [m["kind"] for m in art.masks] == ["ALPHA"], art.masks
    report = _oanim.banner_report()
    assert report[0] > shown_before and "Shape Masks are baked" in report[3] and "Alpha Masks stay" in report[3], report
    assert art.raster_pixel(-1.0, 0.0)[3] > 0.99, art.raster_pixel(-1.0, 0.0)
    assert art.raster_pixel(1.0, 0.0)[3] == 0.0, ("the Shape Mask is baked in", art.raster_pixel(1.0, 0.0))
    ops.ed.undo()
    art = layers.active
    assert art.type == "VECTOR" and [m["kind"] for m in art.masks] == ["SHAPE", "ALPHA"], art.masks

    # Copies that reference it keep what they show.
    home()
    ops.mesh.primitive_box_add()
    layer = layers.active
    lid = layer.id
    assert ops.layer.make_reference() == {"FINISHED"}
    ref = layers.active
    assert ref.reference_source
    count = ref.point_count
    _oanim.layer_set_active(lid)
    assert ops.layer.convert_to_raster(keep_original="0") == {"FINISHED"}
    ref = [l for l in layers.all() if l.id == ref.id][0]
    assert not ref.reference_source and ref.type == "VECTOR" and ref.point_count == count
    print("layer_convert: ok")
