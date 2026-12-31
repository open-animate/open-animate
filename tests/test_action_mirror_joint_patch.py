"""Mirror Action Bone Actions takes a Joint Patch's Length and Side keys to the other side's patch, Side turned over where the
mirror image needs it. A patch in the middle is its own other side, and one with no other side is said.

Run with:  OpenAnimate --background --python tests/test_action_mirror_joint_patch.py
"""

import oanim

mask, layer, armature, anim = oanim.ops.mask, oanim.ops.layer, oanim.ops.armature, oanim.ops.anim
layers, doc = oanim.data.layers, oanim.data.document
DONE = {'FINISHED'}


def fresh():
    global layers, doc
    assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
    layers, doc = oanim.data.layers, oanim.data.document
    doc.frame_current = 0


def find(name):
    return next(l for l in layers.all() if l.name == name)


def into(name, group):
    layers.active = find(name)
    if find(name).parent is None or find(name).parent.name != group:
        assert layer.move_to_group(group=str(find(group).id)) == DONE


def rig(name, group=""):
    assert layer.new_bone() == DONE
    layers.active.name = name
    if group:
        into(name, group)


def bone(rig_name, name, head, tail):
    layers.active = find(rig_name)
    armature.select_none()
    assert armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]),
                             tail_y=str(tail[1])) == DONE


def patch_of(name):
    return next(p for p in oanim.data.joint_patches if name in p["layers"])


def box(name, corner, other, on):
    layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [corner, other], fill=True)
    into(name, "Body")
    layers.active = find(name)
    assert layer.parent_bone_set(bone=on) == DONE


def body(sides, across):
    """Limbs of two boxes on each side, `across`: the upper one's line goes in and out beside each other."""
    fresh()
    rig("Body")
    bone("Body", "Dial_L", (3.0, 3.0), (3.5, 3.0))
    bone("Body", "Hips", (0.0, 0.0), (0.0, 0.5))
    for side, x in sides:
        if across:
            box("under" + side, (0.4 * x, 0.0), (1.4 * x, 0.8), "Hips")
            box("over" + side, (0.2 * x, 0.6), (1.0 * x, 1.4), "Hips")
        else:
            box("under" + side, (0.2 * x, 0.3), (1.0 * x, 0.7), "Hips")
            box("over" + side, (0.8 * x, 0.0), (1.4 * x, 1.0), "Hips")
        assert mask.joint_add(layers=f"under{side}|over{side}", crease="ALWAYS", length="0.5", side="0.5") == DONE


def play(knob, dial):
    doc.frame_current = 5
    for name in ("Dial_L", "Dial_R"):
        if any(b["name"] == name for b in find("Body").bones):
            find("Body").bone_set(name, knob=knob if name == dial else (0, 0))
    doc.frame_current = 6
    doc.frame_current = 5


def key_and_mirror(name):
    """An action of the left dial keying the patch of `name`, mirrored."""
    layers.active = find("Body")
    assert anim.action_new(name="Dial_L Right") == DONE
    doc.frame_current = 1
    patch = patch_of(name)
    own, pid = find(patch["layers"][0]), patch["id"]
    for path in ("length", "side"):
        assert anim.keyframe_toggle(layer=str(own.id), paths=f"joint_patches[{pid}].{path}") == DONE
    doc.frame_current = 24
    assert mask.joint_set(patch=str(pid), length="0.9", side="0.1") == DONE
    layers.active = find("Body")
    assert anim.action_set(name="") == DONE
    doc.frame_current = 0
    armature.select_none()
    find("Body").select_bone("Dial_L")
    assert armature.bone_convert(type="CONTROLLER_2D") == DONE
    assert armature.controller_side(side="RIGHT", action="Dial_L Right") == DONE
    layers.active = find("Body")
    armature.select_none()
    find("Body").select_bone("Dial_L")
    assert armature.symmetrize(action_bone_actions="1") == DONE
    return oanim.wm.banner_report()


# --- The other side's patch: Length as it is, Side turned over only where left and right are swapped ----------------------
for across, side in ((True, 0.9), (False, 0.1)):
    body((("_L", 1), ("_R", -1)), across)
    key_and_mirror("under_L")
    play((24, 0), "Dial_L")
    left, still = patch_of("under_L"), patch_of("under_R")
    assert abs(left["length"] - 0.9) < 1e-4 and abs(left["side"] - 0.1) < 1e-4, left
    assert abs(still["length"] - 0.5) < 1e-4 and abs(still["side"] - 0.5) < 1e-4, still
    play((-24, 0), "Dial_R")
    left, right = patch_of("under_L"), patch_of("under_R")
    assert abs(right["length"] - 0.9) < 1e-4 and abs(right["side"] - side) < 1e-4, right
    assert abs(left["length"] - 0.5) < 1e-4 and abs(left["side"] - 0.5) < 1e-4, left

# --- One in the middle is its own other side; one with none is said ---------------------------------------------------------
body((("", 1),), True)
key_and_mirror("under")
play((-24, 0), "Dial_R")
assert abs(patch_of("under")["length"] - 0.9) < 1e-4 and abs(patch_of("under")["side"] - 0.9) < 1e-4, patch_of("under")
body((("_L", 1), ("_R", -1)), True)
assert mask.joint_remove(patch=str(patch_of("under_R")["id"])) == DONE
said = key_and_mirror("under_L")
assert any("Joint Patch" in str(s) and "no other side" in str(s) for s in said), said

print("action mirror joint patch ok")
