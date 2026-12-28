"""Clip to Below as an Alpha Mask of the layer below, and what happens to it as layers move.

A clipped layer shows only where the layer below it shows, as faint as it is there: its opacity, soft lines, pixels and
own masks count. A hard layer below is cut by its shapes (the stencil), the same picture for less work. A layer put
between clipped layers and what they clip to joins them, deleting what they clip to lets them go, and Convert makes
the clip an ordinary Alpha Mask.

The pixel checks need GL: background runs only say they were skipped there. Run it in a window (a private copy):
    OpenAnimate --python tests/test_clip_to_below.py
"""

import json
import pathlib
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops, wm = oanim.ops, oanim.wm
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_clip_"))
W = H = 160
ZOOM = 20.0  # pixels a document unit
ROW = 22.0


def find(name):
    return next(l for l in layers.all() if l.name == name)


def new():
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}


def square(name, x0, x1, color=(1.0, 0.0, 0.0, 1.0), opacity=1.0, line=None):
    """A square layer above the active one."""
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [(x0, x0), (x1, x1)], fill=True)
    style = {"fill": color}
    if line is None:
        style["has_outline"] = False
    else:
        style["line"], style["line_width"] = line
    l.set_shape_style(0, **style)
    l.opacity = opacity
    return l


def names():
    return [n for n, depth, _id in wm.layers_rows() if n in NAMES]


def clipped():
    return [n for n in names() if find(n).clip_to_below]


def stack():
    """Top first: other, shade (clipped), shine (clipped), face, back."""
    global NAMES
    NAMES = ["other", "shade", "shine", "face", "back"]
    new()
    for name in reversed(NAMES):
        l = square(name, -1.0, 1.0)
        if name in ("shade", "shine"):
            assert ops.mask.clip_to_below(layer=name, set="1") == {"FINISHED"}
    assert names() == NAMES, names()
    # (An operator, so what was set from Python is in an undo step.)
    ops.mask.clip_to_below(layer="shade", set="0")
    ops.mask.clip_to_below(layer="shade", set="1")


def pick(name):
    for l in layers.all():
        l.select = False
    layers.active = find(name)


