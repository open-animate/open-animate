"""A pinned foot goes on from the pose on frame 0, as from one on any other frame: posed there and nowhere else it stays where it was
put, and with keys after it a frame shows what the same poses five frames on show five frames later. So it is with the hips in the
leg's own bone layer or in one around it, with keys that play again, and with it pinned on frame 0 to a bone that moves after it. Frame 0 itself
stays as it was at rest. (A leg in a bone layer inside, hung from a bone that a constraint moves in that pose, goes on from that bone
at rest.)

Run with:  OpenAnimate --background --python tests/test_pinned_posed_on_0.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
POSES = {0: dict(root=.3, hips=-.4, other=.35, thigh=.3, shin=-.6), 8: dict(hips=.3, other=-.3, thigh=-.2, shin=-.2),
         20: dict(hips=-.1, other=.1, thigh=.4, shin=.3)}


def named(name):
    return next(l for l in layers.all() if l.name == name)


def go(frame):
    """Frame "Pose" is frame 0 in Pose."""
    doc.frame_current = 0 if frame == "Pose" else frame
    if doc.frame_current == 0:
        oanim.wm.set_edit_mode("POSE" if frame == "Pose" else "EDIT")


def rig(around, base=""):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.auto_key, doc.frame_current, doc.frame_end = True, 0, 60
    assert ops.layer.new_bone() == DONE
    layers.active.name = "Body"
    if around:
        assert ops.layer.new_bone() == DONE
        layers.active.name = "Leg"
        if layers.active.parent is None:
            assert ops.layer.move_to_group(group=str(named("Body").id)) == DONE
    leg = "Leg" if around else "Body"
    for layer, name, head, tail, parent in (("Body", "root", (0, -.2), (0, 0), ""), ("Body", "hips", (0, 0), (0, .6), "root"),
                                            (leg, "other", (1, 0), (1.3, .1), "" if around else "root"),
                                            (leg, "thigh", (0, 0), (.2, -.8), "" if around else "hips"),
                                            (leg, "shin", (.2, -.8), (0, -1.6), "thigh")):
        layers.active = named(layer)
        assert ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                                     parent=parent) == DONE
        if around and name == "thigh":
            assert ops.armature.bone_parent_set(bone="thigh", parent="hips", parent_layer=str(named("Body").id)) == DONE
        ops.armature.select_none()
    layers.active = named(leg)
    assert ops.armature.ik_end_add(bone="shin") == DONE
    if base:
        assert ops.armature.ik_base_add(bone=base) == DONE
    assert ops.armature.ik_pin_set(bone="shin", type="IK_END", to="SCENE") == DONE
    return leg


def ends():
    return {b["name"]: tuple(l.to_document(b["tail"][:2])) for l in layers.all() if l.type == "BONE" for b in l.bones}


def animated(around, shift, cycle, pin, limited=False, hips=-.4):
    """POSES, each `shift` frames later. `cycle`: the leg's last keys (and "all": the hips' too) play the ones before again. `limited`:
    the hips have a constraint, `hips` their turn on frame 0."""
    leg = rig(around, "hips" if pin and not around else "")
    if limited:
        layers.active = named("Body")
        assert ops.armature.constraint_add(bone="hips", type="LIMIT_ANGLE") == DONE
        named("Body").bone_constraint_set("hips", 0, min_angle=-.1)
    at_rest = ends()
    setup = {b["name"]: b["setup_angle"] for l in layers.all() if l.type == "BONE" for b in l.bones}
    for frame, turns in POSES.items():
        go(frame + shift or "Pose")
        for name, turn in dict(turns, hips=hips if frame == 0 else turns["hips"]).items():
            if name == "root" and (limited or not around):
                # (In the leg's own chain: with the poses later it would have two keys, and not play again with the others.)
                continue
            named("Body" if name in ("root", "hips") else leg).bone_set(name, angle=setup[name] + turn)
        if pin and frame == 0:
            layers.active = named(leg)
            assert ops.armature.ik_pin_set(bone="shin", type="IK_END", to="other") == DONE
    # (Linear: a Smooth key's way out of frame 0 leans on no key before it.)
    go(1)
    for layer in {named("Body"), named(leg)}:
        layers.active = layer
        ops.anim.keys_deselect_all()
        assert ops.anim.keys_select(layers=str(layer.id), frame_start="0", frame_end="60") == DONE
        assert ops.anim.keys_interpolation_set(interp="LINEAR") == DONE
        ops.anim.keys_deselect_all()
        for name in ("hips", "other", "thigh", "shin"):
            if cycle and any(b["name"] == name for b in layer.bones) and (cycle == "all" or name != "hips"):
                assert ops.anim.keys_select(layers=str(layer.id), path='bones["%s"].angle' % name, frame_start=str(20 + shift),
                                            frame_end=str(20 + shift), extend="1") == DONE
                assert ops.anim.keys_interpolation_set(interp="CYCLE", cycle_back="20") == DONE
    ops.anim.keys_deselect_all()
    out = {}
    for f in range(0, 45):
        go(f + shift or "Pose")
        out[f] = ends()
    go(0)
    assert max(math.dist(at_rest[n], p) for n, p in ends().items()) < 1e-4, "frame 0 is at rest in Edit"
    return out


# --- Posed on frame 0 and nowhere else
for around in (False, True):
    leg = rig(around, "" if around else "hips")
    go("Pose")
    layers.active = named(leg)
    x, y = (.35, -1.4)
    assert ops.armature.ik_drag(bone="shin", type="IK_END", x=repr(x), y=repr(y)) == DONE
    for f in ("Pose", 1, 2, 10, 30):
        go(f)
        assert math.dist(ends()["shin"], (x, y)) < 2e-3, (around, f, ends()["shin"])

# --- And with keys after it
for around in (False, True):
    for cycle in ("", "leg", "all"):
        for pin in (False, True):
            here, later = animated(around, 0, cycle, pin), animated(around, 5, cycle, pin)
            far = max((round(max(math.dist(here[f][n], later[f][n]) for n in here[f]), 4), f) for f in here)
            assert far[0] < 3e-3, ("the hips around" if around else "one bone layer", "plays again: " + cycle, "pinned to a bone" if pin else "",
                                   "farthest off, on frame", far)
            if cycle == "all":
                far = max((round(math.dist(here[f]["shin"], here[f + 20]["shin"]), 4), f) for f in range(1, 20))
                assert far[0] < 3e-3, (around, pin, "the next time round", far)

# --- Hung from a bone a constraint moves in the pose on frame 0: how far that one is turned there is nothing to the foot after it
turned, straight = animated(True, 0, "", False, True), animated(True, 0, "", False, True, 0)
assert math.dist(turned[0]["shin"], straight[0]["shin"]) > .05
assert max(math.dist(turned[f]["shin"], straight[f]["shin"]) for f in range(1, 9)) < 1e-3

print("pinned, posed on frame 0: ok")
