"""Render as SVG: the current frame through the camera as vectors. Fills are Bezier paths in their colours, lines
filled outlines, masks SVG masks the art refers to, a see-through layer a group with an opacity; the file is
well-formed and sized as the document.

Run with:  OpenAnimate --background --python tests/test_render_svg.py
"""

import base64
import cmath
import math
import pathlib
import random
import re
import struct
import tempfile
import time
import xml.etree.ElementTree as ET
import zlib

import oanim

doc = oanim.data.document
layers = oanim.data.layers
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_render_svg_"))
SVG = "{http://www.w3.org/2000/svg}"


def square(name, x0, x1, hidden=False, fill=True):
    oanim.ops.layer.new()
    l = layers.active
    l.name = name
    l.add_curve([(x0, x0), (x1, x0), (x1, x1), (x0, x1)], closed=True, fill=fill)
    l.visible = not hidden
    return l


def render(name, **args):
    path = folder / name
    assert oanim.ops.export.svg(filepath=str(path), **args) == {'FINISHED'}
    assert path.exists(), path
    return ET.parse(path).getroot()


def paths(root):
    return [e for e in root.iter(SVG + "path")]


# Without a filepath and no window there's nothing to ask: it says so.
assert oanim.ops.export.svg() == {'CANCELLED'}

art = square("art", -0.5, 0.5)
root = render("plain.svg")
assert root.tag == SVG + "svg", root.tag
assert (root.get("width"), root.get("height")) == (str(doc.width), str(doc.height)), root.attrib
assert root.get("viewBox") == "0 0 %d %d" % (doc.width, doc.height)
# The background, then the square's fill (Beziers) and its line (an outline, filled).
ps = paths(root)
assert len(ps) == 3, [p.attrib for p in ps]
background, fill, line = ps
assert background.get("d") == "M0 0L%d 0 %d %d 0 %dZ" % (doc.width, doc.width, doc.height, doc.height), background.attrib
assert "C" in fill.get("d") and fill.get("d").endswith("Z"), fill.get("d")[:80]
assert "C" not in line.get("d"), line.get("d")[:80]
# The square is in the middle of the picture: its corners at the frame's +-0.5 (the frame 2 units tall).
# (Every third point is on the curve; the others are handles.)
xs = [float(v) for v in fill.get("d").replace("M", " ").replace("C", " ").replace("Z", " ").split()][0::2][0::3]
assert abs(min(xs) - (doc.width / 2 - doc.height / 4)) < 0.6 and abs(max(xs) - (doc.width / 2 + doc.height / 4)) < 0.6, xs

# The document's Transparent does it for every export not told otherwise; saved with the file.
assert doc.render_transparent is False
doc.render_transparent = True
assert len(paths(render("document_clear.svg"))) == 2
assert len(paths(render("told_not.svg", transparent="0"))) == 3
saved = str(folder / "clear.oanim")
assert oanim.ops.wm.save_as_mainfile(filepath=saved) == {'FINISHED'}
doc.render_transparent = False
assert oanim.ops.wm.open_mainfile(filepath=saved, confirmed="1") == {'FINISHED'}
assert oanim.data.document.render_transparent is True, "kept in the file"
doc.render_transparent = False

# A transparent one has no background.
root = render("clear.svg", transparent="1")
assert len(paths(root)) == 2, "no background"

# A .svg is added when the name has none.
assert oanim.ops.export.svg(filepath=str(folder / "named")) == {'FINISHED'}
assert (folder / "named.svg").exists()

# A mask: the art refers to a mask (its layer's card), painted from the hidden square's shape.
square("cut", 0.0, 2.0, hidden=True)
layers.active = art
assert oanim.ops.mask.add(sources="cut", mode="SUBTRACT") == {'FINISHED'}
root = render("masked.svg")
masks = {m.get("id"): m for m in root.iter(SVG + "mask")}
assert masks, "masks written"
masked = [g for g in root.iter(SVG + "g") if g.get("mask")]
assert masked, "the art masked"
mask_id = masked[0].get("mask")[5:-1]
assert mask_id in masks, mask_id
# The hidden mask layer isn't drawn in colour, only in the mask.
drawn = [p for e in root if e.tag != SVG + "defs" for p in e.iter(SVG + "path")]
assert len(drawn) == 3, [p.attrib for p in drawn]

# A see-through layer fades as a whole: its shapes in a group with its opacity.
art.opacity = 0.5
root = render("faded.svg")
faded = [g for g in root.iter(SVG + "g") if g.get("opacity") == "0.5"]
assert faded and len(paths(faded[0])) == 2, [g.attrib for g in root.iter(SVG + "g")]