# --- What it says -------------------------------------------------------------------------------------------------
stack()
shade = find("shade")
assert shade.mask_summary == "Shows: clipped to face", shade.mask_summary
assert shade.masks == [], "not one of its own cards"
pick("shade")
assert ops.mask.clip_to_below(exclude_strokes="1") == {"FINISHED"}
assert shade.mask_summary == "Shows: clipped to face's fills", shade.mask_summary
# Its eye, an undo step, kept in the file.
assert ops.mask.clip_to_below(show="0") == {"FINISHED"}
assert ops.mask.clip_to_below(show="0") == {"CANCELLED"}, "already off"
assert shade.clip_to_below and not shade.clip_show and shade.mask_summary == "Shows everything", shade.mask_summary
path = str(folder / "clip.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
assert find("shade").clip_to_below and not find("shade").clip_show and find("shade").clip_exclude_strokes
assert find("shine").clip_show
ops.ed.undo()
# Clipped again, it works again.
pick("shade")
assert ops.mask.clip_to_below(set="0") == {"FINISHED"} and ops.mask.clip_to_below(set="1") == {"FINISHED"}
assert find("shade").clip_show

# --- Put between clipped layers and what they clip to -------------------------------------------------------------
def drop(name, over, share):
    """`name` dragged to `share` down `over`'s row."""
    pick(name)
    rows = [n for n, depth, _id in wm.layers_rows()]
    return wm.layers_drop(find(name), 60.0, (rows.index(over) + share) * ROW, True)["moved"]


stack()
assert drop("other", "shine", 0.9), names()
assert names() == ["shade", "shine", "other", "face", "back"], names()
assert clipped() == ["shade", "shine", "other"], clipped()
assert find("shade").mask_summary == "Shows: clipped to face"
ops.ed.undo()
assert names() == NAMES and clipped() == ["shade", "shine"], "one undo step"
# Above the clipped layers, or under what they clip to: as it was.
assert drop("back", "shade", 0.1) and clipped() == ["shade", "shine"], (names(), clipped())
stack()
assert drop("other", "face", 0.9) and names() == ["shade", "shine", "face", "other", "back"], names()
assert clipped() == ["shade", "shine"], clipped()
# A clipped layer moved elsewhere follows what is below it there.
stack()
assert drop("shade", "face", 0.9) and names() == ["other", "shine", "face", "shade", "back"], names()
assert find("shade").mask_summary == "Shows: clipped to back", find("shade").mask_summary

# New layers there too: an empty one under them would hide them.
stack()
pick("face")
ops.layer.new()
layers.active.name = "new"
NAMES = NAMES + ["new"]
assert names() == ["other", "shade", "shine", "new", "face", "back"], names()
assert clipped() == ["shade", "shine", "new"], clipped()
stack()
pick("shade")
ops.layer.new()
assert not layers.active.clip_to_below, "above them all it isn't"

# Copied and pasted there.
stack()
pick("other")
assert ops.layer.copy() == {"FINISHED"}
pick("face")
assert ops.layer.paste() == {"FINISHED"}
assert layers.active.clip_to_below and find("shade").mask_summary == "Shows: clipped to face", find("shade").mask_summary

# --- Steps: through a clipped stack and out, as it was --------------------------------------------------------------
stack()
pick("other")
for want in (["shade", "shine", "other"], ["shade", "shine", "other"], ["shade", "shine"]):
    assert ops.layer.move_down() == {"FINISHED"}
    assert sorted(clipped()) == sorted(want), (names(), clipped())
assert names() == ["shade", "shine", "face", "other", "back"], names()
for want in (["shade", "shine"], ["shade", "shine", "other"], ["shade", "shine", "other"]):
    assert ops.layer.move_up() == {"FINISHED"}
    if names()[0] != "other" or want == ["shade", "shine"]:
        assert find("shade").mask_summary in ("Shows: clipped to face", "Shows: clipped to other"), names()

# What they clip to moved keeps its own state.
stack()
pick("face")
assert ops.layer.move_down() == {"FINISHED"}
assert names() == ["other", "shade", "shine", "back", "face"] and clipped() == ["shade", "shine"], (names(), clipped())
assert find("shade").mask_summary == "Shows: clipped to back"

# --- Deleting what they clip to ---------------------------------------------------------------------------------------
stack()
pick("face")
assert ops.layer.delete() == {"FINISHED"}
assert clipped() == [], "let go, not clipped to back"
ops.ed.undo()
assert clipped() == ["shade", "shine"], "in the same undo step"
pick("shine")
assert ops.layer.delete() == {"FINISHED"}
assert clipped() == ["shade"], "a clipped one deleted lets nothing go"

# --- Nothing below ---------------------------------------------------------------------------------------------------
new()
NAMES = ["only"]
only = square("only", -1.0, 1.0)
for l in list(layers.all()):
    if l.name != "only":
        pick(l.name)
        ops.layer.delete()
only = find("only")
only.clip_to_below = True
assert only.mask_summary == "Shows everything", only.mask_summary

# --- The menu item: greyed with nothing below in the group, ticked while on --------------------------------------------
def item(*picked):
    return _oanim.layers_clip_state([find(n).id for n in picked])


assert item("only") == (True, True), "nothing below but clipped: it can be turned off"
pick("only")
assert ops.mask.clip_to_below() == {"FINISHED"} and not only.clip_to_below
assert item("only") == (False, False), "nothing below"
stack()
assert item("shade") == (True, True) and item("face") == (True, False) and item("back") == (True, False)
assert item("shade", "shine") == (True, True) and item("shade", "other") == (True, False)
# The last layer of a group has nothing below, whatever is under the group; picked with a clipped one it doesn't count.
for l in layers.all():
    l.select = l.name in ("shine", "face")
layers.active = find("face")
assert ops.layer.group() == {"FINISHED"}
assert item("face") == (False, False), item("face")
assert item("shine", "face") == (True, True), item("shine", "face")
for l in layers.all():
    l.select = l.name in ("shine", "face")
layers.active = find("shine")
assert ops.mask.clip_to_below() == {"FINISHED"}, "let go, though face can't be clipped"
assert not find("shine").clip_to_below and not find("face").clip_to_below
assert ops.mask.clip_to_below() == {"FINISHED"} and find("shine").clip_to_below, "and on again"

# --- Grouped ------------------------------------------------------------------------------------------------------------
stack()
pick("shine")
assert ops.layer.group() == {"FINISHED"}
group = layers.active
assert group.clip_to_below and not find("shine").clip_to_below, "the group clips in its place"
assert group.mask_summary == "Shows: clipped to face" == find("shade").mask_summary, find("shade").mask_summary
stack()
pick("face")
assert ops.layer.group() == {"FINISHED"}
assert not layers.active.clip_to_below and find("shade").mask_summary == "Shows: clipped to " + layers.active.name

# --- Convert --------------------------------------------------------------------------------------------------------------
stack()
pick("shade")
assert ops.mask.clip_convert() == {"FINISHED"}
shade = find("shade")
assert not shade.clip_to_below and len(shade.masks) == 1, shade.masks
card = shade.masks[0]
assert card["kind"] == "ALPHA" and card["steps"][0]["layers"] == ["face"] and card["name"] == "Clip to face", card
assert ops.mask.clip_convert() == {"CANCELLED"}, "nothing left to convert"
assert drop("shade", "back", 0.9) and find("shade").masks[0]["steps"][0]["layers"] == ["face"], "kept wherever it goes"

# --- SVG: a faded base fades what's clipped to it ----------------------------------------------------------------------
new()
square("face", -0.5, 0.5, (0.0, 0.0, 1.0, 1.0), opacity=0.5)
square("art", -0.9, 0.9)
assert ops.mask.clip_to_below(layer="art", set="1") == {"FINISHED"}
svg = folder / "clip.svg"
assert ops.export.svg(filepath=str(svg)) == {"FINISHED"}
text = svg.read_text()
mask = text[text.index("<mask"):text.index("</mask>")]
assert 'opacity="0.5"' in mask, mask[:800]
# (A faded group's layers fade together: where two overlap, what is clipped is no stronger.)
new()
square("low", -0.5, 0.1, (0.0, 0.0, 1.0, 1.0))
square("high", -0.1, 0.5, (0.0, 0.0, 1.0, 1.0))
pick("low")
find("high").select = True
assert ops.layer.group() == {"FINISHED"}
layers.active.opacity = 0.5
square("art", -0.9, 0.9)
assert ops.mask.clip_to_below(layer="art", set="1") == {"FINISHED"}
assert ops.export.svg(filepath=str(svg)) == {"FINISHED"}
text = svg.read_text()
mask = text[text.index("<mask"):text.index("</mask>")]
assert mask.count("<path") == 2 and mask.count('opacity="0.5"') == 1, mask[:800]

# --- SVG: clipped to a picture, a layer is cut by where the picture is and how see-through; to a raster layer,
# by its pixels; to a gradient, which the file leaves out, it is drawn whole and the export says so -----------------------------------------


def picture_file(name, alphas):
    """A picture a pixel tall, a pixel of each of these alphas side by side."""
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    row = b"\0" + b"".join(bytes((20, 160, 40, a)) for a in alphas)
    (folder / name).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", len(alphas), 1, 8, 6, 0, 0, 0)) +
                                chunk(b"IDAT", zlib.compress(row)) + chunk(b"IEND", b""))
    return str(folder / name)


