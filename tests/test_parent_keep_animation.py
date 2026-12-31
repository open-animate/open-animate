"""Parent Bone's Keep Animation: changing the bone a layer follows (or freeing it) keeps the layer where it
showed on every keyed frame, its position, rotation and scale keyed again there against the new bone (the
reverse of Keep Poses: the setup is left alone, the poses kept). A drawing its bones bend unevenly (weights, a chain
with Deform: Curve) has its points keyed there instead, and so have the drawings inside a group; what can't be held is
said. Off, the layer follows the new bone's motion from its setup pose.

Run with:  OpenAnimate --background --python tests/test_parent_keep_animation.py
"""

import math

import _oanim
import oanim

layers = oanim.data.layers
doc = oanim.data.document
ops = oanim.ops
doc.frame_current = 0


def close(a, b, eps=1e-4):
    return all(abs(x - y) < eps for x, y in zip(a, b))


assert ops.layer.new_bone() == {'FINISHED'}
rig = layers.active
ops.armature.bone_add(name="arm", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")
ops.armature.bone_add(name="leg", head_x="0", head_y="-1", tail_x="1", tail_y="-1", parent="")
ops.layer.new()
prop = layers.active
prop.name = "prop"
prop.add_curve([(0.5, 0.2), (0.9, 0.3)])
assert ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}
prop = next(l for l in layers.all() if l.name == "prop")
layers.active = prop
assert ops.layer.parent_bone_set(bone="arm", deform="LAYER") == {'FINISHED'}

# Posed: the arm and leg keyed on frame 10, the prop's own position on frame 5.
doc.frame_current = 10
rig.bone_set("arm", angle=0.8)
rig.bone_set("leg", angle=-0.5, position=(0.3, -1.2))
layers.active = rig
ops.armature.select_all()
ops.anim.keyframe_insert()
doc.frame_current = 5
layers.active = prop
prop.location_x = 0.4
ops.anim.keyframe_insert()
doc.frame_current = 0


def placed():
    """Where the prop's two points show (document space) on the frames that matter."""
    out = {}
    for f in (5, 10, 15):
        doc.frame_current = f
        out[f] = [prop.to_document(p[:2]) for p in prop.points]
    doc.frame_current = 0
    return out


was = placed()
setup = [prop.to_document(p[:2]) for p in prop.points]

# Keep Animation: to the leg, then free: the prop shows where it did on every frame, frame 0 too.
layers.active = prop
assert ops.layer.parent_bone_set(bone="leg", keep_animation="1") == {'FINISHED'}
assert prop.parent_bone == "leg"
assert oanim.wm.undo_history()[0][-1] == "Parent to Bone, Keeping Animation"
now = placed()
for f in was:
    assert all(close(a, b) for a, b in zip(now[f], was[f])), ("frame %d stays" % f, now[f], was[f])
assert all(close(a, b) for a, b in zip([prop.to_document(p[:2]) for p in prop.points], setup)), "the setup too"
# Again, already on it: nothing to do, and each layer is left where it was in memory (the list clicked goes on with them).
layers.active = prop
held = [(l.id, _oanim.layer_address(l.id)) for l in layers.all()]
assert ops.layer.parent_bone_set(bone="leg", keep_animation="1") == {'CANCELLED'}
assert [(l.id, _oanim.layer_address(l.id)) for l in layers.all()] == held
layers.active = prop
assert ops.layer.parent_bone_set(bone="", keep_animation="1") == {'FINISHED'}
now = placed()
for f in was:
    assert all(close(a, b) for a, b in zip(now[f], was[f])), ("freed, frame %d stays" % f, now[f], was[f])

# Off: the prop follows the new bone's motion instead.
ops.ed.undo()
ops.ed.undo()
assert prop.parent_bone == "arm"
layers.active = prop
assert ops.layer.parent_bone_set(bone="leg") == {'FINISHED'}
now = placed()
assert not all(close(a, b) for a, b in zip(now[10], was[10])), "off: it moves with the leg"
assert all(close(a, b) for a, b in zip([prop.to_document(p[:2]) for p in prop.points], setup))

