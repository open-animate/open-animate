"""Clip to Layers: a pattern shown on several layers, each piece drawn in the place of the layer it is on.

A mask with Follow Draw Order on draws its layer in pieces, one straight after each masking layer and only on it, so a
piece goes behind whatever that layer is behind. Clip to Layers makes such a mask of the picked layers, under their lines.

The pixel checks need GL: background runs only say they were skipped there. Run it in a window (a private copy):
    OpenAnimate --python tests/test_clip_to_layers.py
"""

import pathlib
import re
import tempfile

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops, wm = oanim.ops, oanim.wm
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_clip_layers_"))
W = H = 200
ZOOM = 20.0  # pixels a document unit
RED, GREEN, BLUE = (1.0, 0.0, 0.0, 1.0), (0.0, 1.0, 0.0, 1.0), (0.0, 0.0, 1.0, 1.0)
BLACK = (0.0, 0.0, 0.0, 1.0)


def find(name):
    return next(l for l in layers.all() if l.name == name)


def square(name, x0, x1, color, line=None):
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
    return l


def pick(*names):
    """The layers picked, the last one active."""
    for l in layers.all():
        l.select = False
    for name in names[:-1]:
        find(name).select = True
    layers.active = find(names[-1])


def scene(line=None):
    """Bottom first: far, head over its corner, near over head's corner, pattern over them all."""
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    for l in list(layers.all()):
        l.visible = False
    square("far", -3.0, 0.0, BLUE, line)
    square("head", -1.0, 2.0, GREEN)
    square("near", 1.0, 3.5, BLUE, line)
    square("pattern", -4.0, 4.0, RED)
    pick("pattern")
    # (An operator, so what was set from Python is in an undo step.)
    assert ops.mask.clip_to_below(layer="pattern", set="1") == {"FINISHED"}
    assert ops.mask.clip_to_below(layer="pattern", set="0") == {"FINISHED"}


def clip(*onto):
    assert ops.mask.clip_to_layers(layer="pattern", sources="|".join(onto)) == {"FINISHED"}


def steps():
    """What is drawn, bottom first: a layer's name, a piece as pattern@far, what is left in its own place pattern@*."""
    names = {l._id: l.name for l in layers.all()}
    out = []
    for layer, pieces in _oanim.draw_order_steps():
        name = names[layer]
        for _of, onto, rest in pieces:
            name += "@" + ("*" if rest else "+".join(names[i] for i in onto))
        out.append(name)
    return out


def refused(call, **args):
    before = [dict(m) for m in find("pattern").masks]
    assert call(**args) == {"CANCELLED"}, args
    assert [dict(m) for m in find("pattern").masks] == before, "refused, it changes nothing"


# --- What it makes ---------------------------------------------------------------------------------------------------
scene()
assert steps() == ["far", "head", "near", "pattern"], steps()
clip("near", "far")
masks = find("pattern").masks
assert len(masks) == 1 and masks[0]["follow_order"], masks
assert [s["layers"] for s in masks[0]["steps"]] == [["far"], ["near"]], "the lowest first"
assert all(s["fills_only"] and s["under"] for s in masks[0]["steps"]), masks[0]["steps"]
assert _oanim.mask_area_rows() == [], "its list has no rows to pick"
assert steps() == ["far", "pattern@far", "head", "near", "pattern@near"], steps()
# One undo step.
ops.ed.undo()
assert find("pattern").masks == [] and steps() == ["far", "head", "near", "pattern"], steps()
ops.ed.redo()
assert steps() == ["far", "pattern@far", "head", "near", "pattern@near"], steps()
# More layers join the same mask; ones there already change nothing.
clip("head")
assert len(find("pattern").masks) == 1 and len(find("pattern").masks[0]["steps"]) == 3
assert steps() == ["far", "pattern@far", "head", "pattern@head", "near", "pattern@near"], steps()
refused(ops.mask.clip_to_layers, layer="pattern", sources="head")
# None named (what else is picked doesn't count), only itself, or a layer that isn't there: refused.
pick("near", "far", "pattern")
refused(ops.mask.clip_to_layers, layer="pattern")
refused(ops.mask.clip_to_layers, layer="pattern", sources="pattern")
refused(ops.mask.clip_to_layers, layer="pattern", sources="far|nowhere")

