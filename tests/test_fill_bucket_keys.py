"""The Fill Bucket between lines that are keyed (data/vector_fill.hh): the fill takes keys that hold it on the lines on
every frame they are keyed on, turned handles too; a corner where two lines cross is where they cross there, a gap's bridge
goes from end to end; from another layer's line art, and in an action both layers are in.

Run with:  OpenAnimate --background --python tests/test_fill_bucket_keys.py
"""

import json
import math
import os
import tempfile
import zipfile

import oanim

ops = oanim.ops
layers = oanim.data.layers
doc = oanim.data.document
W, H = doc.width, doc.height
PS = 2.0 / H
LW = 0.01


def fresh():
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    doc.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    oanim.wm.set_draw(line_color=(0.1, 0.1, 0.1, 1.0), fill_color=(1.0, 0.0, 0.0, 1.0), line_width=LW)
    return layers.active


def by_name(name):
    return [l for l in layers.all() if l.name == name][0]


def bucket(u, v, **kw):
    """A click at (u, v), document units."""
    args = {"x": str(int(u / PS + W / 2)), "y": str(int(H / 2 - v / PS)), "sample": "ACTIVE", "close_gaps": "0"}
    args.update({k: str(v) for k, v in kw.items()})
    return ops.draw.fill_bucket(**args)


def line(layer, pts, closed=False, sharp=True):
    before = layer.point_count
    layer.add_curve(pts, closed=closed)
    if sharp:
        layer.select_points(range(layer.point_count), False)
        layer.select_points(range(before, layer.point_count))
        assert ops.mesh.peak() == {"FINISHED"}
    layer.select_points(range(layer.point_count), False)


def pose(layer, frame, points, turn=0.0, size=1.0, move=(0.0, 0.0)):
    """Turns (degrees), sizes and moves points of the layer on a frame, keyed."""
    doc.frame_current = frame
    layers.active = layer
    layer.select_points(range(layer.point_count), False)
    layer.select_points(points)
    if turn:
        assert ops.mesh.rotate(angle=str(turn)) == {"FINISHED"}
    if size != 1.0:
        assert ops.mesh.resize(scale_x=str(size), scale_y=str(size)) == {"FINISHED"}
    if move != (0.0, 0.0):
        assert ops.mesh.translate(move_x=str(move[0]), move_y=str(move[1])) == {"FINISHED"}
    layer.select_points(range(layer.point_count), False)


def fill_of(layer):
    for i in range(len(layer.shapes)):
        st = layer.shape_style(i)
        if st["has_fill"] and not st["has_outline"]:
            return i
    raise AssertionError("no fill")


def bezier(layer, curve, seg):
    P, C = layer.shown()[0], layer.shown()[1]
    pts = C[curve][0]
    a, b = pts[seg], pts[(seg + 1) % len(pts)]
    return [P[a[0]][:2], a[2], b[1], P[b[0]][:2]]


def at(c, t):
    s = 1 - t
    w = (s * s * s, 3 * s * s * t, 3 * s * t * t, t * t * t)
    return tuple(sum(w[k] * c[k][i] for k in range(4)) for i in (0, 1))


def trace(layer, curves, n=400):
    out = []
    for c in curves:
        pts, closed = layer.shown()[1][c][0], layer.shown()[1][c][1]
        for s in range(len(pts) - (0 if closed else 1)):
            b = bezier(layer, c, s)
            out += [at(b, k / n) for k in range(n + 1)]
    return out


def off(layer, art=None, lines=None):
    """How far the fill's outline is from the lines, at most, on the frame shown."""
    art = art or layer
    f = fill_of(layer)
    mine = [c for c in layer.shapes[f][1]]
    if lines is None:
        lines = [c for i in range(len(art.shapes)) if not (art is layer and i == f) for c in art.shapes[i][1]]
    near = trace(art, lines)
    return max(min(math.dist(p, q) for q in near) for p in trace(layer, mine, 6))


def check(name, layer, art=None, frames=(0, 10, 20), most=2e-3):
    for f in frames:
        doc.frame_current = f
        assert off(layer, art) < most, (name, "frame", f, "off by", off(layer, art))
    doc.frame_current = 0


SQUARE = [(-0.3, -0.3), (0.3, -0.3), (0.3, 0.3), (-0.3, 0.3)]

# --- A closed line turned, sized and moved, one of its points on another frame too: straight sides and curved. --------------
for sharp in (True, False):
    for whole in (True, False):
        layer = fresh()
        layer.key_whole_drawing = whole
        line(layer, SQUARE, closed=True, sharp=sharp)
        pose(layer, 10, range(4), turn=40, size=1.3, move=(0.2, 0.1))
        pose(layer, 20, [1], move=(0.3, -0.2))
        doc.frame_current = 0
        before = len(oanim.wm.undo_history()[0])
        assert bucket(0.0, 0.0) == {"FINISHED"}
        assert len(oanim.wm.undo_history()[0]) == before + 1
        # Between the keys too, each point timed as the line's own.
        check(("square", sharp, whole), layer, frames=(0, 3, 5, 10, 15, 20))

# --- Lines crossing, one moved and one turned: the corners stay where they cross, still ones still. -------------------------
layer = fresh()
for pts in ([(-0.5, -0.2), (0.5, -0.2)], [(-0.5, 0.2), (0.5, 0.2)], [(-0.2, -0.5), (-0.2, 0.5)], [(0.2, -0.5), (0.2, 0.5)]):
    line(layer, pts)
