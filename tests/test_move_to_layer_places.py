"""Points put into another layer on a posed frame stay where they show there.

- Moved (P) from a drawing following a bone as a whole to one bent by its points, or back: the bone's move isn't on them twice,
  nor lost.
- Moved into a layer stretched one way more than the other, between two Smooth keys: they are held where they were by a key.
- Pasted with their keyframes into a drawing keyed whole on other frames: held too, and still there once the frame is left and
  come back to.

Run with:  OpenAnimate --background --python tests/test_move_to_layer_places.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}
SHAPE = [(0.0, -0.2), (0.6, -0.1), (1.2, -0.2), (1.2, 0.2), (0.6, 0.3)]


def named(name):
    return next(l for l in layers.all() if l.name == name)


def look(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def new_file():
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0


def new_drawing(name, points):
    ops.layer.select_none()
    assert ops.layer.new() == FIN
    layers.active.name = name
    named(name).add_curve(points)


def last_shown(name, count):
    return [p[:2] for p in named(name).shown()[0]][-count:]


def off(was, now):
    return max(math.dist(p, q) for p, q in zip(was, now))


# --- One bone, followed one way there and another way here ----------------------------------------------------------
for here, there in (("LAYER", ""), ("LAYER", "POINTS"), ("POINTS", "LAYER"), ("LAYER", "LAYER"), ("POINTS", "POINTS")):
    new_file()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    assert ops.armature.bone_add(name="Arm", head_x="0", head_y="0", tail_x="0.6", tail_y="0.15") == FIN
    for name, points, deform in (("From", SHAPE, here), ("To", [(0.0, -0.5), (0.6, -0.6), (1.2, -0.5)], there)):
        new_drawing(name, points)
        assert ops.layer.move_to_group(group=str(named("Rig").id)) == FIN
        layers.active = named(name)
        if deform:
            assert ops.layer.parent_bone_set(bone="Arm", deform=deform) == FIN
    look(10)
    named("Rig").bone_set("Arm", angle=named("Rig").bones[0]["angle"] + 0.7)
    look(10)
    was = last_shown("From", 5)
    assert off(was, SHAPE) > 0.3, "the bone turns it"
    layers.active = named("From")
    assert ops.mesh.select_all() == FIN
    assert ops.mesh.move_to_layer(target="To") == FIN
    look(10)
    assert off(was, last_shown("To", 5)) < 1e-4, (here, there, "off by", off(was, last_shown("To", 5)))

# --- Into a layer half as tall ---------------------------------------------------------------------------------------
for tall in (1.0, 0.5):
    new_file()
    new_drawing("From", [(-0.4, 0.0), (-0.2, 0.3), (0.1, 0.1), (0.4, 0.3)])
    new_drawing("To", [(-0.4, -0.5), (0.4, -0.5), (0.5, -0.9)])
    named("To").scale_y = tall
    for frame, move in ((5, ("0.2", "0.4")), (20, ("-0.3", "0.1"))):
        doc.frame_current = frame
        layers.active = named("From")
        ops.mesh.select_none()
        named("From").select_points([1])
        assert ops.mesh.translate(move_x=move[0], move_y=move[1]) == FIN
    look(10)
    was = last_shown("From", 4)
    assert ops.mesh.select_all() == FIN
    assert ops.mesh.move_to_layer(target="To") == FIN
    now = last_shown("To", 4)
    look(10)
    assert off(was, now) < 1e-4 and off(was, last_shown("To", 4)) < 1e-4, (tall, off(was, now), off(was, last_shown("To", 4)))

# --- Pasted with keyframes -------------------------------------------------------------------------------------------
new_file()
new_drawing("From", [(-0.4, 0.0), (-0.2, 0.3), (0.1, 0.1), (0.4, 0.3)])
new_drawing("To", [(-0.4, -0.5), (0.4, -0.5), (0.5, -0.9)])
for name, frame, turn in (("From", 20, 60), ("To", 12, 0), ("To", 25, 0)):
    named(name).key_whole_drawing = True
    doc.frame_current = frame
    layers.active = named(name)
    assert ops.mesh.select_all() == FIN
    assert ops.mesh.translate(move_x="0.2", move_y="0.1") == FIN
    if turn:
        assert ops.mesh.rotate(angle=str(turn)) == FIN
    ops.mesh.select_none()
look(17)
was = last_shown("From", 4)
layers.active = named("From")
assert ops.mesh.select_all() == FIN
assert ops.mesh.copy() == FIN
layers.active = named("To")
assert ops.mesh.paste(keyframes="1", keep_look="1") == FIN
assert off(was, last_shown("To", 4)) < 1e-4
look(17)
assert off(was, last_shown("To", 4)) < 1e-4, ("pasted", off(was, last_shown("To", 4)))
look(20)
was = last_shown("From", 4)
assert off(was, last_shown("To", 4)) < 1e-4, "their own keys as they were"
print("test_move_to_layer_places: ok")
