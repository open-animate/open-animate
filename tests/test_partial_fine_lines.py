"""A partial render draws a zoomed-out brushed line as the whole render does (SceneRenderer::draw_dabs).

Zoomed out past the line's engine pixels, a Traced line is painted in an image of those pixels and shrunk onto the
screen, when that image fits (4096 pixels a side); a bigger one is laid straight on the screen. Whether it fitted went by
the line's box cut to what is being drawn, so a partial render (an edit nearby: a layer moved or faded over the line)
found the part it redrew small enough and painted the line finely there, while the whole render around it had laid it
straight: a seam of edge pixels at 94% where the rest showed 37%. Now both go by the box a whole render has.

Each case renders once with a kept renderer, makes an edit near the line, renders again (a partial render) and compares
with a fresh renderer's whole render: the same picture.

The pictures need GL: background runs only check that. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_partial_fine_lines.py
"""

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops = oanim.ops
W, H = 640, 480


def square(name, x0, x1, y0, y1, color, line=None, opacity=1.0):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [(x0, y0), (x1, y1)], fill=True)
    style = {"fill": color}
    if line is None:
        style["has_outline"] = False
    else:
        style["line"], style["line_width"] = line
    l.set_shape_style(0, **style)
    l.opacity = opacity
    return l


def apart(a, b):
    if a == b:
        return 0, 0
    differ = [i for i in range(0, len(a), 4) if a[i:i + 4] != b[i:i + 4]]
    return len(differ), max(abs(a[i + k] - b[i + k]) for i in differ for k in range(4))


assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
if _oanim.render_kept(64, 48, 20.0, 0.0, 0.0) is None:
    print("partial fine lines: no OpenGL here, pictures skipped")
else:
    renderer = 40
    for zoom in (10.0, 20.0, 40.0):
        for edit in ("move", "fade", "other view between"):
            assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
            # A face with a brushed line (the default Round brush, a Traced line), a square over its corner.
            face = square("face", -8.0, 8.0, -6.0, 6.0, (0.9, 0.8, 0.7, 1.0), line=((0.0, 0.0, 0.0, 1.0), 0.5))
            assert _oanim.layer_shape_style(face._id, 0)["brush"], "a brushed line"
            over = square("over", 4.0, 10.0, -9.0, -3.0, (0.2, 0.7, 0.9, 1.0), opacity=0.7)
            renderer += 1
            _oanim.render_kept(W, H, zoom, 0.0, 0.0, renderer=renderer)
            if edit == "other view between":
                _oanim.render_kept(W, H, zoom, -14.0, 3.0, renderer=renderer + 100)
            if edit == "move":
                over.location_x = 0.5
            else:
                over.opacity = 1.0
            again, redrawn = _oanim.render_kept(W, H, zoom, 0.0, 0.0, renderer=renderer)
            assert redrawn is not None, (zoom, edit, "drew all of it")
            fresh = _oanim.render_kept(W, H, zoom, 0.0, 0.0, fresh=True)[0]
            count, most = apart(again, fresh)
            assert count == 0, (zoom, edit, "drawn again in part, not as a whole render", count, most, redrawn)
        print("partial fine lines: zoom", zoom, "ok")
print("partial fine lines ok")
