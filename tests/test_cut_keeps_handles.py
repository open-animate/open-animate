"""A fill erased, or a sub shape applied to it, keeps what its outline's handles do: every point the outline still runs
through has its handles as they were on every frame, by the timeline's keys and every action's, whichever way round its
outline was drawn, and a handle whose segment is cut the same share of its own on all of them. They were left as shown on
the frame of the cut, on every frame. The points' curvature keys stay too.

Run with:  OpenAnimate --background --python tests/test_cut_keeps_handles.py
"""

import math
import os
import tempfile

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}
FRAMES = (0, 5, 12)
BOX = [(-0.4, -0.4), (0.4, -0.4), (0.4, 0.4), (-0.4, 0.4)]
DOT = [(i * 0.01, 0.0) for i in range(5)]


def fresh(points=BOX):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.frame_current = 0
    doc.auto_key = True
    layer = layers.active
    layer.add_curve(points, closed=True, fill=True)
    ops.mesh.select_none()
    return layer


def bend(layer, frame=12):
    """Its first point's handles turned and pulled out on `frame`, the next one's In too."""
    doc.frame_current = frame
    for index, side, by in ((0, "IN", (-0.3, 0.1)), (0, "OUT", (0.05, -0.4)), (1, "IN", (0.1, -0.3))):
        x, y = layer.points[index][:2]
        layer.place_handle(0, index, side, (x + by[0], y + by[1]), True)
    doc.frame_current = 0


def erase(points):
    ops.wm.tool_draw(mode="FILL_ERASER")
    wm.set_draw(fill_size=0.08, stabilize_window=0)
    rows = ";".join("%r,%r,1.0,%r" % (x, y, 0.008 * i) for i, (x, y) in enumerate(points))
    assert ops.draw.stroke(samples=rows, pixel=repr(2.0 / 1080)) == FIN


def bite(layer):
    """Across the middle of the outline between the first point and the one at the top left of the box."""
    doc.frame_current = 0
    on = [p[:2] for p in layer.points]
    sides = layer.curve_handles(0)
    a = 0
    b = next(i for i, p in enumerate(on) if math.dist(p, BOX[3]) < 1e-6)
    ha, hb = (sides[a][1], sides[b][2]) if b == 3 else (sides[a][2], sides[b][1])
    x, y = (0.125 * (on[a][k] + on[b][k]) + 0.375 * (ha[k] + hb[k]) for k in (0, 1))
    return [(x, y + 0.01 * i) for i in range(5)]


def handles(layer):
    """{frame: {point id: its two handles, as offsets, by the id of the point each runs to}}."""
    out = {}
    for frame in FRAMES:
        doc.frame_current = frame
        points, ids = layer.points, layer.point_ids
        there = out[frame] = {}
        for c in range(layer.curve_count):
            on = layer.curve_points(c)
            for i, (p, (_, *sides)) in enumerate(zip(on, layer.curve_handles(c))):
                there[ids[p]] = {ids[on[(i + step) % len(on)]]: (h[0] - points[p][0], h[1] - points[p][1])
                                 for step, h in zip((-1, 1), sides)}
    doc.frame_current = 0
    return out


def kept(before, after, name, cut=()):
    """Every handle is as it was, but the ones in `cut` ((point, the one it ran to)): one share of theirs on every frame."""
    for point, sides in before[0].items():
        for to, rest in sides.items():
            if (point, to) not in cut:
                for frame in FRAMES:
                    was, now = before[frame][point][to], after[frame][point][to]
                    assert math.dist(was, now) < 2e-5, (name, "point", point, "frame", frame, was, "is", now)
                continue
            (new,) = [t for t in after[0][point] if t not in before[0][point]]
            shares = []
            for frame in FRAMES:
                (bx, by), (ax, ay) = before[frame][point][to], after[frame][point][new]
                assert abs(bx * ay - by * ax) < 1e-5 and bx * ax + by * ay > 0.0, (name, "turned", point, frame)
                shares.append(math.hypot(ax, ay) / math.hypot(bx, by))
            assert shares[0] < 0.95 and max(shares) - min(shares) < 1e-4, (name, "cut alike on each frame", point, shares)


