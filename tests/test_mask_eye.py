"""The eye on each row of the Masking tab's Masking Layers list: open, the area masks (while its layer is hidden too:
hidden_masks); the chain, only while its layer is shown (hidden_masks off); shut, it masks nothing (MaskStep::muted),
its settings kept. A group's eye is open or shut. Shut is kept with the file and undone, each use of a shared area has
its own, and an area shut in a group leaves the rest of the group as it was.

Run with:  OpenAnimate --background --python tests/test_mask_eye.py
"""

import json
import pathlib
import tempfile
import zipfile

import _oanim
import oanim

layers = oanim.data.layers
ops = oanim.ops
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_mask_eye_"))


def find(name):
    return next(l for l in layers.all() if l.name == name)


def square(name, x0, x1, hidden=True):
    ops.layer.new()
    l = layers.active
    l.name = name
    l.add_curve([(x0, x0), (x1, x0), (x1, x1), (x0, x1)], closed=True, fill=True)
    l.visible = not hidden
    return l


def picks(x, y):
    """The layer Alt-click picks at (x, y): masks hide what they hide."""
    layers.active = find("Layer 1")  # empty: never picked
    if ops.layer.select_at(x=str(x), y=str(y)) != {'FINISHED'}:
        return None
    return layers.active.name


def scene():
    """art (-3..3) shown inside head (-1..1) and patch (1.5..2), both hidden."""
    assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
    square("head", -1.0, 1.0)
    square("patch", 1.5, 2.0)
    art = square("art", -3.0, 3.0, hidden=False)
    layers.active = art
    assert ops.mask.add(sources="head", mode="ADD") == {'FINISHED'}
    assert ops.mask.add(card="0", sources="patch", mode="ADD") == {'FINISHED'}
    assert picks(0.0, 0.0) == "art" and picks(1.75, 1.75) == "art" and picks(2.5, 2.5) is None
    return art


def saved_steps(path, name):
    with zipfile.ZipFile(path) as z:
        data = json.loads(z.read("document.json"))
    for l in data["document"]["layers"]:
        if l.get("name") == name:
            return l["masks"][0]["steps"]
    raise AssertionError(name)


# --- Shut, an area masks nothing; open again, it masks; undone and redone
art = scene()
assert art.masks[0]["steps"][0]["muted"] is False
layers.active = art
assert ops.mask.set(index="0", step="0", muted="1") == {'FINISHED'}
assert art.masks[0]["steps"][0]["muted"] is True
assert art.masks[0]["steps"][0]["layers"] == ["head"], "its settings kept"
assert picks(0.0, 0.0) is None, "head shut: masks nothing"
assert picks(1.75, 1.75) == "art", "the area above it as it was"
assert "head" not in art.mask_summary and "patch" in art.mask_summary, art.mask_summary
ops.ed.undo()
assert picks(0.0, 0.0) == "art"
ops.ed.redo()
assert picks(0.0, 0.0) is None
layers.active = art
assert ops.mask.set(index="0", step="0", muted="0") == {'FINISHED'}
assert picks(0.0, 0.0) == "art"
# Its layer's eye counts for nothing while it's shut, whatever Masks While Hidden says.
find("head").visible = True
layers.active = art
assert ops.mask.set(index="0", step="0", muted="1", hidden_masks="0") == {'FINISHED'}
assert picks(0.0, 0.0) == "head", "art hidden there: head itself, shown, is under it"
step = art.masks[0]["steps"][0]
assert step["muted"] is True and step["hidden_masks"] is False

# --- Shut is saved (only when shut) and opened
art = scene()
layers.active = art
assert ops.mask.set(index="0", step="1", muted="1") == {'FINISHED'}
path = folder / "eye.oanim"
assert ops.wm.save_as_mainfile(filepath=str(path)) == {'FINISHED'}
saved = saved_steps(path, "art")
assert "muted" not in saved[0] and saved[1]["muted"] is True, saved
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=str(path)) == {'FINISHED'}
art = find("art")
assert [s["muted"] for s in art.masks[0]["steps"]] == [False, True]
assert picks(0.0, 0.0) == "art" and picks(1.75, 1.75) is None

# --- From Hide All, with only a group that adds nothing left on it: still hidden, not shown whole
for verb in ("REMOVE", "INTERSECT"):
    assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
    square("head", -1.0, 1.0)
    square("patch", 0.0, 2.0)
    art = square("art", -3.0, 3.0, hidden=False)
    assert ops.mask.add(sources="head", mode="ADD") == {'FINISHED'}
    assert art.masks[0]["start"] == "NOTHING"
    assert ops.mask.group(index="0", verb=verb) == {'FINISHED'}
    assert ops.mask.add(card="0", group="1", sources="patch", verb="ADD") == {'FINISHED'}
    assert picks(2.5, 2.5) is None
    layers.active = art
    assert ops.mask.set(index="0", step="0", muted="1") == {'FINISHED'}
    assert [picks(x, x) for x in (-2.0, -0.5, 0.5, 1.5, 2.5)] == [None] * 5, verb
    layers.active = art
    assert ops.mask.set(index="0", step="0", muted="0") == {'FINISHED'}
    assert picks(-0.5 if verb == "REMOVE" else 0.5, 0.5 if verb == "INTERSECT" else -0.5) == "art", verb
    # The same with the area above it of a layer that is hidden, and only masks while it is shown.
    layers.active = art
    assert ops.mask.add(card="0", sources="head", verb="ADD") == {'FINISHED'}
    assert ops.mask.set(index="0", step="0", muted="1") == {'FINISHED'}
    assert picks(-0.5, -0.5) == "art", verb
    layers.active = art
    assert ops.mask.set(index="0", step="2", hidden_masks="0") == {'FINISHED'}
    assert [picks(x, x) for x in (-2.0, -0.5, 0.5, 1.5, 2.5)] == [None] * 5, (verb, "its layer hidden")

