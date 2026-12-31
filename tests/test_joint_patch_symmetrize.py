"""Symmetrize Layers makes the other side's Joint Patches too: Length and Side with their keys, Side turned over where a mirror
image needs it, the patch's shape mirrored. Run again it brings the settings over and makes no second patch.

The pixel checks need GL: run it in a window too (a private copy).

Run with:  OpenAnimate --background --python tests/test_joint_patch_symmetrize.py
"""

import oanim
from oanim import _oanim

mask, layer = oanim.ops.mask, oanim.ops.layer
layers, doc = oanim.data.layers, oanim.data.document
DONE = {'FINISHED'}
W = 400
GL = _oanim.render_kept(W, W, 200.0, 0.0, 0.0) is not None


def fresh():
    global layers, doc
    assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
    layers, doc = oanim.data.layers, oanim.data.document
    doc.frame_current = 0


def patches():
    return oanim.data.joint_patches


def patch_of(*pair):
    found = [p for p in patches() if set(p["layers"]) == set(pair)]
    assert len(found) == 1, (pair, patches())
    return found[0]


def find(name):
    return next(l for l in layers.all() if l.name == name)


def names():
    return sorted(l.name for l in layers.all())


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


def two(under="under_L", over="over_L"):
    """Two boxes, the upper one's corner over the other: its line goes into that at the left and out at the right."""
    box(under, (0.4, 0.0), (1.4, 0.8))
    box(over, (0.2, 0.6), (1.0, 1.4))