pose(layer, 10, [6, 7], move=(0.15, 0.0))
pose(layer, 20, [2, 3], turn=15)
doc.frame_current = 0
assert bucket(0.0, 0.0) == {"FINISHED"}
check("crossing", layer)
doc.frame_current = 10
assert sorted((round(p[0], 3), round(p[1], 3)) for p in layer.points[8:]) == [(-0.2, -0.2), (-0.2, 0.2), (0.35, -0.2), (0.35, 0.2)]

# --- A gap shut by a bridge: it goes with the ends, no hole between the fill and them. --------------------------------------
layer = fresh()
y = 5 * PS + LW / 2
line(layer, [(0.3, y), (0.3, 0.3), (-0.3, 0.3), (-0.3, -0.3), (0.3, -0.3), (0.3, -y)])
pose(layer, 10, range(6), turn=50, size=1.2)
doc.frame_current = 0
assert bucket(0.0, 0.0, close_gaps=14) == {"FINISHED"}
doc.frame_current = 10
a = math.radians(50)
turned = lambda x, y: (1.2 * (x * math.cos(a) - y * math.sin(a)), 1.2 * (x * math.sin(a) + y * math.cos(a)))
f = fill_of(layer)
assert layer.shape_contains(f, turned(0.298, 0.0)) and layer.shape_contains(f, turned(-0.29, -0.29))
assert not layer.shape_contains(f, turned(0.31, 0.0)), "the bridge stays between the ends"

# --- Another layer's line art, turned, sized and mirrored against the one filled. -------------------------------------------
# (Between two keys Smooth eases across and up apart, so there turned layers are only near.)
fresh()
for name in ("Art", "Colour"):
    assert ops.layer.new() == {"FINISHED"}
    layers.active.name = name
art = by_name("Art")
line(art, SQUARE, closed=True, sharp=False)
art.line_art = True
art.rotation, art.scale_x, art.scale_y = 20.0, -0.7, 0.9
colour = by_name("Colour")
colour.rotation, colour.scale_x, colour.scale_y = -35.0, 1.2, 1.2
pose(by_name("Art"), 10, range(4), turn=150)
pose(by_name("Art"), 20, [1, 2], move=(0.2, 0.1))
doc.frame_current = 0
layers.active = by_name("Colour")
assert bucket(0.0, 0.0, sample="LINE_ART") == {"FINISHED"}
check("another layer", by_name("Colour"), by_name("Art"), frames=(0, 10, 20))

# --- In an action both are in; taken away and put back; saved and opened. ----------------------------------------------------
fresh()
assert ops.layer.new_bone() == {"FINISHED"}
layers.active.name = "Rig"
for name in ("Art", "Colour"):
    assert ops.layer.new() == {"FINISHED"}
    layers.active.name = name
    assert ops.layer.move_to_group(group=str(by_name("Rig").id)) == {"FINISHED"}
line(by_name("Art"), SQUARE, closed=True, sharp=False)
by_name("Art").line_art = True
layers.active = by_name("Rig")
assert ops.anim.action_new(name="wave") == {"FINISHED"}
pose(by_name("Art"), 10, range(4), turn=40)
assert ops.anim.action_set(name="") == {"FINISHED"}
pose(by_name("Art"), 20, [1, 2], move=(0.2, 0.1))
doc.frame_current = 0
layers.active = by_name("Colour")
assert bucket(0.0, 0.0, sample="LINE_ART") == {"FINISHED"}
assert ops.ed.undo() == {"FINISHED"} and by_name("Colour").point_count == 0
assert ops.ed.redo() == {"FINISHED"}
with tempfile.TemporaryDirectory() as folder:
    path = os.path.join(folder, "fill.oanim")
    assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
    for opened in (False, True):
        if opened:
            assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
        check(("the main timeline", opened), by_name("Colour"), by_name("Art"))
        layers.active = by_name("Rig")
        assert ops.anim.action_set(name="wave") == {"FINISHED"}
        check(("the action", opened), by_name("Colour"), by_name("Art"))
        assert ops.anim.action_set(name="") == {"FINISHED"}

# --- Frame 0 is the setup the fill's keys are changes from: nothing is keyed off it there -----------------------------------------
art = fresh()
oanim.wm.set_draw(line_width=0.02)
art.add_primitive("CIRCLE", [(-0.35, -0.35), (0.35, 0.35)], fill=False)
ops.mesh.select_none()
line(art, [(-0.6, -0.1), (0.0, 0.1), (0.6, -0.05)], sharp=False)
pose(art, 10, [1, 2, art.point_count - 2], turn=30, move=(0.08, 0.03))
doc.frame_current = 0
assert bucket(0.0, 0.2) == {"FINISHED"}
with tempfile.TemporaryDirectory() as folder:
    path = os.path.join(folder, "zero.oanim")
    assert ops.wm.save_copy(filepath=path) == {"FINISHED"}
    with zipfile.ZipFile(path) as z:
        saved = json.loads(z.read("document.json"))


def frame_zero_keys(node, name=""):
    """Every value keyed on frame 0 for a point or a handle, wherever it is in the file."""
    if isinstance(node, dict):
        for key, value in node.items():
            yield from frame_zero_keys(value, key)
    elif isinstance(node, list):
        for item in node:
            if name in ("handle_in_keys", "handle_out_keys", "pos_keys") and isinstance(item, dict) and item.get("frame") == 0:
                yield name, item["value"]
            else:
                yield from frame_zero_keys(item, name)


zeros = list(frame_zero_keys(saved))
assert zeros and all(math.hypot(*value) == 0.0 for _, value in zeros), [z for z in zeros if math.hypot(*z[1])]

print("test_fill_bucket_keys: ok")
