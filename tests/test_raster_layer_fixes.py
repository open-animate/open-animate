"""Raster and media layers, from the bug sweep: a picture given a Parent Bone rides it whole whatever its Deform, an
endless selection's Fill stays in the frame on a turned layer, a selection moved past its reach is cut there, Copy to New
Layer keeps a flattened layer's transform, Trace says when Ignore Specks left everything out, and Snap leaves a layer in a
group scaled to nothing.

Run with:  OpenAnimate --background --python tests/test_raster_layer_fixes.py
"""

import math
import os

import _oanim
import oanim

wm, ops, layers, doc = oanim.wm, oanim.ops, oanim.data.layers, oanim.data.document
HERE = os.path.dirname(os.path.abspath(__file__)) if "__file__" in globals() else os.path.join(os.getcwd(), "tests")
MEDIA = os.path.join(HERE, "data", "media", "still.png")
W, H = doc.width, doc.height
OK = {"FINISHED"}


class Push(oanim.types.Operator):
    """An undo step of the document as it is."""
    idname = "test.push"
    label = "Push"

    def execute(self, context):
        layers.active.name = layers.active.name
        return OK


oanim.utils.register_class(Push)


def home():
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0


def named(name):
    return next(l for l in layers.all() if l.name == name)


def raster():
    home()
    assert ops.layer.new_raster() == OK
    return layers.active