# A media picture shown in renders goes in as a PNG, placed by a matrix (a guide doesn't).
STILL = str(pathlib.Path(__file__).parent / "data" / "media" / "still.png")
assert oanim.ops.media.add(filepath=STILL) == {'FINISHED'}
still = layers.active
doc.frame_current = 1
root = render("guide.svg")
assert not list(root.iter(SVG + "image")), "a guide isn't rendered"
still.media_guide = False
root = render("picture.svg")
(image,) = list(root.iter(SVG + "image"))
href = image.get("{http://www.w3.org/1999/xlink}href")
assert href.startswith("data:image/png;base64,") and image.get("transform").startswith("matrix("), image.attrib

# A plain Round line's outline is as wide as its stamps: each point's own size thin at one end and full at the other,
# the outline is too.
oanim.ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
doc.frame_current = 0
oanim.ops.draw.preset_load(name="Ink")
oanim.ops.layer.new()
pressed = layers.active
pressed.add_curve([(-0.6 + 0.1 * i, 0.0) for i in range(13)], fill=False)
for i in range(13):
    oanim._oanim.layer_point_pen_data_set(pressed.id, i, {"size_scale": 0.2 + 0.8 * i / 12, "size_fixed": True})
width_px = pressed.shape_style(0)["line_width"] * doc.height / 2
# As its stamps are seen: their anti-aliased edge (Medium, a ramp of 2.5 pixels or the stamp's radius) half seen 5/8 of
# it in from each side.
seen_px = width_px - 2 * 0.625 * min(2.5, width_px / 2)
(outline,) = [p for p in paths(render("pressed.svg")) if p.get("fill") != "#ebebeb"]
nums = [float(v) for v in outline.get("d").replace("M", " ").replace("L", " ").replace("Z", " ").split()]
places = list(zip(nums[0::2], nums[1::2]))


def thickness(x):
    """The outline's height across, in pixels, where it is at x (pixels)."""
    ys = [y for px, y in places if abs(px - x) < 3.0]
    return max(ys) - min(ys)


light, firm = thickness(doc.width / 2 - 0.45 * doc.height / 2), thickness(doc.width / 2 + 0.45 * doc.height / 2)
assert firm > 0.8 * seen_px and light < 0.5 * firm, ("as wide as the stamps", light, firm, seen_px)

# A soft brush's line can't be a solid outline: its Traced stamps go in painted into a picture where they fall.
oanim.ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
oanim.ops.layer.new()
oanim.ops.draw.preset_load(name="Ink")
rows = [(-0.5 + i / 40, 0.1 * (i % 7) / 7, 0.8, i / 120) for i in range(41)]
assert oanim.ops.draw.stroke(samples=";".join("%f,%f,%f,%f" % r for r in rows), pixel=2.0 / doc.height) == {"FINISHED"}
oanim.ops.mesh.select_all()
assert oanim.ops.brush.setting_set(setting="falloff", value="6") == {"FINISHED"}
root = render("brushed.svg")
images = [i.get("{http://www.w3.org/1999/xlink}href") for i in root.iter(SVG + "image")]
assert len(images) == 1 and images[0].startswith("data:image/png;base64,"), images
assert [p.get("fill") for p in paths(root)] == ["#ebebeb"], "no outline in its place"



def rings(path):
    """A path of straight pieces as its rings of points, in pixels."""
    out = []
    for ring in path.get("d").split("M")[1:]:
        nums = [float(v) for v in ring.replace("L", " ").replace("Z", " ").split()]
        out.append(list(zip(nums[0::2], nums[1::2])))
    return out


# --- End Lines at Edge: a line ends on both sides of a masking shape narrower than the line's samples are apart.
for half in (0.01, 0.025, 0.1):
    oanim.ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    oanim.ops.layer.new()
    gap = layers.active
    gap.name = "Gap"
    gap.add_primitive("BOX", [(-half, -0.5), (half, 0.5)], fill=True)
    gap.set_shape_style(0, has_outline=False)
    oanim.ops.layer.new()
    crossing = layers.active
    crossing.add_curve([(-1.2, 0.05), (1.3, 0.05)], closed=False)
    crossing.set_shape_style(0, line=(1.0, 0.0, 0.0, 1.0), line_width=0.08)
    assert oanim.ops.mask.add(sources="Gap", mode="SUBTRACT", end_lines="1", shape="FILLS_ONLY") == {"FINISHED"}
    pieces = [r for p in paths(render("ended.svg")) if p.get("fill") == "#ff0000" for r in rings(p)]
    middle = doc.width / 2
    assert len(pieces) == 2, ("a piece on each side of the shape", half, len(pieces))
    assert not any(min(x for x, _ in r) < middle - 1 and max(x for x, _ in r) > middle + 1 for r in pieces), half

