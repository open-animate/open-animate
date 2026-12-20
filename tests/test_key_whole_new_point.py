"""Key Whole Drawing and a point added between keys: on the frame shown, the drawing's keys hold what shows there.

A point added to an animated curve (Subdivide, the knife) takes its neighbours' motion: keys on their frames, blended
from theirs, and a setup that puts it where it was added on the frame shown. Between keys its own keys needn't give that
place (its neighbours can be timed differently), so when the edit keys that frame (Key Whole Drawing keys every point
there), its key holds where it shows, not what its keys would give; leaving the frame and coming back leaves it there.

Run with:  OpenAnimate --background --python tests/test_key_whole_new_point.py
"""

import oanim

ops = oanim.ops
layers = oanim.data.layers
doc = oanim.data.document
doc.auto_key = True
doc.auto_freeze_keys = False


def close(a, b, eps=1e-5):
    return all(abs(x - y) < eps for x, y in zip(a, b))


def frames(layer, path):
    return [k["frame"] for k in layer.keyframes(path)]


# --- Subdivide between two points timed differently, on a frame between their keys ------------------------------
ops.layer.new()
line = layers.active
assert line.key_whole_drawing
doc.frame_current = 0
line.add_curve([(0.0, 0.0), (2.0, 0.0)])
doc.frame_current = 40
line.set_point(0, (0.0, 1.0))
line.set_point(1, (2.0, 1.0))
doc.frame_current = 0
for f in (0, 40):
    line.keyframe_set("points[0].pos", f, interp="LINEAR")
    line.keyframe_set("points[1].pos", f, interp="EASE_IN_OUT")
doc.frame_current = 10
y0, y1 = line.points[0][1], line.points[1][1]
assert abs(y0 - y1) > 0.05, "timed differently: they are at different heights between their keys"
ops.mesh.select_none()
line.select_points([0, 1])
assert ops.mesh.subdivide() == {'FINISHED'} and line.point_count == 3
shown = line.points[2][:2]
assert 10 in frames(line, "points[2].pos"), "the edit keyed the frame shown, the new point with the rest"
doc.frame_current = 0
doc.frame_current = 10
assert close(line.points[2][:2], shown), (line.points[2][:2], shown, "the new point stays where it was added")
assert close(line.points[0][:2], (0.0, y0)) and close(line.points[1][:2], (2.0, y1)), "its neighbours as they were"
# Through undo and redo too.
ops.ed.undo()
ops.ed.redo()
doc.frame_current = 0
doc.frame_current = 10
assert close(line.points[2][:2], shown), (line.points[2][:2], shown)

print("key_whole_new_point: ok")
