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
# (Places two drawings follow by, and a bone's and a layer's own colours: pairs and threes of numbers.)
for l in whole["document"]["layers"]:
    for b in l.get("bones", [])[:1]:
        b["custom_colors"] = [[0.1, 0.2, 0.3]] * 3
        b.setdefault("constraints", []).append(dict(
            {"type": "FOLLOW_POINT", "follow_layer": 0, "follow_two": True, "follow_three": True},
            **{"follow_%s%s" % (k, n): [0.1, 0.2] for k in ("point", "rest", "shift") for n in ("", "2", "3")}))
    for b in l.get("bones", [])[1:2]:
        b.update(type="CONTROLLER_2D", controller_actions={"UP": "Look Up", "LEFT": "Look Left"})
    l["custom_colors"] = [[0.1, 0.2, 0.3]] * 3
    l.setdefault("modifiers", []).append({"type": "FOLLOW_DEFORM", "point": [0.1, 0.2], "point2": [0.1, 0.2],
                                          "shift": [0.1, 0.2], "shift2": [0.1, 0.2]})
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
            if not isinstance(node[i], (dict, list)):
                yield at + (i,)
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

# --- A key that big is left out, in an action as on the main timeline: kept, it was no number any more in the next save.
data = copy.deepcopy(whole)
keyed = [0]


def spoil(node, inside=False):
    if isinstance(node, dict):
        for k, v in node.items():
            if k.endswith("angle_keys") and v:
                v[-1]["value"] = "@"
                keyed[0] += 1
            elif k.endswith("_keys_actions"):
                for keys in v.values():
                    if keys:
                        keys[-1]["value"] = ["@", 0.0] if isinstance(keys[-1]["value"], list) else "@"
                        keyed[0] += 1
            else:
                spoil(v)
    elif isinstance(node, list):
        for v in node:
            spoil(v)


spoil(data["document"])
assert keyed[0] >= 2, keyed
assert opens(data) == {"FINISHED"}
assert ops.wm.save_copy(filepath=plain) == {"FINISHED"}
with zipfile.ZipFile(plain) as z:
    again = json.loads(z.read("document.json"))


def nones(node, at=""):
    if isinstance(node, dict):
        return [x for k, v in node.items() for x in nones(v, at + "." + k)]
    if isinstance(node, list):
        return [x for i, v in enumerate(node) for x in nones(v, at + ".%d" % i)]
    return [at] if node is None else []


lost = [x for x in nones(again) if "_keys" in x]
assert not lost, lost[:5]
print("damaged fields:", tried, "tried: OK")
