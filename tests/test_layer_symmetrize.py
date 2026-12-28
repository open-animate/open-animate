"""Layer Symmetrize (the Layers editor's right-click Symmetrize + to - and - to +): a layer named for a
side gets its other side made, or remade, mirrored across the document's vertical axis (a bone
layer's, inside one), from whichever of the pair sits on the side it copies from; groups named for a
side go as a whole; masks and Parent Bone move to the other side's layers and bones; layers named
for neither are symmetrized in place.

Run with:  OpenAnimate --background --python tests/test_layer_symmetrize.py
"""

import os

import _oanim
import oanim

doc = oanim.data.document
layers = oanim.data.layers
doc.frame_current = 0


def find(name):
    return next((l for l in layers.all() if l.name == name), None)


def shown(layer):
    points, _, _ = layer.evaluated()
    return [layer.to_document(p) for p in points]


def close(a, b, eps=1e-4):
    return all(abs(x - y) < eps for x, y in zip(a, b))


def mirrored(a, b, axis=0.0):
    """Layer b shows layer a's points flipped across x = axis."""
    pa, pb = shown(a), shown(b)
    assert len(pa) == len(pb), (len(pa), len(pb))
    for p, q in zip(pa, pb):
        assert close((2 * axis - p[0], p[1]), q), (p, q)
    return True


def new(name, points, closed=True):
    oanim.ops.layer.new()
    l = layers.active
    l.name = name
    l.add_curve(points, closed=closed, fill=closed)
    return l


head = new("Head_X", [(-1.0, 0.0), (1.0, 0.0), (0.0, 1.5)])
eye_r = new("Eye_R", [(-0.6, 0.5), (-0.4, 0.5), (-0.5, 0.7)])
eye_l = new("Eye_L", [(0.6, 0.5), (0.4, 0.5), (0.5, 0.7)])
ear = new("Ear_L", [(1.0, 0.5), (1.4, 0.6), (1.5, 1.2), (1.1, 1.0)])
ear.location_x = 0.3
ear.rotation = 20.0

# Masked with the head (no side) and the left eye: the copy keeps the head and takes the right eye.
layers.active = ear
assert oanim.ops.mask.add(sources="Head_X") == {'FINISHED'}
assert oanim.ops.mask.add(sources="Eye_L", outside="1") == {'FINISHED'}

# Off the setup frame it waits.
doc.frame_current = 5
assert oanim.ops.layer.symmetrize(direction="POSITIVE_TO_NEGATIVE") == {'CANCELLED'}
doc.frame_current = 0
assert oanim.ops.layer.symmetrize(direction="SIDEWAYS") == {'CANCELLED'}

# + to -: Ear_L is on the + side, so Ear_R is made from it, just above it.
assert oanim.ops.layer.symmetrize(direction="POSITIVE_TO_NEGATIVE") == {'FINISHED'}
ear_r = find("Ear_R")
assert ear_r is not None, [l.name for l in layers.all()]
assert mirrored(ear, ear_r)
assert abs(ear_r.rotation + 20.0) < 1e-3 and abs(ear_r.location_x + 0.3) < 1e-4, (ear_r.rotation, ear_r.location_x)
assert [m["layers"] for m in ear_r.masks] == [["Head_X"], ["Eye_R"]], ear_r.masks
assert [m["layers"] for m in ear.masks] == [["Head_X"], ["Eye_L"]], "the source is left as it was"
names = [l.name for l in layers.all()]
assert names.index("Ear_R") == names.index("Ear_L") - 1, names
assert oanim.wm.undo_history()[0][-1] == "Symmetrize Right to Left"

# - to + with Ear_L picked: Ear_R (on the - side) is the source now, and Ear_L is remade in place,
# keeping its id (so masks naming it still do).
ear_id = ear.id
ear_r.location_x = -0.5
layers.active = ear
assert oanim.ops.layer.symmetrize(direction="NEGATIVE_TO_POSITIVE") == {'FINISHED'}
ear = find("Ear_L")
assert ear.id == ear_id
assert mirrored(ear_r, ear)
assert abs(ear.location_x - 0.5) < 1e-4