def exported():
    """The SVG's masks, what is drawn, and what the export says."""
    assert ops.export.svg(filepath=str(svg)) == {"FINISHED"}
    said, (defs, _, drawn) = str(wm.banner_report()), svg.read_text().rpartition("</defs>")
    return defs, drawn, said


for kind in ("solid", "see-through", "raster", "gradient", "empty raster", "group"):
    new()
    if kind in ("solid", "see-through"):
        ops.media.add(filepath=picture_file(kind + ".png", (255, 255) if kind == "solid" else (255, 90, 0)))
        layers.active.media_guide = False
    elif kind == "gradient":
        ops.layer.new_gradient(x1="-1", y1="0", x2="1", y2="0")
    else:
        ops.layer.new_raster()
        if kind != "empty raster":
            _oanim.layer_raster_fill(layers.active.id, 0, 0, 40, 40, 0.0, 0.6, 0.0, 1.0)
    if kind == "group":
        # (A drawing in it too: that is in the file, and clips there.)
        painted = layers.active.id
        square("face", -0.5, 0.5, (0.0, 0.0, 1.0, 1.0))
        assert ops.layer.group() == {"FINISHED"}
        group = layers.active.id
        layers.active = next(l for l in layers.all() if l.id == painted)
        assert ops.layer.move_to_group(group=str(group)) == {"FINISHED"}
        layers.active = next(l for l in layers.all() if l.id == group)
    square("art", -0.9, 0.9)
    assert ops.mask.clip_to_below(layer="art", set="1") == {"FINISHED"}
    defs, drawn, said = exported()
    if kind == "gradient":
        assert "<mask" not in defs and 'fill="#ff0000"' in drawn, (kind, defs[:800])
        assert "Left out: 1 gradient layer, 1 layer's Clip to Below" in said, (kind, said)
    else:
        assert "<mask" in defs and "mask=" in drawn, kind
        assert "Clip to Below" not in said, (kind, said)
        # A solid picture masks as a shape, a see-through one as a picture (which isn't one more the file shows),
        # and so do a raster layer's pixels, in a group too.
        assert ("<image" in defs) == (kind in ("see-through", "raster", "group")), kind
        if kind in ("solid", "see-through"):
            assert "1 media pictures" in said and drawn.count("<image") == 1, (kind, said)