# --- A see-through line crossing itself is one path where it is cut in pieces, so the crossing isn't painted twice.
for how in ("a mask", "a hidden edge"):
    oanim.ops.wm.read_homefile(confirmed="1")
    gap = layers.active
    gap.name = "Gap"
    gap.add_primitive("BOX", [(0.6, -0.4), (1.2, 0.5)], fill=True)
    gap.visible = False
    oanim.ops.layer.new()
    loop = layers.active
    loop.add_curve([(-0.7, -0.5), (0.5, 0.3), (0.9, -0.1), (0.3, -0.2), (-0.6, 0.6)], closed=False, fill=False)
    loop.set_shape_style(0, line=(1.0, 0.0, 0.0, 0.4), line_width=0.1)
    oanim.ops.mesh.select_none()
    if how == "a mask":
        assert oanim.ops.mask.add(sources="Gap", mode="SUBTRACT", end_lines="1") == {"FINISHED"}
    else:
        loop.select_points([2, 3])
        loop.set_selected_edges_visible(False)
    (line,) = [p for p in paths(render("crossing.svg")) if p.get("fill") == "#ff0000"]
    assert line.get("fill-opacity") == "0.4" and line.get("fill-rule") != "evenodd", line.attrib
    assert len(rings(line)) == 2, (how, "its two pieces", len(rings(line)))

# --- A line Inside a shape narrower than itself fills the shape and stays in it, corners too.
for tall, width in ((0.1, 0.12), (0.05, 0.06), (0.1, 0.05)):
    oanim.ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    oanim.ops.layer.new()
    layers.active.add_primitive("BOX", [(-0.5, 0.0), (0.5, tall)], fill=True)
    layers.active.set_shape_style(0, line=(0.0, 0.0, 0.0, 1.0), has_outline=True, line_align="INSIDE", line_width=width)
    unit = doc.height / 2
    line = [q for p in paths(render("inside.svg")) if p.get("fill") == "#000000" for r in rings(p) for q in r]
    assert line, (tall, width)
    out = max(max(abs(x - doc.width / 2) - 0.5 * unit, y - unit, unit - tall * unit - y) for x, y in line)
    assert out < 1.5, ("a line Inside reaches out of its shape, in pixels", tall, width, out)

# --- A wide line round a tight curve is as round as it is drawn, zoomed in too: no flat pieces along its edge.
oanim.ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
oanim.ops.layer.new()
layers.active.add_primitive("CIRCLE", [(-0.3, -0.025), (0.3, 0.025)], fill=True)
layers.active.set_shape_style(0, line=(0.0, 0.0, 0.0, 1.0), has_outline=True, line_width=0.2)
oanim.data.camera.zoom = 3.0
turn = 0.0
for ring in (r for p in paths(render("round.svg")) if p.get("fill") == "#000000" for r in rings(p)):
    for a, b, c in zip(ring, ring[1:] + ring[:1], ring[2:] + ring[:2]):
        u, v = complex(b[0] - a[0], b[1] - a[1]), complex(c[0] - b[0], c[1] - b[1])
        if abs(u) > 2.0 and abs(v) > 2.0:
            turn = max(turn, abs(math.degrees(cmath.phase(v / u))))
assert 0.0 < turn < 10.0, ("the edge turns by this many degrees at once", turn)

# --- End Lines at Edge with a brush that tapers (Ends: Brush): the ends a mask makes narrow as the line's own do.
oanim.ops.wm.read_homefile(confirmed="1")
box = layers.active
box.name = "Box"
box.add_primitive("BOX", [(-0.5, -0.6), (0.5, 0.6)], fill=True)
box.set_shape_style(0, has_outline=False)
box.visible = False
oanim.ops.layer.new()
oanim.ops.draw.preset_load(name="Tapered")
layers.active.add_curve([(-1.4, 0.0), (0.0, 0.0), (1.4, 0.0)], closed=False)
layers.active.set_shape_style(0, line=(1.0, 0.0, 0.0, 1.0), line_width=0.12)
assert oanim.ops.mask.add(sources="Box", end_lines="1") == {"FINISHED"}
assert layers.active.masks[0]["ends"] == "BRUSH", layers.active.masks[0]
high, across = oanim.data.document.height, oanim.data.document.width
outline = [[((x - across / 2) / (high / 2), 1 - y / (high / 2)) for x, y in r]
           for p in paths(render("tapered.svg")) if p.get("fill") == "#ff0000" for r in rings(p)]
assert max(abs(x) for r in outline for x, y in r) < 0.51, "the line ends at the box's edge"


def half_near(at):
    """Half the height of the outline at `at` across."""
    return max((abs(a[1] + (b[1] - a[1]) * (at - a[0]) / (b[0] - a[0])) for r in outline for a, b in zip(r, r[1:] + r[:1])
                if a[0] != b[0] and min(a[0], b[0]) <= at <= max(a[0], b[0])), default=0.0)