# Neither on the side it copies from: nothing happens.
layers.active = eye_r
assert oanim.ops.layer.symmetrize(direction="POSITIVE_TO_NEGATIVE") == {'FINISHED'}, "Eye_L is on +"
assert mirrored(find("Eye_L"), find("Eye_R"))
layers.active = find("Eye_R")
before = shown(find("Eye_R"))
oanim.ops.layer.new()
lone = layers.active
lone.name = "Cheek_L"
lone.add_curve([(-0.9, 0.2), (-0.7, 0.2), (-0.8, 0.4)])
assert oanim.ops.layer.symmetrize(direction="POSITIVE_TO_NEGATIVE") == {'CANCELLED'}, "Cheek_L sits on -"
assert find("Cheek_R") is None

# A group named for a side goes as a whole: its layers flip names where they have a side.
oanim.ops.layer.new_group()
arm = layers.active
arm.name = "Arm_L"
arm.location_x = 2.0
hand = new("Hand_L", [(0.0, 0.0), (0.5, 0.1), (0.4, 0.5)])
assert oanim.ops.layer.move_to_group(group=str(arm.id)) == {'FINISHED'}
sleeve = new("Sleeve", [(-0.2, 0.0), (0.3, -0.2), (0.1, 0.4)])
assert oanim.ops.layer.move_to_group(group=str(arm.id)) == {'FINISHED'}
hand = find("Hand_L")
hand.location_x = 0.25
hand.rotation = 30.0
layers.active = find("Arm_L")
assert oanim.ops.layer.symmetrize(direction="POSITIVE_TO_NEGATIVE") == {'FINISHED'}
arm_r = find("Arm_R")
assert arm_r is not None
inside = [l.name for l in arm_r.children]
assert "Hand_R" in inside and len(inside) == 2, inside
assert mirrored(find("Hand_L"), find("Hand_R"))
sleeve_copy = next(l for l in arm_r.children if l.name != "Hand_R")
assert mirrored(find("Sleeve"), sleeve_copy)
# Remade: the layers inside keep their ids.
hand_r_id = find("Hand_R").id
layers.active = find("Arm_L")
assert oanim.ops.layer.symmetrize(direction="POSITIVE_TO_NEGATIVE") == {'FINISHED'}
assert find("Hand_R").id == hand_r_id
assert len(find("Arm_R").children) == 2

# Inside a bone layer: across the bone layer's own axis, and Parent Bone takes the other side's bone.
assert oanim.ops.layer.new_bone() == {'FINISHED'}
rig = layers.active
rig.location_x = 3.0
assert oanim.ops.armature.bone_primitive_add() == {'FINISHED'}
_oanim.layer_bone_set(rig.id, rig.bones[0]["name"], {"name": "brow_L"})
rig.bone_set("brow_L", position=(0.5, 0.2))
rig.select_bone("brow_L")
assert oanim.ops.armature.symmetrize() == {'FINISHED'}
brow = new("Brow_L", [(0.3, 0.5), (0.8, 0.6), (0.6, 0.8)], closed=False)
assert oanim.ops.layer.move_to_group(group=str(rig.id)) == {'FINISHED'}
brow = find("Brow_L")
layers.active = brow
assert oanim.ops.layer.parent_bone_set(bone="brow_L") == {'FINISHED'}
assert oanim.ops.layer.symmetrize(direction="POSITIVE_TO_NEGATIVE") == {'FINISHED'}
brow_r = find("Brow_R")
assert brow_r.parent_bone == "brow_R", brow_r.parent_bone
assert mirrored(brow, brow_r, axis=3.0)

