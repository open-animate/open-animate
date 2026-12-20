"""Shape Masks and Alpha Masks (LayerMask::kind), Line: Under, and a group's Grow.

A Shape Mask is what every mask card was: a stencil of the masking layers' shapes, between vector layers only. An
Alpha Mask uses its masking layers' alpha as they are drawn (opacity, soft edges, raster pixels), applied after every
Shape Mask: a raster or media layer takes Alpha Masks only, and masks only in them. Cards keep their kinds apart in
the list (Shape Masks above), Convert To moves one to its kind's place and drops what only shapes have, Copy and
Paste carry one to another layer, and the kind and Line are saved with the file.

The pixel checks need GL: background runs only say they were skipped there. Run it in a window (a private copy, over
remote control) for them:
    OpenAnimate --python tests/test_mask_kinds.py
"""

import json
import pathlib
import tempfile
import zipfile

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops = oanim.ops
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_mask_kinds_"))
W = H = 160
ZOOM = 20.0  # pixels a document unit: the view is 8 units across, centred on 0


def find(name):
    return next(l for l in layers.all() if l.name == name)


def square(name, x0, x1, hidden=False, color=(1.0, 0.0, 0.0, 1.0), opacity=1.0, line=None):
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
    l.visible = not hidden
    l.opacity = opacity
    return l


def scene():
    """art (red, -3..3) on top; soft (-1..1, half opacity, hidden) and head (-2..2, hidden) to mask it with."""
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    square("head", -2.0, 2.0, hidden=True)
    square("soft", -1.0, 1.0, hidden=True, opacity=0.5)
    art = square("art", -3.0, 3.0)
    layers.active = art
    return art


def kinds(layer):
    return [m["kind"] for m in layer.masks]


# --- Adding: kind=, places, refusals -----------------------------------------------------------------------------
art = scene()
assert ops.mask.add(sources="soft", mode="ADD", kind="ALPHA") == {"FINISHED"}
assert ops.mask.add(sources="head", mode="ADD") == {"FINISHED"}
# A Shape Mask goes after the last Shape Mask: above the Alpha Mask added first.
assert kinds(art) == ["SHAPE", "ALPHA"], kinds(art)
assert art.masks[1]["steps"][0]["layers"] == ["soft"]
assert ops.mask.add(empty="1", kind="ALPHA") == {"FINISHED"}
assert ops.mask.add(empty="1", kind="SHAPE") == {"FINISHED"}
assert kinds(art) == ["SHAPE", "SHAPE", "ALPHA", "ALPHA"], kinds(art)
assert ops.mask.add(empty="1", kind="SOFT") == {"CANCELLED"}
# Moves stay within a kind.
assert ops.mask.move(index=1, to=2) == {"CANCELLED"}
assert ops.mask.move(index=3, to=2) == {"FINISHED"}
assert art.masks[3]["steps"][0]["layers"] == ["soft"], art.masks
assert ops.mask.move(index=0, to=1) == {"FINISHED"}
assert kinds(art) == ["SHAPE", "SHAPE", "ALPHA", "ALPHA"]

# The summary: the Alpha Masks after the Shape Masks, "then", faded by their alpha.
summary = art.mask_summary
assert "then everything" not in summary and "faded by its alpha" in summary, summary
assert summary.index("inside head") < summary.index("faded by its alpha"), summary

# A raster layer takes Alpha Masks only, and masks only in them.
ops.layer.new_raster()
paint = layers.active
paint.name = "paint"
assert ops.mask.add(sources="soft", mode="ADD") == {"FINISHED"}
assert kinds(paint) == ["ALPHA"], kinds(paint)
assert ops.mask.add(sources="soft", mode="ADD", kind="SHAPE") == {"CANCELLED"}
assert ops.mask.add(empty="1", kind="SHAPE") == {"CANCELLED"}
assert kinds(paint) == ["ALPHA"]
layers.active = art
assert ops.mask.add(sources="paint", mode="ADD", kind="SHAPE") == {"CANCELLED"}
before = len(art.masks)
assert ops.mask.add(sources="paint", mode="SUBTRACT") == {"FINISHED"}
assert len(art.masks) == before + 1 and art.masks[-1]["kind"] == "ALPHA", art.masks[-1]
# Nor can a Shape Mask's area be given a raster layer, or a step added naming one.
assert art.masks[1]["steps"][0]["layers"] == ["head"]  # (the empty one moved above it)
assert ops.mask.set(index=1, step=0, sources="paint") == {"CANCELLED"}
assert ops.mask.add(card=1, sources="paint", mode="ADD") == {"CANCELLED"}
assert art.masks[1]["steps"][0]["layers"] == ["head"]