# --- A hole, and a bite out of the edge between the first point and the last, both ways round. --------------------------
for turned in (False, True):
    for name, where in (("hole", None), ("bite", bite)):
        layer = fresh([BOX[0]] + BOX[:0:-1] if turned else BOX)
        bend(layer)
        before = handles(layer)
        ids = layer.point_ids
        assert math.dist(before[0][ids[0]][ids[1]], before[12][ids[0]][ids[1]]) > 0.1, "it moves"
        end = ids[1] if turned else ids[3]
        # (An undo step of its own.)
        ops.mesh.select_all()
        ops.mesh.select_none()
        erase(where(layer) if where else DOT)
        cut = {(ids[0], end), (end, ids[0])} if name == "bite" else ()
        after = handles(layer)
        kept(before, after, (name, turned), cut)
        # Undone, and done again, saved and opened.
        ops.ed.undo()
        kept(before, handles(layer), (name, turned, "undone"))
        ops.ed.redo()
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "cut.oanim")
            assert ops.wm.save_as_mainfile(filepath=path) == FIN and ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
        layer = layers.active
        kept(before, handles(layer), (name, turned, "opened"), cut)

# --- Cut on the posed frame: as much is left of each handle on the others. ------------------------------------------------
layer = fresh()
bend(layer)
before = handles(layer)
ids = layer.point_ids
doc.frame_current = 12
wm.set_edit_mode("EDIT_FRAME_0")
erase(DOT)
kept(before, handles(layer), "on frame 12")

# --- Handles with no length on frame 0, pulled out on frame 12. ---------------------------------------------------------
for turned in (False, True):
    layer = fresh([BOX[0]] + BOX[:0:-1] if turned else BOX)
    for index in (0, 1):
        for side in ("IN", "OUT"):
            layer.place_handle(0, index, side, layer.points[index][:2], True)
    bend(layer)
    before = handles(layer)
    erase(DOT)
    after = handles(layer)
    kept(before, after, ("no length", turned))

# --- In an action. ----------------------------------------------------------------------------------------------------------
assert ops.wm.read_homefile(confirmed="1") == FIN
doc.auto_key = True
ops.layer.new_bone()
rig = layers.active
ops.layer.new()
layer = layers.active
if layer.parent is None:
    assert ops.layer.move_to_group(group=str(rig.id)) == FIN
layers.active = layer
layer.add_curve(BOX, closed=True, fill=True)
ops.mesh.select_none()
layers.active = rig
assert ops.anim.action_new(name="Swing") == FIN
layers.active = layer
bend(layer)
before = handles(layer)
layers.active = rig
assert ops.anim.action_set(name="") == FIN
layers.active = layer
ids = layer.point_ids
assert math.dist(before[0][ids[0]][ids[1]], handles(layer)[12][ids[0]][ids[1]]) < 1e-6, "only the action moves it"
erase(DOT)
layers.active = rig
assert ops.anim.action_set(name="Swing", layer=str(rig.id)) == FIN
layers.active = layer
kept(before, handles(layer), "action")

# --- Curvature keys. --------------------------------------------------------------------------------------------------------
layer = fresh()
layer.key_whole_drawing = False
layer.keyframe_insert("curves[0].points[2].curvature", 12)
keyed = [k["frame"] for k in layer.keyframes("curves[0].points[2].curvature")]
assert 12 in keyed, keyed
ids = layer.point_ids
erase(bite(layer))
for c in range(layer.curve_count):
    for i, p in enumerate(layer.curve_points(c)):
        frames = [k["frame"] for k in layer.keyframes("curves[%d].points[%d].curvature" % (c, i))]
        assert (frames == keyed) == (layer.point_ids[p] == ids[2]), ("curvature keys", c, i, frames)

# --- A sub shape applied. ---------------------------------------------------------------------------------------------------
layer = fresh()
bend(layer)
before = handles(layer)
ids = layer.point_ids
assert layer.add_primitive("CIRCLE", [(-0.1, -0.1), (0.1, 0.1)], fill=True)
ops.mesh.select_none()
(parent,) = [s for s, (_, curves) in zip(layer.shape_ids, layer.shapes) if 0 in curves]
(child,) = [s for s in layer.shape_ids if s != parent]
assert ops.mesh.shape_parent_set(shape=str(child), parent=str(parent)) == FIN
assert ops.mesh.shape_op_set(shape=str(child), op="SUBTRACT") == FIN
assert ops.mesh.shape_apply(shape=str(child)) == FIN
kept(before, handles(layer), "applied")
print("Cut keeps handles tests passed")