# Named for neither side: symmetrized in place (a point needs a partner on the other side).
layers.active = head
head_points = shown(head)
assert oanim.ops.layer.symmetrize(direction="POSITIVE_TO_NEGATIVE") == {'FINISHED'}
assert len(shown(head)) == len(head_points)
uneven = new("Nose_X", [(0.1, 0.0), (0.3, 0.1), (0.2, 0.3)])
assert oanim.ops.layer.symmetrize(direction="POSITIVE_TO_NEGATIVE") == {'CANCELLED'}, "3 on the right, none left"

# One undo step takes it back.
layers.active = find("Eye_L")
count = len(layers.all())
oanim.ops.layer.delete()
layers.active = find("Eye_R")
assert oanim.ops.layer.symmetrize(direction="NEGATIVE_TO_POSITIVE") == {'FINISHED'}, "Eye_R makes Eye_L again"
assert find("Eye_L") is not None and len(layers.all()) == count
oanim.ops.ed.undo()
assert find("Eye_L") is None

# A raster layer's picture is turned over with it, pixel for pixel, moved and turned as its mirror image.
oanim.ops.wm.read_homefile(confirmed="1")
doc.frame_current = 0
oanim.ops.layer.new_raster()
hand = layers.active
hand.name = "Hand_L"
_oanim.layer_raster_fill(hand.id, 20, -40, 300, 40, 1.0, 0.0, 0.0, 1.0)
_oanim.layer_raster_fill(hand.id, 250, -40, 300, 10, 0.0, 0.0, 1.0, 1.0)
hand.location_x, hand.rotation = 0.4, 20.0
size = hand.raster_info["pixel_size"]
at = lambda layer, x, y: layer.raster_pixel((x + 0.5) * size, (y + 0.5) * size)
kept = {(x, y): at(hand, x, y) for x in range(-310, 310, 3) for y in (-30, 0, 30)}
assert len(set(kept.values())) == 3, "red, blue and nothing"
layers.active = hand
assert oanim.ops.layer.symmetrize() == {'FINISHED'}
copy = find("Hand_R")
assert close((copy.location_x, copy.rotation), (-0.4, -20.0)), (copy.location_x, copy.rotation)
for (x, y), pixel in kept.items():
    assert at(copy, -1 - x, y) == pixel, (x, y, pixel, at(copy, -1 - x, y))
    assert at(hand, x, y) == pixel, "the original stays"


# A media layer's picture is turned over too, on every frame, moved, turned, tilted and sized as its mirror image: each corner of it lies
# across from where it is. Symmetrized back from there it is as it was, and with no keys the setup is mirrored.
still = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "media", "still.png")
corner = [(-1, -1), (1, -1), (1, 1), (-1, 1)]
for nested in (False, True):
    for animation in ("MIRROR", "NONE"):
        oanim.ops.wm.read_homefile(confirmed="1")
        doc.frame_current = 0
        assert oanim.ops.media.add(filepath=still) == {'FINISHED'}
        photo = layers.active
        photo.name = "Photo_L"
        photo.scale_x, photo.scale_y, photo.location_x, photo.rotation, photo.shear_x = 0.3, 0.4, -0.9, 25.0, 10.0
        if nested:
            assert oanim.ops.layer.group() == {'FINISHED'}
            layers.active.name = "Frame_L"
        doc.auto_key = True
        doc.frame_current = 10
        photo = find("Photo_L")
        photo.scale_x, photo.location_x, photo.rotation = 0.6, -0.5, -15.0
        photo.selected = True
        assert oanim.ops.anim.keyframe_insert() == {'FINISHED'}
        doc.frame_current = 0
        layers.active = find("Frame_L" if nested else "Photo_L")
        assert oanim.ops.layer.symmetrize(animation=animation) == {'FINISHED'}
        copy, frames = find("Photo_R"), (0, 5, 10) if animation == "MIRROR" else (0,)
        for frame in frames:
            doc.frame_current = frame
            for c in corner:
                x, y = find("Photo_L").to_document(c)
                assert close(copy.to_document(c), (-x, y)), (nested, animation, frame, c)
        doc.frame_current = 0
        assert copy.scale_x < 0 < find("Photo_L").scale_x
        was = [find("Photo_L").to_document(c) for c in corner]
        layers.active = find("Frame_R" if nested else "Photo_R")
        assert oanim.ops.layer.symmetrize(animation=animation) == {'FINISHED'}
        assert find("Photo_L").scale_x > 0 and all(close(find("Photo_L").to_document(c), w) for c, w in zip(corner, was))