for end in (-1, 1):
    halves = [half_near(end * x) for x in (0.49, 0.42, 0.35, 0.28)]
    assert halves[0] < 0.015 and all(a < b for a, b in zip(halves, halves[1:])), ("its cut ends taper", end, halves)
assert half_near(0.0) > 0.03, half_near(0.0)


# --- A line narrowed to nothing is nothing there, not a hair that goes on; Minimum Width keeps it as wide as it says.
def half_at_nothing(width, **settings):
    """How far a straight line's outline, its middle points at Width 0, reaches from the line between them, in pixels."""
    oanim.ops.wm.read_homefile(confirmed="1")
    oanim.ops.draw.preset_load(name="Ink")
    layer = layers.active
    layer.add_curve([(-0.8 + 0.4 * i, 0.0) for i in range(5)], closed=False)
    layer.set_shape_style(0, line=(1.0, 0.0, 0.0, 1.0), line_width=width)
    oanim.ops.mesh.select_all()
    for name, value in settings.items():
        assert oanim.ops.brush.setting_set(setting=name, value=str(value), target="SHAPES") == {"FINISHED"}, name
    oanim.ops.mesh.select_none()
    layer.select_points([1, 2, 3])
    assert oanim.ops.mesh.points_mean_set(what="WIDTH", value="0") == {"FINISHED"}
    height, middle = oanim.data.document.height, oanim.data.document.width / 2
    line = [q for p in paths(render("nothing.svg")) if p.get("fill") == "#ff0000" for r in rings(p) for q in r]
    assert max(abs(y - height / 2) for x, y in line) > 0.4 * width * height / 2, "as wide as it was at its ends"
    return max((abs(y - height / 2) for x, y in line if abs(x - middle) < 0.35 * height / 2), default=0.0)


for width in (0.1, 0.02):
    assert half_at_nothing(width) < 0.1, ("a hair where the line is nothing", width, half_at_nothing(width))
    assert 0.8 < half_at_nothing(width, minWidthPx=2) < 1.2, (width, half_at_nothing(width, minWidthPx=2))

# --- A wide line folded over itself, its points close together, is written at once: the time goes up with its points, not
# with their cube (16 seconds here). (A wide limit: other programs may be busy.)
oanim.ops.wm.read_homefile(confirmed="1")
spread = random.Random(3)
layers.active.add_curve([(spread.uniform(-0.3, 0.3), spread.uniform(-0.1, 0.1)) for _ in range(12)], closed=True, fill=True)
layers.active.set_shape_style(0, line=(0.0, 0.0, 1.0, 1.0), line_width=0.08, has_outline=True)
assert oanim.ops.object.modifier_add(type="RESAMPLE") == {"FINISHED"}
layers.active.modifier_set(0, split="COUNT", pieces=16)
started = time.monotonic()
(line,) = [p for p in paths(render("scribble.svg", width="640", height="360")) if p.get("fill") == "#0000ff"]
took = time.monotonic() - started
assert took < 5.0, ("seconds to write a scribble", took)


def area(ring):
    return sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(ring, ring[1:] + ring[:1])) / 2


# One outline and its holes, no slivers where its pieces were joined.
sizes = [area(r) for r in rings(line)]
assert abs(sum(sizes)) > 1000 and min(abs(a) for a in sizes) > 0.1, sorted(sizes, key=abs)

# --- Where a sub shape's own line goes on from its parent's, the parent's ends flat: an Inside one stays in its shape, no
# splinters past its edge, and nothing round of a wide one that turns just before its end reaches past it.
def beside_sub_line(fade=False, **style):
    """The outline of a box's line, the box's right side a circle's with a line of its own: its points, in the frame's
    units. With `fade` one of its points is faded, and the middles of its picture's painted pixels are given."""
    oanim.ops.wm.read_homefile(confirmed="1")
    layer = layers.active
    layer.add_primitive("BOX", [(-0.7, -0.45), (0.6, 0.5)], fill=True)
    box = layer.shape_ids[0]
    layer.add_primitive("CIRCLE", [(0.2, -0.3), (0.9, 0.4)], fill=True)
    circle = next(i for i in layer.shape_ids if i != box)
    assert oanim.ops.mesh.shape_parent_set(shape=str(circle), parent=str(box)) == {"FINISHED"}
    at = {i: k for k, i in enumerate(layer.shape_ids)}
    layer.set_shape_style(at[box], line=(0.0, 0.0, 1.0, 1.0), has_outline=True, **style)
    layer.set_shape_style(at[circle], line=(1.0, 0.0, 0.0, 1.0), line_width=0.02, has_outline=True, use_parent_line=False)
    width, height = oanim.data.document.width, oanim.data.document.height
    if fade:
        oanim.ops.mesh.select_none()
        layer.select_points([0])
        assert oanim.ops.mesh.points_mean_set(what="OPACITY", value="0.5") == {"FINISHED"}
        root = render("beside.svg")
        ((across, up, rows),), (image,) = pictures(root), root.iter(SVG + "image")
        sx, _, _, sy, x0, y0 = (float(v) for v in re.findall(r"[-.\de]+", image.get("transform").split("(")[1]))
        return [((x0 + sx * (x + 0.5) / across - width / 2) / (height / 2), 1 - (y0 + sy * (y + 0.5) / up) / (height / 2))
                for y in range(up) for x in range(across) if rows[y][x * 4 + 3] > 40]
    line = [q for p in paths(render("beside.svg")) if p.get("fill") == "#0000ff" for r in rings(p) for q in r]
    return [((x - width / 2) / (height / 2), 1 - y / (height / 2)) for x, y in line]