def fill(layer, x0, y0, x1, y1):
    """The document's pixels [x0, x1) x [y0, y1), rows down."""
    _oanim.layer_raster_fill(layer.id, x0 - W // 2, H // 2 - y1, x1 - W // 2, H // 2 - y0, 1.0, 0.0, 0.0, 1.0)


# --- A picture, a video or a text given a Parent Bone rides it whole, whatever its Deform ------------------------------
def bound(kind, **how):
    home()
    assert ops.layer.new_bone() == OK
    layers.active.name = "Rig"
    ops.armature.bone_add(name="B", head_x="0", head_y="0", tail_x="0.5", tail_y="0")
    if kind == "RASTER":
        ops.layer.new_raster()
        fill(layers.active, W // 2, H // 2, W // 2 + 50, H // 2 + 50)
    elif kind == "MEDIA":
        ops.media.add(filepath=MEDIA)
    else:
        ops.layer.new_text(text="Hi", size="0.3")
    layers.active.name = "Pic"
    ops.layer.move_to_group(group=str(named("Rig").id))
    layers.active = named("Pic")
    assert ops.layer.parent_bone_set(bone="B") == OK
    if how:
        ops.layer.parent_bone_set(**how)
    return named("Pic"), named("Rig")


for kind in ("RASTER", "MEDIA", "TEXT"):
    for how in ({}, {"deform": "LAYER"}, {"deform": "CURVE"}, {"attached_to": "HEAD"}):
        pic, rig = bound(kind, **how)
        pic.location_x, pic.location_y = 0.0, 0.0
        at = pic.to_document((0.2, 0.0))
        doc.frame_current = 10
        rig.bone_set("B", angle=math.pi / 2)
        turned = pic.to_document((0.2, 0.0))
        assert math.hypot(turned[0] + at[1], turned[1] - at[0]) < 1e-4, (kind, how, at, turned, "didn't turn with its bone")

# --- Select All, then Fill: only the frame, on a turned layer too -----------------------------------------------------
for turn in (0.0, 30.0, 90.0):
    layer = raster()
    layer.rotation = turn
    assert ops.test.push() == OK
    ops.raster.select_all()
    assert ops.raster.fill() == OK
    a = math.radians(-turn)

    def alpha(x, y):
        return layer.raster_pixel(math.cos(a) * x - math.sin(a) * y, math.sin(a) * x + math.cos(a) * y)[3]

    half = W / H
    for x, y in ((0, 0), (half - 0.01, 0.99), (-half + 0.01, -0.99), (half - 0.01, -0.99)):
        assert alpha(x, y) == 1.0, (turn, x, y, "inside the frame, not filled")
    for x, y in ((half + 0.01, 0), (half + 0.4, 0), (0, 1.01), (0, 1.5), (-half - 0.01, 0.9)):
        assert alpha(x, y) == 0.0, (turn, x, y, "past the frame, filled")

# --- A selection moved far off: cut at its reach, so joining it with one here stays small ------------------------------
layer = raster()
fill(layer, 100, 100, 200, 200)
assert ops.test.push() == OK
ops.raster.select_box(x="100", y="100", width="50", height="50", mode="NEW", circle="0")
assert ops.raster.move_pixels(x="65536", y="65536") == OK
for _ in range(3):
    ops.raster.move_pixels(x="65536", y="65536")
assert _oanim.raster_selection() is None or _oanim.raster_selection()["count"] == 0, _oanim.raster_selection()
assert ops.raster.select_box(x="100", y="100", width="50", height="50", mode="ADD", circle="0") == OK
got = _oanim.raster_selection()
assert (got["width"], got["height"], got["count"]) == (50, 50, 2500), got
# One only partly past it keeps the part within.
ops.raster.select_box(x="0", y="0", width="100", height="100", mode="NEW", circle="0")
edge = 8192 + W // 2 - 50  # the box's own middle on the reach
assert ops.raster.move_pixels(x=str(edge), y="0") in (OK, {"CANCELLED"})  # (nothing painted there: the selection goes)
got = _oanim.raster_selection()
assert got and got["width"] == 50 and got["count"] == 50 * 100, got

# --- Copy to New Layer: a layer flattened to a line is copied as it is ------------------------------------------------
layer = raster()
fill(layer, 900, 500, 1000, 600)
layer.scale_x, layer.rotation, layer.shear_y = 0.0, 30.0, 10.0
assert ops.test.push() == OK
ops.raster.select_all()
assert ops.raster.copy_to_layer() == OK
copy = layers.active
assert (copy.scale_x, copy.scale_y, copy.rotation, copy.shear_y) == (0.0, 1.0, 30.0, 10.0), \
    (copy.scale_x, copy.scale_y, copy.rotation, copy.shear_y)

# --- Trace: what it says when Ignore Specks left everything out -------------------------------------------------------
layer = raster()
_oanim.layer_raster_fill(layer.id, 0, 0, 3, 3, 1.0, 0.0, 0.0, 1.0)
assert ops.test.push() == OK
assert ops.layer.trace_to_vector() == OK
assert layers.active.shape_count == 0
said = _oanim.banner_report()[3]
assert "Ignore Specks" in said and "Threshold" not in said, said

# --- Snap: a layer in a group scaled to nothing stays, the others go --------------------------------------------------
home()


def drawing(name, x, y):
    assert ops.layer.new() == OK
    l = layers.active
    l.name = name
    l.add_curve([(-0.1, -0.1), (0.1, -0.1), (0.1, 0.1), (-0.1, 0.1)], closed=True)
    l.location_x, l.location_y = x, y


drawing("A", -0.4, 0.0)
drawing("Z", 0.4, 0.25)
assert ops.layer.group() == OK
group = next(l for l in layers.all() if l.type == "GROUP")
group.scale_x = 0.0
assert ops.test.push() == OK
ops.wm.tool_transform_layer()
for l in layers.all():
    l.selected = False
layers.active = named("A")
named("Z").selected = True
wm.set_cursor((0.3, 0.2))
assert ops.view.snap_selected_to_cursor() == OK
z = named("Z")
assert abs(z.location_x - 0.4) < 1e-6 and abs(z.location_y - 0.25) < 1e-6, (z.location_x, z.location_y)
assert abs(named("A").location_x - 0.3) < 1e-5 and abs(named("A").location_y - 0.2) < 1e-5, "the other one went"
for l in layers.all():
    l.selected = False
layers.active = named("Z")
assert ops.view.snap_selected_to_cursor() == {"CANCELLED"}, "nothing to move: no undo step"

# --- A setting that takes a number refuses nan -------------------------------------------------------------------------
for name, value in (("raster_mask_opacity", math.nan), ("raster_mask_color", (math.nan, 0.0, 0.0)), ("point_size", math.nan)):
    try:
        wm.set_overlay(name, value)
        assert False, (name, "took nan")
    except ValueError:
        pass
assert all(math.isfinite(v) for v in wm.overlays()["raster_mask_color"])

print("ok")
