"""What an eraser cuts free moves on with the drawing: a hole in a fill, the middle left by two cuts across one and the middle
of a line cut twice have none of the points that were keyed or weighted, and stayed where they were cut on every other
frame. They take the motion (the timeline's and every action's), the widths and the bone weights of the place they were
cut from; a new fill or line of its own takes nothing.

Run with:  OpenAnimate --background --python tests/test_cut_pieces_follow.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}
PIXEL = 2.0 / 1080


def fresh(whole=True):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = True
    layer = layers.active
    layer.key_whole_drawing = whole
    return layer


def line(ax, ay, bx, by, count=40):
    return [(ax + (bx - ax) * i / (count - 1), ay + (by - ay) * i / (count - 1)) for i in range(count)]


def stroke(points):
    rows = ";".join("%r,%r,1.0,%r" % (x, y, 0.008 * i) for i, (x, y) in enumerate(points))
    return ops.draw.stroke(samples=rows, pixel=repr(PIXEL))


DOT = line(0.0, 0.0, 0.04, 0.0, 5)
ACROSS = line(-0.1, -0.5, -0.1, 0.5) + line(-0.1, 0.5, 0.1, 0.5) + line(0.1, 0.5, 0.1, -0.5)


def tool(mode, **settings):
    ops.wm.tool_draw(mode=mode)
    wm.set_draw(fill_size=0.08, line_width=0.08, stabilize_window=0, **settings)


def erase(mode, points, **settings):
    tool(mode, **settings)
    assert stroke(points) == FIN
    ops.mesh.select_none()


def places(frame):
    doc.frame_current = frame
    return [p[:2] for p in layers.active.shown()[0]]


def new_points(before):
    """The active layer's points at none of the places in `before`."""
    now = places(0)
    return [i for i, p in enumerate(now) if all(math.dist(p, q) > 1e-6 for q in before)]


def moves_as(where, name, frame=12, eps=2e-3):
    """Every point is on `frame` where `where` takes its place on frame 0."""
    rest, there = places(0), places(frame)
    for i, (p, q) in enumerate(zip(rest, there)):
        assert math.dist(where(p), q) < eps, (name, i, p, "is at", q, "not", where(p))
    doc.frame_current = 0


def shifted(p):
    return p[0] + 0.3, p[1] + 0.2


def box(layer):
    layer.add_primitive("BOX", [(-0.4, -0.3), (0.4, 0.3)], fill=True)


def bar(layer):
    layer.add_curve([(-0.5, 0.0), (0.5, 0.0)])


def shift(frame=12):
    doc.frame_current = frame
    ops.mesh.select_all()
    assert ops.mesh.translate(move_x="0.3", move_y="0.2") == FIN
    ops.mesh.select_none()
    doc.frame_current = 0


BOTH = {"erase": "BOTH", "erase_line": "TOUCHED"}
LINES = {"erase": "LINES", "erase_line": "TOUCHED"}

# --- Moved whole: all of it goes along, whichever eraser cut it, and frame 0 is as it is without keys
for whole in (True, False):
    for name, make, mode, path, settings in (
            ("a hole", box, "FILL_ERASER", DOT, {}),
            ("a hole, lines and fills", box, "STROKE_ERASER", DOT, BOTH),
            ("the middle of a fill", box, "FILL_ERASER", ACROSS, {}),
            ("the middle of a line", bar, "STROKE_ERASER", ACROSS, LINES)):
        layer = fresh(whole)
        make(layer)
        ops.mesh.select_none()
        erase(mode, path, **settings)
        plain = places(0)
        assert not any(layer.keyframes("points[%d].pos" % i) for i in range(layer.point_count)), "nothing keyed takes no keys"
        layer = fresh(whole)
        make(layer)
        shift()
        before = places(0)
        erase(mode, path, **settings)
        assert places(0) == plain, (name, "frame 0")
        assert new_points(before), name
        moves_as(shifted, (name, whole))
        for i in range(layer.point_count):
            assert [k["frame"] for k in layer.keyframes("points[%d].pos" % i)] == [0, 12], (name, i)
        after = places(12)
        doc.frame_current = 0
        ops.ed.undo()
        assert places(0) == before, (name, "undone")
        ops.ed.redo()
        assert places(0) == plain and places(12) == after, (name, "done again")