for width in (0.15, 0.25):
    line = beside_sub_line(line_width=width, line_align="INSIDE")
    out = max(max(-0.7 - x, x - 0.6, -0.45 - y, y - 0.5) for x, y in line) * oanim.data.document.height / 2
    assert out < 4.0, ("an Inside line reaches out of its shape beside a sub shape's, in pixels", width, out)
# (The circle comes out of the box's right side at y 0.344 and -0.244.)
past = [(x, y) for x, y in beside_sub_line(line_width=0.4) if x > 0.5 and -0.24 < y < 0.34]
assert not past, ("a line reaches past its flat end", past[:4])


# --- A small Smoothing turns that sub shape's own wide line into its parent's side just before it ends: the end is cut
# there, not a strip off the line's side before it.
def side_of_rounded(smoothing):
    """How far out the line of a box standing on another reaches on its left, from low to high."""
    oanim.ops.wm.read_homefile(confirmed="1")
    layer = layers.active
    layer.add_primitive("BOX", [(-1.1, -0.8), (1.1, -0.1)], fill=True)
    low = layer.shape_ids[0]
    oanim.ops.mesh.select_none()
    layer.add_curve([(-0.4, -0.4), (-0.4, 0.5), (0.4, 0.5), (0.4, -0.4)], closed=True, fill=True)
    tall = next(i for i in layer.shape_ids if i != low)
    oanim.ops.mesh.select_all()
    assert oanim.ops.mesh.peak() == {"FINISHED"}
    oanim.ops.mesh.select_none()
    assert oanim.ops.mesh.shape_parent_set(shape=str(tall), parent=str(low)) == {"FINISHED"}
    assert oanim.ops.mesh.shape_smoothing_set(shape=str(tall), value=str(smoothing)) == {"FINISHED"}
    at = {i: k for k, i in enumerate(layer.shape_ids)}
    layer.set_shape_style(at[low], line=(0.0, 0.0, 1.0, 1.0), line_width=0.02, has_outline=True)
    layer.set_shape_style(at[tall], line=(1.0, 0.0, 0.0, 1.0), line_width=0.2, has_outline=True, use_parent_line=False)
    width, height = oanim.data.document.width, oanim.data.document.height
    line = [r for p in paths(render("rounded.svg")) if p.get("fill") == "#ff0000" for r in rings(p)]
    out = []
    for y in [-0.04 + 0.02 * i for i in range(24)]:
        down = height / 2 * (1 - y)
        out.append(min(a[0] + (b[0] - a[0]) * (down - a[1]) / (b[1] - a[1]) for ring in line
                       for a, b in zip(ring, ring[1:] + ring[:1]) if (a[1] < down) != (b[1] < down)))
    return [(x - width / 2) / (height / 2) for x in out]


for smoothing in (0.01, 0.05):
    side = side_of_rounded(smoothing)
    assert max(side) < -0.49, ("a strip off the line's side", smoothing, side)