# A base with an Alpha Mask clips without it, and the export says so, whether the base itself is in the file (a drawing) or
# isn't (a raster layer).
for kind in ("drawing", "raster", "in a group", "hidden"):
    new()
    square("mask", 0.0, 0.5)
    if kind == "drawing":
        square("base", -0.5, 0.5)
    else:
        ops.layer.new_raster()
        layers.active.name = "base"
        _oanim.layer_raster_fill(layers.active.id, -40, -40, 40, 40, 0.0, 0.6, 0.0, 1.0)
    assert ops.mask.add(sources="mask", kind="ALPHA") == {"FINISHED"}
    if kind == "hidden":
        layers.active.visible = False
    if kind == "in a group":
        assert ops.layer.group() == {"FINISHED"}
    square("art", -0.9, 0.9)
    assert ops.mask.clip_to_below(layer="art", set="1") == {"FINISHED"}
    said = exported()[2]
    assert ("1 layer's Alpha Masks" in said) == (kind != "hidden"), (kind, said)

# --- Pixels (GL only) -----------------------------------------------------------------------------------------------------
def pixel(x, y):
    pixels, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, touch=True)
    px, py = int(W / 2 + x * ZOOM), int(H / 2 - y * ZOOM)
    return tuple(v / 255.0 for v in pixels[(py * W + px) * 4:(py * W + px) * 4 + 4])


RED, BLUE = (1.0, 0.0, 0.0, 1.0), (0.0, 0.0, 1.0, 1.0)
if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
    print("test_clip_to_below: pixel checks skipped (no GL in a background run)")
