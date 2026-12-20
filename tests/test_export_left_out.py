"""Export SVG and Export PDF say what a vector file can't hold: raster layers, gradient layers and blend modes.

Run with:  OpenAnimate --background --python tests/test_export_left_out.py
"""
import os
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

print("ok")
