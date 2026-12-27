"""What a drag on a rig works out again and again is cheap: a drawing's action keys are shared by its copies until one
changes, and the box round a layer's drawings works them out side by side, each where its bone carries it.

Run with:  OpenAnimate --background --python tests/test_drag_costs.py
"""

import math

import _oanim
import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
DONE = {'FINISHED'}

assert ops.wm.read_homefile(confirmed="1") == DONE
doc.auto_key = True
assert ops.layer.new_bone() == DONE
rig_id = layers.active.id
rig = lambda: next(l for l in layers.all() if l.id == rig_id)
ops.armature.select_none()
assert ops.armature.bone_add(name="arm", head_x="0.0", head_y="0.0", tail_x="0.5", tail_y="0.0") == DONE
arts = []
for k in range(3):
    layers.active = rig()
    assert ops.layer.new() == DONE
    art = layers.active
    if art.parent is None:
        assert ops.layer.move_to_group(group=str(rig_id)) == DONE
    arts.append(layers.active.id)
    layers.active.add_curve([(0.1, 0.1 * k), (0.5, 0.1 * k), (0.5, 0.1 * k + 0.05), (0.1, 0.1 * k + 0.05)], closed=True,
                            fill=True)
    assert ops.layer.parent_bone_set(bone="arm") == DONE
art = lambda k: next(l for l in layers.all() if l.id == arts[k])

# --- Action keys ---------------------------------------------------------------------------------------------------
layers.active = rig()
assert ops.anim.action_new(name="wave") == DONE
doc.frame_current = 10
for i in range(3):
    x, y = art(0).points[i][:2]
    art(0).set_point(i, (x + 0.02, y))
doc.frame_current = 11
layers.active = rig()
assert ops.anim.action_set(name="") == DONE
doc.frame_current = 0
lists, shared, left, changed = _oanim.layer_action_keys_shared(arts[0], "")
assert lists >= 3 and shared == lists and left == lists, (lists, shared, left)
for change in ("ERASE", "WRITE", "CLEAR"):
    lists, shared, left, changed = _oanim.layer_action_keys_shared(arts[0], change)
    assert shared == lists and left == 0, (change, lists, shared, left)
    assert changed == 0, (change, "changed the drawing it was copied from", changed)

# --- A Smooth stretch's way, measured once ---------------------------------------------------------------------------
layers.active = art(1)
doc.frame_current = 20
x, y = art(1).points[0][:2]
art(1).set_point(0, (x + 0.3, y + 0.2))
doc.frame_current = 27
places, measured = {}, []
for go in range(2):
    before = _oanim.stretch_smooth_measured()
    for frame in range(3, 18, 2):
        doc.frame_current = frame
        assert places.setdefault(frame, art(1).points[0][:2]) == art(1).points[0][:2], frame
    measured.append(_oanim.stretch_smooth_measured() - before)
assert measured[0] >= 8 and measured[1] == 0, ("the same places on it are found, not measured again", measured)

# --- The box round a bone layer's drawings -------------------------------------------------------------------------
doc.frame_current = 5
rig().bone_set("arm", angle=math.pi / 2)
doc.frame_current = 6
doc.frame_current = 5
layers.active = rig()
box = wm.layer_box()
assert box["layers"] == [rig_id], box
points = [p for k in range(3) for p in art(k).evaluated_outline(0, steps=8)[0]] + [(0.0, 0.0), (0.0, 0.5)]
for side, pick in (("lo", min), ("hi", max)):
    want = (pick(p[0] for p in points), pick(p[1] for p in points))
    assert math.dist(box[side], want) < 1e-4, (side, box, want)
assert box["hi"][1] - box["lo"][1] > 0.4, ("the bone turned them upright", box)
print("drag costs: ok")
