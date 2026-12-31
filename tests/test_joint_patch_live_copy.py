"""A live copy of a group with two layers joined by a Joint Patch looks as its original does: joined as they are by their patch
as it is now, its shape too, wherever that is. A copy of only one of the two is that one alone. Broken, the copy has patches of
its own.

The pixel checks need GL: run it in a window too (a private copy).

Run with:  OpenAnimate --background --python tests/test_joint_patch_live_copy.py
"""

import pathlib
import re
import tempfile

import oanim
from oanim import _oanim

mask, layer = oanim.ops.mask, oanim.ops.layer
layers, doc = oanim.data.layers, oanim.data.document
DONE = {'FINISHED'}
W, FAR = 400, 3.0
GL = _oanim.render_kept(W, W, 200.0, 0.0, 0.0) is not None


def fresh():
    global layers, doc
    assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
    layers, doc = oanim.data.layers, oanim.data.document
    doc.frame_current = 0


def patches():
    return oanim.data.joint_patches


def find(name):
    """(The undermost: a live copy has its original's names, and is over it.)"""
    return [l for l in layers.all() if l.name == name][-1]


def pick(*picked):
    for l in layers.all():
        l.selected = l.name in picked
    layers.active = find(picked[-1])


def box(name, corner, other):
    """A box with straight sides."""
    layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [corner, other], fill=True)
    l.set_shape_style(0, fill=(1.0, 1.0, 1.0, 1.0), line=(0.0, 0.0, 0.0, 1.0), line_width=0.03)
    return l


def two():
    """Two boxes, the upper one's corner over the other."""
    box("under", (0.4, 0.0), (1.4, 0.8))
    box("over", (0.2, 0.6), (1.0, 1.4))


def inside(group, start):
    return next(l for l in group.children if l.name.startswith(start))


def picture(x):
    return _oanim.render_kept(W, W, 180.0, x, 0.7, fresh=True, touch=True)[0]