# Points (the default for drawings): the bone moves the points; Keep Animation keys the layer's own
# transform so they still show where they did.
doc.frame_current = 0
layers.active = rig
ops.layer.new()
dots = layers.active
dots.name = "dots"
dots.add_curve([(0.5, 0.4), (0.8, 0.6)])
assert ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}
dots = next(l for l in layers.all() if l.name == "dots")
layers.active = dots
assert ops.layer.parent_bone_set(bone="arm") == {'FINISHED'}
assert dots.parent_bone_deform == "CURVE"


def shown_dots():
    """On the setup frame, the bones' key frame (10) and after it; in between it eases its own way."""
    out = {}
    for f in (0, 10, 15):
        doc.frame_current = f
        out[f] = dots.shown()[0]
    doc.frame_current = 0
    return out


was = shown_dots()
assert not all(close(a, b) for a, b in zip(was[10], [(0.5, 0.4), (0.8, 0.6)])), "the arm moves them"
layers.active = dots
assert ops.layer.parent_bone_set(bone="leg", keep_animation="1") == {'FINISHED'}
now = shown_dots()
for f in was:
    assert all(close(a, b) for a, b in zip(now[f], was[f])), ("points: frame %d stays" % f, now[f], was[f])

# Every action, not just the one being edited: keys in the mainline and in an action "wave", reparented
# from the mainline, both still show the layer where it was.
doc.frame_current = 0
if doc.action != "":
    ops.anim.action_set(name="")
layers.active = rig
ops.layer.new()
flag = layers.active
flag.name = "flag"
flag.add_curve([(0.3, 0.3), (0.6, 0.4)])
assert ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}
flag = next(l for l in layers.all() if l.name == "flag")
layers.active = flag
assert ops.layer.parent_bone_set(bone="arm", deform="LAYER") == {'FINISHED'}
layers.active = rig
assert ops.anim.action_new(name="wave") == {'FINISHED'} and doc.action == "wave"
doc.frame_current = 12
rig.bone_set("arm", angle=-0.6)
doc.frame_current = 18
rig.bone_set("leg", angle=0.7, position=(0.2, -1.3))
doc.frame_current = 19
doc.frame_current = 0


def flag_at(action, frame):
    if doc.action != action:
        assert ops.anim.action_set(name=action) == {'FINISHED'}
    doc.frame_current = frame
    return flag.shown()[0]


frames = (("", 10), ("", 15), ("wave", 12), ("wave", 18))
before = {k: flag_at(*k) for k in frames}
flag_at("", 0)
layers.active = flag
assert ops.layer.parent_bone_set(bone="leg", keep_animation="1") == {'FINISHED'}
assert doc.action == "", "back in the action it was done in"
for k in frames:
    now = flag_at(*k)
    assert all(close(a, b) for a, b in zip(now, before[k])), ("kept in %s frame %d" % (k[0] or "the mainline", k[1]), now, before[k])
ops.anim.action_set(name="")



# Bent unevenly by its bones, before or after: no transform of the layer puts that back, so its points are keyed.
FIN = {'FINISHED'}
STRIP = [(0, -0.1), (1, -0.1), (2, -0.1), (3, -0.1), (3, 0.1), (2, 0.1), (1, 0.1), (0, 0.1)]


def chain_scene(kind):
    """A chain of three bones and one apart; the drawing on one bone, along the chain, by weights, or in a group."""
    global doc, layers, rig
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_key, doc.auto_freeze_keys, doc.frame_current = True, False, 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    rig = layers["Rig"]
    for name, x, y, parent in (("A", 0, 0, ""), ("B", 1, 0, "A"), ("C", 2, 0, "B"), ("Still", 0, -2, "")):
        assert ops.armature.bone_add(name=name, head_x=str(x), head_y=str(y), tail_x=str(x + 1), tail_y=str(y), parent=parent) == FIN
        ops.armature.select_none()
        if parent:
            ops.armature.bone_relations_set(bone=name, connected="1")
    assert (ops.layer.new_fbf_vector() if kind == "frames" else ops.layer.new()) == FIN
    layers.active.name = "Art"
    layers["Art"].add_curve(STRIP, closed=True, fill=True)
    assert ops.layer.move_to_group(group=str(rig.id)) in (FIN, {'CANCELLED'})
    layers.active = layers["Art"]
    if kind in ("weights", "frames"):
        ops.layer.parent_bone_set(follow="WEIGHTS")
        ops.mesh.select_all()
        assert ops.weight.automatic() == FIN
    elif kind == "group":
        assert ops.layer.group() == FIN
        layers.active.name = "Holder"
        assert ops.layer.parent_bone_set(bone="B", deform="POINTS") == FIN
    else:
        assert ops.layer.parent_bone_set(bone="A", **({"deform": "CURVE", "chain_end": "C"} if kind == "chain" else {})) == FIN
    layers.active = rig
    assert ops.anim.action_new(name="wave") == FIN
    for action, frame, a, b in (("wave", 6, -0.4, 0.8), ("", 10, 0.5, 0.6), ("", 20, -0.3, -0.7)):
        if doc.action != action:
            assert ops.anim.action_set(name=action, layer=str(rig.id)) == FIN
        doc.frame_current = frame
        rig.bone_set("A", angle=a)
        rig.bone_set("B", angle=b)
        doc.frame_current = 0
    layers.active = layers["Holder" if kind == "group" else "Art"]