def assert_mirrored(message):
    """The picture is its own mirror image."""
    if not GL:
        return
    pixels = _oanim.render_kept(W, W, 130.0, 0.0, 0.5, fresh=True, touch=True)[0]
    off = 0
    for row in range(W):
        line = pixels[row * W * 4:(row + 1) * W * 4]
        for col in range(W // 2):
            a, b = line[col * 4:col * 4 + 4], line[(W - 1 - col) * 4:(W - col) * 4]
            off += any(abs(u - v) > 40 for u, v in zip(a, b))
    print("joint patch symmetrize:", message, "pixels unlike their mirror image", off)
    assert off < 12, (message, off)


# --- Both picked, and in one group: patched on the other side, at the mirrored corner ------------------------------------
for grouped in (False, True):
    for side in ("0", "1", "0.5"):
        fresh()
        two()
        if grouped:
            pick("under_L", "over_L")
            assert layer.group() == DONE
            layers.active.name = "hair_L"
        assert mask.joint_add(layers="under_L|over_L", crease="ALWAYS", length="0.5", side=side) == DONE
        pick(*(("hair_L",) if grouped else ("under_L", "over_L")))
        assert layer.symmetrize() == DONE
        assert len(patches()) == 2, patches()
        was, now = patch_of("under_L", "over_L"), patch_of("under_R", "over_R")
        assert (now["crease"], now["length"], now["front"]) == ("ALWAYS", 0.5, "over_R"), now
        assert abs(now["side"] - (1.0 - float(side))) < 1e-6 and was["side"] == float(side), (was, now)
        assert_mirrored(f"side {side}{' in a group' if grouped else ''}")

# --- Again, after changes on one side: the same patch, set anew ----------------------------------------------------------
again = patch_of("under_R", "over_R")["id"]
source = str(patch_of("under_L", "over_L")["id"])
assert mask.joint_set(patch=source, length="0.8", side="0.25", ends="FLAT") == DONE
pick("hair_L")
assert layer.symmetrize() == DONE
now = patch_of("under_R", "over_R")
assert len(patches()) == 2 and now["id"] == again, patches()
assert (round(now["length"], 5), round(now["side"], 5), now["ends"]) == (0.8, 0.75, "FLAT"), now
assert_mirrored("again")
oanim.ops.ed.undo()
assert patch_of("under_R", "over_R")["ends"] == "BRUSH", "undone with it"

# --- Keys come along, Side's turned over ---------------------------------------------------------------------------------
fresh()
two()
assert mask.joint_add(layers="under_L|over_L", crease="ALWAYS", length="0.5", side="0") == DONE
pid = str(patches()[0]["id"])
doc.frame_current = 10
for path in ("length", "side"):
    assert oanim.ops.anim.keyframe_toggle(layer=str(find("under_L").id), paths=f"joint_patches[{pid}].{path}") == DONE
assert mask.joint_set(patch=pid, length="0.2", side="0.75") == DONE
doc.frame_current = 0
pick("under_L", "over_L")
assert layer.symmetrize() == DONE
for frame, length, side in ((0, 0.5, 1.0), (10, 0.2, 0.25)):
    doc.frame_current = frame
    now = patch_of("under_R", "over_R")
    assert abs(now["length"] - length) < 1e-5 and abs(now["side"] - side) < 1e-5, (frame, now)
doc.frame_current = 0
# None of the keys, where none are asked for.
kept = patch_of("under_R", "over_R")["id"]
pick("under_L", "over_L")
assert layer.symmetrize(animation="NONE") == DONE
doc.frame_current = 10
now = patch_of("under_R", "over_R")
assert now["id"] == kept and abs(now["length"] - 0.5) < 1e-5 and abs(now["side"] - 1.0) < 1e-5, now
doc.frame_current = 0

# --- Two corners one above the other: the lower one is the lower one on the other side too -------------------------------
for side in ("0", "1"):
    fresh()
    box("stem_L", (0.2, 0.3), (1.0, 0.7))
    box("leaf_L", (0.8, 0.0), (1.4, 1.0))
    assert mask.joint_add(layers="stem_L|leaf_L", crease="ALWAYS", length="0.4", side=side) == DONE
    pick("stem_L", "leaf_L")
    assert layer.symmetrize() == DONE
    assert patch_of("stem_R", "leaf_R")["side"] == float(side), patches()
    assert_mirrored(f"one above the other, side {side}")

# --- One of the two alone: with the other's other side, or with one in the middle; else none -----------------------------
fresh()
two()
assert mask.joint_add(layers="under_L|over_L", crease="ALWAYS", length="0.5", side="0") == DONE
pick("over_L")
assert layer.symmetrize() == DONE
assert len(patches()) == 1, "under has no other side"
pick("under_L")
assert layer.symmetrize() == DONE
assert patch_of("under_R", "over_R")["length"] == 0.5
fresh()
box("body", (-0.4, -0.4), (0.4, 0.6))
box("arm_L", (0.3, 0.1), (1.2, 0.4))
assert mask.joint_add(layers="body|arm_L", crease="ALWAYS", length="0.4", side="0.5") == DONE
pick("arm_L")
assert layer.symmetrize() == DONE
assert patch_of("body", "arm_R")["length"] == patch_of("body", "arm_L")["length"]
assert_mirrored("joined to one in the middle")

# --- A patch shape is mirrored too, once ---------------------------------------------------------------------------------
fresh()
two()
assert mask.joint_add(layers="under_L|over_L", crease="SHAPE") == DONE
assert patches()[0]["shape"] == "over_L Patch Shape"
pick("under_L", "over_L")
assert layer.symmetrize() == DONE
now = patch_of("under_R", "over_R")
assert now["crease"] == "SHAPE" and now["shape"] == "over_R Patch Shape", now
assert_mirrored("a patch shape")
had = names()
find("over_L Patch Shape").location_y = 0.1
pick("under_L", "over_L", "over_L Patch Shape")
layers.active = find("over_L")
assert layer.symmetrize() == DONE
assert names() == had and patch_of("under_R", "over_R")["shape"] == "over_R Patch Shape", names()
assert abs(find("over_R Patch Shape").location_y - 0.1) < 1e-5
assert_mirrored("a patch shape moved")

print("joint patch symmetrize ok")