def assert_alike(message, flipped=False):
    """The copy's picture is the original's."""
    if not GL:
        return
    a, b = picture(0.8), picture(FAR + (-0.8 if flipped else 0.8))
    off = 0
    for i in range(0, W * W * 4, 4):
        row, col = divmod(i // 4, W)
        j = (row * W + W - 1 - col) * 4 if flipped else i
        off += any(abs(a[i + k] - b[j + k]) > 40 for k in range(4))
    print("joint patch live copy:", message, "pixels unlike the original", off)
    assert off < 12, (message, off)


def set_up(crease="ALWAYS", shape_in=False, **options):
    """The two in a group, joined, and a live copy of the group to the right."""
    fresh()
    two()
    assert mask.joint_add(layers="under|over", crease=crease, **options) == DONE
    pick(*(["over Patch Shape"] if shape_in else []), "under", "over")
    assert layer.group() == DONE
    layers.active.name = "pair"
    assert len(find("pair").children) == (3 if shape_in else 2)
    pick("pair")
    assert layer.make_reference() == DONE
    copy = layers.active
    copy.name = "copy"
    copy.location_x = FAR
    return copy


def joined(group, x):
    """The front one's line is hidden inside the other's fill."""
    return not inside(group, "over").line_shows(x + 0.7, 0.6)


# --- As its original, and as it is changed -------------------------------------------------------------------------------
for side in ("0", "1"):
    copy = set_up(length="0.3", side=side)
    assert len(patches()) == 1, "followed, not copied"
    assert joined(find("pair"), 0.0) == joined(copy, FAR)
    assert_alike(f"side {side}")
pid = str(patches()[0]["id"])
for change in ({"length": "0.7"}, {"side": "0"}, {"ends": "FLAT"}, {"render": "0"}, {"render": "1"}):
    assert mask.joint_set(patch=pid, **change) == DONE
    assert_alike(str(change))
assert mask.joint_set(patch=pid, length="0") == DONE
assert joined(find("pair"), 0.0) and joined(copy, FAR), "its line is hidden in the copy too"
assert mask.joint_set(patch=pid, enabled="0") == DONE
assert not joined(find("pair"), 0.0) and not joined(copy, FAR), "off in both"
assert mask.joint_set(patch=pid, enabled="1") == DONE
assert joined(copy, FAR)
assert mask.joint_remove(patch=pid) == DONE
assert not joined(copy, FAR), "gone from both"
oanim.ops.ed.undo()
assert joined(copy, FAR)

# --- In an export: the copy's paths are its original's, moved --------------------------------------------------------------
with tempfile.TemporaryDirectory() as folder:
    svg = pathlib.Path(folder) / "copy.svg"
    counts = []
    for visible in ("pair", copy.name):
        for name in ("pair", copy.name):
            find(name).visible = name == visible
        assert oanim.ops.export.svg(filepath=str(svg)) == DONE
        counts.append([len(re.findall(r"[A-Za-z]", d))
                       for d in re.findall(r'\sd="([^"]*)"', svg.read_text(encoding="utf-8"))])
    assert counts[0] and counts[0] == counts[1], counts

# --- Turned over: its corners are its original's ---------------------------------------------------------------------------
for side in ("0", "1"):
    copy = set_up(length="0.3", side=side)
    copy.scale_x = -1.0
    assert_alike(f"turned over, side {side}", flipped=True)
    # And once it rests so.
    doc.frame_current = 10
    doc.frame_current = 0
    assert_alike(f"turned over at rest, side {side}", flipped=True)

# --- Copies of the copy, and one pasted without its original: joined too --------------------------------------------------
for how in ("duplicate", "make_reference", "copy"):
    copy = set_up(length="0", side="0")
    assert getattr(layer, how)() == DONE
    if how == "copy":
        assert layer.paste() == DONE
        assert len(patches()) == 2, patches()
    assert layers.active.id != copy.id
    layers.active.location_x = 2.0 * FAR
    assert joined(layers.active, 2.0 * FAR), how
# And with the two deeper in the group.
fresh()
two()
assert mask.joint_add(layers="under|over", crease="ALWAYS", length="0") == DONE
pick("over")
assert layer.group() == DONE
pick("under", layers.active.name)
assert layer.group() == DONE
assert layer.make_reference() == DONE
copy = layers.active
copy.location_x = FAR
over = next(l for l in layers.all() if l.name == "over" and l.id != find("over").id)
assert not over.line_shows(FAR + 0.7, 0.6)

# --- A copy of only one of the two is that one alone ----------------------------------------------------------------------
fresh()
two()
assert mask.joint_add(layers="under|over", crease="ALWAYS", length="0") == DONE
assert not find("over").line_shows(0.7, 0.6)
pick("over")
assert layer.make_reference() == DONE
assert layers.active.line_shows(0.7, 0.6), "whole over its original"

# --- Its shape, in the group and outside it --------------------------------------------------------------------------------
for shape_in in (True, False):
    copy = set_up("SHAPE", shape_in)
    assert_alike(f"a shape {'in the group' if shape_in else 'outside it'}")
    own = find("over Patch Shape")
    find("pair").location_x, copy.location_x = -0.25, FAR - 0.25
    own.location_y = 0.1
    doc.frame_current = 10
    assert oanim.ops.anim.keyframe_toggle(layer=str(own.id), paths="position") == DONE
    own.location_y = -0.2
    assert_alike("the shape moved, at a key")
    doc.frame_current = 0
    assert_alike("the shape moved")
    pick(copy.name)
    assert layer.break_reference() == DONE
    assert len(patches()) == 2, patches()
    new = patches()[1]
    shapes = [l for l in layers.all() if l.name.startswith("over Patch Shape")]
    assert new["crease"] == "SHAPE" and new["shape"] and len(shapes) == 2, (new, shapes)
    assert_alike("broken")
    doc.frame_current = 10
    assert_alike("broken, at a key")
    doc.frame_current = 0
    before = picture(FAR + 0.8) if GL else None
    own.location_y = 5.0
    assert not GL or picture(FAR + 0.8) == before, "the original's shape is no longer its"

# --- Broken: a patch of its own, with its keys -----------------------------------------------------------------------------
copy = set_up(length="0.3", side="1")
pid = str(patches()[0]["id"])
owner = patches()[0]["layers"][0]
doc.frame_current = 10
assert oanim.ops.anim.keyframe_toggle(layer=str(find(owner).id), paths=f"joint_patches[{pid}].length") == DONE
assert mask.joint_set(patch=pid, length="0.8") == DONE
assert_alike("at a key")
doc.frame_current = 0
name = "copy"
pick(name)
assert layer.break_reference() == DONE
assert len(patches()) == 2, patches()
own = patches()[1]
assert {n.split()[0] for n in own["layers"]} == {"under", "over"} and own["id"] != int(pid), own
for frame, length in ((0, 0.3), (10, 0.8)):
    doc.frame_current = frame
    assert abs(patches()[1]["length"] - length) < 1e-5, (frame, patches()[1])
    assert_alike(f"broken, frame {frame}")
doc.frame_current = 0
assert mask.joint_remove(patch=pid) == DONE
assert len(patches()) == 1 and joined(find(name), FAR), "each its own"
oanim.ops.ed.undo()
while len(patches()) > 1:
    oanim.ops.ed.undo()
assert joined(find("pair"), 0.0) and joined(find(name), FAR), "followed again"

# --- The original deleted: the copy stays as it was --------------------------------------------------------------------------
pick("pair")
assert layer.delete() == DONE
assert len(patches()) == 1, patches()
assert joined(find(name), FAR)

print("joint patch live copy ok")
