"""The Masking tab's newest parts, through their operators: Masks While Hidden (a masking area whose layer is
hidden, by its own eye or a group's above it, masks only while it's on, kept with the file and undone), an empty
mask (Add Mask: a card with no areas yet, which hides nothing until one is added) and the Layer row's eyedropper
(the layer clicked becomes that area's layer; with no area picked it adds a mask).

Run with:  OpenAnimate --background --python tests/test_mask_hidden.py
"""

import json
import pathlib
import tempfile
import zipfile

import oanim

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_mask_hidden_"))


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
    layers.active = find("Layer 1")  # empty: never picked, so a pick always changes something
    if ops.layer.select_at(x=str(x), y=str(y)) != {'FINISHED'}:
        return None
    return layers.active.name


def scene():
    """art (-3..3) shown only inside head (-1..1, hidden); patch (1.5..2) and eye (-2.5..-2) beside it."""
    assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
    head = square("head", -1.0, 1.0)
    square("patch", 1.5, 2.0)
    square("eye", -2.5, -2.0)
    art = square("art", -3.0, 3.0, hidden=False)
    layers.active = art
    assert ops.mask.add(sources="head", mode="ADD") == {'FINISHED'}
    assert picks(0.0, 0.0) == "art" and picks(2.5, 2.5) is None
    return head, art


def step(layer, card=0, index=0):
    return layer.masks[card]["steps"][index]


def saved_masks(path, name):
    with zipfile.ZipFile(path) as z:
        data = json.loads(z.read("document.json"))
    found = []

    def walk(items):
        for l in items:
            if l.get("name") == name:
                found.append(l.get("masks", []))
            walk(l.get("children", []))
    walk(data["document"]["layers"])
    return found[0]


# --- Masks While Hidden off: a hidden layer masks nothing, by its own eye or a group's above it
head, art = scene()
assert step(art)["hidden_masks"] is True
layers.active = art
assert ops.mask.set(index="0", step="0", hidden_masks="0") == {'FINISHED'}
assert step(art)["hidden_masks"] is False
assert picks(2.5, 2.5) == "art", "head is hidden: with Masks While Hidden off it masks nothing"
assert art.mask_summary == "Shows everything", art.mask_summary
head.visible = True
assert picks(2.5, 2.5) is None, "head shown again: it masks"
# Hidden by the group it's in, its own eye on.
for l in layers.all():
    l.selected = l.id == head.id
layers.active = head
assert ops.layer.group() == {'FINISHED'}
group = layers.active
assert head.parent is not None and head.parent.id == group.id
assert picks(2.5, 2.5) is None
group.visible = False
assert picks(2.5, 2.5) == "art", "head's group hidden: head masks nothing"
group.visible = True
assert picks(2.5, 2.5) is None
# On again: a hidden layer masks as before.
group.visible = False
layers.active = art
assert ops.mask.set(index="0", step="0", hidden_masks="1") == {'FINISHED'}
assert picks(2.5, 2.5) is None and picks(0.0, 0.0) == "art"
# Undone, it's off again; redone, on.
assert ops.ed.undo() == {'FINISHED'}
assert step(art)["hidden_masks"] is False and picks(2.5, 2.5) == "art"
assert ops.ed.redo() == {'FINISHED'}
assert step(art)["hidden_masks"] is True and picks(2.5, 2.5) is None