def art_shown():
    out = {}
    for action, frame in (("wave", 6), ("", 0), ("", 10), ("", 20)):
        if doc.action != action:
            assert ops.anim.action_set(name=action, layer=str(rig.id)) == FIN
        doc.frame_current = frame
        out[action, frame] = layers["Art"].shown()[0]
    doc.frame_current = 0
    return out


for kind, how in (("chain", dict(bone="")), ("chain", dict(bone="Still")), ("chain", dict(bone="Still", deform="CURVE")),
                  ("weights", dict(bone="Still")), ("weights", dict(bone="B", deform="CURVE")), ("weights", dict(follow="BONE")),
                  ("bone", dict(bone="A", deform="CURVE", chain_end="C")), ("bone", dict(bone="Still")),
                  ("group", dict(bone="Still")), ("group", dict(bone="")), ("group", dict(bone="B", deform="LAYER"))):
    chain_scene(kind)
    was = art_shown()
    layers.active = layers["Holder" if kind == "group" else "Art"]
    assert ops.layer.parent_bone_set(keep_animation="1", **how) == FIN, (kind, how)
    now = art_shown()
    for k in was:
        assert all(close(a, b, 2e-3) for a, b in zip(now[k], was[k])), (kind, how, k, now[k], was[k])
    if kind == "bone" and "deform" not in how:
        doc.frame_current = 10
        assert abs(math.radians(layers["Art"].rotation) - 0.5) < 1e-3, "one bone moves it as one: its transform is keyed, not its points"
        doc.frame_current = 0

# --- A frame only the drawing's own points are posed on, between the rig's keys: it shows as it did there too, its layer
# moved as a whole; and in a group, the pose of what is inside.
for kind, how in (("bone", dict(bone="Still")), ("bone", dict(bone="")), ("group", dict(bone=""))):
    chain_scene("bone")
    layers.active = layers["Art"]
    if kind == "group":
        assert ops.layer.parent_bone_set(bone="") == FIN and ops.layer.group() == FIN
        layers.active.name = "Holder"
    # (A bone that turns away from the layer's own middle, so its place doesn't go straight between two keys.)
    assert ops.layer.parent_bone_set(bone="B", deform="LAYER") == FIN
    doc.frame_current = 4
    x, y = layers["Art"].points[1][:2]
    layers["Art"].set_point(1, (x + 0.1, y - 0.2))
    doc.frame_current = 0
    def seen():
        out = {}
        for frame in (0, 4, 10, 20):
            doc.frame_current = frame
            out[frame] = layers["Art"].shown()[0]
        doc.frame_current = 0
        return out
    was = seen()
    layers.active = layers["Holder" if kind == "group" else "Art"]
    assert ops.layer.parent_bone_set(keep_animation="1", **how) == FIN, (kind, how)
    now = seen()
    for k in was:
        assert all(close(a, b, 2e-3) for a, b in zip(now[k], was[k])), (kind, how, k, now[k], was[k])

# A frame-by-frame drawing has no keyed points: it is said that it moves.
chain_scene("frames")
layers.active = layers["Art"]
assert ops.layer.parent_bone_set(bone="Still", keep_animation="1") == FIN
assert oanim.wm.banner_report()[3].startswith("Keep Animation can't hold Art"), oanim.wm.banner_report()

print("parent_keep_animation: ok")