# A text's letters stay the right way round; they lie where their mirror image would, on every frame, boxed or not.
def text_box(layer):
    lo, hi = layer.text_bounds
    corners = [layer.to_document((x, y)) for x in (lo[0], hi[0]) for y in (lo[1], hi[1])]
    return [f(c[i] for c in corners) for i in (0, 1) for f in (min, max)]


for align in ("LEFT", "CENTER", "RIGHT"):
    for box in (0.0, 0.9):
        for nested in (False, True):
            oanim.ops.wm.read_homefile(confirmed="1")
            doc.frame_current = 0
            oanim.ops.layer.new_text(text="Hi there", size="0.3", x="-1.2", y="0.2")
            word = layers.active
            word.name = "Word_L"
            word.text_align = align
            word.text_box_width = box
            if nested:
                assert oanim.ops.layer.group() == {'FINISHED'}
                layers.active.name = "Sign_L"
            word = find("Word_L")
            doc.auto_key = True
            doc.frame_current = 10
            word.location_x = -0.7
            doc.frame_current = 0
            layers.active = find("Sign_L" if nested else "Word_L")
            assert oanim.ops.layer.symmetrize() == {'FINISHED'}
            for frame in (0, 5, 10):
                doc.frame_current = frame
                a, b = text_box(find("Word_L")), text_box(find("Word_R"))
                assert close((-a[1], -a[0], a[2], a[3]), b, 2e-3), (align, box, nested, frame, a, b)
            assert find("Word_R").text_body == "Hi there"

# A mask that extends to one side extends to the other in the copy, up and down staying; a shared area turned over is the
# copy's own from then on, the original's left as it was.
for extend, want in (("LEFT", "RIGHT"), ("RIGHT", "LEFT"), ("UP", "UP"), ("DOWN", "DOWN")):
    oanim.ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    new("Lid", [(-0.2, 0.0), (0.2, 0.0), (0.0, 0.3)])
    eye = new("Eye_L", [(0.6, 0.5), (0.4, 0.5), (0.5, 0.7)])
    layers.active = eye
    assert oanim.ops.mask.add(sources="Lid", extend=extend) == {'FINISHED'}
    assert oanim.ops.layer.symmetrize() == {'FINISHED'}
    got = [find(name).masks[0]["steps"][0]["extend"] for name in ("Eye_L", "Eye_R")]
    assert got == [extend, want], got

# A layer clipped to the one below, mirrored: each side stays clipped to its own, whichever of the two are picked and
# whatever else is clipped there.
def clipped_to():
    """Each clipped layer with what it clips to: the first below it that isn't clipped."""
    names, clips = [l.name for l in layers.all()], [l.clip_to_below for l in layers.all()]
    return {n: next(m for m, c in zip(names[i + 1:], clips[i + 1:]) if not c) for i, n in enumerate(names) if clips[i]}