# --- In a group, each area keeps its own Masks While Hidden: they don't join as one
# (+ patch, - dent off the base would join as patch minus dent: dent, hidden with it off, must cut nothing)
head, art = scene()
square("dent", 1.6, 1.9)
layers.active = art
assert ops.mask.group(index="0", verb="ADD") == {'FINISHED'}
assert ops.mask.add(card="0", sources="patch", verb="ADD", group="1") == {'FINISHED'}
assert ops.mask.add(card="0", sources="dent", verb="REMOVE", group="1") == {'FINISHED'}
kids = art.masks[0]["steps"][1]["children"]
assert [(c["layers"], c["verb"]) for c in kids] == [(["patch"], "ADD"), (["dent"], "REMOVE")], kids
assert picks(1.55, 1.55) == "art" and picks(1.75, 1.75) is None, "patch minus dent"
layers.active = art
assert ops.mask.set(index="0", step="1", child="1", hidden_masks="0") == {'FINISHED'}
assert [c["hidden_masks"] for c in art.masks[0]["steps"][1]["children"]] == [True, False]
assert picks(1.75, 1.75) == "art", "dent, hidden with it off, cuts nothing from patch"
assert picks(1.55, 1.55) == "art" and picks(0.0, 0.0) == "art" and picks(2.5, 2.5) is None

# --- Masks While Hidden is saved (only when off) and opened
head, art = scene()
layers.active = art
assert ops.mask.add(card="0", sources="patch", verb="ADD") == {'FINISHED'}
assert ops.mask.set(index="0", step="1", hidden_masks="0") == {'FINISHED'}
assert [s["hidden_masks"] for s in art.masks[0]["steps"]] == [True, False]
assert picks(1.75, 1.75) is None, "patch hidden, off: only head shows art"
path = folder / "hidden.oanim"
assert ops.wm.save_as_mainfile(filepath=str(path)) == {'FINISHED'}
steps = saved_masks(path, "art")[0]["steps"]
assert "hidden_masks" not in steps[0] and steps[1]["hidden_masks"] is False, steps
assert ops.wm.open_mainfile(filepath=str(path)) == {'FINISHED'}
art = find("art")
assert [s["hidden_masks"] for s in art.masks[0]["steps"]] == [True, False]
assert picks(0.0, 0.0) == "art" and picks(1.75, 1.75) is None
layers.active = art
assert ops.mask.set(index="0", step="1", hidden_masks="1") == {'FINISHED'}
assert picks(1.75, 1.75) == "art", "patch hidden, on: it adds to where art shows"

# --- Add Mask: an empty mask hides nothing until an area is added, and is kept
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
square("head", -1.0, 1.0)
art = square("art", -3.0, 3.0, hidden=False)
layers.active = art
assert ops.mask.add(empty="1") == {'FINISHED'}
assert len(art.masks) == 1 and art.masks[0]["steps"] == [], art.masks
assert art.masks[0]["start"] == "EVERYTHING", "it starts from Show All"
assert picks(0.0, 0.0) == "art" and picks(2.5, 2.5) == "art", "an empty mask hides nothing"
path = folder / "empty.oanim"
assert ops.wm.save_as_mainfile(filepath=str(path)) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=str(path)) == {'FINISHED'}
art = find("art")
assert len(art.masks) == 1 and art.masks[0]["steps"] == [], art.masks
layers.active = art
assert ops.mask.add(card="0", sources="head", verb="INTERSECT") == {'FINISHED'}
assert [s["layers"] for s in art.masks[0]["steps"]] == [["head"]]
assert picks(0.0, 0.0) == "art" and picks(2.5, 2.5) is None
assert ops.ed.undo() == {'FINISHED'}
assert art.masks[0]["steps"] == [] and picks(2.5, 2.5) == "art"
# A second empty mask joins the first, and undo takes only it.
layers.active = art
n = len(art.masks)
assert ops.mask.add(empty="1") == {'FINISHED'}
assert len(art.masks) == n + 1 and art.masks[-1]["steps"] == []
assert ops.ed.undo() == {'FINISHED'} and len(art.masks) == n