# --- The eyedropper: the first layer clicked, nothing picked before; then + adds more, masked with as the last is ----------
scene()
assert ops.mask.pick(layer="pattern", clip="1") == {"FINISHED"}
assert find("pattern").masks == [], "nothing until a layer is clicked"
assert oanim.wm.layer_eyedropper_pick(find("far")) is True
masks = find("pattern").masks
assert len(masks) == 1 and masks[0]["follow_order"] and [s["layers"] for s in masks[0]["steps"]] == [["far"]], masks
assert steps() == ["far", "pattern@far", "head", "near"], steps()
assert ops.mask.pick(layer="pattern", index="0", verb="ADD") == {"FINISHED"}
assert oanim.wm.layer_eyedropper_pick(find("near")) is True
added = find("pattern").masks[0]["steps"][1]
assert added["layers"] == ["near"] and added["fills_only"] and added["under"] and not added["hidden_masks"], added
assert steps() == ["far", "pattern@far", "head", "near", "pattern@near"], steps()
# (Over the line: the next one is too, added either way; a setting given counts.)
assert ops.mask.areas_set(layer="pattern", index="0", rows="0|256", shape="AS_DRAWN") == {"FINISHED"}
assert ops.mask.pick(layer="pattern", clip="1") == {"FINISHED"}
assert oanim.wm.layer_eyedropper_pick(find("head")) is True
added = find("pattern").masks[0]["steps"][2]
assert added["layers"] == ["head"] and added["shape"] == "AS_DRAWN" and not added["hidden_masks"], added
# Shift held: it stays out, each layer clicked going into the same mask; the one clicked without Shift is the last.
scene()
assert ops.mask.pick(layer="pattern", clip="1") == {"FINISHED"}
assert oanim.wm.layer_eyedropper_pick(find("far"), shift=True) is True
assert oanim.wm.layer_eyedropper_pick(find("head"), shift=True) is True
assert oanim.wm.layer_eyedropper_pick(find("near")) is True
assert oanim.wm.layer_eyedropper_pick(find("far")) is False, "put away"
masks = find("pattern").masks
assert len(masks) == 1 and [s["layers"] for s in masks[0]["steps"]] == [["far"], ["head"], ["near"]], masks
# Itself clicked: nothing.
scene()
assert ops.mask.pick(layer="pattern", clip="1") == {"FINISHED"}
oanim.wm.layer_eyedropper_pick(find("pattern"))
assert find("pattern").masks == [], find("pattern").masks
# A mask that doesn't follow Draw Order gets plain areas, as before.
scene()
assert ops.mask.add(layer="pattern", sources="far", shape="FILLS_ONLY") == {"FINISHED"}
assert ops.mask.add(layer="pattern", card="0", sources="near", verb="ADD") == {"FINISHED"}
assert find("pattern").masks[0]["steps"][1]["shape"] == "AS_DRAWN", find("pattern").masks

