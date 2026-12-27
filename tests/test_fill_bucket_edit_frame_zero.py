"""The Fill Bucket used in Edit Frame 0 on a frame the lines are keyed on: the fill is on them on every keyed frame, as one
made on frame 0 is, where they are turned, stretched, moved, or have a handle turned; between lines that cross, across a gap,
from another layer's lines, and on a layer a bone turns there. Its keys were made as if the lines rested where that frame
shows them, so on all the other frames it stood off them.

Run with:  OpenAnimate --background --python tests/test_fill_bucket_edit_frame_zero.py
"""

import math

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


CROSS = ([(-0.5, -0.2), (0.5, -0.2)], [(-0.5, 0.2), (0.5, 0.2)], [(-0.2, -0.5), (-0.2, 0.5)], [(0.2, -0.5), (0.2, 0.5)])
ARCHES = ([(-0.5, -0.2), (0.0, 0.3), (0.5, -0.2)], [(-0.5, 0.1), (0.0, -0.35), (0.5, 0.1)])


def drawn(layer, lines, sharp=True):
    layers.active = layer
    for pts in lines:
        line(layer, pts, sharp=sharp)
    return layer


def two_poses(layer):
    pose(layer, 10, range(layer.point_count), turn=60)
    pose(layer, 20, range(layer.point_count), turn=20, size=0.7)


def parts_posed(layer):
    pose(layer, 10, [6, 7], move=(0.15, 0.0))
    pose(layer, 20, [2, 3], turn=15)


def handle_turned(layer):
    doc.frame_current = 10
    layer.place_handle(0, 1, "OUT", (0.2, 0.45), True)
    doc.frame_current = 20
    layer.place_handle(1, 1, "IN", (-0.25, -0.2), True)


def stretched(layer):
    pose(layer, 10, range(layer.point_count), move=(0.05, 0.02))
    doc.frame_current = 20
    ops.mesh.select_all()
    assert ops.mesh.resize(scale_x="1.4", scale_y=".6") == {"FINISHED"}
    ops.mesh.select_none()


def filled(layer, frame, spot=(0.0, 0.0), **kw):
    layers.active = layer
    doc.frame_current = frame
    if frame:
        oanim.wm.set_edit_mode("EDIT_FRAME_0")
    assert bucket(*spot, **kw) == {"FINISHED"}, (frame, spot)


for name, lines, sharp, do in (("lines crossing, turned", CROSS, True, two_poses),
                               ("lines crossing, two of them posed", CROSS, True, parts_posed),
                               ("curves turned", ARCHES, False, two_poses), ("curves stretched", ARCHES, False, stretched),
                               ("a handle turned", ARCHES, False, handle_turned)):
    for frame in (0, 10, 20):
        layer = drawn(fresh(), lines, sharp)
        do(layer)
        filled(layer, frame)
        check((name, "filled on", frame), layer)

# --- A gap: its bridge goes from end to end, as when it is filled on frame 0. ------------------------------------------------
made = {}
for frame in (0, 10):
    layer = drawn(fresh(), ([(-0.3, 0.02), (-0.3, 0.3), (0.3, 0.3), (0.3, -0.3), (-0.3, -0.3), (-0.3, -0.02)],))
    two_poses(layer)
    filled(layer, frame, close_gaps="60")
    made[frame] = {}
    for f in (0, 10, 20):
        doc.frame_current = f
        made[frame][f] = trace(layer, layer.shapes[fill_of(layer)][1], 6)
for f in (0, 10, 20):
    worst = max(min(math.dist(p, q) for q in made[0][f]) for p in made[10][f])
    assert worst < 2e-3, ("across a gap, frame", f, "off by", worst)

# --- Another layer's line art, the filled layer empty. ------------------------------------------------------------------------
for frame in (10, 20):
    art = drawn(fresh(), CROSS)
    art.line_art = True
    art.name = "Lines"
    two_poses(art)
    doc.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    layer = layers.active
    layer.name = "Fill"
    filled(layer, frame, sample="LINE_ART")
    check(("another layer's lines, filled on", frame), by_name("Fill"), by_name("Lines"))

# --- A layer a bone turns there: before the bend, the two are as they are without it. -------------------------------------------
for frame in (0, 10, 14):
    fresh()
    ops.layer.select_none()
    assert ops.layer.new_bone() == {"FINISHED"}
    rig = layers.active
    assert ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="0.4", tail_y="0", parent="") == {"FINISHED"}
    assert ops.layer.new() == {"FINISHED"}
    layer = layers.active
    if layer.parent is None or layer.parent.id != rig.id:
        assert ops.layer.move_to_group(group=str(rig.id)) == {"FINISHED"}
    drawn(layer, CROSS)
    assert ops.layer.parent_bone_set(bone="arm", deform="POINTS") == {"FINISHED"}
    two_poses(layer)
    doc.frame_current = 10
    layers.active = rig
    rig.bone_set("arm", angle=0.7)
    ops.armature.select_none()
    filled(layer, frame)
    check(("turned by a bone, filled on", frame), layer)
print("fill bucket in Edit Frame 0: ok", flush=True)
