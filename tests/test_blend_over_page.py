"""A layer with a blend mode over the bare page: the viewport's image, laid over the background colour, is what a final render
gives (it showed the layer Normal there), for every mode, see-through layers and ones in groups too, and after the colour
changes. A group drawn as one image blends within itself first, over nothing, in both.

The pictures need GL. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_blend_over_page.py
"""
import json
import os
import tempfile
import zipfile

import oanim
from oanim import _oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
W, H, ZOOM = 320, 240, 40.0


def box(name, x0, y0, x1, y1, color):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [(x0, y0), (x1, y1)], fill=True)
    l.set_shape_style(0, fill=color, has_outline=False)
    return l


def page_set(color):
    """The page's colour, changed in the saved file (Python has no name for it), which is opened again."""
    global doc, PAGE
    path = os.path.join(tempfile.gettempdir(), "oanim_blend_over_page_%d.oanim" % os.getpid())
    ops.wm.save_copy(filepath=path)
    with zipfile.ZipFile(path) as z:
        files = {n: z.read(n) for n in z.namelist()}
    data = json.loads(files["document.json"])
    data["document"]["background"] = list(color) + [1.0]
    files["document.json"] = json.dumps(data).encode()
    with zipfile.ZipFile(path, "w") as z:
        for name, text in files.items():
            z.writestr(name, text)
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
    os.remove(path)
    doc, PAGE = oanim.data.document, color


def named(name):
    return next(l for l in layers.all() if l.name == name)


def shown(fresh=True):
    """The viewport's image laid over the page, and the final render, as the largest difference and one pixel."""
    view = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=fresh, page=True)[0]
    final = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, final=True)[0]
    page = [c * 255 for c in PAGE]
    off = 0
    for i in range(0, len(view), 4):
        rest = 255 - view[i + 3]
        for k in range(3):
            off = max(off, abs(view[i + k] + page[k] * rest / 255 - final[i + k]))
    return off, final


def at(picture, x, y):
    i = ((H // 2 - 1 - int(y * ZOOM)) * W + W // 2 + int(x * ZOOM)) * 4
    return tuple(picture[i:i + 3])


if _oanim.render_kept(64, 48, ZOOM, 0.0, 0.0) is None:
    print("blend over the page: no OpenGL here, skipped")
else:
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    page_set((0.8, 0.5, 0.25))
    box("under", -3.0, -1.0, 0.0, 1.0, (0.2, 0.7, 0.9, 1.0))
    top = box("top", -1.5, -2.0, 2.0, 2.0, (0.6, 0.4, 0.7, 1.0))
    plain = at(shown()[1], 1.0, 0.0)
    for mode in ("MULTIPLY", "SCREEN", "OVERLAY", "DIFFERENCE"):
        for opacity in (1.0, 0.5):
            top.blend_mode, top.opacity = mode, opacity
            off, final = shown()
            assert off <= 2.0, (mode, opacity, off)
            assert opacity < 1.0 or at(final, 1.0, 0.0) != plain, (mode, "it blends with the page")
    top.blend_mode, top.opacity = "MULTIPLY", 1.0
    # The same view kept from frame to frame, the page's colour changed under it.
    assert shown(False)[0] <= 2.0
    page_set((0.3, 0.9, 0.6))
    top = named("top")
    off = shown(False)[0]
    assert off <= 2.0, ("the colour changed", off)
    # Renders with the background left out have nothing there to blend with.
    view = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, page=True)[0]
    doc.render_transparent = True
    clear = _oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, page=True)[0]
    assert at(clear, 1.0, 0.0) == plain != at(view, 1.0, 0.0), (at(clear, 1.0, 0.0), plain, at(view, 1.0, 0.0))
    doc.render_transparent = False
    # In a group, and in one drawn as one image.
    layers.active = top
    assert ops.layer.group() == {"FINISHED"}
    group = layers.active
    assert shown()[0] <= 2.0, "in a group"
    group.opacity = 0.5
    assert shown()[0] <= 2.0, "in a faded group"
    group.opacity, group.blend_mode = 1.0, "SCREEN"
    assert shown()[0] <= 2.0, "in a blended group"
    print("blend over the page: as rendered")
