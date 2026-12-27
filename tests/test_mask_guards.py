"""Mask operators given what they can't take, and the edges of their data: a row, index or step that isn't a place
in the list (negative, text, 1e6) is refused and changes nothing (it once read past the stack, or wiped every mask),
as is a number that isn't one (grow=nan once set 0); an area can't be left naming nothing; a shared area used twice in
one mask stays the same in both; Paste keeps an empty mask and an empty group; a group's area keeps its open arrow
through a save; and a hidden area with Masks While Hidden off in a Difference or Intersection masks nothing.

Run with:  OpenAnimate --background --python tests/test_mask_guards.py
"""

import json
import pathlib
import tempfile
import zipfile

import oanim

layers = oanim.data.layers
ops = oanim.ops
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_mask_guards_"))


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
    layers.active = find("Layer 1")
    if ops.layer.select_at(x=str(x), y=str(y)) != {'FINISHED'}:
        return None
    return layers.active.name


def fresh():
    assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}


def art_json(path):
    with zipfile.ZipFile(path) as z:
        d = json.loads(z.read("document.json"))

    def walk(ls):
        for l in ls:
            yield l
            yield from walk(l.get("children", []))
    return next(l for l in walk(d["document"]["layers"]) if l["name"] == "art")


# --- Rows, indexes and steps that aren't places are refused and change nothing
fresh()
square("head", -1.0, 1.0)
square("patch", 1.5, 2.0)
art = square("art", -3.0, 3.0, hidden=False)
layers.active = art
assert ops.mask.add(sources="head", mode="SUBTRACT") == {'FINISHED'}
assert ops.mask.add(card="0", sources="patch", verb="REMOVE") == {'FINISHED'}
assert ops.mask.add(sources="patch", mode="ADD") == {'FINISHED'}
before = art.masks
assert [len(m["steps"]) for m in before] == [2, 1]
for op, args in ((ops.mask.areas_group, {"index": "0", "rows": "-256"}),
                 (ops.mask.areas_group, {"index": "0", "rows": "0|-2147483648"}),
                 (ops.mask.area_move, {"index": "0", "rows": "-512", "to": "0"}),
                 (ops.mask.areas_delete, {"index": "0", "rows": "-1"}),
                 (ops.mask.areas_delete, {"index": "0", "rows": "abc"}),
                 (ops.mask.remove, {"index": "-1"}),
                 (ops.mask.remove, {"index": "abc"}),
                 (ops.mask.remove, {"index": "1e6"}),
                 (ops.mask.remove, {"index": "0", "step": "-1"}),
                 (ops.mask.remove, {"index": "0", "step": "abc"}),
                 (ops.mask.set, {"index": "1e6", "grow": "3"}),
                 (ops.mask.set, {"index": "0", "step": "x", "grow": "3"}),
                 (ops.mask.group, {"index": "abc"}),
                 (ops.mask.duplicate, {"index": "1.5"})):
    layers.active = art
    r = op(**args)
    assert r == {'CANCELLED'} and art.masks == before, (args, r, [len(m["steps"]) for m in art.masks])
# areas_delete with a bad index removes nothing either.
layers.active = art
ops.mask.areas_delete(index="-1", rows="0")
assert art.masks == before, [len(m["steps"]) for m in art.masks]
# Without index, Remove still removes them all.
assert ops.mask.remove() == {'FINISHED'} and art.masks == []

# --- A number that isn't one is refused, not set to 0
fresh()
square("head", -1.0, 1.0)
art = square("art", -3.0, 3.0, hidden=False)
layers.active = art
assert ops.mask.add(sources="head", mode="SUBTRACT") == {'FINISHED'}
assert ops.mask.set(index="0", grow="5", reach="1.5") == {'FINISHED'}
for bad in ("nan", "inf", "-inf", "2e7", "abc"):
    assert ops.mask.set(index="0", grow=bad) == {'CANCELLED'}, bad
    assert ops.mask.set(index="0", reach=bad) == {'CANCELLED'}, bad
    assert art.masks[0]["steps"][0]["grow"] == 5.0 and art.masks[0]["reach"] == 1.5, (bad, art.masks[0])
assert ops.mask.set(index="0", grow="1e6") == {'FINISHED'} and art.masks[0]["steps"][0]["grow"] == 64.0

# --- An area can't be left naming nothing (only the layer it masks, or no layer)
fresh()
square("head", -1.0, 1.0)
art = square("art", -3.0, 3.0, hidden=False)
layers.active = art
assert ops.mask.add(sources="head", mode="SUBTRACT") == {'FINISHED'}
for sources in (str(art.id), "art", ""):
    layers.active = art
    assert ops.mask.set(index="0", step="0", sources=sources) == {'CANCELLED'}, sources
    assert art.masks[0]["steps"][0]["layers"] == ["head"], (sources, art.masks[0]["steps"])

