"""An operator given several settings, or run on several layers, that refuses one of them changes nothing: refused, it
makes no undo step, so what it had written before would stay with nothing to take it back. And settings that go
together in one call all take.

Run with:  OpenAnimate --background --python tests/test_refused_whole.py
"""

import json
import os
import tempfile
import zipfile

import oanim

ops, L = oanim.ops, oanim.data.layers
folder = tempfile.mkdtemp()


def saved():
    """The document's layers as saved, what is picked left out."""
    path = os.path.join(folder, "now.oanim")
    assert ops.wm.save_copy(filepath=path) == {"FINISHED"}
    return json.dumps(json.loads(zipfile.ZipFile(path).read("document.json"))["document"]["layers"], sort_keys=True)


# --- Add Mask on a drawing and a raster layer: the raster layer, which takes Alpha Masks only, refuses Lines Only, and
# the drawing done before it keeps no card.
for order in (0, 1):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    made = []
    for kind in ((ops.layer.new, ops.layer.new_raster) if order else (ops.layer.new_raster, ops.layer.new)):
        assert kind() == {"FINISHED"}
        made.append(L.active)
    for l in L.all():
        l.selected = l.id in [m.id for m in made]
    was = saved()
    assert ops.mask.add(empty="1", lines_only="1") == {"CANCELLED"}
    assert not any(l.masks for l in L.all()), [(l.name, l.masks) for l in L.all()]
    assert saved() == was
    # What both take goes on both.
    assert ops.mask.add(empty="1") == {"FINISHED"}
    assert all(len(l.masks) == 1 for l in L.all() if l.selected)


# --- Bone Relations.
def rig():
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_bone() == {"FINISHED"}
    for name, x, parent in (("Up", 0.0, ""), ("Low", 1.5, "Up")):
        assert ops.armature.bone_add(name=name, head_x=str(x), head_y="0.2", tail_x=str(x + 1), tail_y="0.3",
                                     parent=parent) == {"FINISHED"}
    return L.active


def low(layer):
    return next(b for b in layer.bones if b["name"] == "Low")


def bone_saved(field):
    text = json.loads(saved())
    return next(b for l in text for b in l.get("bones", []) if b["name"] == "Low").get(field)


r = rig()
was, steps = saved(), len(oanim.wm.undo_history()[0])
for refused in ({"inherit_scale": "SIDEWAYS"}, {"knob_independent": "1"}, {"knob_parent": "Nobody"}):
    assert ops.armature.bone_relations_set(bone="Low", connected="1", keep_end_distance="0", **refused) == {"CANCELLED"}
    assert saved() == was, (refused, "left what it wrote before")
    assert len(oanim.wm.undo_history()[0]) == steps, refused

# Connected with a setting as it already is: what changed took, with its undo step.
assert ops.armature.bone_relations_set(bone="Low", connected="1", inherit_rotation="1") == {"FINISHED"}
assert bone_saved("connected") is True
assert ops.ed.undo() == {"FINISHED"}
assert saved() == was
# Several at once: every one of them.
assert ops.armature.bone_relations_set(bone="Low", connected="1", keep_end_distance="0",
                                       inherit_rotation="0") == {"FINISHED"}
assert bone_saved("connected") is True and bone_saved("inherit_rotation") is False
together = saved()
rig()
for one in ({"connected": "1"}, {"keep_end_distance": "0"}, {"inherit_rotation": "0"}):
    assert ops.armature.bone_relations_set(bone="Low", **one) == {"FINISHED"}, one
apart = json.loads(saved())
bones = [next(b for l in t for b in l.get("bones", []) if b["name"] == "Low") for t in (json.loads(together), apart)]
assert bones[0] == bones[1], bones
# A script's setter given several values and refusing one changes none of them (a modifier's, a constraint's, a shape's).
ops.wm.read_homefile(confirmed="1")
bent = L.active
bent.name = "Bent"
bent.add_curve([(0, 0), (1, 0), (1, 1)], closed=True, fill=True)
bent_id = bent.id
for name in ("One", "Two"):
    ops.layer.new()
    L.active.name = name
    L.active.add_curve([(0, 0), (1, 0)])
L.active = next(l for l in L.all() if l.id == bent_id)
bent = L.active
assert ops.object.modifier_add(type="CURVE_DEFORM") == {"FINISHED"}


def refused(setter, read, *errors):
    was = read()
    for values in errors:
        try:
            setter(**values)
        except (ValueError, KeyError, RuntimeError, TypeError):
            pass
        else:
            raise AssertionError(("taken", values))
        assert read() == was, (values, was, read())


bent.modifier_set(0, layer="One")
refused(lambda **v: bent.modifier_set(0, **v), lambda: bent.modifiers[0],
        dict(layer="Two", shape="no such shape"), dict(show=False, no_such_setting=1))
refused(lambda **v: bent.set_shape_style(0, **v), lambda: bent.shape_style(0),
        dict(line_width=0.5, no_such_setting=1), dict(line_width=0.5, fill="red"))

print("test_refused_whole: ok")
