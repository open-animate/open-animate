"""I on a layer with one number of its Location 2-Way Linked, Auto Keying off: the linked number's edit is keyed on the
side read, whose keys the link plays. Only an edit is: with just the other number moved the side read gets no key.

Run with:  OpenAnimate --background --python tests/test_one_number_link_insert_key.py
"""

import json

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}


def look(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def frames(layer, path="position"):
    return [k["frame"] for k in layer.keyframes(path)]


def linked(keys=True):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    a = layers.active
    a.name = "Leader"
    ops.layer.new()
    b = layers.active
    b.name = "Follower"
    if keys:
        doc.frame_current = 20
        a.location_x = 0.2
    look(0)
    target = dict(layer=str(b.id), path="position", component="0")
    assert ops.anim.driver_add(vars=json.dumps([{"name": "v", "layer": a.id, "path": "position", "component": 0}]),
                               expression="v", **target) == FIN
    assert ops.anim.driver_two_way(**target) == FIN
    look(12)
    doc.auto_key = False
    layers.active = b
    return a, b


# The linked number edited: keyed on the side read, on this frame alone.
a, b = linked()
b.location_x = 0.7
b.location_y = 0.4
assert ops.anim.keyframe_insert() == FIN
look(12)
assert abs(b.location_x - 0.7) < 1e-5 and abs(b.location_y - 0.4) < 1e-5, (b.location_x, b.location_y)
assert abs(a.location_x - 0.7) < 1e-5 and frames(a) == [0, 12, 20], (a.location_x, frames(a))
look(20)
assert abs(b.location_x - 0.2) < 1e-5

# Keyed there already: the edit after it too.
look(12)
b.location_x = -0.3
assert ops.anim.keyframe_insert() == FIN
look(12)
assert abs(b.location_x + 0.3) < 1e-5 and frames(a) == [0, 12, 20]

# The side read with no keys at all: an edit of it is there on every frame, as of any property with none.
a, b = linked(keys=False)
b.location_x = 0.7
assert ops.anim.keyframe_insert() == FIN
look(24)
assert abs(b.location_x - 0.7) < 1e-5 and frames(a) == [], (b.location_x, frames(a))

# Only the other number moved: nothing of the side read is keyed.
a, b = linked()
b.location_y = 0.5
assert ops.anim.keyframe_insert() == FIN
look(12)
assert abs(b.location_y - 0.5) < 1e-5 and 12 in frames(b)
assert frames(a) == [0, 20], frames(a)

# Nor with the side read's own other number moved, which isn't linked.
a, b = linked()
a.location_y = 0.3
ops.layer.select_none()
layers.active = b
b.location_y = 0.5
assert ops.anim.keyframe_insert() == FIN
assert frames(a) == [0, 20], frames(a)

# An edit not keyed isn't by something else done on the frame.
a, b = linked()
b.location_x = 0.7
ops.layer.select_none()
look(12)
assert frames(a) == [0, 20], frames(a)
print("test_one_number_link_insert_key: OK")