# --- A shared area used twice in one mask stays the same in both
fresh()
square("head", -1.0, 1.0)
square("patch", 0.0, 2.0)
art2 = square("art2", -3.0, 3.0, hidden=False)
art = square("art", -3.0, 3.0, hidden=False)
layers.active = art
assert ops.mask.add(sources="head", mode="SUBTRACT") == {'FINISHED'}
assert ops.mask.area_global(index="0", step="0", action="MAKE") == {'FINISHED'}
g = str(art.masks[0]["steps"][0]["global"])
assert ops.mask.add(card="0", sources="patch", mode="ADD") == {'FINISHED'}
assert ops.mask.area_global(index="0", step="1", action="LINK", **{"global": g}) == {'FINISHED'}
layers.active = art2
assert ops.mask.add(sources="patch", mode="SUBTRACT") == {'FINISHED'}
assert ops.mask.area_global(index="0", step="0", action="LINK", **{"global": g}) == {'FINISHED'}
layers.active = art
assert ops.mask.set(index="0", step="0", grow="5", hidden_masks="0") == {'FINISHED'}
uses = [art.masks[0]["steps"][0], art.masks[0]["steps"][1], art2.masks[0]["steps"][0]]
assert [s["grow"] for s in uses] == [5.0, 5.0, 5.0], [s["grow"] for s in uses]
assert [s["hidden_masks"] for s in uses] == [False, False, False]
layers.active = art
assert ops.mask.set(index="0", step="1", sources="patch") == {'FINISHED'}
assert [s["layers"] for s in (art.masks[0]["steps"][0], art.masks[0]["steps"][1], art2.masks[0]["steps"][0])] == \
    [["patch"]] * 3

# --- Paste keeps an empty mask and an empty group
fresh()
square("head", -1.0, 1.0)
art = square("art", -3.0, 3.0, hidden=False)
layers.active = art
assert ops.mask.add(empty="1") == {'FINISHED'}
assert ops.mask.add(sources="head", mode="SUBTRACT") == {'FINISHED'}
assert ops.mask.group(index="1", verb="REMOVE") == {'FINISHED'}
want = [len(m["steps"]) for m in art.masks]
assert want == [0, 2]
for l in layers.all():
    l.selected = l.id == art.id
layers.active = art
assert ops.layer.copy() == {'FINISHED'} and ops.layer.paste() == {'FINISHED'}
copy = layers.active
assert copy.id != art.id
assert [len(m["steps"]) for m in copy.masks] == want, [len(m["steps"]) for m in copy.masks]
assert copy.masks[1]["steps"][0]["layers"] == ["head"]
# A row naming only layers left behind still goes.
fresh()
square("head", -1.0, 1.0)
art = square("art", -3.0, 3.0, hidden=False)
layers.active = art
assert ops.mask.add(empty="1") == {'FINISHED'}
assert ops.mask.add(sources="head", mode="SUBTRACT") == {'FINISHED'}
for l in layers.all():
    l.selected = l.id == art.id
layers.active = art
assert ops.layer.copy() == {'FINISHED'}
find("head").name = "gone"
for l in layers.all():
    l.selected = l.name == "gone"
layers.active = find("gone")
assert ops.layer.delete() == {'FINISHED'}
layers.active = art
assert ops.layer.paste() == {'FINISHED'}
copy = layers.active
assert [len(m["steps"]) for m in copy.masks] == [0], [len(m["steps"]) for m in copy.masks]

# --- A group's area keeps its open arrow through a save
fresh()
square("head", -1.0, 1.0)
art = square("art", -3.0, 3.0, hidden=False)
layers.active = art
assert ops.mask.add(sources="head", mode="SUBTRACT") == {'FINISHED'}
assert ops.mask.group(index="0", verb="REMOVE") == {'FINISHED'}
assert ops.mask.add(card="0", group="1", sources="head", verb="ADD") == {'FINISHED'}
p1, p2, p3 = (str(folder / n) for n in ("a.oanim", "b.oanim", "c.oanim"))
assert ops.wm.save_as_mainfile(filepath=p1) == {'FINISHED'}
with zipfile.ZipFile(p1) as z:
    data = {n: z.read(n) for n in z.namelist()}
d = json.loads(data["document.json"])


def art_in(d):
    def walk(ls):
        for l in ls:
            yield l
            yield from walk(l.get("children", []))
    return next(l for l in walk(d["document"]["layers"]) if l["name"] == "art")


art_in(d)["masks"][0]["steps"][1]["children"][0]["show_expanded"] = True  # opened in the Masking tab
data["document.json"] = json.dumps(d).encode()
with zipfile.ZipFile(p2, "w") as z:
    for n, b in data.items():
        z.writestr(n, b)
assert ops.wm.open_mainfile(filepath=p2) == {'FINISHED'}
assert ops.wm.save_as_mainfile(filepath=p3) == {'FINISHED'}
assert art_json(p3)["masks"][0]["steps"][1]["children"][0]["show_expanded"] is True

# --- Masks While Hidden off in a Difference or Intersection: the hidden layer's shape is nothing
for combine in ("DIFFERENCE", "INTERSECTION"):
    fresh()
    square("head", -1.0, 1.0)
    square("patch", 0.5, 2.0, hidden=False)
    art = square("art", -3.0, 3.0, hidden=False)
    layers.active = art
    assert ops.mask.add(sources="head|patch", mode="SUBTRACT") == {'FINISHED'}
    assert ops.mask.set(index="0", step="0", combine=combine) == {'FINISHED'}
    shown = {p: picks(*p) for p in ((0.0, 0.0), (0.75, 0.75), (1.5, 1.5), (2.5, 2.5))}
    layers.active = art
    assert ops.mask.set(index="0", step="0", hidden_masks="0") == {'FINISHED'}
    assert all(picks(*p) == "art" for p in shown), (combine, {p: picks(*p) for p in shown})
    assert art.mask_summary == "Shows everything", (combine, art.mask_summary)
    # Only the second layer hidden: a Difference is the first one's shape (art hidden over head), an Intersection
    # still nothing (art shown over head).
    find("head").visible = True
    find("patch").visible = False
    over_head = picks(0.0, 0.0)
    assert over_head == ("head" if combine == "DIFFERENCE" else "art"), (combine, over_head)
    assert picks(1.5, 1.5) == "art" and picks(2.5, 2.5) == "art", combine

print("mask_guards: ok")
