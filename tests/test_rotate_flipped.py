"""R turns the picked bones the way the mouse goes round them, under a bone flipped by a pose or on frame 0 too: by as
much, and the same way as the box's knob does.

- Each of several picked bones by its own base, a child with its picked parent once.
- A bone that takes no size from its flipped parent as well.
- A 2 Axis Controller's knob, a bone layer hung from a flipped bone.

Run with:  OpenAnimate --background --python tests/test_rotate_flipped.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}
FRAME = 12


def named(name):
    return next(l for l in layers.all() if l.name == name)


def bone(name, layer="Rig"):
    return next(b for b in named(layer).bones if b["name"] == name)


def look(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def add(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                 tail_y=repr(tail[1]), parent=parent) == FIN
    ops.armature.select_none()


def rig():
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    add("Body", (0, -1), (0, -0.5))
    add("Arm", (0, 0), (0.8, 0.2), "Body")
    add("Hand", (0.8, 0.2), (1.2, 0.5), "Arm")
    add("Leg", (0.1, -1), (0.3, -1.8), "Body")
    layers.active = named("Rig")


def way(name):
    b = bone(name)
    return math.atan2(b["tail"][1] - b["head"][1], b["tail"][0] - b["head"][0])


def turned(names, degrees, watch, op="rotate"):
    """How far each of `watch` turns, in degrees, with `names` picked and turned by `degrees`."""
    look(doc.frame_current)
    was = [way(n) for n in watch]
    ops.armature.select_none()
    for n in names:
        named("Rig").select_bone(n, extend=True)
    if op == "rotate":
        assert ops.armature.rotate(angle=repr(degrees)) == FIN
    else:
        head = bone(names[0])["head"]
        assert ops.armature.transform(angle=repr(degrees), origin_x=repr(head[0]), origin_y=repr(head[1])) == FIN
    look(doc.frame_current)
    return [math.degrees(math.remainder(way(n) - w, 2 * math.pi)) for n, w in zip(watch, was)]


def near(got, want, what):
    assert all(abs(g - w) < 0.05 for g, w in zip(got, want)), (what, got, want)


for flipped in (None, FRAME, 0):
    for scale in ((-1, 1), (1, -1), (-1.4, 1.4)) if flipped is not None else ((1, 1),):
        def start(**relations):
            rig()
            if relations:
                assert ops.armature.bone_relations_set(bone="Arm", **relations) == FIN
            doc.frame_current = flipped or 0
            named("Rig").bone_set("Body", scale=scale)
            doc.frame_current = FRAME

        what = ("body", scale, "on frame", flipped)
        start()
        near(turned(["Arm"], 30, ["Arm", "Hand"]), (30, 30), (what, "one bone, its child with it"))
        near(turned(["Arm"], -75, ["Arm"]), (-75,), (what, "the other way"))
        near(turned(["Arm"], 30, ["Arm"], "transform"), (30,), (what, "as the knob"))
        start()
        near(turned(["Hand"], 200, ["Hand", "Arm"]), (-160, 0), (what, "more than a half turn, lower down"))
        start()
        near(turned(["Arm", "Hand", "Leg"], 30, ["Arm", "Hand", "Leg"]), (30, 30, 30), (what, "several, each once"))
        heads = bone("Arm")["head"], bone("Leg")["head"]
        turned(["Arm", "Leg"], 40, ["Arm"])
        assert math.dist(heads[0], bone("Arm")["head"]) < 1e-4 and math.dist(heads[1], bone("Leg")["head"]) < 1e-4, \
            (what, "each about its own base")
        start(inherit_scale="NONE")
        near(turned(["Arm"], 30, ["Arm", "Hand"]), (30, 30), (what, "taking no size from the body"))
        start()
        near(turned(["Body"], 30, ["Body", "Arm"]), (30, 30), (what, "the flipped bone itself"))
        # Whole turns are kept, the way shown.
        start()
        was = bone("Arm")["angle"]
        turned(["Arm"], 390, ["Arm"])
        assert abs(abs(bone("Arm")["angle"] - was) - math.radians(390)) < 1e-3, (what, "more than a turn")

# On frame 0 itself, the body flipped there.
rig()
named("Rig").bone_set("Body", scale=(-1, 1))
look(0)
near(turned(["Arm"], 30, ["Arm"]), (30,), "on frame 0")

# A 2 Axis Controller's knob turns in its box: the other way under a flipped body too, as a pin's children would show.
for scale in ((1, 1), (-1, 1)):
    rig()
    add("Dial", (1.5, 0), (1.8, 0), "Body")
    named("Rig").select_bone("Dial")
    assert ops.armature.bone_convert(type="CONTROLLER_2D") == FIN
    ops.armature.select_none()
    add("Rider", (1.5, 0.4), (1.9, 0.4), "Dial")
    assert ops.armature.bone_relations_set(bone="Rider", follow_knob="1") in (FIN, {'CANCELLED'})
    layers.active = named("Rig")
    doc.frame_current = FRAME
    named("Rig").bone_set("Body", scale=scale)
    near(turned(["Dial"], 30, ["Rider"]), (30,), ("a controller's knob", scale))

print("ok")
