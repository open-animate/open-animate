"""On Path for a bone in a bone layer inside another, moved by an action of a bone of the outer one: put on its path, or a dot
of it moved, it stays where it was on the frames keyed, as it does with both bones in one bone layer. So do a key added past
its last, a pose held beside an edit there, a spring hung from it, and its path in an action of the outer bone layer.

Run with:  OpenAnimate --background --python tests/test_on_path_inner_bones.py
"""

import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN = {'FINISHED'}
FRAMES = range(1, 27)
KEYED = (5, 12, 18)


def at(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def bone(layer, name):
    return next(b for b in layer.bones if b["name"] == name)


def pick(layer, name):
    layers.active = layer
    ops.armature.select_none()
    layer.select_bone(name)


def turn_action(layer, driver, moves):
    """Turning `driver` moves the kite by `moves`."""
    at(0)
    pick(layers[layer], driver)
    assert ops.armature.bone_turn_action_new(direction="CCW") == FIN
    string = layers.active if "kite" in [b["name"] for b in layers.active.bones] else layers["String"]
    for frame, (x, y) in moves.items():
        at(frame)
        string.bone_set("kite", position=(0.6 + x, 0.1 + y))
    at(0)
    assert ops.anim.action_set(name="") == FIN


def hill(inside, own_action=False):
    """`wind` of Hill moves `kite`, in Hill as well or in the bone layer String inside it."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    at(0)
    doc.auto_key = True
    doc.auto_freeze_keys = False
    doc.motion_paths = True
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Hill"
    if inside:
        assert ops.layer.new_bone() == FIN
        layers.active.name = "String"
        if layers["String"].parent is None:
            assert ops.layer.move_to_group(group=str(layers["Hill"].id)) == FIN

    def add(layer, name, head, tail, parent=""):
        layers.active = layers[layer]
        ops.armature.select_none()
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                                     tail_y=str(tail[1]), parent=parent) == FIN

    home = "String" if inside else "Hill"
    add("Hill", "wind", (3, 2), (3.4, 2))
    add(home, "kite", (0.6, 0.1), (1.1, 0.3))
    add(home, "tail", (1.1, 0.3), (1.4, 0.3), "kite")
    if own_action:
        add(home, "hand", (3, 1), (3.4, 1))
    at(0)
    turn_action("Hill", "wind", {10: (0.3, 0.2), 30: (-0.2, 0.3)})
    if own_action:
        turn_action(home, "hand", {10: (0.1, -0.2), 30: (0.2, -0.3)})
    for name, layer in (("wind", "Hill"), ("hand", home)) if own_action else (("wind", "Hill"),):
        rest = bone(layers[layer], name)["setup_angle"]
        for frame, turn in ((10, 0.6), (20, 1.0)):
            at(frame)
            layers[layer].bone_set(name, angle=rest + turn)
    string = layers[home]
    for frame, (x, y) in zip(KEYED, ((0.2, 0.1), (-0.1, 0.3), (0.1, -0.2))):
        at(frame)
        p = bone(string, "kite")["position"]
        string.bone_set("kite", position=(p[0] + x, p[1] + y))
    at(24)
    string.bone_set("tail", angle=bone(string, "tail")["angle"] + 0.4)
    at(5)
    pick(string, "kite")
    return string


def film(string, name="kite", end="head"):
    out = {}
    for frame in FRAMES:
        at(frame)
        out[frame] = tuple(string.to_document(bone(string, name)[end]))
    return out


def off(a, b, frames=FRAMES):
    return max(math.dist(a[f], b[f]) for f in frames)


def target(string):
    return dict(layer=str(string.id), bone="kite", head="1")


def dot_moved(string, frame):
    at(frame)
    p = string.to_document(bone(string, "kite")["head"])
    assert ops.anim.motion_path_move(frame=str(frame), x=str(p[0] + 0.07), y=str(p[1] - 0.04), **target(string)) == FIN


shown = {}
for inside in (False, True):
    got = shown[inside] = []
    # On Path: nothing moves on the keyed frames, nor past them.
    string = hill(inside)
    was = film(string)
    assert ops.anim.motion_path_on_path(on="1", **target(string)) == FIN
    now = film(string)
    assert off(was, now, KEYED) < 1e-3 and off(was, now) < 1e-2, (inside, "on path", off(was, now, KEYED), off(was, now))
    got.append(now)
    # A key added past its last holds it where it is.
    assert ops.anim.motion_path_key_add(frame="22", **target(string)) == FIN
    now = film(string)
    assert off(got[0], now, (*KEYED, 22)) < 1e-3, (inside, "key past the end", off(got[0], now, (*KEYED, 22)))
    got.append(now)
    # A dot moved on a path not On Path yet: the keys hold.
    string = hill(inside)
    dot_moved(string, 10)
    now = film(string)
    assert off(was, now, KEYED) < 1e-3 and off(was, now, (10,)) > 0.05, (inside, "dot", off(was, now, KEYED))
    got.append(now)
    # Auto-Freeze Keys, an edit past its last key: the pose after it stays, and its last key's.
    assert ops.anim.motion_path_on_path(on="1", **target(string)) in (FIN, {'CANCELLED'})
    before = film(string)
    doc.auto_freeze_keys = True
    at(21)
    p = bone(string, "kite")["position"]
    string.bone_set("kite", position=(p[0] + 0.1, p[1] + 0.1))
    now = film(string)
    doc.auto_freeze_keys = False
    assert off(before, now, (*KEYED, 24)) < 1e-3, (inside, "pose held", [round(off(before, now, (f,)), 4) for f in (*KEYED, 24)])
    assert off(before, now, (21,)) > 0.05
    # A spring on what hangs from it swings by where it is.
    string = hill(inside)
    assert ops.armature.constraint_add(type="DYNAMICS", bone="tail") == FIN
    assert ops.anim.motion_path_on_path(on="1", **target(string)) == FIN
    got.append(film(string, "tail", "tail"))
for i, (one, two) in enumerate(zip(shown[False], shown[True])):
    assert off(one, two) < 2e-3, ("in one bone layer and in two", i, off(one, two))

# An action of the outer bone layer: the kite's keys there are added to what the others do, On Path on the main timeline or not,
# and a dot moved there doesn't put it On Path.
gusts = []
for on_main in (False, True):
    string = hill(True, own_action=True)
    if on_main:
        assert ops.anim.motion_path_on_path(on="1", **target(string)) == FIN
    main = film(string)
    at(0)
    layers.active = layers["Hill"]
    assert ops.anim.action_new(name="Gust") == FIN
    # (The wind turned there too, so its own action plays onto the kite.)
    wind = bone(layers["Hill"], "wind")["setup_angle"]
    for frame, turn in ((6, 0.5), (14, 0.9)):
        at(frame)
        p = bone(string, "kite")["position"]
        layers["Hill"].bone_set("wind", angle=wind + turn)
        assert math.dist(p, bone(string, "kite")["position"]) > 0.02, "the wind's action plays onto it there"
        string.bone_set("kite", position=(p[0] + frame * 0.02, p[1] - 0.1))
    was = film(string)
    gusts.append(was)
    pick(string, "kite")
    dot_moved(string, 10)
    now = film(string)
    assert off(was, now, (6, 14)) < 1e-3 and off(was, now, (10,)) > 0.05, ("in an action", on_main, off(was, now, (6, 14)))
    at(0)
    assert ops.anim.action_set(name="") == FIN
    assert off(main, film(string)) < 1e-3, ("the main timeline", on_main, off(main, film(string)))
assert off(*gusts) < 1e-3, ("the action, On Path or not", off(*gusts))
print("test_on_path_inner_bones ok")