# --- A group "+ head, Keep Only patch", patch's layer hidden and its area only while it is shown: the group is head alone,
# whatever lies under it
for shut in ("eye", "layer"):
    assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
    square("all", -4.0, 4.0)
    square("head", -1.0, 1.0)
    square("patch", 0.0, 2.0)
    art = square("art", -3.0, 3.0, hidden=False)
    assert ops.mask.add(sources="all", mode="ADD") == {'FINISHED'}
    assert ops.mask.group(index="0", verb="INTERSECT") == {'FINISHED'}
    for source, verb in (("head", "ADD"), ("patch", "INTERSECT")):
        assert ops.mask.add(card="0", group="1", sources=source, verb=verb) == {'FINISHED'}
    if shut == "eye":
        assert ops.mask.set(index="0", step="1", child="1", muted="1") == {'FINISHED'}
    else:
        assert ops.mask.set(index="0", step="1", child="1", hidden_masks="0") == {'FINISHED'}
    assert [picks(x, x) for x in (-2.0, -0.5, 0.5, 1.5)] == [None, "art", "art", None], shut
    if shut == "layer":
        # Head's area the same, its layer shown (behind art): two areas set alike are worked out as one.
        find("head").visible = True
        layers.active = art
        assert ops.mask.set(index="0", step="1", child="0", hidden_masks="0") == {'FINISHED'}
        assert [picks(x, x) for x in (-2.0, -0.5, 0.5, 1.5)] == [None, "art", "art", None], "set alike"

# --- In a group: an area shut leaves the others as they were (+ patch, - dent off the base)
art = scene()
square("dent", 1.6, 1.9)
layers.active = art
# The area of patch below shut (the group's place, 2, stays): patch only through the group.
assert ops.mask.set(index="0", step="1", muted="1") == {'FINISHED'}
assert ops.mask.group(index="0", verb="ADD") == {'FINISHED'}
assert ops.mask.add(card="0", sources="patch", verb="ADD", group="2") == {'FINISHED'}
assert ops.mask.add(card="0", sources="dent", verb="REMOVE", group="2") == {'FINISHED'}
assert picks(1.55, 1.55) == "art" and picks(1.75, 1.75) is None, "patch minus dent"
layers.active = art
assert ops.mask.set(index="0", step="2", child="1", muted="1") == {'FINISHED'}
assert picks(1.75, 1.75) == "art", "dent shut: patch whole"
layers.active = art
assert ops.mask.set(index="0", step="2", child="1", muted="0") == {'FINISHED'}
assert ops.mask.set(index="0", step="2", child="0", muted="1") == {'FINISHED'}
assert picks(1.55, 1.55) is None and picks(1.75, 1.75) is None, "patch shut: the group is only - dent, adding nothing"
assert picks(0.0, 0.0) == "art", "head below it as it was"
# dent keeps its place in the group (second), which a held View on a row compares: patch's View leaves it out.
group_row = _oanim.layer_mask_rows(art.id)[0][1]
assert [(c["layers"], c["place"]) for c in group_row["children"]] == [(["dent"], (2 << 8) | 2)], group_row
# The group's own eye shut: nothing in it masks.
layers.active = art
assert ops.mask.set(index="0", step="2", child="0", muted="0") == {'FINISHED'}
assert ops.mask.set(index="0", step="2", muted="1") == {'FINISHED'}
assert art.masks[0]["steps"][2]["muted"] is True and len(art.masks[0]["steps"][2]["children"]) == 2
assert picks(1.55, 1.55) is None and picks(0.0, 0.0) == "art"

# --- A shared area: each use has its own eye
art = scene()
art2 = square("art2", -3.0, 3.0, hidden=False)
layers.active = art
assert ops.mask.area_global(index="0", step="0", action="MAKE") == {'FINISHED'}
g = str(art.masks[0]["steps"][0]["global"])
layers.active = art2
assert ops.mask.add(sources="patch", mode="ADD") == {'FINISHED'}
assert ops.mask.area_global(index="0", step="0", action="LINK", **{"global": g}) == {'FINISHED'}
layers.active = art
assert ops.mask.set(index="0", step="0", muted="1") == {'FINISHED'}
assert art.masks[0]["steps"][0]["muted"] is True and art2.masks[0]["steps"][0]["muted"] is False
layers.active = art
assert ops.mask.set(index="0", step="0", grow="2") == {'FINISHED'}
assert art2.masks[0]["steps"][0]["grow"] == 2.0 and art2.masks[0]["steps"][0]["muted"] is False, "shared, but not its eye"

print("mask_eye: ok")