# --- A line bent by a Cage Deform's Envelope, drawn by its edges, can't be ended at a mask's edge: End Lines at Edge
# masks it, Cuts Fills leaves it whole.
def bent_line_masked(**mask):
    """The masks a bent circle's line is in, by its own mask and its groups'."""
    oanim.ops.wm.read_homefile(confirmed="1")
    square("Cutter", -0.5, 0.5, hidden=True)
    oanim.ops.layer.new()
    art = layers.active
    art.name = "Art"
    art.add_primitive("CIRCLE", [(-0.9, -0.3), (0.9, 0.8)], fill=True)
    art.set_shape_style(0, has_outline=True, line=(0.0, 0.0, 1.0, 1.0), line_width=0.08)
    oanim.ops.layer.new()
    cage = layers.active
    cage.name = "Cage"
    cage.add_curve([(-1.2, -0.9), (1.2, -0.9), (1.2, 0.9), (-1.2, 0.9)], closed=True, fill=False)
    cage.visible = cage.render_visible = False
    layers.active = art
    assert oanim.ops.object.modifier_add(type="CAGE_DEFORM") == {"FINISHED"}
    art.modifier_set(0, layer="Cage", shape=cage.shapes[0][0])
    art.modifier_set(0, cage_method="ENVELOPE")
    doc.frame_current = 10
    cage.set_point(2, (1.0, 0.6))
    layers.active = art
    assert oanim.ops.mask.add(sources="Cutter", **mask) == {"FINISHED"}
    root = render("bent.svg")
    found = []

    def walk(e, masks):
        masks = masks + ([e.get("mask")] if e.get("mask") else [])
        if e.tag == SVG + "path" and e.get("fill") == "#0000ff":
            found.append(masks)
        if e.tag != SVG + "mask":
            for child in e:
                walk(child, masks)
    walk(root, [])
    doc.frame_current = 0
    assert len(found) == 1, found
    return found[0]


for mask in ({}, {"end_lines": "1"}, {"end_lines": "1", "cuts": "LINES"}, {"cuts": "LINES"}):
    assert len(bent_line_masked(**mask)) == 1, ("a bent line isn't masked", mask)
assert not bent_line_masked(cuts="FILLS"), "a mask that cuts only fills cuts a bent line"

# --- A masking line's stretch at Opacity 0 (its points') masks nothing, as it is drawn; at any more the whole line does.
for opacity, across in ((1.0, True), (0.02, True), (0.0, False)):
    oanim.ops.wm.read_homefile(confirmed="1")
    line = layers.active
    line.name = "Line"
    line.add_curve([(-1.2, 0.0), (-0.4, 0.1), (0.4, 0.1), (1.2, 0.0)], closed=False)
    line.set_shape_style(0, line=(0.0, 0.0, 0.0, 1.0), line_width=0.2)
    oanim.ops.mesh.select_none()
    line.select_points([1, 2])
    oanim.ops.mesh.points_mean_set(what="OPACITY", value=opacity)
    oanim.ops.mesh.select_none()
    line.visible = False
    square("Art", -0.9, 0.9)
    assert oanim.ops.mask.add(sources="Line") == {"FINISHED"}
    root = render("faint.svg")
    spans = [(min(x for x, _ in r), max(x for x, _ in r))
             for m in root.iter(SVG + "mask") for p in m.iter(SVG + "path") for r in rings(p)]
    spans = [(lo, hi) for lo, hi in spans if lo >= 0]  # (The page under them lies past its edges.)
    middle = doc.width / 2
    assert spans and any(lo < middle for lo, _ in spans) and any(hi > middle for _, hi in spans), spans
    assert any(lo < middle - 20 and hi > middle + 20 for lo, hi in spans) == across, ("a faint mask", opacity, spans)

# --- The fill reaches the middle of a sub shape's own line (Use Parent Line off) whatever its width, wherever the parent's
# line is placed.
for align, sign in (("INSIDE", -1), ("MIDDLE", 0), ("OUTSIDE", 1)):
    for width, own in ((0.1, 0.02), (0.02, 0.1), (0.1, 0.1)):
        oanim.ops.wm.read_homefile(confirmed="1")
        doc = oanim.data.document
        art = layers.active
        art.add_primitive("BOX", [(-0.8, -0.7), (0.8, 0.1)], fill=True)
        parent = art.shape_ids[0]
        art.add_primitive("BOX", [(-0.4, -0.2), (0.4, 0.6)], fill=True)
        child = next(i for i in art.shape_ids if i != parent)
        oanim.ops.mesh.select_all()
        oanim.ops.mesh.peak()
        assert oanim.ops.mesh.shape_parent_set(shape=child, parent=parent) == {"FINISHED"}
        ids = list(art.shape_ids)
        art.set_shape_style(ids.index(parent), fill=(0.0, 1.0, 0.0, 1.0), has_outline=True,
                            line=(0.0, 0.0, 1.0, 1.0), line_width=width, line_align=align)
        art.set_shape_style(ids.index(child), use_parent_line=False, has_outline=True, line=(1.0, 0.0, 0.0, 1.0),
                            line_width=own)
        root, unit = render("beside.svg"), doc.height / 2
        tops = {}
        for p in paths(root):
            ys = [float(v) for v in re.findall(r"-?[0-9.]+", p.get("d"))[1::2]]
            tops[p.get("fill")] = 1.0 - min(ys) / unit
        wanted = 0.6 + sign * own / 2
        assert abs(tops["#00ff00"] - wanted) < 0.003, ("the fill's edge beside a sub shape's line", align, width, own, tops)
        assert abs(tops["#ff0000"] - wanted - own / 2) < 0.003, ("the sub shape's line", align, width, own, tops)