# --- An empty mask takes its own settings (its header's name and switches, the Cut panel, Show All or Hide All)
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
art = square("art", -3.0, 3.0, hidden=False)
layers.active = art
assert ops.mask.add(empty="1") == {'FINISHED'}
assert ops.mask.set(index="0", name="Ears") == {'FINISHED'} and art.masks[0]["name"] == "Ears"
assert ops.mask.set(index="0", toggle="1") == {'FINISHED'} and art.masks[0]["enabled"] is False
assert ops.mask.set(index="0", render="0") == {'FINISHED'} and art.masks[0]["render"] is False
assert ops.mask.set(index="0", cuts="LINES", end_lines="1") == {'FINISHED'}
assert art.masks[0]["cuts"] == "LINES" and art.masks[0]["end_lines"] is True
assert ops.mask.set(index="0", start="NOTHING") == {'FINISHED'} and art.masks[0]["start"] == "NOTHING"
assert art.masks[0]["steps"] == []
assert ops.ed.undo() == {'FINISHED'} and art.masks[0]["start"] == "EVERYTHING"
# A refused setting changes nothing, a step's among them; and there's no step to set.
layers.active = art
before = art.masks
assert ops.mask.set(index="0", name="Nose", mode="BOGUS") == {'CANCELLED'}
assert art.masks == before, art.masks
assert ops.mask.set(index="0", step="1", name="Nose") == {'CANCELLED'} and art.masks == before

# --- The Layer row's eyedropper: the layer clicked becomes that area's layer
head, art = scene()
layers.active = art
assert ops.mask.add(card="0", sources="patch", verb="ADD") == {'FINISHED'}
assert [s["layers"] for s in art.masks[0]["steps"]] == [["head"], ["patch"]]
eye = find("eye")
layers.active = art
assert ops.mask.pick(index="0", step="0") == {'FINISHED'}
assert oanim.wm.layer_eyedropper_pick(eye) is True
assert [s["layers"] for s in art.masks[0]["steps"]] == [["eye"], ["patch"]], art.masks
assert len(art.masks) == 1
assert picks(0.0, 0.0) is None and picks(-2.25, -2.25) == "art", "art now shows inside eye, not head"
assert ops.ed.undo() == {'FINISHED'}
assert [s["layers"] for s in art.masks[0]["steps"]] == [["head"], ["patch"]]
# The layer being masked can't be its own area: nothing changes.
layers.active = art
before = art.masks
assert ops.mask.pick(index="0", step="1") == {'FINISHED'}
oanim.wm.layer_eyedropper_pick(art)
assert art.masks == before, art.masks
# With no area picked it adds a mask, as before.
layers.active = art
assert ops.mask.pick(mode="INSIDE") == {'FINISHED'}
assert oanim.wm.layer_eyedropper_pick(eye) is True
assert len(art.masks) == 2 and art.masks[1]["steps"][0]["layers"] == ["eye"], art.masks
# Shift held: the layers clicked after the first go into the card it made, as it does (shown inside, or hidden).
for mode, verb in (("ADD", "ADD"), ("SUBTRACT", "REMOVE")):
    head, art = scene()
    eye = find("eye")
    layers.active = art
    cards = len(art.masks)
    assert ops.mask.pick(mode=mode) == {'FINISHED'}
    assert oanim.wm.layer_eyedropper_pick(eye, shift=True) is True
    assert oanim.wm.layer_eyedropper_pick(find("patch"), shift=True) is True
    assert oanim.wm.layer_eyedropper_pick(head) is True and oanim.wm.layer_eyedropper_pick(eye) is False
    assert len(art.masks) == cards + 1, art.masks
    made = next(m for m in art.masks if len(m["steps"]) == 3)
    assert [(s["layers"], s["verb"]) for s in made["steps"]] == [(["eye"], verb), (["patch"], verb), (["head"], verb)], made
# One masking area's own layer is one, Shift or not.
head, art = scene()
layers.active = art
assert ops.mask.pick(index="0", step="0") == {'FINISHED'}
assert oanim.wm.layer_eyedropper_pick(find("eye"), shift=True) is True
assert oanim.wm.layer_eyedropper_pick(find("patch"), shift=True) is False

