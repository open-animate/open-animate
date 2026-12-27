"""A line cut by an eraser or the Vector Trimmer looks on every other keyed frame as it did before, less what went: its new ends
have the place, the handle, the width and the bone weights the line had there, by the timeline's keys and an action's. They
followed what was left of their own piece alone, so a line turned on another frame was bent at the cut and one keyed
thinner stayed wide there.

Run with:  OpenAnimate --background --python tests/test_line_cut_follows.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}


def line(ax, ay, bx, by, count=40):
    return [(ax + (bx - ax) * i / (count - 1), ay + (by - ay) * i / (count - 1)) for i in range(count)]


def cut(points, mode="STROKE_ERASER", ends="ROUND"):
    ops.wm.tool_draw(mode=mode)
    wm.set_draw(line_width=0.08, stabilize_window=0, erase="LINES", erase_line="TOUCHED", erase_ends=ends)
    rows = ";".join("%r,%r,1.0,%r" % (x, y, 0.008 * i) for i, (x, y) in enumerate(points))
    assert ops.draw.stroke(samples=rows, pixel=repr(2.0 / 1080)) == FIN
    ops.mesh.select_none()


def fresh(whole=True, points=((-0.6, -0.1), (0.0, 0.3), (0.6, 0.1))):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = True
    layer = layers.active
    layer.key_whole_drawing = whole
    layer.add_curve(list(points))
    ops.mesh.select_none()
    return layer


def segments(layer, frame):
    """Every segment on `frame`, as a Bezier."""
    doc.frame_current = frame
    points, out = layer.points, []
    for c in range(layer.curve_count):
        on, sides = layer.curve_points(c), layer.curve_handles(c)
        for i in range(len(on) - 1):
            out.append((points[on[i]][:2], sides[i][2], sides[i + 1][1], points[on[i + 1]][:2]))
    doc.frame_current = 0
    return out


def at(c, t):
    u = 1.0 - t
    return tuple(c[0][k] * u ** 3 + 3 * c[1][k] * u * u * t + 3 * c[2][k] * u * t * t + c[3][k] * t ** 3 for k in (0, 1))


def off_piece(p, a, b):
    """How far `p` is from the straight piece `a` to `b`."""
    along, there = (b[0] - a[0], b[1] - a[1]), (p[0] - a[0], p[1] - a[1])
    size = along[0] ** 2 + along[1] ** 2
    t = max(0.0, min(1.0, (along[0] * there[0] + along[1] * there[1]) / size)) if size > 0.0 else 0.0
    return math.hypot(there[0] - along[0] * t, there[1] - along[1] * t)


def on_line(before, after, name, eps=1e-3):
    """What is left lies on the line as it was, on each frame."""
    for frame, was in before.items():
        old = [[at(c, i / 100) for i in range(101)] for c in was]
        for c in after[frame]:
            for i in range(11):
                p = at(c, i / 10)
                off = min(off_piece(p, a, b) for piece in old for a, b in zip(piece, piece[1:]))
                assert off < eps, (name, "frame", frame, p, "is off the line by", off)


UP = line(-0.25, -0.6, -0.25, 0.6)
TWICE = UP + line(-0.25, 0.7, 0.2, 0.7) + line(0.2, 0.6, 0.2, -0.6)


def turned():
    assert ops.mesh.rotate(angle="90") == FIN


def halved():
    assert ops.mesh.resize(scale_x=".5", scale_y=".5") == FIN


for whole in (True, False):
    for do in (turned, halved):
        for name, points in (("once", UP), ("twice", TWICE)):
            layer = fresh(whole)
            doc.frame_current = 12
            ops.mesh.select_all()
            do()
            ops.mesh.select_none()
            before = {f: segments(layer, f) for f in (0, 12)}
            count = layer.point_count
            cut(points)
            assert layer.point_count == count + (4 if points is TWICE else 2) and layer.curve_count == (3 if points is TWICE else 2)
            on_line(before, {f: segments(layer, f) for f in (0, 12)}, (do.__name__, name, whole))
            for i in range(layer.point_count):
                assert [k["frame"] for k in layer.keyframes("points[%d].pos" % i)] == [0, 12], (name, i)

# --- Handles keyed, the points still. -------------------------------------------------------------------------------------
layer = fresh(False, ((-0.6, 0.0), (0.6, 0.0)))
layer.place_handle(0, 0, "OUT", (-0.4, 0.5))
layer.place_handle(0, 1, "IN", (0.4, 0.5))
doc.frame_current = 12
layer.place_handle(0, 0, "OUT", (-0.1, -0.7))
layer.place_handle(0, 1, "IN", (0.3, -0.4))
doc.frame_current = 0
before = {f: segments(layer, f) for f in (0, 12)}
cut(UP)
on_line(before, {f: segments(layer, f) for f in (0, 12)}, "handles alone")

# --- The Vector Trimmer. --------------------------------------------------------------------------------------------------------
layer = fresh(points=((-0.6, 0.0), (0.0, 0.4), (0.6, 0.0)))
for x in (-0.3, 0.3):
    layer.add_curve([(x, -0.2), (x, 0.6)])
doc.frame_current = 12
ops.mesh.select_all()
turned()
ops.mesh.select_none()
before = {f: segments(layer, f) for f in (0, 12)}
cut(line(0.0, 0.3, 0.0, 0.5), "TRIMMER")
assert layer.curve_count == 4, layer.curve_count
on_line(before, {f: segments(layer, f) for f in (0, 12)}, "trimmed")

# --- Keyed thinner: as wide at its new ends, and with Eraser Edge the same share of it on both frames. -----------------------------
for ends in ("ROUND", "ERASER_EDGE"):
    layer = fresh(points=((-0.6, 0.0), (0.6, 0.0)))
    wide = layer.radii[0]
    doc.frame_current = 12
    ops.mesh.select_all()
    assert ops.mesh.points_mean_set(what="WIDTH", value="0.4") == FIN
    ops.mesh.select_none()
    doc.frame_current = 0
    cut(UP, ends=ends)
    widths = {}
    for frame in (0, 12):
        doc.frame_current = frame
        widths[frame] = list(layer.radii)
    assert len(widths[0]) >= 4, widths
    for a, b in zip(widths[0], widths[12]):
        assert abs(b / 0.4 - a / wide) < 1e-3, (ends, widths)

# --- In an action, and between two bones. -------------------------------------------------------------------------------------------
assert ops.wm.read_homefile(confirmed="1") == FIN
doc.auto_key = True
ops.layer.select_none()
assert ops.layer.new_bone() == FIN
rig = layers.active
for name, head, tail, parent in (("low", -0.6, 0.0, ""), ("top", 0.0, 0.6, "low")):
    assert ops.armature.bone_add(name=name, head_x=repr(head), head_y="0", tail_x=repr(tail), tail_y="0", parent=parent) == FIN
ops.layer.new()
art = layers.active
if art.parent is None or art.parent.id != rig.id:
    assert ops.layer.move_to_group(group=str(rig.id)) == FIN
layers.active = art
art.add_curve([(-0.5, 0.0), (0.5, 0.0)])
ops.mesh.select_all()
rig.select_bone("low")
rig.select_bone("top", extend=True)
assert ops.weight.automatic() == FIN
ops.mesh.select_none()
ops.armature.select_none()
layers.active = rig
rig.select_bone("top")
assert ops.anim.action_new(name="Swing") == FIN
layers.active = art
doc.frame_current = 8
art.set_point(1, (0.5, 0.8))
before = {f: segments(art, f) for f in (0, 8)}
layers.active = rig
assert ops.anim.action_set(name="") == FIN
layers.active = art
ends = art.bone_weights("top")
cut(UP)
points, top = art.points, art.bone_weights("top")
for i, (x, y, *_) in enumerate(points):
    assert abs(top[i] - (ends[0] + (ends[1] - ends[0]) * (x + 0.5))) < 0.06, ("weights", x, top[i], ends)
layers.active = rig
assert ops.anim.action_set(name="Swing", layer=str(rig.id)) == FIN
layers.active = art
on_line(before, {f: segments(art, f) for f in (0, 8)}, "in the action")
print("Line cut follows tests passed")