BOTH = {"Top_L": "Base_L", "Dot": "Base_L", "Top_R": "Base_R"}
for picked, order in ((("Base_L", "Top_L"), "LR"), (("Top_L", "Base_L"), "RL"), (("Base_L",), ""), (("Base_L",), "Top_L")):
    oanim.ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    first = layers.active
    new("Base_L", [(-1.2, -0.4), (-0.4, -0.4), (-0.8, 0.6)])
    new("Top_L", [(-1.0, -0.2), (-0.2, -0.2), (-0.6, 0.4)]).clip_to_below = True
    new("Dot", [(-0.9, 0.0), (-0.7, 0.0), (-0.8, 0.2)]).clip_to_below = True
    layers.active = first
    assert oanim.ops.layer.delete() == {'FINISHED'}
    names = [l.name for l in layers.all()]
    assert names == ["Dot", "Top_L", "Base_L"], names
    for l in layers.all():
        l.selected = l.name in picked
    layers.active = find(picked[-1])
    assert oanim.ops.layer.symmetrize() == {'FINISHED'}
    want = {k: v for k, v in BOTH.items() if k != "Top_R" or "Top_L" in picked}
    assert clipped_to() == want, (picked, clipped_to(), [l.name for l in layers.all()])
    if order == "Top_L":
        # (Then the clipped one alone, its base's other side there already.)
        for l in layers.all():
            l.selected = l.name == "Top_L"
        layers.active = find("Top_L")
        assert oanim.ops.layer.symmetrize() == {'FINISHED'}
        assert clipped_to() == BOTH, (clipped_to(), [l.name for l in layers.all()])

# --- The other side goes in the other side's collections, its bones and the bones' panel too ---------------------------
oanim.ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
doc.frame_current = 0
assert oanim.ops.layer.new_bone() == {'FINISHED'}
rig = layers.active
rig.name = "Hand_L"
for name, head, tail in (("Thumb_L", 0.5, 0.8), ("Palm", 0.9, 1.3)):
    assert oanim.ops.armature.bone_add(name=name, head_x=str(head), head_y="0", tail_x=str(tail), tail_y="0.2",
                                       parent="") == {'FINISHED'}
for name in ("Side_L", "Side_R", "Both", "Odd_L"):
    assert oanim.ops.armature.collection_add(name=name) == {'FINISHED'}
    for b in ("Thumb_L", "Palm") if name != "Side_R" else ():
        assert oanim.ops.armature.bone_collection_link(bone=b, collection=name) == {'FINISHED'}
assert oanim.ops.armature.collection_set(collection="Side_L", visible="0") == {'FINISHED'}
sleeve = new("Sleeve_L", [(0.3, 0.0), (0.8, 0.0), (0.5, 0.6)])
for name in ("Side_L", "Both", "Odd_L"):
    assert oanim.ops.layer.collection_link(layer=str(sleeve.id), collection=name, on="1") == {'FINISHED'}


def bone_tags(layer):
    return {b["name"]: sorted(b["collections"]) for b in layer.bones}


def panel(layer):
    return {c["name"]: c["visible"] for c in layer.bone_collections if not c["fixed"]}


for again in (False, True):
    for name in ("Sleeve_L", "Hand_L"):
        for l in layers.all():
            l.selected = l.name == name
        layers.active = find(name)
        assert oanim.ops.layer.symmetrize() == {'FINISHED'}
    assert sorted(find("Sleeve_L").collections) == ["Both", "Odd_L", "Side_L"], "the one copied stays"
    assert sorted(find("Sleeve_R").collections) == ["Both", "Odd_L", "Side_R"], find("Sleeve_R").collections
    left, right = ["Both", "Odd_L", "Side_L"], ["Both", "Odd_L", "Side_R"]
    assert bone_tags(find("Hand_L")) == {"Thumb_L": left, "Palm": left}, bone_tags(find("Hand_L"))
    assert bone_tags(find("Hand_R")) == {"Thumb_R": right, "Palm": right}, bone_tags(find("Hand_R"))
    was, now = panel(find("Hand_L")), panel(find("Hand_R"))
    assert was["Side_L"] is False and was["Side_R"] is True, was
    assert now["Side_R"] is False and now["Side_L"] is True, now

print("layer_symmetrize: ok")