# --- Masks While Hidden off on a group's area: each layer inside it counts by its own eye
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
left = square("left", -2.5, -1.5, hidden=False)
right = square("right", 1.5, 2.5, hidden=False)
nose = square("nose", -0.5, 0.5, hidden=False)
for l in layers.all():
    l.selected = l.id == nose.id
layers.active = nose
assert ops.layer.group() == {'FINISHED'}
inner = layers.active
inner.name = "inner"
for l in layers.all():
    l.selected = l.id in (left.id, right.id, inner.id)
layers.active = left
assert ops.layer.group() == {'FINISHED'}
face = layers.active
face.name = "face"
assert left.parent.id == face.id and nose.parent.id == inner.id and inner.parent.id == face.id
layers.active = find("Layer 1")
art = square("art", -3.0, 3.0, hidden=False)
assert art.parent is None
layers.active = art
assert ops.mask.add(sources="face", mode="SUBTRACT") == {'FINISHED'}
assert art.mask_summary == "Shows: everything but face", art.mask_summary
left.visible = False
assert picks(-2.0, -2.0) is None, "on: left, hidden, still masks"
layers.active = art
assert ops.mask.set(index="0", step="0", hidden_masks="0") == {'FINISHED'}
assert picks(-2.0, -2.0) == "art", "off: left, hidden, masks nothing"
summary = art.mask_summary
assert "right" in summary and "nose" in summary and "left" not in summary and "face" not in summary, summary
# A group inside, hidden: what's in it masks nothing.
inner.visible = False
assert picks(0.0, 0.0) == "art"
summary = art.mask_summary
assert "right" in summary and "nose" not in summary, summary
# Every layer in it hidden: the group masks nothing.
right.visible = False
assert picks(2.0, 2.0) == "art" and art.mask_summary == "Shows everything", art.mask_summary
# Shown again, each masks again.
left.visible = True
assert "left" in art.mask_summary and "right" not in art.mask_summary, art.mask_summary
right.visible = True
inner.visible = True
assert art.mask_summary == "Shows: everything but face", art.mask_summary
# The group's own eye off: all of it masks nothing.
face.visible = False
assert art.mask_summary == "Shows everything" and picks(-2.0, -2.0) == "art"
# On again: the whole group masks, hidden or not.
layers.active = art
assert ops.mask.set(index="0", step="0", hidden_masks="1") == {'FINISHED'}
assert art.mask_summary == "Shows: everything but face" and picks(-2.0, -2.0) is None

# --- A switch's area: with Masks While Hidden off, the children switched out mask nothing
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
assert ops.layer.new_switch() == {'FINISHED'}
sw = layers.active
for name, x0 in (("A", -2.5), ("B", 1.5)):
    layers.active = sw
    ops.layer.new()
    l = layers.active
    l.name = name
    l.add_curve([(x0, x0), (x0 + 1.0, x0), (x0 + 1.0, x0 + 1.0), (x0, x0 + 1.0)], closed=True, fill=True)
    assert ops.layer.move_to_group(group=str(sw.id)) == {'FINISHED'}
layers.active = sw
assert sw.switch_active == "A"
sw.visible = False  # the switch kept hidden, as a mask shape is: its own eye doesn't count with this on
layers.active = find("Layer 1")
art = square("art", -3.0, 3.0, hidden=False)
layers.active = art
assert ops.mask.add(sources=str(sw.id), mode="SUBTRACT") == {'FINISHED'}
doc.frame_current = doc.frame_current
assert picks(2.0, 2.0) is None and picks(-2.0, -2.0) is None, "on: every child masks"
sw.visible = True
layers.active = art
assert ops.mask.set(index="0", step="0", hidden_masks="0") == {'FINISHED'}
doc.frame_current = doc.frame_current
assert picks(2.0, 2.0) == "art", "off: B, switched out, masks nothing"
assert picks(-2.0, -2.0) == "A", "A, switched in, shows (and masks art under it)"
assert "B" not in art.mask_summary and "A" in art.mask_summary, art.mask_summary

print("mask_hidden: ok")