# --- An Inside line narrowing into its shape's sharp corners stays in the shape, no splinters past its edge, where it ends
# flat too: straight up to a sub shape's own line, far from the corners.
oanim.ops.wm.read_homefile(confirmed="1")
wedge = layers.active
wedge.add_curve([(-1.4, 0.0), (0.6, 0.25), (0.6, -0.25)], closed=True, fill=True)
parent = wedge.shape_ids[0]
wedge.add_primitive("CIRCLE", [(0.4, -0.2), (0.9, 0.2)], fill=True)
child = next(i for i in wedge.shape_ids if i != parent)
oanim.ops.mesh.select_none()
wedge.select_points([0, 1, 2])
oanim.ops.mesh.peak()
assert oanim.ops.mesh.shape_parent_set(shape=child, parent=parent) == {"FINISHED"}
ids = list(wedge.shape_ids)
wedge.set_shape_style(ids.index(parent), line=(0.0, 0.0, 1.0, 1.0), has_outline=True, line_width=0.4, line_align="INSIDE")
wedge.set_shape_style(ids.index(child), line=(1.0, 0.0, 0.0, 1.0), has_outline=True, line_width=0.02, use_parent_line=False)
root, unit = render("wedge.svg"), oanim.data.document.height / 2
tall = max(abs(1.0 - y / unit) for p in paths(root) if p.get("fill") == "#0000ff" for r in rings(p) for _, y in r)
assert 0.2 < tall < 0.255, ("an Inside line reaches out of its shape's corners", tall)