else:
    def near(value, want, what):
        assert all(abs(a - b) < 0.04 for a, b in zip(value, want)), (what, value, want)

    def two(below, kind="VECTOR"):
        """art (red, -3..3) clipped to `below` (blue, -1..1 unless it says)."""
        new()
        for l in list(layers.all()):
            l.visible = False
        below()
        art = square("art", -3.0, 3.0)
        assert ops.mask.clip_to_below(layer="art", set="1") == {"FINISHED"}
        return art

    def both_ways(check):
        """Cut by shapes and pictured: the same."""
        for on in (True, False):
            _oanim.alpha_masks_stencil(on)
            check()
        _oanim.alpha_masks_stencil(True)

    # Hard: whole inside, nothing outside.
    two(lambda: square("face", -1.0, 1.0, BLUE))

    def hard():
        near(pixel(0.0, 0.0), RED, "hard, inside")
        near(pixel(2.0, 2.0), (0, 0, 0, 0), "hard, outside")

    both_ways(hard)
    find("art").clip_show = False
    near(pixel(2.0, 2.0), RED, "its eye shut")

    # Half faded, the layer or its fill: red at half over blue at half (premultiplied).
    for make in (lambda: square("face", -1.0, 1.0, BLUE, opacity=0.5),
                 lambda: square("face", -1.0, 1.0, (0.0, 0.0, 1.0, 0.5))):
        two(make)
        near(pixel(0.0, 0.0), (0.5, 0.0, 0.25, 0.75), "half faded, inside")
        near(pixel(2.0, 2.0), (0, 0, 0, 0), "half faded, outside")
    # Hidden, it hides what's clipped to it.
    find("face").visible = False
    near(pixel(0.0, 0.0), (0, 0, 0, 0), "hidden")

    # Its own masks: face shown only inside head (-1..0).
    def masked():
        square("head", -1.0, 0.0, BLUE).visible = False
        square("face", -1.0, 1.0, BLUE)
        assert ops.mask.add(sources="head", mode="ADD") == {"FINISHED"}

    two(masked)

    def own_masks():
        near(pixel(-0.5, -0.5), RED, "inside its mask")
        near(pixel(0.5, 0.5), (0, 0, 0, 0), "outside its mask")

    both_ways(own_masks)
    find("face").opacity = 0.5
    near(pixel(-0.5, -0.5), (0.5, 0.0, 0.25, 0.75), "faded, inside its mask")
    near(pixel(0.5, 0.5), (0, 0, 0, 0), "faded, outside its mask")

    # Pixels, and a raster layer clipped.
    def raster():
        ops.layer.new_raster()
        layers.active.name = "face"
        _oanim.layer_raster_fill(layers.active._id, -4000, -4000, 4000, 4000, 0.0, 0.0, 1.0, 1.0)
        layers.active.opacity = 0.5

    two(raster)
    near(pixel(0.0, 0.0), (0.5, 0.0, 0.25, 0.75), "over half faded pixels")
    two(lambda: square("face", -1.0, 1.0, BLUE, opacity=0.5))
    find("art").visible = False
    ops.layer.new_raster()
    layers.active.name = "paint"
    _oanim.layer_raster_fill(layers.active._id, -4000, -4000, 4000, 4000, 1.0, 0.0, 0.0, 1.0)
    find("art").clip_to_below = True
    assert ops.mask.clip_to_below(layer="paint", set="1") == {"FINISHED"}
    near(pixel(0.0, 0.0), (0.5, 0.0, 0.25, 0.75), "a raster layer clipped, inside")
    near(pixel(2.0, 2.0), (0, 0, 0, 0), "a raster layer clipped, outside")

    # Fills Only: a faded face with a thick black line.
    two(lambda: square("face", -1.0, 1.0, BLUE, opacity=0.5, line=((0.0, 0.0, 0.0, 1.0), 0.4)))
    at = (0.0, 1.1)  # the line's outer half
    assert pixel(*at)[0] > 0.4, ("on the line", pixel(*at))
    assert ops.mask.clip_to_below(layer="art", exclude_strokes="1") == {"FINISHED"}
    assert pixel(*at)[0] < 0.04, ("Fills Only: not on the line", pixel(*at))
    assert pixel(0.0, 0.0)[0] > 0.4, ("Fills Only: on the fill", pixel(0.0, 0.0))

    # Groups: a group clipped, and a group clipped to, to something faded.
    two(lambda: square("face", -1.0, 1.0, BLUE, opacity=0.5))
    pick("art")
    assert ops.layer.group() == {"FINISHED"}
    assert layers.active.clip_to_below
    near(pixel(0.0, 0.0), (0.5, 0.0, 0.25, 0.75), "a group clipped, inside")
    near(pixel(2.0, 2.0), (0, 0, 0, 0), "a group clipped, outside")
    two(lambda: square("face", -1.0, 1.0, BLUE, opacity=0.5))
    pick("face")
    assert ops.layer.group() == {"FINISHED"}
    near(pixel(0.0, 0.0), (0.5, 0.0, 0.25, 0.75), "clipped to a group, inside")
    near(pixel(2.0, 2.0), (0, 0, 0, 0), "clipped to a group, outside")
    layers.active.opacity = 0.5
    near(pixel(0.0, 0.0), (0.25, 0.0, 0.1875, 0.4375), "clipped to a faded group")

    # Inside a group an Alpha Mask takes: the clip still counts (0.75 there, nothing where art alone would reach).
    two(lambda: square("face", -1.0, 1.0, BLUE, opacity=0.5))
    for l in layers.all():
        l.select = l.name in ("face", "art")
    assert ops.layer.group() == {"FINISHED"}
    layers.active.name = "pair"
    square("top", -3.0, 3.0, (0.0, 1.0, 0.0, 1.0))
    assert ops.mask.add(sources="pair", mode="ADD", kind="ALPHA") == {"FINISHED"}
    find("pair").visible = False
    near(pixel(2.0, 2.0), (0, 0, 0, 0), "masked by a group with a clip in it, outside")
    near(pixel(0.0, 0.0), (0.0, 0.75, 0.0, 0.75), "masked by a group with a clip in it, inside")

    # A masking layer that is itself clipped lends its whole shape, whether what it clips to is solid or see-through.
    for solid in (1.0, 0.5):
        two(lambda: square("face", -1.0, 1.0, BLUE, opacity=solid))
        square("top", -4.0, 4.0, (0.0, 1.0, 0.0, 1.0))
        assert ops.mask.add(sources="art", mode="ADD", kind="ALPHA") == {"FINISHED"}
        find("art").visible = False
        near(pixel(2.0, 2.0), (0.0, 1.0, 0.0, 1.0), ("masked by a clipped layer, past its base", solid))
        near(pixel(3.5, 3.5), (0, 0, 0, 0), ("masked by a clipped layer, outside", solid))

    # Converted, the same picture.
    two(lambda: square("face", -1.0, 1.0, BLUE, opacity=0.5))
    assert ops.mask.clip_convert(layer="art") == {"FINISHED"}
    near(pixel(0.0, 0.0), (0.5, 0.0, 0.25, 0.75), "converted, inside")
    near(pixel(2.0, 2.0), (0, 0, 0, 0), "converted, outside")
    find("face").visible = False
    near(pixel(0.0, 0.0), (0, 0, 0, 0), "converted, hidden with it")

    # What it clips to has masks of its own: converted, still only where that shows. One clipped above it, to the same layer, goes
    # with it, and stays as it was: left, it would be clipped to the one converted.
    for kind in ("SHAPE", "ALPHA"):
        new()
        square("hole", -.5, .5)
        square("face", -1.0, 1.0, BLUE)
        assert ops.mask.add(sources="hole", mode="ADD", kind=kind) == {"FINISHED"}
        find("hole").visible = False
        square("art", -3.0, 3.0)
        assert ops.mask.clip_to_below(layer="art", set="1") == {"FINISHED"}
        for state in ("clipped", "converted"):
            near(pixel(0.0, 0.0), RED, (kind, state, "to a masked layer, inside"))
            near(pixel(.75, .75), (0, 0, 0, 0), (kind, state, "to a masked layer, where its mask hides it"))
            if state == "clipped":
                assert ops.mask.clip_convert(layer="art") == {"FINISHED"}
    new()
    square("face", -2.0, 2.0, BLUE)
    square("small", -1.0, 1.0)
    assert ops.mask.clip_to_below(layer="small", set="1") == {"FINISHED"}
    square("wide", -3.0, 3.0, (0.0, 1.0, 0.0, 1.0))
    assert ops.mask.clip_to_below(layer="wide", set="1") == {"FINISHED"}
    for state in ("clipped", "converted"):
        near(pixel(1.5, 1.5), (0.0, 1.0, 0.0, 1.0), (state, "the one above, past the one converted"))
        near(pixel(2.5, 2.5), (0, 0, 0, 0), (state, "the one above, outside the layer both are clipped to"))
        if state == "clipped":
            assert ops.mask.clip_convert(layer="small") == {"FINISHED"}
    assert not find("wide").clip_to_below and len(find("wide").masks) == 1

    # The masks of the layer clipped to, on the layer converted: not where the clip's eye is shut, nor what they do to that
    # layer's own lines; as they reach under the masking layer's line; and none made to hide all where they mask nothing.
    def clipped(stroke=None, **settings):
        new()
        hole = square("hole", -.6, .6, line=stroke)
        square("face", -2.0, 2.0, BLUE)
        assert ops.mask.add(sources="hole", mode="ADD", kind="SHAPE") == {"FINISHED"}
        if settings:
            assert ops.mask.set(index="0", step="0", **settings) == {"FINISHED"}
        return hole

    def both(what, places):
        before = [pixel(*p) for p in places]
        assert ops.mask.clip_convert(layer="art") == {"FINISHED"}
        for p, was in zip(places, before):
            near(pixel(*p), was, (what, p))
        return before

    clipped()
    square("art", -3.0, 3.0)
    assert ops.mask.clip_to_below(layer="art", set="1") == {"FINISHED"}
    assert ops.mask.clip_to_below(layer="art", show="0") == {"FINISHED"}
    assert both("the clip's eye shut", ((0, 0), (1.0, 1.0), (2.5, 2.5)))[2][3] > .9

    clipped()
    assert ops.mask.set(index="0", cuts="LINES") == {"FINISHED"}
    find("hole").visible = False
    square("art", -1.5, 1.5, line=((0.0, 1.0, 0.0, 1.0), .3))
    assert ops.mask.clip_to_below(layer="art", set="1") == {"FINISHED"}
    assert both("masks its lines alone", ((0, 0), (1.0, 1.0), (1.5, 0)))[2][1] > .9
    assert "Affects Lines" in str(oanim.wm.banner_report()), oanim.wm.banner_report()

    clipped(stroke=((0.0, 0.0, 0.0, 1.0), .4), shape="FILLS_ONLY", line="UNDER")
    square("art", -3.0, 3.0)
    assert ops.mask.clip_to_below(layer="art", set="1") == {"FINISHED"}
    # (That line is drawn over the layer clipped to, not over this one, which ends at its middle.)
    assert both("Line: Under", ((0, 0), (.5, 0), (.95, 0)))[1] == RED
    near(pixel(.7, 0), (0.0, 0.0, 0.0, 1.0), "Line: Under, outside its middle")

    clipped(hidden_masks="0")
    find("hole").visible = False
    square("art", -3.0, 3.0)
    assert ops.layer.convert_to_raster() == {"FINISHED"} and find("art").type == "RASTER", find("art").type
    assert ops.mask.clip_to_below(layer="art", set="1") == {"FINISHED"}
    both("a painted layer, the mask masking nothing", ((0, 0), (1.0, 1.0)))
    assert len(find("art").masks) == 1, find("art").masks

    # A painted layer takes a Shape Mask of the layer below as an Alpha Mask, which cuts as strongly as its layer is drawn: said
    # wherever that is see-through (its Opacity now or on another frame, a colour, a layer faded in a masking group).
    for how in ("solid", "opacity", "keyed", "colour", "grouped"):
        new()
        hole = square("hole", -.6, .6, color=(0.0, 0.0, 1.0, .5 if how == "colour" else 1.0))
        if how == "keyed":
            oanim.data.document.frame_current = 10
        if how in ("opacity", "keyed", "grouped"):
            hole.opacity = .5
        oanim.data.document.frame_current = 0
        if how == "keyed":
            assert hole.opacity == 1.0, hole.opacity
        if how == "grouped":
            assert ops.layer.group() == {"FINISHED"}
            layers.active.name = "holes"
        square("face", -2.0, 2.0, BLUE)
        assert ops.mask.add(sources="holes" if how == "grouped" else "hole", mode="SUBTRACT", kind="SHAPE") == {"FINISHED"}
        square("art", -3.0, 3.0)
        assert ops.layer.convert_to_raster() == {"FINISHED"}
        assert ops.mask.clip_to_below(layer="art", set="1") == {"FINISHED"}
        count = wm.banner_report()[0]
        assert ops.mask.clip_convert(layer="art") == {"FINISHED"}
        said = wm.banner_report()
        assert (said[0] > count and "see-through" in str(said)) == (how != "solid"), (how, count, said)

    # Drawn by itself (its ghost in the onion skins), a clipped layer is still clipped to the one below: it once went missing.
    for line, opacity in ((None, 1.0), (None, .99)):
        new()
        doc = oanim.data.document
        doc.auto_key = False
        square("face", -2.0, 2.0, BLUE, opacity=opacity)
        square("art", -1.0, 3.0)
        assert ops.mask.clip_to_below(layer="art", set="1") == {"FINISHED"}
        doc.auto_key = True
        for frame, x in ((10, .001), (20, 30.0)):
            doc.frame_current = frame
            find("art").location_x = x
        doc.onion_skin, doc.onion_mode, doc.onion_before, doc.onion_after = True, "KEYFRAMES", 1, 0
        doc.onion_tint, doc.onion_opacity = 0.0, 1.0
        for l in layers.all():
            l.select = l.name == "art"
        doc.frame_current = 20
        canvas = _oanim.onion_canvas(W, H, ZOOM)[0]

        def ghost(x, y):
            i = ((H // 2 - 1 - int(y * ZOOM)) * W + W // 2 + int(x * ZOOM)) * 4
            return tuple(v / 255.0 for v in canvas[i:i + 4])

        doc.onion_skin = False
        assert ghost(1.0, 1.0)[0] > .8 and ghost(2.5, 2.5)[3] < .1, (opacity, ghost(1.0, 1.0), ghost(2.5, 2.5))

print("test_clip_to_below: ok")
