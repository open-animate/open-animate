"""A pasted layer keeps its keyed Draw Order and its text's material.

Run with:  OpenAnimate --background --python tests/test_paste_keeps_links.py
"""

import oanim

doc, L, ops = oanim.data.document, oanim.data.layers, oanim.ops
OK, NO = {"FINISHED"}, {"CANCELLED"}


def square(name, fill=(1, 0, 0, 1)):
    ops.layer.new()
    layer = L.active
    layer.name = name
    layer.add_curve([(0, 0), (1, 0), (1, 1), (0, 1)], closed=True, fill=True)
    layer.set_shape_style(0, fill=fill)
    return layer


def material(name, fill):
    layer = square(name, fill)
    ops.mesh.select_none()
    layer.select_points(range(4))
    assert ops.material.new(name=name) == OK


def only(layer):
    ops.layer.select_none()
    L.active = layer


# --- Draw Order keys naming a layer left behind find it by name
ops.wm.read_homefile(confirmed="1")
square("Back")
square("Mid")
top = square("Top")
for frame, mode, target in ((10, "BEHIND", "Back"), (20, "FRONT", "Mid")):
    doc.frame_current = frame
    assert ops.layer.draw_order_set(mode=mode, target=target) == OK
doc.frame_current = 0
keys = [(k["frame"], k["value"]) for k in top.keyframes("draw_order")]
assert len(keys) == 3 and keys[1][1] < 0 < keys[2][1], keys
only(top)
assert ops.layer.copy() == OK and ops.layer.paste() == OK
assert L.active.id != top.id
assert [(k["frame"], k["value"]) for k in L.active.keyframes("draw_order")] == keys
# Where no layer has that name they are Normal.
ops.wm.read_homefile(confirmed="1")
assert ops.layer.paste() == OK
assert [k["value"] for k in L.active.keyframes("draw_order")] == [0.0, 0.0, 0.0]

# Those of an action too, each its own.
ops.wm.read_homefile(confirmed="1")
square("Back")
square("Mid")
ops.layer.select_none()
assert ops.layer.new_bone() == OK
L.active.name = "Rig"
ops.armature.bone_add(name="B", head_x="0", head_y="0", tail_x="1", tail_y="0")
top = square("Top")
if top.parent is None:
    assert ops.layer.move_to_group(group=str(L["Rig"].id)) == OK
L.active = L["Rig"]
assert ops.anim.action_new(name="Act") == OK
L.active = top
for frame, mode, target in ((5, "FRONT", "Back"), (10, "BEHIND", "Mid"), (15, "NORMAL", None)):
    doc.frame_current = frame
    assert ops.layer.draw_order_set(mode=mode, **({"target": target} if target else {})) == OK
doc.frame_current = 0
keys = [(k["frame"], k["value"]) for k in top.keyframes("draw_order")]
assert [f for f, _ in keys] == [0, 5, 10, 15] and keys[1][1] > 0 > keys[2][1] and keys[3][1] == 0, keys
doc.action = ""


def pasted_keys():
    rig = L.active
    assert ops.anim.action_set(name="Act") == OK and doc.action == "Act"
    found = [(k["frame"], k["value"]) for k in rig.children[0].keyframes("draw_order")]
    doc.action = ""
    return found


only(L["Rig"])
assert ops.layer.copy() == OK and ops.layer.paste() == OK and L.active.id != top.parent.id
assert pasted_keys() == keys, pasted_keys()
ops.wm.read_homefile(confirmed="1")
assert ops.layer.paste() == OK
assert pasted_keys() == [(f, 0.0) for f, _ in keys], pasted_keys()

# --- Text in a material takes it along to another document
ops.wm.read_homefile(confirmed="1")
material("Red", (1, 0, 0, 1))
material("Blue", (0, 0, 1, 1))
ops.layer.new_text(text="Hey")
text = L.active
runs = text.text_runs
runs[0]["material"] = "Blue"
text.text_runs = runs
only(text)
assert ops.layer.copy() == OK
ops.wm.read_homefile(confirmed="1")
material("Green", (0, 1, 0, 1))
material("Yellow", (1, 1, 0, 1))
assert ops.layer.paste() == OK
text = next(l for l in L.all() if l.type == "TEXT")
assert text.text_runs[0]["material"] == "Blue", text.text_runs[0]["material"]
assert tuple(text.shape_style(0)["fill"][:3]) == (0.0, 0.0, 1.0), text.shape_style(0)["fill"]

print("ok")
