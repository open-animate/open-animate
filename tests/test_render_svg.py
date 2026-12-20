"""Render as SVG: the current frame through the camera as vectors. Fills are Bezier paths in their colours, lines
filled outlines, masks SVG masks the art refers to, a see-through layer a group with an opacity; the file is
well-formed and sized as the document.

Run with:  OpenAnimate --background --python tests/test_render_svg.py
"""

import pathlib
import tempfile
import xml.etree.ElementTree as ET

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

print("render svg OK")
