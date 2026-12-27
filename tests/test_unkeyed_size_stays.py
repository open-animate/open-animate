"""With Auto Keying off, away from frame 0, a bone made longer or bigger and let go of shows as it did in the drag: the
bones hanging from it stay where they were (Keep End Distance), and the drawings on it keep the stretch. Its size at rest
(`setup_scale` in the file) is kept apart from its size, as its place and turn at rest are; files from before it was kept
open as they looked.

Run with:  OpenAnimate --background --python tests/test_unkeyed_size_stays.py
"""

import json
import os
import tempfile
import zipfile

import oanim

ops, wm = oanim.ops, oanim.wm


def find(name):
    return next(l for l in oanim.data.layers.all() if l.name == name)


def scene(auto_key=False):
    """A bone level to the right; on it a bone at its tip, one past its middle and turned, one near its base and one hung
    from the tip's; a drawing on it and one on the tip's bone."""
    global doc
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    ops.layer.new_bone()
    rig = oanim.data.layers.active
    rig.name = "rig"
    for name, head, tail, parent in (("Arm", (0, 0), (1, 0), ""), ("Tip", (1, 0), (1.6, 0.2), "Arm"),
                                     ("Mid", (0.7, 0.2), (1.0, 0.6), "Arm"), ("Low", (0.2, -0.2), (0.4, -0.6), "Arm"),
                                     ("Far", (1.6, 0.2), (1.9, 0.9), "Tip")):
        assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                     tail_y=repr(tail[1]), parent=parent) == {'FINISHED'}
        ops.armature.select_none()
    for name, bone, points in (("on_arm", "Arm", [(0.1, 0.1), (0.9, 0.1), (0.9, -0.1)]),
                               ("on_tip", "Tip", [(1.0, 0.1), (1.6, 0.3)])):
        ops.layer.new()
        oanim.data.layers.active.name = name
        oanim.data.layers.active.add_curve(points, fill=False)
        ops.layer.move_to_group(group=str(find("rig").id))
        oanim.data.layers.active = find(name)
        assert ops.layer.parent_bone_set(bone=bone) == {'FINISHED'}
    oanim.data.layers.active = find("rig")
    doc.auto_key = auto_key
    doc.frame_current = 10


def shown():
    """Every bone's ends and every drawing's points, as shown."""
    out = {b["name"]: [*b["head"], *b["tail"]] for b in find("rig").bones}
    for name in ("on_arm", "on_tip"):
        out[name] = [c for p in wm.points_shown(find(name)) for c in p]
    return out


def same(a, b):
    return a.keys() == b.keys() and all(abs(p - q) < 1e-4 for k in a for p, q in zip(a[k], b[k], strict=True))


def record():
    """An undo step taken: what was edited is stored."""
    assert ops.anim.keys_deselect_all() is not None
    ops.armature.select_none()


def size(name="Arm"):
    return next(b["scale"] for b in find("rig").bones if b["name"] == name)


# --- Let go of, everything stays as the drag showed it, on this frame and the others -----------------------------------
for scale in ((1.0, 1.5), (1.5, 1.5), (0.8, 0.4), (1.3, 1.0)):
    scene()
    rest = shown()
    find("rig").bone_set("Arm", scale=scale)
    drag = shown()
    assert not same(drag, rest)
    record()
    assert same(shown(), drag), (scale, drag, shown())
    doc.frame_current = 25
    assert same(shown(), drag), (scale, "another frame")
    if scale == (1.0, 1.5):
        assert abs(drag["Arm"][2] - 1.5) < 1e-5 and abs(drag["Tip"][2] - 2.1) < 1e-5, "a child rides the tip, no longer"
        assert abs(drag["on_arm"][2] - 1.35) < 1e-4, "the drawing on it is stretched"
    # The same as it shows with Auto Keying on, where it is a key.
    scene(auto_key=True)
    find("rig").bone_set("Arm", scale=scale)
    record()
    assert same(shown(), drag), (scale, "keyed")

# --- Sized twice, with a bone under it sized too ------------------------------------------------------------------------
scene()
for name, scale in (("Arm", (1.0, 1.5)), ("Tip", (1.0, 1.4)), ("Arm", (1.2, 0.7))):
    find("rig").bone_set(name, scale=scale)
    drag = shown()
    record()
    assert same(shown(), drag), (name, scale)

