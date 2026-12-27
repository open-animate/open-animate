"""A file opened after another shows its own layers alone (scene_renderer.cc's last_drawn_).

Files made from a new document give their layers the same ids. A drawing, then a file with a gradient under that id, then the
first file again: its drawing was taken for still there, so the gradient stayed on the canvas around the others.

Needs GL: background runs only build the files. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_opened_after_gradient.py
"""

import os
import tempfile

import oanim
from oanim import _oanim

ops, layers = oanim.ops, oanim.data.layers
FIN = {"FINISHED"}
W, H, ZOOM = 800, 600, 200.0


def box(x, color):
    ops.layer.select_none()
    assert ops.layer.new() == FIN
    assert layers.active.add_primitive("BOX", [(x, -0.4), (x + 0.4, 0.1)], fill=True)
    layers.active.set_shape_style(0, fill=color, has_outline=False)
    ops.mesh.select_none()


def made(folder, kind):
    """A file of three layers, the second of them a box, a gradient or painted."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    ops.layer.select_none()
    if kind == "gradient":
        assert ops.layer.new_gradient() == FIN
    elif kind == "raster":
        assert ops.layer.new_raster() == FIN
        _oanim.layer_raster_fill(layers.active.id, -200, -200, 200, 200, 0.0, 0.6, 0.0, 1.0)
    else:
        box(-0.6, (0.9, 0.2, 0.1, 1.0))
    box(-0.1, (0.1, 0.3, 0.9, 1.0))
    path = os.path.join(folder, kind + ".oanim")
    assert ops.wm.save_copy(filepath=path) == FIN
    return path, [l.id for l in layers.all()]


def opened(path):
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN


with tempfile.TemporaryDirectory() as folder:
    files = {kind: made(folder, kind) for kind in ("box", "gradient", "raster")}
    assert len({tuple(ids) for _, ids in files.values()}) == 1, "the same ids"
    if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, touch=True) is None:
        print("test_opened_after_gradient: pixel checks skipped (no GL in a background run)")
    else:
        for between in ("gradient", "raster"):
            for kind in ("box", between, "box", between):
                opened(files[kind][0])
                kept, _ = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, touch=True)
                kept = bytes(kept)
                fresh = bytes(_oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, touch=True)[0])
                off = sum(abs(a - b) > 24 for a, b in zip(kept, fresh))
                assert off == 0, (kind, "after or before", between, off)
                # (Drawn afresh by a renderer of its own or not, the next one starts from what was kept.)
print("test_opened_after_gradient: ok")
