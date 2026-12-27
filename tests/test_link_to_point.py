"""A location 2-Way Linked with a point's: what is done to the driven side goes to the point, as to anything else a link
reads. The same with a handle's angle and length. Only that point or handle takes it.

Run with:  OpenAnimate --background --python tests/test_link_to_point.py
"""

import json

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}


def look(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def linked(path, component, whole=True):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    a = layers.active
    a.name = "Shape"
    a.add_curve([(0, 0), (1, 0), (1, 1)], closed=True)
    if not whole:
        assert ops.anim.key_whole_drawing_set(layer=str(a.id), on="0") == FIN
    ops.layer.new()
    b = layers.active
    b.name = "Follower"
    target = dict(layer=str(b.id), path="position", component="0")
    assert ops.anim.driver_add(vars=json.dumps([{"name": "v", "layer": a.id, "path": path, "component": component}]),
                               expression="v", **target) == FIN
    assert ops.anim.driver_two_way(**target) == FIN
    look(12)
    return a, b


def value(layer, path, component, frame):
    return next(k["value"] for k in layer.keyframes(path) if k["frame"] == frame)[component]


for component in (0, 1):
    a, b = linked("points[1].pos", component)
    was = [tuple(p[:2]) for p in a.points]
    b.location_x = 0.7
    look(12)
    assert abs(b.location_x - 0.7) < 1e-5, b.location_x
    want = (1.7, 0) if component == 0 else (1, 0.7)
    assert all(abs(p - q) < 1e-5 for p, q in zip(a.points[1][:2], want)), a.points[1]
    assert [tuple(p[:2]) for i, p in enumerate(a.points) if i != 1] == [p for i, p in enumerate(was) if i != 1]
    # The point moved: the other side follows, as it did.
    a.set_point(1, (1.4, 0.2))
    look(12)
    assert abs(b.location_x - (0.4 if component == 0 else 0.2)) < 1e-5, b.location_x
    look(0)
    assert [tuple(p[:2]) for p in a.points] == was

# Each channel keyed for itself: the point's alone.
a, b = linked("points[1].pos", 0, whole=False)
b.location_x = 0.7
look(12)
assert abs(b.location_x - 0.7) < 1e-5
assert 12 in [k["frame"] for k in a.keyframes("points[1].pos")]
for i in (0, 2):
    assert not a.keyframes("points[%d].pos" % i), i

for handle in ("handle_in", "handle_out"):
    for component in (0, 1):
        path = "curves[0].points[1]." + handle
        a, b = linked(path, component)
        b.location_x = 0.3
        look(12)
        assert abs(b.location_x - 0.3) < 1e-5, (path, component, b.location_x)
        assert abs(value(a, path, component, 12) - 0.3) < 1e-5
        assert abs(value(a, path, 1 - component, 12)) < 1e-5

# On frame 0 a point's change is none: the driven side goes back, the drawing left as it is.
a, b = linked("points[1].pos", 0)
look(0)
b.location_x = 0.3
look(0)
assert abs(b.location_x) < 1e-5 and abs(a.points[1][0] - 1) < 1e-6
print("test_link_to_point: OK")
