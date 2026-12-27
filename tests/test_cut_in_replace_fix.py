"""Artwork changed in Edit Frame 0 while a Replace fix is open, on a frame between its keys: there the fix shows the straight way
from pose to pose, which its keys alone don't give, and that isn't an edit. What is cut, painted,
filled or subdivided there stays with the drawing on frame 0, on the fix's keys and between them.

Run with:  OpenAnimate --background --python tests/test_cut_in_replace_fix.py
"""

import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
FIN = {'FINISHED'}
PIXEL = 2.0 / 1080
COLOR = (0.9, 0.3, 0.2, 1.0)
doc.auto_key = True
doc.auto_freeze_keys = False

ops.layer.new_bone()
rig = layers.active
ops.armature.bone_add(name="Bone", head_x="3.0", head_y="3.0", tail_x="3.5", tail_y="3.0")
ops.layer.new()
face = layers.active
face.add_primitive("BOX", [(-0.4, -0.3), (0.4, 0.3)], fill=True)
face.set_shape_style(0, fill=COLOR)
ops.layer.move_to_group(group=str(rig.id))
layers.active = rig


def fresh():
    return next(l for l in layers.all() if l.id == rig.id)


def drawing():
    return next(l for l in layers.all() if l.id == face.id)


REST = [tuple(p[:2]) for p in drawing().points]


def moved(by):
    for i, (x, y) in enumerate(REST):
        drawing().set_point(i, (x, y + by))


def action(name, poses):
    assert ops.anim.action_new(name=name) == FIN
    for frame, by in poses:
        doc.frame_current = frame
        moved(by)
    doc.frame_current = 3
    ops.anim.action_set(name="")
    doc.frame_current = 0


# Right swings the drawing far up halfway and back; the fix goes straight past that.
action("Bone Right", [(12, 1.5), (24, 0.1)])
action("Bone Up", [(24, 0.2)])
fresh().select_bone("Bone")
assert ops.armature.bone_convert(type="CONTROLLER_2D") == FIN
assert ops.armature.controller_side(side="RIGHT", action="Bone Right") == FIN
assert ops.armature.controller_side(side="UP", action="Bone Up") == FIN
doc.frame_current = 5
fresh().bone_set("Bone", knob=(0.0, 24.0))
doc.frame_current = 6
doc.frame_current = 5
fresh().select_bone("Bone")
assert ops.armature.bone_fix_new() == FIN and fresh().bone_fixes[0]["blend"] == "REPLACE"
doc.frame_current = 25
fresh().bone_set("Bone", knob=(24.0, 24.0))
moved(0.4)
# (An operator's undo step takes in what was set before it.)
layers.active = drawing()
ops.mesh.select_all()
assert ops.mesh.translate(move_x="0.0", move_y="0.05") == FIN
FRAMES = (0, 1, 7, 13, 25)


def outline(frame):
    doc.frame_current = frame
    now = drawing().shown()[0]
    return [tuple(p[:2]) for p in now]


def low_high(frame):
    ys = [p[1] for p in outline(frame)]
    xs = [p[0] for p in outline(frame)]
    return min(xs), max(xs), min(ys), max(ys)


was = {f: low_high(f) for f in FRAMES}
high = was[13][3]
assert abs(high - was[1][3]) < 0.5, ("the fix goes past the swing", was)


def stroke(mode, points):
    ops.wm.tool_draw(mode=mode)
    wm.set_draw(fill_size=0.06, line_width=0.06, stabilize_window=0, fill_color=COLOR)
    rows = ";".join("%r,%r,1.0,%r" % (x, y, 0.008 * i) for i, (x, y) in enumerate(points))
    return ops.draw.stroke(samples=rows, pixel=repr(PIXEL))


def subdivide():
    ops.mesh.select_all()
    return ops.mesh.subdivide(number_cuts="1")


def bucket():
    """The box's fill off, and one of the bucket's own put between its lines."""
    drawing().set_shape_style(0, has_fill=False, has_outline=True)
    ps = 2.0 / doc.height
    low = (was[13][2] + high) / 2
    return ops.draw.fill_bucket(x=str(doc.width // 2), y=str(int(doc.height / 2 - low / ps)), sample="ACTIVE", close_gaps="0")


def down(ax, ay, bx, by, n=40):
    return [(ax + (bx - ax) * i / (n - 1), ay + (by - ay) * i / (n - 1)) for i in range(n)]


# How each edit leaves the drawing's box on every frame: taller by the paint put on top, else as it was.
for name, do, taller in (("a bite", lambda: stroke("FILL_ERASER", down(0.0, high + 0.3, 0.0, high - 0.1)), 0.0),
                         ("cut across", lambda: stroke("FILL_ERASER", down(0.0, high + 0.3, 0.0, high - 0.9)), 0.0),
                         ("paint", lambda: stroke("FILL_PEN", down(0.0, high - 0.1, 0.0, high + 0.2)), 0.23),
                         ("subdivided", subdivide, 0.0), ("a bucket's fill", bucket, 0.0)):
    for mode in ("EDIT_FRAME_0",) if name != "subdivided" else ("EDIT_FRAME_0", "POSE"):
        doc.frame_current = 13
        layers.active = drawing()
        wm.set_edit_mode(mode)
        count = len(drawing().points)
        assert do() == FIN, name
        assert len(drawing().points) > count, (name, "put points in")
        for f in FRAMES:
            now = low_high(f)
            then = (*was[f][:3], was[f][3] + taller)
            assert all(abs(a - b) < 6e-3 for a, b in zip(now, then)), (name, mode, "on frame", f, "it was", was[f], "and is", now)
        doc.frame_current = 13
        assert ops.ed.undo() == FIN
        assert len(drawing().points) == count, (name, "undone")

print("cut in a Replace fix: ok")