# --- Through the operator, undone and done again -----------------------------------------------------------------------
scene()
rest = shown()
ops.armature.select_none()
find("rig").select_bone("Arm")
assert ops.armature.resize(scale="1.5", axis="2") == {'FINISHED'}
sized = shown()
assert abs(sized["Tip"][0] - 1.5) < 1e-4 and abs(sized["on_arm"][2] - 1.35) < 1e-4, sized
ops.ed.undo()
assert same(shown(), rest)
ops.ed.redo()
assert same(shown(), sized)

# --- Cleared, it goes back to its size at rest --------------------------------------------------------------------------
assert ops.armature.clear_scale() == {'FINISHED'}
assert same(shown(), rest) and tuple(size()) == (1.0, 1.0)

# --- Keyed after, nothing moves either ----------------------------------------------------------------------------------
scene()
find("rig").bone_set("Arm", scale=(1.0, 1.5))
record()
doc.auto_key = True
find("rig").bone_set("Arm", scale=(1.0, 2.0))
longer = shown()
record()
assert same(shown(), longer)
doc.frame_current = 25
assert same(shown(), longer)

# --- Saved and opened --------------------------------------------------------------------------------------------------
folder = tempfile.mkdtemp()
path, old = os.path.join(folder, "sized.oanim"), os.path.join(folder, "old.oanim")
scene()
find("rig").bone_set("Arm", scale=(1.0, 1.5))
record()
drag = shown()
ops.wm.save_as_mainfile(filepath=path)
ops.wm.open_mainfile(filepath=path, confirmed="1")
assert same(shown(), drag)


def older(edit=lambda bone: None):
    """The file as one from before a size at rest was kept."""
    with zipfile.ZipFile(path) as zin, zipfile.ZipFile(old, "w") as zout:
        for item in zin.namelist():
            data = zin.read(item)
            if item == "document.json":
                j = json.loads(data)
                found = []

                def walk(x):
                    if isinstance(x, dict):
                        if "setup_scale" in x:
                            del x["setup_scale"]
                            edit(x)
                            found.append(x["name"])
                        for v in x.values():
                            walk(v)
                    elif isinstance(x, list):
                        for v in x:
                            walk(v)
                walk(j)
                assert len(found) == 5, found
                data = json.dumps(j)
            zout.writestr(item, data)


# (Unkeyed, its size was its size at rest: what hangs from it takes the size, and the drawing isn't stretched.)
older()
ops.wm.open_mainfile(filepath=old, confirmed="1")
got = shown()
assert abs(got["Tip"][2] - 2.4) < 1e-4 and abs(got["on_arm"][2] - 0.9) < 1e-4, got
# (Keyed, it was its key on frame 0.)
scene(auto_key=True)
find("rig").bone_set("Arm", scale=(1.0, 1.5))
record()
keyed = shown()
ops.wm.save_as_mainfile(filepath=path)
older()
ops.wm.open_mainfile(filepath=old, confirmed="1")
assert same(shown(), keyed), (keyed, shown())

# --- On frame 0 a size is the bone's size at rest, for every frame -------------------------------------------------------
scene()
doc.frame_current = 0
find("rig").bone_set("Arm", scale=(1.0, 1.5))
at_rest = shown()
record()
assert same(shown(), at_rest)
doc.frame_current = 10
assert same(shown(), at_rest), (at_rest, shown())

# --- A driven size stretches the same way as one posed, whatever the bone's size was before, and in an older file --------
def driven(expression="0.125 * frame"):
    assert ops.anim.driver_add(layer=str(find("rig").id), path='bones["Arm"].scale', component="1",
                               expression=expression) == {'FINISHED'}


scene()
find("rig").bone_set("Arm", scale=(1.0, 1.5))
posed = shown()
for before in (None, 0.7):
    scene()
    if before:
        doc.frame_current = 0
        find("rig").bone_set("Arm", scale=(1.0, before))
        record()
    driven()
    doc.frame_current = 12
    assert same(shown(), posed), (before, posed, shown())
    doc.frame_current = 0
    at_rest = shown()
    assert abs(at_rest["Arm"][2] - 1.0) < 1e-5 and abs(at_rest["on_arm"][2] - 0.9) < 1e-5, at_rest
    doc.frame_current = 12
    assert same(shown(), posed), (before, "by way of frame 0")
ops.wm.save_as_mainfile(filepath=path)
older()
ops.wm.open_mainfile(filepath=old, confirmed="1")
assert same(shown(), posed), (posed, shown())

print("unkeyed_size_stays: ok")