# --- Convert To ------------------------------------------------------------------------------------------------
art = scene()
assert ops.mask.add(sources="head", mode="ADD", grow="3", fills_only="1", line="UNDER", cuts="LINES",
                    end_lines="1") == {"FINISHED"}
assert ops.mask.add(sources="soft", mode="SUBTRACT", kind="ALPHA") == {"FINISHED"}
assert art.masks[0]["line"] == "UNDER" and art.masks[0]["under"], art.masks[0]
assert ops.mask.convert(index=0, kind="ALPHA") == {"FINISHED"}
# Moved to the Alpha Masks' place (the bottom), what only shapes have dropped.
assert kinds(art) == ["ALPHA", "ALPHA"]
converted = art.masks[1]
assert converted["steps"][0]["layers"] == ["head"]
assert converted["grow"] == 0 and converted["shape"] == "AS_DRAWN" and converted["line"] == "MIDDLE", converted
assert converted["cuts"] == "ALL" and not converted["end_lines"], converted
assert ops.mask.convert(index=1, kind="ALPHA") == {"CANCELLED"}
assert ops.mask.convert(index=1) == {"FINISHED"}
assert kinds(art) == ["SHAPE", "ALPHA"] and art.masks[0]["steps"][0]["layers"] == ["head"]
ops.ed.undo()
assert kinds(art) == ["ALPHA", "ALPHA"]
# An Alpha Mask naming a raster layer stays one.
ops.layer.new_raster()
layers.active.name = "paint"
layers.active = art
assert ops.mask.add(sources="paint", mode="ADD") == {"FINISHED"}
assert ops.mask.convert(index=2, kind="SHAPE") == {"CANCELLED"}

# --- Line: Under, three ways ------------------------------------------------------------------------------------
art = scene()
assert ops.mask.add(sources="head", mode="ADD", fills_only="1") == {"FINISHED"}
for line, inside, under in (("INSIDE", True, False), ("UNDER", False, True), ("MIDDLE", False, False)):
    assert ops.mask.set(index=0, line=line) == {"FINISHED"}
    step = art.masks[0]["steps"][0]
    assert (step["line"], step["inside_stroke"], step["under"]) == (line, inside, under), step
assert ops.mask.set(index=0, line="ABOVE") == {"CANCELLED"}
assert ops.mask.set(index=0, line="UNDER") == {"FINISHED"}
assert ops.mask.set(index=0, inside_stroke="1") == {"FINISHED"}
assert art.masks[0]["line"] == "INSIDE"
assert ops.mask.set(index=0, line="UNDER") == {"FINISHED"}
assert "under its line" in art.mask_summary, art.mask_summary

# --- Copy and Paste ---------------------------------------------------------------------------------------------
art = scene()
assert ops.mask.add(sources="soft", mode="ADD", kind="ALPHA") == {"FINISHED"}
assert ops.mask.add(sources="head|soft", mode="ADD") == {"FINISHED"}
assert ops.mask.paste() == {"CANCELLED"}  # nothing copied yet
assert ops.mask.copy(index=0) == {"FINISHED"}
layers.active = find("head")
assert ops.mask.paste() == {"FINISHED"}
# Pasted in its kind's place, the layer pasted on left out of it.
assert kinds(find("head")) == ["SHAPE"] and find("head").masks[0]["steps"][0]["layers"] == ["soft"]
ops.layer.new_raster()
assert ops.mask.paste() == {"CANCELLED"}
layers.active = art
assert ops.mask.copy(index=1) == {"FINISHED"}
raster = next(l for l in layers.all() if l.type == "RASTER")
layers.active = raster
assert ops.mask.paste() == {"FINISHED"} and kinds(raster) == ["ALPHA"]

# --- Saved and read back; files from before the kinds -----------------------------------------------------------
art = scene()
assert ops.mask.add(sources="head", mode="ADD", fills_only="1", line="UNDER") == {"FINISHED"}
assert ops.mask.add(sources="soft", mode="SUBTRACT", invert="1", kind="ALPHA") == {"FINISHED"}
path = folder / "kinds.oanim"
assert ops.wm.save_as_mainfile(filepath=str(path)) == {"FINISHED"}
saved = json.loads(zipfile.ZipFile(path).read("document.json"))
saved_layers = saved["layers"] if "layers" in saved else saved["document"]["layers"]
art_json = next(l for l in saved_layers if l["name"] == "art")
assert "kind" not in art_json["masks"][0] and art_json["masks"][1]["kind"] == "ALPHA", art_json["masks"]
assert art_json["masks"][0]["steps"][0]["under"] is True
assert ops.wm.open_mainfile(filepath=str(path)) == {"FINISHED"}
art = find("art")
assert kinds(art) == ["SHAPE", "ALPHA"] and art.masks[0]["line"] == "UNDER"
assert art.masks[1]["steps"][0]["verb"] == "INTERSECT", art.masks[1]["steps"][0]
# A file whose Alpha Mask came first (written by hand or an older build) opens with its Shape Masks above.
art_json["masks"].reverse()
swapped = folder / "kinds_swapped.oanim"
with zipfile.ZipFile(path) as zin, zipfile.ZipFile(swapped, "w") as zout:
    for item in zin.infolist():
        zout.writestr(item, json.dumps(saved) if item.filename == "document.json" else zin.read(item.filename))
