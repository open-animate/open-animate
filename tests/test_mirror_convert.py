"""Converting to Frame by Frame, or a switch back to it, with Mirror X on draws nothing new, so nothing gets another side
(data/layer_mirror.cc, layer_before): an animated drawing rests at its setup once converted, away from where its points
showed, and a switch had no drawing of its own to compare with; both were taken for lines just drawn, and mirrored again.

Run with:  OpenAnimate --background --python tests/test_mirror_convert.py
"""

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN = {"FINISHED"}
ART = [(0.2, 0.1), (0.5, 0.15), (0.6, 0.4)]


def named(name):
    return next(layer for layer in layers.all() if layer.name == name)


def start(*names):
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    for name in names:
        ops.layer.new()
        layers.active.name = name
    act(names[0])


def act(name):
    layers.active = named(name)
    for layer in layers.all():
        layer.selected = layer.name == name


def move_on(frame):
    doc.frame_current = frame
    ops.mesh.select_all()
    assert ops.mesh.translate(move_x="0.1", move_y="0.1") == FIN
    ops.mesh.select_none()


# One layer with art on one side only, animated.
start("X")
named("X").add_curve(ART)
move_on(10)
assert ops.layer.mirror_x_set(on="1") == FIN
assert ops.layer.convert_to_fbf() == FIN
assert named("X").point_count == 3, named("X").point_count

# A pair animated together, one of them converted.
start("Ear_L", "Ear_R")
ops.layer.mirror_x_set(on="1")
named("Ear_L").add_curve(ART)
ops.mesh.select_none()
move_on(10)
assert [named(n).point_count for n in ("Ear_L", "Ear_R")] == [3, 3]
was = [tuple(p[:2]) for p in named("Ear_R").points]
act("Ear_L")
assert ops.layer.convert_to_fbf() == FIN
assert [tuple(p[:2]) for p in named("Ear_R").points] == was, "its other side as it was"

# Frames to a switch and back.
start("X")
assert ops.layer.new_fbf_vector() == FIN
layers.active.name = "F"
doc.frame_current = 1
ops.fbf.drawing_new()
named("F").add_curve(ART)
ops.mesh.select_none()
ops.layer.mirror_x_set(on="1")
count = named("F").point_count
assert ops.layer.convert_to_switch() == FIN and ops.layer.convert_to_fbf() == FIN
assert named("F").point_count == count, (named("F").point_count, count)

print("test_mirror_convert: ok")