# --- Turned and scaled: a hole's points are the same ones turned and scaled, in a round fill as in a box
TURN = 0.7


def turned(p):
    c, s = math.cos(TURN) * 0.5, math.sin(TURN) * 0.5
    return p[0] * c - p[1] * s, p[0] * s + p[1] * c


for kind in ("BOX", "CIRCLE"):
    layer = fresh()
    layer.add_primitive(kind, [(-0.4, -0.4), (0.4, 0.4)], fill=True)
    ops.mesh.select_all()
    doc.frame_current = 12
    assert ops.mesh.rotate(angle=repr(math.degrees(TURN))) == FIN
    assert ops.mesh.resize(scale_x="0.5", scale_y="0.5") == FIN
    doc.frame_current = 0
    ops.mesh.select_none()
    before = places(0)
    erase("FILL_ERASER", [(x + 0.15, y + 0.1) for x, y in DOT])
    moves_as(turned, (kind, "turned"))

# --- One end of a line moved: the middle left by two cuts lies where the line lay
layer = fresh()
bar(layer)
doc.frame_current = 12
layer.set_point(1, (0.5, 0.6))
doc.frame_current = 0
ops.mesh.select_none()
erase("STROKE_ERASER", ACROSS, **LINES)
# (Its handles stay level, so it is an S from one end to the other there.)
moves_as(lambda p: (p[0], 0.6 * (p[0] + 0.5) ** 2 * (2.0 - 2.0 * p[0])) if abs(p[0]) < 0.05 else places(12)[places(0).index(p)],
         "one end moved")
assert sum(abs(x) < 0.05 for x, y in places(0)) == 2, places(0)

# --- Keyed widths: the middle of a line is as wide as the line was there, on both frames
layer = fresh()
bar(layer)
doc.frame_current = 12
ops.mesh.select_all()
assert ops.mesh.points_mean_set(what="WIDTH", value="0.4") == FIN
ops.mesh.select_none()
doc.frame_current = 0
erase("STROKE_ERASER", ACROSS, **LINES)
middle = [i for i, p in enumerate(places(0)) if abs(p[0]) < 0.09]
assert len(middle) == 2, places(0)
for frame, width in ((0, 1.0), (12, 0.4)):
    doc.frame_current = frame
    assert all(abs(layer.radii[i] - width) < 1e-4 for i in middle), (frame, list(layer.radii))

# --- The outline's widths too, where a piece of a fill still has some of it
layer = fresh()
box(layer)
doc.frame_current = 12
ops.mesh.select_all()
assert ops.mesh.points_mean_set(what="WIDTH", value="0.4") == FIN
ops.mesh.select_none()
doc.frame_current = 0
wide = list(layer.radii)
erase("FILL_ERASER", ACROSS)
doc.frame_current = 12
assert layer.point_count == 12 and all(abs(r - 0.4) < 1e-4 for r in layer.radii), list(layer.radii)
doc.frame_current = 0
assert all(abs(r - wide[0]) < 1e-4 for r in layer.radii), list(layer.radii)

# --- The Vector Trimmer: the middle of a line, out to the lines it crosses either side, goes along
layer = fresh()
bar(layer)
for x in (-0.3, -0.1, 0.1, 0.3):
    layer.add_curve([(x, -0.2), (x, 0.2)])
shift()
before = places(0)
erase("TRIMMER", line(-0.2, -0.03, -0.2, 0.4) + line(-0.2, 0.4, 0.2, 0.4) + line(0.2, 0.4, 0.2, -0.03))
assert len(new_points(before)) == 4, places(0)
moves_as(shifted, "trimmed")

# --- Erased twice: beside the first hole, and through it; the second goes along with both
layer = fresh()
box(layer)
shift()
erase("FILL_ERASER", DOT)
erase("FILL_ERASER", [(x + 0.2, y) for x, y in DOT])
moves_as(shifted, "two holes")
erase("FILL_ERASER", line(-0.05, 0.0, 0.25, 0.0))
moves_as(shifted, "one hole of two")

# --- A sub shape cut on its own, and through both
for path in ([(x + 0.4, y) for x, y in DOT], DOT):
    layer = fresh()
    box(layer)
    layer.add_primitive("BOX", [(0.2, -0.2), (0.7, 0.2)], fill=True)
    ids = list(layer.shape_ids)
    assert ops.mesh.shape_parent_set(shape=str(ids[1]), parent=str(ids[0])) == FIN
    shift()
    before = places(0)
    erase("FILL_ERASER", path)
    assert new_points(before)
    moves_as(shifted, "a sub shape")

