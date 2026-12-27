"""The motion path of a point on a Frame by Frame drawing: it follows the drawing shown on each frame, as its layer moves, and
its drawings having no keys, an edit to it is refused and leaves no undo step.

Run: OpenAnimate --background --python tests/test_path_of_frames.py
"""
import oanim

wm, ops, doc, L = oanim.wm, oanim.ops, oanim.data.document, oanim.data.layers

ops.wm.read_homefile(confirmed="1")
doc.auto_key, doc.frame_end = True, 30
ops.layer.new_fbf_vector()
layer = L.active
for frame, x in ((0, 1), (10, 2), (20, 3)):
    doc.frame_current = frame
    if frame:
        ops.fbf.drawing_new(mode="BLANK")
    layer.add_curve([(x, .5), (x + .3, .5), (x, .8)], closed=True, fill=True)
for frame, x in ((0, 0), (12, 1), (25, 0)):
    doc.frame_current = frame
    layer.location_x = x
for other in L.all():
    other.selected = False
L.active = layer
layer.selected = True
doc.motion_paths, doc.path_own_motion = True, False
ops.wm.tool_motion_path()
doc.frame_current = 15
ops.mesh.select_none()
layer.select_points([0])

path = wm.motion_paths(True)[0]["points"]
shown = []
for frame in range(31):
    doc.frame_current = frame
    shown.append(layer.points[0][0] + layer.location_x)
assert len({round(x, 3) for x in shown}) > 4, shown
assert all(abs(p[0] - x) < 1e-4 for p, x in zip(path, shown)), ("each frame's own drawing, moved by its layer", path, shown)
doc.frame_current = 15
ops.mesh.select_none()
layer.select_points([0])

one = dict(layer=str(layer.id), point=str(layer.point_ids[0]))
steps = len(wm.undo_history()[0])
for name, options in (("motion_path_move", dict(frame="15", x="0", y="0")), ("motion_path_key_add", dict(frame="15")),
                      ("motion_path_breakdown", dict(frame="15"))):
    assert getattr(ops.anim, name)(**options, **one) == {"CANCELLED"}, name
for brush in ("GRAB", "SMOOTH"):
    ops.anim.motion_path_stroke(brush=brush, points="2.7,.5;2.9,.7;3,.9", radius="2", strength="1", **one)
assert len(wm.undo_history()[0]) == steps, wm.undo_history()
assert wm.motion_paths(True)[0]["points"] == path, "and the path is as it was"
print("path of frames: ok")