def pictures(root):
    """The pictures in a file, as (width, height, rows of straight RGBA bytes)."""
    out = []
    for image in root.iter(SVG + "image"):
        data = base64.b64decode(image.get("{http://www.w3.org/1999/xlink}href").split(",", 1)[1])
        at, packed = 8, b""
        while at < len(data):
            size, kind = struct.unpack(">I4s", data[at:at + 8])
            body = data[at + 8:at + 8 + size]
            if kind == b"IHDR":
                width, height, depth, colour = struct.unpack(">IIBB", body[:10])
                assert (depth, colour) == (8, 6), (depth, colour)
            packed += body if kind == b"IDAT" else b""
            at += size + 12
        raw, rows, stride = zlib.decompress(packed), [], width * 4
        was = bytes(stride)
        for y in range(height):
            how, row = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
            for i in range(stride) if how else ():
                a, b, c = row[i - 4] if i > 3 else 0, was[i], was[i - 4] if i > 3 else 0
                near = min((abs(b - c), 0, a), (abs(a - c), 1, b), (abs(a + b - 2 * c), 2, c))[2]
                row[i] = (row[i] + (a, b, (a + b) // 2, near)[how - 1]) & 255
            rows.append(bytes(row))
            was = rows[-1]
        out.append((width, height, rows))
    return out


# --- A plain line that its points' own opacity fades is a picture too: a path is one opacity all along.
oanim.ops.wm.read_homefile(confirmed="1")
layers.active.add_curve([(-0.7, 0.0), (0.0, 0.0), (0.7, 0.0)], closed=False)
layers.active.set_shape_style(0, line=(0.4, 0.0, 0.0, 1.0), line_width=0.08)
assert not pictures(render("solid.svg")), "nothing fades it"
oanim.ops.mesh.select_none()
layers.active.select_points([1])
assert oanim.ops.mesh.points_mean_set(what="OPACITY", value="0.2") == {"FINISHED"}
((width, height, rows),) = pictures(render("faded.svg"))
along = [rows[height // 2][int(width * t) * 4 + 3] for t in (0.05, 0.25, 0.5, 0.75, 0.95)]
# (0.2 is 51; the stamps to each side, a little stronger, lie over it.)
assert 45 < along[2] < 80 and along[0] > 200 and along[4] > 200 and along[2] < along[1] < along[0], along

# --- One faded so, painted as a picture, ends flat where a sub shape's own line goes on, as its outline does.
painted = beside_sub_line(fade=True, line_width=0.2)
assert any(0.52 < x < 0.6 and 0.35 < y < 0.45 for x, y in painted), "the line up to its end"
past = [(x, y) for x, y in painted if x > 0.52 and -0.235 < y < 0.335]
assert not past, ("a round end sticks out past where the lines meet", len(past), past[:4])


# --- A textured line masks by its stamps where they are at least half solid, as it does drawn, not by a solid line as
# wide: a picture in the mask, there or not there, however see-through the line; a plain line's is its outline.
def masked_by(preset, see=1.0):
    """What a line drawn with a brush masks by: the pictures in the file and its message."""
    oanim.ops.wm.read_homefile(confirmed="1")
    source = layers.active
    source.name = "Line"
    assert oanim.ops.draw.preset_load(name=preset) == {"FINISHED"}
    source.add_curve([(-0.9, -0.3), (0.0, 0.4), (0.9, -0.3)], closed=False)
    source.set_shape_style(0, line=(0.0, 0.6, 0.0, see), line_width=0.3)
    source.visible = False
    oanim.ops.layer.new()
    layers.active.add_primitive("BOX", [(-1.3, -0.8), (1.3, 0.8)], fill=True)
    layers.active.set_shape_style(0, has_outline=False, fill=(1.0, 0.0, 0.0, 1.0))
    assert oanim.ops.mask.add(sources="Line", shape="STROKES_ONLY") == {"FINISHED"}
    root = render("masked.svg")
    masks = [m for m in root.iter(SVG + "mask")]
    assert masks and sum(len(list(m.iter(SVG + "image"))) for m in masks) == len(list(root.iter(SVG + "image"))), preset
    return pictures(root)


assert masked_by("Ink") == [], "a plain line masks by its outline"
textured = masked_by("Graphite Pencil")
assert len(textured) == 1, ("a textured line's stamps, painted", len(textured))
((width, height, rows),) = textured
inked = [row[x * 4:x * 4 + 4] for row in rows for x in range(width) if row[x * 4 + 3]]
assert set(inked) == {bytes((255, 255, 255, 255))}, sorted(set(inked))[:5]
# (The line is 0.3 wide and about 2.3 long; solid, it masked by all of that.)
share = len(inked) / (0.3 * 2.3 * (oanim.data.document.height / 2) ** 2)
assert 0.02 < share < 0.6, ("of a solid line as wide", share)
assert masked_by("Graphite Pencil", see=0.4) == textured, "a see-through line masks as a solid one does"


def across(root, inside):
    """How far down the lines in a file reach at its middle, those in its masks or those outside them."""
    masked = {id(p) for m in root.iter(SVG + "mask") for p in m.iter(SVG + "path")}
    ys = [y for p in root.iter(SVG + "path") if (id(p) in masked) == inside for r in rings(p) for x, y in r
          if abs(x - oanim.data.document.width / 2) < 40]
    return max(ys) - min(ys)


# A plain line as wide as it is drawn: a brush's pressure and tapers can make that narrower than its Width.
masked_by("Pencil")
as_mask = across(render("masked.svg"), True)
layers.active.visible = False
source = next(l for l in layers if l.name == "Line")
source.visible = True
as_drawn = across(render("drawn.svg"), False)
assert abs(as_mask - as_drawn) < 1.5 < 0.3 * oanim.data.document.height / 2 - as_drawn, (as_mask, as_drawn)

print("render svg OK")

# --- A brushed line's picture is painted as the line is drawn: its flow building up, its paper, its water edge.
def ink(**settings):
    """The opacity (0-255) down the middle columns of the picture of a straight 60 pixel line, drawn with Ink."""
    oanim.ops.wm.read_homefile(confirmed="1")
    px = 2.0 / oanim.data.document.height
    assert oanim.ops.draw.preset_load(name="Ink") == {"FINISHED"}
    oanim.wm.set_draw(line_width=60 * px)
    for name, value in dict(stabilizeWindow=0, **settings).items():
        assert oanim.ops.brush.setting_set(setting=name, value=str(value), target="TOOL") == {"FINISHED"}, name
    samples = ";".join("%r,0.0,0.5,%r" % ((-300 + 8 * i) * px, 0.012 * i) for i in range(76))
    assert oanim.ops.draw.stroke(samples=samples, pixel=px) == {"FINISHED"}
    ((width, height, rows),) = pictures(render("ink.svg"))
    return [[rows[y][x * 4 + 3] for y in range(height)] for x in range(width // 2 - 20, width // 2 + 20)]


light = ink(flow=0.3)
middle = [column[len(column) // 2] for column in light]
assert 40 < min(middle) and max(middle) < 130, ("as much ink as its flow lays", min(middle), max(middle))
paper = [a for column in ink(grain=1, grainName="Pencil Paper", grainDepth=1.0) for a in column[8:-8]]
assert max(paper) < 200 and max(paper) > min(paper) + 15, ("its paper shows", min(paper), max(paper))
edged = ink(waterEdge=1, waterEdgeDarkness=1.0, waterEdgeOpacity=1.0, flow=0.5)
assert all(max(column) > column[len(column) // 2] + 15 for column in edged), "darker along its edges"
