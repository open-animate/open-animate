"""Export SVG and Export PDF say what a vector file can't hold: raster layers, gradient layers and blend modes.

Run with:  OpenAnimate --background --python tests/test_export_left_out.py
"""
import math
import os
import re
import tempfile

import oanim

L, ops = oanim.data.layers, oanim.ops


def said(folder):
    """What both exports report, less the file's name."""
    out = []
    for kind in ("svg", "pdf"):
        assert getattr(ops.export, kind)(filepath=os.path.join(folder, "a." + kind)) == {"FINISHED"}
        out.append(str(oanim.wm.banner_report()))
    return out


with tempfile.TemporaryDirectory() as folder:
    # Nothing is said of a drawing it holds whole
    ops.wm.read_homefile(confirmed="1")
    L.active.add_primitive("BOX", [(0, 0), (0.5, 0.5)], fill=True)
    box = L.active
    assert all("Left out" not in s and "Blend" not in s for s in said(folder)), said(folder)
    ops.layer.new_raster()
    raster = L.active
    ops.layer.new_raster()
    ops.layer.new_gradient()
    box.blend_mode = "MULTIPLY"
    for s in said(folder):
        assert "Left out: 2 raster layers, 1 gradient layer. Blend modes are drawn as Normal" in s, s
    # Hidden ones aren't missed.
    raster.visible = False
    box.blend_mode = "NORMAL"
    for s in said(folder):
        assert s.count("Left out: 1 raster layer, 1 gradient layer") == 1 and "Blend" not in s, s

    # A line's own blend mode is Normal there too.
    ops.wm.read_homefile(confirmed="1")
    L.active.add_curve([(-0.5, 0), (0.5, 0.2)], closed=False)
    ops.mesh.select_all()
    assert ops.brush.setting_set(setting="blend", value="2") == {"FINISHED"}
    assert all("Blend modes are drawn as Normal" in s for s in said(folder)), said(folder)

    # A Shape Mask is in the file; an Alpha Mask isn't.
    ops.wm.read_homefile(confirmed="1")
    L.active.add_primitive("BOX", [(0, 0), (0.5, 0.5)], fill=True)
    mask = L.active.name
    ops.layer.new()
    L.active.add_primitive("BOX", [(0.2, 0.2), (0.8, 0.8)], fill=True)
    assert ops.mask.add(sources=mask, kind="SHAPE", mode="ADD") == {"FINISHED"}
    assert all("Left out" not in s for s in said(folder)), said(folder)
    assert ops.mask.add(sources=mask, kind="ALPHA", mode="ADD") == {"FINISHED"}
    for s in said(folder):
        assert "Left out: 1 layer's Alpha Masks" in s, s

    # An Inside line narrowed into a thin shape's ends doesn't bulge past the shape in the file.
    ops.wm.read_homefile(confirmed="1")
    layer = L.active
    layer.add_primitive("CIRCLE", [(-0.075, -0.4), (0.075, 0.4)], fill=True)
    layer.set_shape_style(0, has_outline=True, line_width=0.08, line_align="INSIDE", line=(1.0, 0.0, 0.0, 1.0))
    said(folder)
    svg = open(os.path.join(folder, "a.svg")).read()
    width, height = (float(v) for v in re.search(r'viewBox="0 0 ([\d.]+) ([\d.]+)"', svg).groups())
    lines = [d for d in re.findall(r' d="([^"]+)"', svg) if "C" not in d and len(d) > 2000]
    assert lines, "the line's outline"
    past = 0.0
    for d in lines:
        for x, y in re.findall(r"(-?[\d.]+)[ ,](-?[\d.]+)", d):
            u, v = (float(x) - width / 2) / (height / 2), (float(y) - height / 2) / (height / 2)
            past = max(past, math.hypot(u / 0.075, v / 0.4))
    assert past < 1.05, ("past the shape", past)

print("ok")
