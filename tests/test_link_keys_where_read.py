"""Insert Keyframe on a bone whose turn is 2-Way Linked to a bone of another bone layer: the key goes to the bone read,
on the timeline shown.

With an action of the first bone layer open, a bone layer outside it keeps its main timeline as it was, keyed or not, edited
or not; one inside it is keyed in the action.

In Pose on frame 0, Auto Keying off, the turn becomes the pose there, as on any other frame, and the setup stays.

Run with:  OpenAnimate --background --python tests/test_link_keys_where_read.py
"""

import json

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN = {'FINISHED'}
TURN = 'bones["%s"].angle'


def at(frame):
    """`frame`, -1 for Pose on frame 0."""
    doc.frame_current = max(frame, 0) + 1
    doc.frame_current = max(frame, 0)
    if frame == -1:
        oanim.wm.set_edit_mode("POSE")


def bone(layer, name):
    return next(b for b in layer.bones if b["name"] == name)


def turn(layer, name):
    b = bone(layer, name)
    return round(b["angle"] - b["setup_angle"], 4)


def turned(layer, name, by):
    layer.bone_set(name, angle=bone(layer, name)["setup_angle"] + by)


def frames(layer, name):
    return [k["frame"] for k in layer.keyframes(TURN % name)]


def plant(where, keyed):
    """`bough` of Stem reads `twig`, in the same bone layer, one inside it or one beside it."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    at(0)
    doc.auto_key = True
    assert ops.layer.new_bone() == FIN
    stem = layers.active
    stem.name = "Stem"
    assert ops.armature.bone_add(name="bough", head_x="0", head_y="0", tail_x="0.6", tail_y="0", parent="") == FIN
    vine = stem
    if where != "same":
        assert ops.layer.new_bone() == FIN
        vine = layers.active
        vine.name = "Vine"
        if where == "inside":
            assert ops.layer.move_to_group(group=str(stem.id)) == FIN
    layers.active = vine
    ops.armature.select_none()
    assert ops.armature.bone_add(name="twig", head_x="0", head_y="1", tail_x="0.6", tail_y="1", parent="") == FIN
    if keyed:
        at(12)
        turned(vine, "twig", 0.4)
    at(0)
    link = dict(layer=str(stem.id), path=TURN % "bough")
    assert ops.anim.driver_add(expression="v", vars=json.dumps(
        [{"name": "v", "layer": vine.id, "path": TURN % "twig", "component": -1}]), **link) == FIN
    assert ops.anim.driver_two_way(**link) == FIN
    assert (vine in stem.children) == (where == "inside")
    layers.active = stem
    ops.armature.select_none()
    stem.select_bone("bough")
    return stem, vine


def shown(stem, vine, over=(-1, 0, 8, 12)):
    out = {}
    for f in over:
        at(f)
        out[f] = (turn(stem, "bough"), turn(vine, "twig"))
    return out


# An action of Stem open: what is outside it keeps its main timeline.
for keyed in (False, True):
    for edited in (False, True):
        for auto in (False, True):
            stem, vine = plant("beside", keyed)
            before = shown(stem, vine), vine.keyframes(TURN % "twig")
            at(0)
            assert ops.anim.action_new(name="Sway") == FIN
            at(8)
            doc.auto_key = auto
            if edited:
                turned(stem, "bough", 0.25)
            ops.anim.keyframe_insert()
            at(0)
            assert frames(stem, "bough") == [], frames(stem, "bough")
            assert ops.anim.action_set(name="") == FIN
            after = shown(stem, vine), vine.keyframes(TURN % "twig")
            assert after == before, (keyed, edited, auto, before, after)

# Inside it, it is keyed in the action, and the main timeline stays as it was.
stem, vine = plant("inside", True)
before = shown(stem, vine)
at(0)
assert ops.anim.action_new(name="Sway") == FIN
at(8)
doc.auto_key = False
turned(stem, "bough", 0.25)
assert ops.anim.keyframe_insert() == FIN
assert frames(vine, "twig") == [0, 8] and shown(stem, vine, (8,)) == {8: (0.25, 0.25)}, (frames(vine, "twig"), shown(stem, vine, (8,)))
at(0)
assert ops.anim.action_set(name="") == FIN
assert shown(stem, vine) == before, (before, shown(stem, vine))

# In Pose, and on frame 8 as well.
for where in ("same", "inside", "beside"):
    for keyed in (False, True):
        for frame, key in ((-1, 0), (8, 8)):
            stem, vine = plant(where, keyed)
            doc.auto_key = False
            at(frame)
            turned(stem, "bough", 0.25)
            assert ops.anim.keyframe_insert() == FIN
            case = where, keyed, frame, frames(vine, "twig")
            assert frames(stem, "bough") == [] and frames(vine, "twig") == sorted({0, key} | ({12} if keyed else set())), case
            for again in range(2):
                got = shown(stem, vine)
                assert got[frame] == (0.25, 0.25) and got[0] == (0, 0), (case, got)
                assert got[12] == ((0.4, 0.4) if keyed else (0.25, 0.25)), (case, got)
                if frame == 8:
                    assert got[-1] == (0, 0), (case, got)
print("test_link_keys_where_read ok")