# --- The switch: off, all of it in its own place ------------------------------------------------------------------------
scene()
clip("far", "near")
assert ops.mask.set(layer="pattern", index="0", follow_order="0") == {"FINISHED"}
assert steps() == ["far", "head", "near", "pattern"] and not find("pattern").masks[0]["follow_order"], steps()
assert ops.mask.set(layer="pattern", index="0", follow_order="1") == {"FINISHED"}
assert steps() == ["far", "pattern@far", "head", "near", "pattern@near"], steps()
# Kept in the file.
path = str(folder / "clip.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
assert steps() == ["far", "pattern@far", "head", "near", "pattern@near"], steps()
# Its eye shut, the mask is off and so are the pieces.
assert ops.mask.set(layer="pattern", index="0", enabled="0") == {"FINISHED"}
assert steps() == ["far", "head", "near", "pattern"], steps()
# A mask that starts from everything is on no layer in particular.
scene()
assert ops.mask.add(sources="far", mode="SUBTRACT") == {"FINISHED"}
refused(ops.mask.set, layer="pattern", index="0", follow_order="1")
assert steps() == ["far", "head", "near", "pattern"], steps()
# Ticked on a second mask, it goes from the first.
scene()
clip("far", "near")
assert ops.mask.add(sources="head", mode="ADD") == {"FINISHED"}
assert ops.mask.set(layer="pattern", index="1", follow_order="1") == {"FINISHED"}
assert [m["follow_order"] for m in find("pattern").masks] == [False, True]
assert steps() == ["far", "head", "pattern@head", "near"], steps()

# --- Line: over the layers' lines or under them, one setting for them all -------------------------------------------------
def lines():
    return [(s["fills_only"], s["under"]) for s in find("pattern").masks[0]["steps"]]


UNDER, OVER = (True, True), (False, False)
scene()
refused(ops.mask.clip_to_layers, layer="pattern", line="OVER")
clip("far", "near")
assert lines() == [UNDER, UNDER], lines()
assert ops.mask.clip_to_layers(layer="pattern", line="OVER") == {"FINISHED"}
assert lines() == [OVER, OVER], lines()
refused(ops.mask.clip_to_layers, layer="pattern", line="OVER")
refused(ops.mask.clip_to_layers, layer="pattern", line="MIDDLE")
clip("head")
assert lines() == [OVER] * 3, "the next one as the others"
ops.ed.undo()
ops.ed.undo()
assert lines() == [UNDER, UNDER], "one undo step each"
assert ops.mask.clip_to_layers(layer="pattern", sources="head", line="OVER") == {"FINISHED"}
assert lines() == [OVER] * 3, "given with a layer, it is all of theirs"
# Its eye shut, the next layer still joins it.
assert ops.mask.remove(layer="pattern", index="0", step="2") == {"FINISHED"}
assert ops.mask.set(layer="pattern", index="0", enabled="0") == {"FINISHED"}
clip("head")
assert len(find("pattern").masks) == 1 and len(lines()) == 3, find("pattern").masks

# --- Into a Clip to Layers and back ------------------------------------------------------------------------------------
scene()
assert ops.mask.add(layer="pattern", sources="far", mode="ADD", shape="FILLS_ONLY", line="MIDDLE", grow="3") == {"FINISHED"}
assert ops.mask.add(layer="pattern", card="0", sources="near", verb="ADD") == {"FINISHED"}
assert ops.mask.add(layer="pattern", card="0", sources="head", verb="REMOVE") == {"FINISHED"}
assert ops.mask.set(layer="pattern", index="0", cuts="FILLS") == {"FINISHED"}
assert ops.mask.set(layer="pattern", index="0", follow_order="1") == {"FINISHED"}
card = find("pattern").masks[0]
assert card["follow_order"] and card["cuts"] == "ALL" and [s["layers"] for s in card["steps"]] == [["far"], ["near"]], card
assert lines() == [UNDER, UNDER] and all(s["grow"] == 0.0 and not s["hidden_masks"] for s in card["steps"]), card
assert ops.mask.set(layer="pattern", index="0", follow_order="0") == {"FINISHED"}
assert lines() == [UNDER, UNDER] and not find("pattern").masks[0]["follow_order"], "back, it keeps its layers"
# A layer has one: a copy is a mask, and so is one pasted beside it.
scene()
clip("far")
assert ops.mask.duplicate(layer="pattern", index="0") == {"FINISHED"}
assert ops.mask.copy(layer="pattern", index="0") == {"FINISHED"}
assert ops.mask.paste(layer="pattern") == {"FINISHED"}
assert [m["follow_order"] for m in find("pattern").masks] == [True, False, False], find("pattern").masks
# A raster layer has no shapes: the clip then takes every layer as it is drawn, over the lines, till that one is out.
scene()
clip("far")
assert ops.layer.new_raster() == {"FINISHED"}
layers.active.name = "paint"
clip("paint")
card = find("pattern").masks[0]
assert len(find("pattern").masks) == 1 and card["kind"] == "ALPHA" and card["follow_order"], find("pattern").masks
assert lines() == [OVER, OVER], lines()
refused(ops.mask.clip_to_layers, layer="pattern", line="UNDER")
assert ops.mask.remove(layer="pattern", index="0", step="1") == {"FINISHED"}
assert ops.mask.clip_to_layers(layer="pattern", line="UNDER") == {"FINISHED"}
assert find("pattern").masks[0]["kind"] == "SHAPE" and lines() == [UNDER], find("pattern").masks

# --- With Draw Order --------------------------------------------------------------------------------------------------
scene()
clip("far", "near")
assert ops.layer.draw_order_set(layer="near", mode="BEHIND", target="head") == {"FINISHED"}
assert steps() == ["far", "pattern@far", "near", "pattern@near", "head"], steps()

# --- Groups: everything in one, a layer put in later too, the pattern itself never ------------------------------------
scene()
pick("near", "far")
assert ops.layer.group() == {"FINISHED"}
layers.active.name = "pair"
clip("pair")
assert sorted(s for s in steps() if "@" in s) == ["pattern@far", "pattern@near"], steps()
assert steps().index("pattern@far") == steps().index("far") + 1, steps()
assert steps().index("pattern@near") == steps().index("near") + 1, steps()
pick("near")
square("bow", 0.0, 1.0, BLUE)
assert "pattern@bow" in steps(), steps()
# A faded group is drawn as one picture, its pieces in it.
find("pair").opacity = 0.5
assert steps().index("pattern@far") == steps().index("far") + 1 and "pattern" not in steps(), steps()
find("pair").opacity = 1.0
# The pattern in the very group it is clipped to.
scene()
pick("pattern", "far", "near")
assert ops.layer.group() == {"FINISHED"}
layers.active.name = "all"
clip("all")
assert "pattern" not in steps() and sorted(s for s in steps() if "@" in s) == ["pattern@far", "pattern@near"], steps()

# --- Hidden: the piece goes with its layer -----------------------------------------------------------------------------
scene()
clip("far", "near")
find("near").visible = False
assert steps() == ["far", "pattern@far", "head"], steps()
find("near").visible = True
find("pattern").visible = False
assert steps() == ["far", "head", "near"], steps()
# A mask made to work while its layer is hidden: what is on that one stays in the pattern's own place.
find("pattern").visible = True
find("near").visible = False
assert ops.mask.set(layer="pattern", index="0", step="1", hidden_masks="1") == {"FINISHED"}
assert steps() == ["far", "pattern@far", "head", "pattern@*"], steps()

# --- Two patterns, one on the other ------------------------------------------------------------------------------------
scene()
square("dots", -4.0, 4.0, BLACK)
assert ops.mask.clip_to_layers(layer="dots", sources="pattern") == {"FINISHED"}
clip("far", "near")
got = steps()
assert got.index("far") < got.index("pattern@far") < got.index("head"), got
assert sum(s.startswith("dots") for s in got) == 2 and "dots" not in got, got
# Each on the other: drawn, and no endless loop.
assert ops.mask.clip_to_layers(layer="pattern", sources="dots") == {"FINISHED"}
assert len(steps()) < 40, steps()

# --- Several masking layers at once --------------------------------------------------------------------------------------
scene()
clip("far", "near", "head")
assert ops.mask.areas_set(layer="pattern", index="0", rows="0|256", shape="AS_DRAWN") == {"FINISHED"}
assert [s["fills_only"] for s in find("pattern").masks[0]["steps"]] == [False, False, True]
ops.ed.undo()
assert [s["fills_only"] for s in find("pattern").masks[0]["steps"]] == [True] * 3, "one undo step"
assert ops.mask.areas_set(layer="pattern", index="0", rows="0|256|512", line="INSIDE") == {"FINISHED"}
assert [s["inside_stroke"] for s in find("pattern").masks[0]["steps"]] == [True] * 3
# Line only where it means something: rows with Fills.
assert ops.mask.areas_set(layer="pattern", index="0", rows="0", shape="STROKES_ONLY") == {"FINISHED"}
assert ops.mask.areas_set(layer="pattern", index="0", rows="0|256", line="UNDER") == {"FINISHED"}
assert [s["under"] for s in find("pattern").masks[0]["steps"]] == [False, True, False]
refused(ops.mask.areas_set, layer="pattern", index="0", rows="0", line="MIDDLE")
refused(ops.mask.areas_set, layer="pattern", index="0", rows="0|256", shape="ROUND")
refused(ops.mask.areas_set, layer="pattern", index="0", rows="0|256")

# --- Clicking finds the piece where it shows -------------------------------------------------------------------------------
scene()
clip("far", "near")


def top(x, y):
    return [l.name for l in oanim.layers_at((x, y))]


assert top(-2.0, -2.0)[0] == "pattern", top(-2.0, -2.0)
assert top(-0.5, -0.5)[0] == "head", ("head is over far's piece", top(-0.5, -0.5))
assert top(1.5, 1.5)[0] == "pattern", ("near is over head", top(1.5, 1.5))
assert "pattern" not in top(0.5, 0.5), top(0.5, 0.5)
assert top(-2.0, -2.0).count("pattern") == 1

# --- SVG: the pieces in the same order, each with a mask of its own -----------------------------------------------------
svg_path = str(folder / "clip.svg")
assert ops.export.svg(filepath=svg_path) == {"FINISHED"}
svg = pathlib.Path(svg_path).read_text(encoding="utf-8").lower()
body = svg[svg.rfind("</defs>"):] if "</defs>" in svg else svg
reds = [i for i in range(len(body)) if body.startswith("#ff0000", i)]
greens = [i for i in range(len(body)) if body.startswith("#00ff00", i)]
assert len(reds) == 2 and len(greens) == 1 and reds[0] < greens[0] < reds[1], (len(reds), len(greens), body[:2000])
# (Each red's mask, the nearest one named before it, lets one layer's square through, not both.)
used = [re.findall(r'mask="url\(#([^)]+)\)"', body[:at])[-1] for at in reds]
within = [re.findall(r'mask="url\(#([^)]+)\)"', re.search(r'<mask id="%s".*?</mask>' % name, svg, re.S).group(0)) for name in used]
assert [len(w) for w in within] == [1, 1] and within[0] != within[1], (used, within)

# A line that ends where its mask does, running from one of the layers into the other: both its pieces are of the one line, which
# ends at the layers' outer edges.
scene()
find("head").visible = find("pattern").visible = False
find("near").location_x = find("near").location_y = -1.5
square("line", -4.0, 4.0, RED)
layers.active = line = find("line")
assert ops.mesh.select_all() == {"FINISHED"} and ops.mesh.delete() == {"FINISHED"}
line.add_curve([(-4.0, -4.0), (4.0, 4.0)])
line.set_shape_style(0, line=RED, line_width=0.6, has_fill=False)
assert ops.mask.clip_to_layers(layer="line", sources="far|near") == {"FINISHED"}
assert ops.mask.set(layer="line", index="0", end_lines="1") == {"FINISHED"}
assert ops.export.svg(filepath=svg_path) == {"FINISHED"}
svg = pathlib.Path(svg_path).read_text(encoding="utf-8")
unit = oanim.data.document.height / 2
ends = []
for d in re.findall(r'<path d="([^"]*)"[^>]*#ff0000', svg, re.I):
    xs = [(float(x) - oanim.data.document.width / 2) / unit for x in re.findall(r"(-?[0-9.]+) -?[0-9.]+", d)]
    ends.append((min(xs), max(xs)))
assert len(ends) == 2 and all(-3.4 < a < -2.6 and 1.6 < b < 2.4 for a, b in ends), ends

# --- Pixels (GL only) -----------------------------------------------------------------------------------------------------
if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
    print("test_clip_to_layers: pixel checks skipped (no GL in a background run)")
else:
    def pixel(x, y):
        pixels, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, touch=True)
        px, py = int(W / 2 + x * ZOOM), int(H / 2 - y * ZOOM)
        return tuple(v / 255.0 for v in pixels[(py * W + px) * 4:(py * W + px) * 4 + 4])

    def near(x, y, want, what):
        got = pixel(x, y)
        assert all(abs(a - b) < 0.04 for a, b in zip(got, want)), (what, (x, y), got, want)

    def kept(x, y):
        """The same from a renderer that keeps its images between renders."""
        pixels, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=False, touch=True)
        px, py = int(W / 2 + x * ZOOM), int(H / 2 - y * ZOOM)
        return tuple(v / 255.0 for v in pixels[(py * W + px) * 4:(py * W + px) * 4 + 4])

    CLEAR = (0.0, 0.0, 0.0, 0.0)
    for kind in ("SHAPE", "ALPHA"):
        scene()
        assert ops.mask.clip_to_layers(layer="pattern", sources="far|near", kind=kind) == {"FINISHED"}
        near(-2.0, -2.0, RED, kind + ": on far")
        near(-0.5, -0.5, GREEN, kind + ": far's piece is behind head")
        near(1.5, 1.5, RED, kind + ": near's is over it")
        near(3.0, 3.0, RED, kind + ": on near")
        near(0.5, 0.5, GREEN, kind + ": none on head")
        near(-3.5, -3.5, CLEAR, kind + ": none off the layers")
        # In the pattern's own place, over head too.
        assert ops.mask.set(layer="pattern", index="0", follow_order="0") == {"FINISHED"}
        near(-0.5, -0.5, RED, kind + ": all of it over head")
        assert ops.mask.set(layer="pattern", index="0", follow_order="1") == {"FINISHED"}
        assert ops.layer.draw_order_set(layer="near", mode="BEHIND", target="head") == {"FINISHED"}
        near(1.5, 1.5, GREEN, kind + ": near behind head, its piece with it")
        near(3.0, 3.0, RED, kind + ": and still on near")

    # Drawn again as things change, from the images kept: the same.
    scene()
    clip("far", "near")
    assert all(abs(a - b) < 0.04 for a, b in zip(kept(1.5, 1.5), RED))
    assert ops.layer.draw_order_set(layer="near", mode="BEHIND", target="head") == {"FINISHED"}
    assert all(abs(a - b) < 0.04 for a, b in zip(kept(1.5, 1.5), GREEN)), kept(1.5, 1.5)
    assert ops.mask.set(layer="pattern", index="0", follow_order="0") == {"FINISHED"}
    assert all(abs(a - b) < 0.04 for a, b in zip(kept(1.5, 1.5), RED)), kept(1.5, 1.5)

    # Half faded: a piece as faint as its own layer, once.
    scene()
    clip("far", "near")
    find("pattern").opacity = 0.5
    near(-2.0, -2.0, (0.5, 0.0, 0.5, 1.0), "half red over blue")
    near(-0.5, -0.5, GREEN, "head whole over it")

    # Its line under far's: black over the pattern, all of it.
    scene(line=(BLACK, 0.4))
    clip("far", "near")
    near(-2.9, -2.0, BLACK, "the line's inner half stays")
    near(-3.1, -2.0, BLACK, "its outer half too")
    near(-2.0, -2.0, RED, "the pattern inside it")
    # Over the line.
    assert ops.mask.clip_to_layers(layer="pattern", line="OVER") == {"FINISHED"}
    near(-2.9, -2.0, RED, "Over covers the inner half")
    near(-3.1, -2.0, RED, "and the outer")

    # A faded group holding what it is on: once, faded with it.
    scene()
    pick("near", "far")
    assert ops.layer.group() == {"FINISHED"}
    layers.active.name = "pair"
    clip("pair")
    find("pair").opacity = 0.5
    near(3.0, 3.0, (0.5, 0.0, 0.0, 0.5), "its piece in the group's picture")
    print("test_clip_to_layers: pixels ok")

    # --- The Masking tab draws its card, its lines over, under and mixed, as a mask and with no layers left --------------
    import json
    import subprocess
    import sys
    import time

    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools" / "remote"))
    import oa_remote

    session, start = folder / "private.json", folder / "start.py"
    start.write_text("import json, os, _oanim\nport = _oanim.remote_start(0)\n"
                     "json.dump({'pid': os.getpid(), 'port': port, 'token': _oanim.remote_token()}, open(%r, 'w'))\n"
                     % str(session))
    env = oa_remote.private_env(LOCALAPPDATA=str(folder / "appdata"))
    pathlib.Path(env["LOCALAPPDATA"]).mkdir()
    proc = subprocess.Popen([sys.executable, "--python", str(start)], env=env, cwd=str(folder),
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(120):
            if session.exists() and session.stat().st_size > 0:
                break
            assert proc.poll() is None, "the private copy closed"
            time.sleep(0.5)
        time.sleep(1.0)
        for code in ("oanim.ops.wm.open_mainfile(filepath=%r, confirmed='1')\n"
                     "oanim.data.layers.active = next(l for l in oanim.data.layers.all() if l.name == 'pattern')\n"
                     "_oanim.properties_tab(6)" % path,
                     "oanim.ops.mask.set(layer='pattern', index='0', enabled='1', follow_order='0')",
                     "oanim.ops.mask.set(layer='pattern', index='0', follow_order='1')",
                     "oanim.ops.mask.remove(layer='pattern')\n"
                     "oanim.ops.mask.clip_to_layers(layer='pattern', sources='far|near')",
                     "oanim.ops.mask.clip_to_layers(layer='pattern', line='OVER')",
                     "oanim.ops.mask.areas_set(layer='pattern', index='0', rows='0', shape='FILLS_ONLY', line='UNDER')",
                     "oanim.ops.mask.remove(layer='pattern', index='0', step='1')",
                     "oanim.ops.mask.set(layer='pattern', index='0', start='EVERYTHING')"):
            oa_remote.run(str(session), "import oanim\nfrom oanim import _oanim\n" + code)
            time.sleep(0.4)
            assert proc.poll() is None, ("it closed while drawing the tab", code)
    finally:
        proc.kill()
    print("test_clip_to_layers: panel ok")

print("test_clip_to_layers: ok")
