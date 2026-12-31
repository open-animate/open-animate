"""Shape Masks and Alpha Masks (LayerMask::kind), Line: Under, and a group's Grow.

A Shape Mask is what every mask card was: a stencil of the masking layers' shapes, between vector layers only. An
Alpha Mask uses its masking layers' alpha as they are drawn (opacity, soft edges, raster pixels), applied after every
Shape Mask: a raster or media layer takes Alpha Masks only, and masks only in them. Cards keep their kinds apart in
the list (Shape Masks above), Convert To moves one to its kind's place and drops what only a Shape Mask has (Line, Extend, Cut), Copy and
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
# Moved to the Alpha Masks' place (the bottom): Mask With and Grow kept, what only a Shape Mask has dropped.
assert kinds(art) == ["ALPHA", "ALPHA"]
converted = art.masks[1]
assert converted["steps"][0]["layers"] == ["head"]
assert converted["grow"] == 3 and converted["shape"] == "FILLS_ONLY" and converted["line"] == "MIDDLE", converted
assert converted["cuts"] == "ALL" and not converted["end_lines"], converted
assert ops.mask.convert(index=1, kind="ALPHA") == {"CANCELLED"}
assert ops.mask.convert(index=1) == {"FINISHED"}
assert kinds(art) == ["SHAPE", "ALPHA"] and art.masks[0]["steps"][0]["layers"] == ["head"]
# (Its Fills end where they did as an Alpha Mask.)
assert art.masks[0]["shape"] == "FILLS_ONLY" and art.masks[0]["line"] == "INSIDE", art.masks[0]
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

    # A Shape Mask by a see-through line: the whole of its line masks, however faint, as with a solid one (and as a
    # see-through fill's or layer's shape does).
    counts = {}
    for how in ("line", "points", "fill", "layer"):
        for alpha in (1.0, 0.7, 0.51, 0.3, 0.04) + ((0.0,) if how != "points" else ()):
            assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
            by = square("by", -1.5, 1.5, hidden=True, color=(0.1, 0.5, 0.1, alpha if how == "fill" else 1.0),
                        line=((0.1, 0.5, 0.1, alpha if how == "line" else 1.0), 0.8) if how in ("line", "points") else None)
            if how in ("line", "points"):
                by.set_shape_style(0, has_fill=False)
            if how == "points":
                # (Faded by its points' own Opacity.)
                layers.active = by
                ops.mesh.select_all()
                assert ops.mesh.points_mean_set(what="OPACITY", value=str(alpha)) == {"FINISHED"} or alpha == 1.0
            elif how == "layer":
                by.opacity = alpha
            layers.active = square("art", -3.0, 3.0)
            assert ops.mask.add(sources="by", mode="SUBTRACT") == {"FINISHED"}
            for name, more in (("viewport", {}), ("solid", {"solid": True}), ("render", {"final": True})):
                pixels, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, touch=True, **more)
                shows = [pixels[i] > 200 and pixels[i + 1] < 60 for i in range(0, len(pixels), 4)]
                want = counts.setdefault((how, name), shows)
                off = sum(1 for a, b in zip(shows, want) if a != b)
                # (Its edge may round a pixel here and there the other way.)
                assert off <= 12 and 0 < sum(shows) < len(shows), (how, alpha, name, off, "pixels masked otherwise")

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

    # A line bent by a Cage Deform's Envelope, drawn by its edges: a line to masks (Cuts Fills leaves it whole, Cuts
    # Lines cuts it alone), though there is nothing of it to end, so End Lines at Edge cuts it too.
    def bent(cards):
        assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
        for name, x0, x1 in (("left", -4.0, 0.0), ("right", 0.0, 4.0)):
            ops.layer.new()
            layers.active.name = name
            layers.active.add_curve([(x0, -4), (x1, -4), (x1, 4), (x0, 4)], closed=True, fill=True)
            ops.mesh.select_all()
            ops.mesh.peak()
            layers.active.visible = False
        art = square("bent art", -1.5, 1.5, color=(1.0, 0.0, 0.0, 1.0), line=((0.0, 1.0, 0.0, 1.0), 0.4))
        ops.layer.new()
        cage = layers.active
        cage.name = "cage"
        cage.add_curve([(-2, -2), (2, -2), (2, 2), (-2, 2)], closed=True, fill=False)
        cage.visible = cage.render_visible = False
        layers.active = art
        assert ops.object.modifier_add(type="CAGE_DEFORM") == {"FINISHED"}
        art.modifier_set(0, layer="cage", shape=cage.shapes[0][0])
        art.modifier_set(0, cage_method="ENVELOPE")
        oanim.data.document.frame_current = 10
        cage.set_point(2, (1.9, 1.8))
        layers.active = art
        for more in cards:
            assert ops.mask.add(**more) == {"FINISHED"}

    def shows(**how):
        """Whether the line and the fill show on the left and on the right."""
        pixels, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, touch=True, **how)
        n = {}
        for i in range(0, len(pixels), 4):
            red, green, blue, alpha = pixels[i:i + 4]
            if alpha > 200 and max(red, green) > 200 and min(red, green) < 60 and blue < 60:
                key = ("line" if green > red else "fill", "left" if i // 4 % W < W // 2 else "right")
                n[key] = n.get(key, 0) + 1
        return {k for k, v in n.items() if v > 20}

    EVERY = {("line", "left"), ("line", "right"), ("fill", "left"), ("fill", "right")}
    END = {"end_lines": "1"}
    for cards, gone in (
            ([dict(sources="left")], {("line", "right"), ("fill", "right")}),
            ([dict(sources="left", cuts="FILLS")], {("fill", "right")}),
            ([dict(sources="left", cuts="LINES")], {("line", "right")}),
            ([dict(sources="left", **END)], {("line", "right"), ("fill", "right")}),
            ([dict(sources="left", cuts="LINES", **END)], {("line", "right")}),
            ([dict(sources="right", cuts="FILLS"), dict(sources="left", **END)],
             {("line", "right"), ("fill", "right"), ("fill", "left")})):
        bent(cards)
        for gpu_geometry in (True, False):
            oanim.wm.set_shading("gpu_geometry", gpu_geometry)
            for how in ({}, {"solid": True}, {"final": True}):
                found = shows(**how)
                assert found == EVERY - gone, ("a bent line under a mask", cards, gpu_geometry, how, found)
        oanim.wm.set_shading("gpu_geometry", True)
        oanim.data.document.frame_current = 0

    # Grow goes round a sharp corner, no farther there than anywhere, and so does a shrink round a sharp notch.
    def narrow(grow, notch):
        """A narrow wedge's (or, notch, a box's with a wedge cut in from above) mask over a big box, grown."""
        assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
        wedge = [(-0.5, -2.0), (0.0, 1.0), (0.5, -2.0)]
        if notch:
            wedge = [(-3.0, 3.0), (-0.5, 3.0), (0.0, 0.0), (0.5, 3.0), (3.0, 3.0), (3.0, -3.0), (-3.0, -3.0)]
        shape = layers.active
        shape.name = "wedge"
        shape.add_curve(wedge, closed=True, fill=True)
        ops.mesh.select_all()
        ops.mesh.peak()
        shape.set_shape_style(0, has_outline=False)
        shape.visible = False
        square("art", -3.9, 3.9)
        assert ops.mask.add(sources="wedge", grow=str(grow)) == {"FINISHED"}

    def column(**how):
        """The rows (document y) that show straight above the middle, the lowest and the highest."""
        pixels, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, touch=True, **how)
        ys = [(H / 2 - py) / ZOOM for py in range(H) if pixels[(py * W + W // 2) * 4 + 3] > 128]
        return min(ys), max(ys)

    # (How far 10 is here comes from the wedge's flat foot.)
    narrow(10, False)
    for how in ({}, {"solid": True}):
        grown_foot, grown_tip = column(**how)
        by = -2.0 - grown_foot
        assert by > 0.3, grown_foot
        assert abs((grown_tip - 1.0) - by) < 0.12, ("Grow makes a spike of a corner", how, grown_tip - 1.0, by)
    narrow(-10, True)
    for how in ({}, {"solid": True}):
        low, high = column(**how)
        assert abs(low + 3.0 - by) < 0.12, (how, low, by)
        assert abs(-high - by) < 0.12, ("a shrink makes a spike of a notch", how, high, by)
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
