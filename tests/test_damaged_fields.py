"""A project with a field of the wrong kind (text for a number, a number for text, 1e39) opens with that field's default or
is refused with a message: never an exception, which would end the app, and never a number that isn't one.

Run with:  OpenAnimate --background --python tests/test_damaged_fields.py
"""
import copy
import json
import math
import os
import tempfile
import zipfile

import oanim

ops, L, doc = oanim.ops, oanim.data.layers, oanim.data.document
folder = tempfile.mkdtemp()
path = os.path.join(folder, "bad.oanim")

# A bone group with a controller, a drawing bound to a bone, keys, a switch and a pose.
ops.wm.read_homefile(confirmed="1")
ops.layer.new_bone()
rig = L.active
for i, name in enumerate(("Arm", "Hand")):
    ops.armature.bone_add(name=name, head_x=str(i), head_y="0", tail_x=str(i + 1), tail_y="0", parent="")
ops.armature.bone_drive_action_new(drive="SLIDE_X", side="0")
ops.anim.action_set(name="", layer=str(rig.id))
ops.layer.new()
art = L.active
art.name = "Art"
art.add_curve([(0, 0), (1, 0), (1, 1)], closed=True, fill=True)
ops.layer.move_to_group(group=str(rig.id))
ops.layer.parent_bone_set(bone="Arm")
doc.auto_key = True
doc.frame_current = 10
rig.bone_set("Arm", angle=0.5)
doc.frame_current = 0
ops.layer.new()
ops.layer.wrap_in_switch()
plain = os.path.join(folder, "plain.oanim")
assert ops.wm.save_copy(filepath=plain) == {"FINISHED"}
whole = json.loads(zipfile.ZipFile(plain).read("document.json"))
whole["document"].setdefault("next_pose_id", 1)
whole["document"].setdefault("next_switch_link", 1)


def opens(data):
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("document.json", json.dumps(data).replace('"@"', "1e39"))
    return ops.wm.open_mainfile(filepath=path, confirmed="1")


def places(node, at=()):
    """Every field, once for each way there to it (the first of a list stands for the rest)."""
    if isinstance(node, dict):
        for k, v in node.items():
            yield at + (k,)
            yield from places(v, at + (k,))
    elif isinstance(node, list) and node:
        for i in range(min(len(node), 2)):
            yield from places(node[i], at + (i,))


assert opens(whole) == {"FINISHED"}
tried, threw = 0, []
for at in list(places(whole["document"])):
    node = whole["document"]
    for k in at:
        node = node[k]
    for wrong in ("x", 7, -1.5, [], {}) if not isinstance(node, str) else (7, None, [3]):
        data = copy.deepcopy(whole)
        into = data["document"]
        for k in at[:-1]:
            into = into[k]
        into[at[-1]] = wrong
        tried += 1
        try:
            opens(data)
        except Exception as e:
            threw.append((".".join(map(str, at)), wrong, type(e).__name__, str(e)[:80]))
assert not threw, (len(threw), threw[:8])
assert tried > 400, tried

# --- 1e39 is a number in the file and infinity here: the field's default.
data = copy.deepcopy(whole)


def layer_of(list_, name):
    for l in list_:
        if l.get("name") == name:
            return l
        inner = layer_of(l.get("children", []), name)
        if inner:
            return inner
    return None


layer_of(data["document"]["layers"], "Art")["opacity"] = "@"
assert opens(data) == {"FINISHED"}
opacity = next(l for l in L.all() if l.name == "Art").opacity
assert math.isfinite(opacity), opacity
print("damaged fields:", tried, "tried: OK")