assert ops.wm.open_mainfile(filepath=str(swapped)) == {"FINISHED"}
assert kinds(find("art")) == ["SHAPE", "ALPHA"], kinds(find("art"))
assert find("art").masks[0]["line"] == "UNDER", find("art").masks[0]

# --- A group's Grow ----------------------------------------------------------------------------------------------
art = scene()
assert ops.mask.add(empty="1") == {"FINISHED"}
assert ops.mask.group(index=0, verb="ADD") == {"FINISHED"}
assert ops.mask.add(card=0, group=0, sources="head", mode="ADD") == {"FINISHED"}
assert ops.mask.set(index=0, step=0, grow="4") == {"FINISHED"}
assert art.masks[0]["steps"][0]["grow"] == 4.0
# As it paints, the group's Grow goes into its layers: an Add area grows by it, a Subtract area shrinks by it.
assert ops.mask.add(card=0, group=0, sources="soft", mode="SUBTRACT") == {"FINISHED"}
grows = {}
def rows_grow(rows):
    for r in rows:
        for name in r["layers"]:
            grows[name] = r["grow"]
        rows_grow(r["children"])
assert ops.mask.set(index=0, start="NOTHING") == {"FINISHED"}
rows_grow(_oanim.layer_mask_rows(art._id)[0])
assert grows == {"head": 4.0, "soft": -4.0}, grows

# --- Pixels (GL only) --------------------------------------------------------------------------------------------
def shown_at(x, y):
    """How much shows at (x, y) (document space), 0 to 1: the render's alpha there (it has no page under it)."""
    pixels, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True)
    px, py = int(W / 2 + x * ZOOM), int(H / 2 - y * ZOOM)  # rows top first
    return pixels[(py * W + px) * 4 + 3] / 255.0


if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
    print("test_mask_kinds: pixel checks skipped (no GL in a background run)")
else:
    def near(value, want, what):
        assert abs(value - want) < 0.06, (what, value, want)

    # Show Inside a half-faded layer: half the art inside it, none outside; Subtract the other way round; Intersect.
    for verb, start, inside, outside in (("ADD", "NOTHING", 0.5, 0.0), ("REMOVE", "EVERYTHING", 0.5, 1.0),
                                         ("INTERSECT", "EVERYTHING", 0.5, 0.0)):
        art = scene()
        assert ops.mask.add(empty="1", kind="ALPHA", start=start) == {"FINISHED"}
        assert ops.mask.add(card=0, sources="soft", verb=verb) == {"FINISHED"}
        near(shown_at(0.0, 0.0), inside, (verb, "inside"))
        near(shown_at(2.5, 2.5), outside, (verb, "outside"))
    # Shape Masks first, then the Alpha Masks: inside head (a stencil), less half inside soft.
    art = scene()
    assert ops.mask.add(sources="head", mode="ADD") == {"FINISHED"}
    assert ops.mask.add(sources="soft", mode="SUBTRACT", kind="ALPHA") == {"FINISHED"}
    near(shown_at(0.0, 0.0), 0.5, "inside soft")
    near(shown_at(1.5, 1.5), 1.0, "inside head")
    near(shown_at(2.5, 2.5), 0.0, "outside head")
    # Off, it masks nothing.
    assert ops.mask.set(index=1, enabled="0") == {"FINISHED"}
    near(shown_at(0.0, 0.0), 1.0, "Alpha Mask off")

    # A raster layer faded by an Alpha Mask.
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    square("soft", -1.0, 1.0, hidden=True, opacity=0.5)
    ops.layer.new_raster()
    paint = layers.active
    _oanim.layer_raster_fill(paint._id, -4000, -4000, 4000, 4000, 1.0, 0.0, 0.0, 1.0)
    near(shown_at(0.0, 0.0), 1.0, "raster unmasked")
    assert ops.mask.add(sources="soft", mode="ADD") == {"FINISHED"}
    near(shown_at(0.0, 0.0), 0.5, "raster inside soft")
    near(shown_at(2.5, 2.5), 0.0, "raster outside soft")

    # Line: Under: a brown mouth masked inside a head with a thick black line; Middle covers the line's inner half
    # with the mouth, Under draws the head's line again over it.
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    square("head", -2.0, 2.0, color=(1.0, 1.0, 1.0, 1.0), line=((0.0, 0.0, 0.0, 1.0), 0.4))
    mouth = square("mouth", -1.0, 3.0, color=(0.6, 0.4, 0.1, 1.0))
    assert ops.mask.add(sources="head", mode="ADD", fills_only="1") == {"FINISHED"}
    inner_half = (1.0, 1.92)  # inside the line's middle, under its inner half

    def dark(x, y):
        pixels, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True)
        px, py = int(W / 2 + x * ZOOM), int(H / 2 - y * ZOOM)  # rows top first
        r, g, b, a = pixels[(py * W + px) * 4:(py * W + px) * 4 + 4]
        return a > 200 and max(r, g, b) < 40

    assert not dark(*inner_half), "Middle: the mouth covers the line's inner half"
    assert ops.mask.set(index=0, line="UNDER") == {"FINISHED"}
    assert dark(*inner_half), "Under: the head's line drawn over the mouth"
    assert not dark(1.0, 1.0), "Under: the mouth still shows inside"
    assert not dark(1.0, 2.6), "Under: nothing outside the head"
    # The head hidden, Under is Middle (no line to draw again).
    find("head").visible = False
    assert not dark(*inner_half), "Under with the head hidden"
    print("Mask kinds pixel tests passed")