# --- Mirror X: the hole on the other side goes along with that side
layer = fresh()
layer.add_primitive("BOX", [(-0.7, -0.3), (-0.1, 0.3)], fill=True)
layer.add_primitive("BOX", [(0.1, -0.3), (0.7, 0.3)], fill=True)
shift()
assert ops.layer.mirror_x_set(on="1") == FIN
before = places(0)
erase("FILL_ERASER", [(x + 0.4, y) for x, y in DOT])
made = [places(0)[i] for i in new_points(before)]
assert any(x > 0 for x, y in made) and any(x < 0 for x, y in made), made
moves_as(shifted, "mirrored")

# --- In Edit Frame 0, on the frame it is moved to: the hole shows where it was erased, and goes along
layer = fresh()
box(layer)
shift()
doc.frame_current = 12
wm.set_edit_mode("EDIT_FRAME_0")
before = places(12)
erase("FILL_ERASER", [(x + 0.3, y + 0.2) for x, y in DOT])
hole = [p for p in places(12) if all(math.dist(p, q) > 1e-6 for q in before)]
assert hole and all(math.dist(p, (0.32, 0.2)) < 0.08 for p in hole), hole
moves_as(shifted, "in Edit Frame 0")
wm.set_edit_mode("POSE")

# --- In a rig: the hole has weights, and turns with the bones; the points an action moves take it along in that action
fresh()
ops.layer.select_none()
assert ops.layer.new_bone() == FIN
rig = layers.active
for name, head, tail, parent in (("low", -0.6, 0.0, ""), ("top", 0.0, 0.6, "low")):
    assert ops.armature.bone_add(name=name, head_x=repr(head), head_y="0", tail_x=repr(tail), tail_y="0", parent=parent) == FIN
    ops.armature.select_none()
ops.layer.new()
art = layers.active
if art.parent is None or art.parent.id != rig.id:
    assert ops.layer.move_to_group(group=str(rig.id)) == FIN
layers.active = art
box(art)
ops.mesh.select_all()
rig.select_bone("low")
rig.select_bone("top", extend=True)
assert ops.weight.automatic() == FIN
ops.mesh.select_none()
ops.armature.select_none()
layers.active = rig
rig.select_bone("top")
assert ops.anim.action_new(name="Bend") == FIN
layers.active = art
shift(8)
assert doc.action == "Bend"
moves_as(shifted, "the box in its action", 8)
assert ops.anim.action_set(name="") == FIN
before = places(0)
erase("FILL_ERASER", [(x + 0.2, y) for x, y in DOT])
hole = new_points(before)
low, top = art.bone_weights("low"), art.bone_weights("top")
assert hole and all(abs(low[i] + top[i] - 1.0) < 1e-3 for i in hole), [(low[i], top[i]) for i in hole]
assert all(min(top[:4]) < top[i] < max(top[:4]) for i in hole), (top, "between what the fill's corners have")
assert ops.anim.action_set(name="Bend", layer=str(rig.id)) == FIN
moves_as(shifted, "in the action", 8)
assert ops.anim.action_set(name="") == FIN
assert not any(art.keyframes("points[%d].pos" % i) for i in range(art.point_count)), "no keys but the action's"

# --- A frame-by-frame drawing keeps none, and a fill or line drawn apart from the rest takes nothing
fresh()
assert ops.layer.new_fbf_vector() == FIN
layer = layers.active
box(layer)
ops.mesh.select_none()
erase("FILL_ERASER", DOT)
assert layer.point_count > 4 and not any(layer.keyframes("points[%d].pos" % i) for i in range(layer.point_count))

for mode in ("FILL_PEN", "FREEHAND"):
    layer = fresh()
    box(layer)
    shift()
    count = layer.point_count
    tool(mode)
    assert stroke(line(-0.8, 0.7, -0.4, 0.7)) == FIN
    ops.mesh.select_none()
    now, there = places(0), places(12)
    assert layer.point_count > count and now[count:] == there[count:], (mode, "drawn apart, it moves with nothing")
print("Cut pieces follow tests passed")
