"""A plain Round line drawn by its solid outline in place of its stamps (Envelope Deform's edges, Curve Deform's and Cage
Deform's Envelope methods alike, and SVG export) is as wide as its stamps are seen. The Round tip's anti-aliasing fades
its edge in from inside the stamps (Medium: half seen 5/8 of 2.5 of the document's pixels in, the brush shader's
traced_tip), so the line looks that much narrower each side than its width; the outline once had the full width, and a
line looked thicker as soon as an Envelope was on it, bent or not (2026-12-03: 25 pixels against 16 at zoom 1600).

Run with:  OpenAnimate --background --python tests/test_round_line_seen_width.py
(a window also checks the render: the line as wide with the modifier on as off)
"""

import pathlib
import tempfile
import xml.etree.ElementTree as ET

import oanim
from oanim import _oanim

ops = oanim.ops
layers = oanim.data.layers
WIDTH = 0.02


def doc_pixel():
    return 2.0 / oanim.data.document.height


def seen(width, aa):
    """How wide a Round line of `width` looks with Anti-aliasing `aa` pixels: as wide as it is, its edge's fade centred
    on its edge."""
    return width


def new_layer(name):
    ops.layer.new()
    layer = layers.active
    layer.name = name
    return layer


def scene(kind, width=WIDTH, aa=None):
    """A straight Round line along y 0 under an Envelope (Curve Deform's, or Cage Deform's round a loop), on frame 1
    with nothing keyed: not bent at all."""
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    oanim.data.document.frame_current = 0
    if kind == "CURVE_DEFORM":
        env = new_layer("Env")
        env.add_curve([(-0.8, 0.3), (0.0, 0.35), (0.8, 0.3)], fill=False)
    else:
        env = new_layer("Env")
        env.add_curve([(-0.9, -0.4), (0.9, -0.4), (0.9, 0.4), (-0.9, 0.4)], closed=True, fill=False)
    art = new_layer("Art")
    ops.draw.preset_load(name="Ink")
    art.add_curve([(-0.6, 0.0), (0.0, 0.0), (0.6, 0.0)], fill=False)
    art.set_shape_style(0, line_width=width, line=(0.0, 0.0, 0.0, 1.0))
    style = art.shape_style(0)
    assert style["brush"] == "Round (built-in)", style
    if aa is not None:
        ops.mesh.select_all()
        assert ops.brush.setting_set(setting="anti_alias", value=str(aa)) == {"FINISHED"}
    assert ops.object.modifier_add(type=kind) == {"FINISHED"}
    settings = dict(layer="Env", shape=env.shapes[0][0], precision=0.0)
    if kind == "CURVE_DEFORM":
        settings["curve_method"] = "ENVELOPE"
    else:
        settings["cage_method"] = "ENVELOPE"
    art.modifier_set(0, **settings)
    oanim.data.document.frame_current = 1
    return art


def thickness(rings, x):
    """How far apart the rings' edges are across x (layer space): the line's width there."""
    ys = []
    for ring in rings:
        for k in range(len(ring)):
            (x0, y0), (x1, y1) = ring[k], ring[(k + 1) % len(ring)]
            if (x0 <= x) != (x1 <= x):
                ys.append(y0 + (x - x0) / (x1 - x0) * (y1 - y0))
    assert ys, "no edges across x %g" % x
    return max(ys) - min(ys)


# --- Envelope edges: Curve Deform's and Cage Deform's -------------------------------------------------------------
for kind in ("CURVE_DEFORM", "CAGE_DEFORM"):
    for width, aa in ((WIDTH, None), (WIDTH, 3.5), (WIDTH, 0), (WIDTH, 5.0), (0.003, None)):
        art = scene(kind, width, aa)
        rings = art.evaluated_line_edges(0, render=True)
        assert rings, (kind, "the line is drawn by its edges")
        want = seen(width, 1.0 if aa is None else aa)
        for x in (-0.3, 0.0, 0.3):
            got = thickness(rings, x)
            assert abs(got - want) < 0.02 * width, (kind, width, aa, "edges as wide as the stamps are seen", x, got,
                                                    want, width)

# --- SVG export ---------------------------------------------------------------------------------------------------
art = scene("CURVE_DEFORM")
art.modifier_set(0, show_viewport=False, show_render=False)
path = pathlib.Path(tempfile.mkdtemp(prefix="oanim_round_seen_")) / "line.svg"
assert ops.export.svg(filepath=str(path)) == {"FINISHED"}
SVG = "{http://www.w3.org/2000/svg}"
outlines = [p for p in ET.parse(path).getroot().iter(SVG + "path") if p.get("fill") == "#000000"]
assert outlines, "the line's outline"
doc = oanim.data.document
places = []
for p in outlines:
    nums = [float(v) for v in p.get("d").replace("M", " ").replace("L", " ").replace("Z", " ").split()]
    ring = list(zip(nums[0::2], nums[1::2]))
    # The line's, along the frame's middle (not Env's, above it).
    if all(abs(y - doc.height / 2) < 0.05 * doc.height for _, y in ring):
        places.append(ring)
px = doc.height / 2  # the frame is 2 units tall
got = thickness(places, doc.width / 2) / px
assert abs(got - seen(WIDTH, 2)) < 0.02 * WIDTH, ("the SVG's outline as wide as the stamps are seen", got,
                                                   seen(WIDTH, 2), WIDTH)

# --- In a window: the render as wide with the Envelope on as off --------------------------------------------------
W = 400


def drawn_width(zoom):
    """The line's width in the render, pixels: its coverage summed down a column across it."""
    pixels, _ = _oanim.render_kept(W, W, zoom, 0.0, 0.0, fresh=True)
    return sum(pixels[(row * W + W // 2) * 4 + 3] for row in range(W)) / 255.0


if _oanim.render_kept(8, 8, 100.0, 0.0, 0.0) is None:
    print("test_round_line_seen_width: render skipped (no GL in a background run)")
else:
    for kind, aa in (("CURVE_DEFORM", None), ("CAGE_DEFORM", None), ("CURVE_DEFORM", 5.0)):
        art = scene(kind, aa=aa)
        for zoom in (800.0, 1600.0):
            art.modifier_set(0, show_viewport=True, show_render=True)
            on = drawn_width(zoom)
            art.modifier_set(0, show_viewport=False, show_render=False)
            off = drawn_width(zoom)
            assert abs(on - off) < max(1.0, 0.06 * off), (kind, zoom, "as wide with the Envelope on", on, off)
print("test_round_line_seen_width passed")