# --- Duplicate (a masking layer's right-click menu, Shift D over its row): a copy just above each, picked -----------
ROW = lambda step, child=-1: (step << 8) | (child + 1)
art = scene()
assert ops.mask.add(sources="head", mode="ADD") == {"FINISHED"}
assert ops.mask.add(card="0", sources="soft", verb="REMOVE") == {"FINISHED"}
assert ops.mask.set(index="0", step="1", grow="2", shape="FILLS_ONLY", line="UNDER") == {"FINISHED"}
assert ops.mask.areas_duplicate(index="0", rows=str(ROW(1))) == {"FINISHED"}
steps = art.masks[0]["steps"]
assert [(s["verb"], s["layers"]) for s in steps] == [("ADD", ["head"]), ("REMOVE", ["soft"]), ("REMOVE", ["soft"])], steps
assert steps[2]["grow"] == 2.0 and steps[2]["line"] == "UNDER", steps[2]
assert _oanim.mask_area_rows() == [ROW(2)], _oanim.mask_area_rows()
names, at = oanim.wm.undo_history()
assert names[at] == "Duplicate Masking Area", (names, at)
# Two at once, the lower first in the list: each copy lands above its own.
assert ops.mask.areas_duplicate(index="0", rows="%d|%d" % (ROW(0), ROW(2))) == {"FINISHED"}
assert [s["layers"] for s in art.masks[0]["steps"]] == [["head"], ["head"], ["soft"], ["soft"], ["soft"]]
assert _oanim.mask_area_rows() == [ROW(1), ROW(4)], _oanim.mask_area_rows()
# In a group: the copy stays in it, the group's other layers as they were.
assert ops.mask.areas_group(index="0", rows="%d|%d" % (ROW(3), ROW(4))) == {"FINISHED"}
group = art.masks[0]["steps"][3]
assert group["group"] and len(group["children"]) == 2, group
assert ops.mask.areas_duplicate(index="0", rows=str(ROW(3, 0))) == {"FINISHED"}
assert len(art.masks[0]["steps"][3]["children"]) == 3 and len(art.masks[0]["steps"]) == 4
assert _oanim.mask_area_rows() == [ROW(3, 1)], _oanim.mask_area_rows()
# A whole group copies with what's in it.
assert ops.mask.areas_duplicate(index="0", rows=str(ROW(3))) == {"FINISHED"}
assert len(art.masks[0]["steps"]) == 5 and len(art.masks[0]["steps"][4]["children"]) == 3
# Rows past the end, or none, change nothing.
before = art.masks
assert ops.mask.areas_duplicate(index="0", rows=str(ROW(9))) == {"CANCELLED"}
assert ops.mask.areas_duplicate(index="0", rows=str(ROW(3, 7))) == {"CANCELLED"}
assert ops.mask.areas_duplicate(index="5", rows=str(ROW(0))) == {"CANCELLED"}
assert art.masks == before
ops.ed.undo()
assert len(art.masks[0]["steps"]) == 4

print("Mask kinds tests passed")
