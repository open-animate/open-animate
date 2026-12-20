"""Line: Under through a depth mark (scene_renderer.cc's draw_under_marked).

A masked layer with Line: Under (a Fills Only step whose masking layer's line is drawn again over it, as Bangs' hair
over the face) was drawn into an image of its own, the masking layers' lines into another laid Atop it, and the two
laid on under its masks: two images and two full passes a layer, every render (a test rig: about 1.8 of its masks'
2.2 ms of GPU time). With GPU Geometry, a solid layer at full strength (solid fills, plain solid lines or lines Inside
over their own fill, normal blend) whose masks all cut fills and lines alike is drawn as any other instead, then
where it shows is made one depth mask level deeper, and the lines are drawn only there. Soft ones (a fill not fully
opaque, a faded layer) and those with a card cutting fills or lines only are still pictured.

Each scene is drawn with it off (`_oanim.under_lines_marked(False)`: every Under pictured, as before) and on: the same
picture but for the soft outer row of the masked layer's line where it crosses a masking layer's line: the picture laid
that line on by the row's alpha, the mark leaves the row out, as a mask's coverage does (ten pixels a view, by up to 19
levels here). Marking every pixel the row touches instead drew the masking line whole over whatever lay under the row
(a collar over the face's line: 128 levels).

The pictures need GL: background runs only check the switch. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_under_lines_marked.py
"""

import oanim
from oanim import _oanim

layers = oanim.data.layers
ops = oanim.ops
W, H = 800, 600
ZOOM = 20.0  # pixels a document unit: the view is 40 units across


def square(name, x0, x1, y0=None, y1=None, color=(1.0, 0.0, 0.0, 1.0), opacity=1.0, line=None, hidden=False,
           align=None):
    ops.layer.new()
    l = layers.active
    l.name = name
    y0 = x0 if y0 is None else y0
    y1 = x1 if y1 is None else y1
    assert l.add_primitive("BOX", [(x0, y0), (x1, y1)], fill=True)
    style = {"fill": color}
    if line is None:
        style["has_outline"] = False
    else:
        style["line"], style["line_width"] = line
        if align:
            style["line_align"] = align
    l.set_shape_style(0, **style)
    l.opacity = opacity
    l.visible = not hidden
    return l


def circle(name, cx, cy, r, color=(1.0, 1.0, 1.0, 1.0), hidden=False):
    ops.layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("CIRCLE", [(cx - r, cy - r), (cx + r, cy + r)], fill=True)
    l.set_shape_style(0, fill=color, has_outline=False)
    l.visible = not hidden
    return l


def into(layer, group):
    layers.active = layer
    assert ops.layer.move_to_group(group=str(group.id)) == {"FINISHED"}


def new_group(name):
    assert ops.layer.new_group() == {"FINISHED"}
    g = layers.active
    g.name = name
    return g


def under(layer, source, **settings):
    """`layer` masked inside `source`'s fills, `source`'s line drawn again over it."""
    layers.active = layer
    assert ops.mask.add(sources=source, mode="ADD", use="FILLS_ONLY", line="UNDER", **settings) == {"FINISHED"}


def face_and_hair(hair_color=(0.3, 0.2, 0.6, 1.0), hair_line=((0.1, 0.0, 0.2, 1.0), 0.6), align=None):
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    square("face", -6.0, 6.0, -5.0, 5.0, color=(0.9, 0.8, 0.7, 1.0), line=((0.0, 0.0, 0.0, 1.0), 0.5))
    hair = square("hair", -7.0, 7.0, 3.0, 8.0, color=hair_color, line=hair_line, align=align)
    under(hair, "face")
    return hair


def compare(label, marked, edges=10, views=((0.0, 0.0), (9.0, 6.0), (-17.0, 0.0))):
    """The scene with Under pictured, then through the mark where it can be, at each view: `marked` layers drawn
    through the mark a render (0: none can), and the same picture but for `edges` pixels more than a level apart."""
    worst = []
    for (x, y) in views:
        _oanim.under_lines_marked(False)
        off = _oanim.render_kept(W, H, ZOOM, x, y, fresh=True)[0]
        before = _oanim.under_lines_marked(True)
        on = _oanim.render_kept(W, H, ZOOM, x, y, fresh=True)[0]
        taken = _oanim.under_lines_marked() - before
        assert taken == marked, (label, (x, y), "layers through the mark", taken)
        if off == on:
            continue
        differ = [i for i in range(0, len(off), 4) if off[i:i + 4] != on[i:i + 4]]
        far = [i for i in differ if max(abs(off[i + k] - on[i + k]) for k in range(4)) > 1]
        most = max(abs(off[i + k] - on[i + k]) for i in differ for k in range(4))
        worst.append((len(differ), len(far), most))
        assert len(far) <= edges, (label, (x, y), "pictures differ", len(differ), len(far), most,
                                   [(i // 4 % W, i // 4 // W, list(off[i:i + 4]), list(on[i:i + 4]))
                                    for i in far[:6]])
    print("under lines marked:", label, worst)


assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
assert _oanim.under_lines_marked(True) >= 0
if _oanim.render_kept(64, 48, ZOOM, 0.0, 0.0) is None:
    print("under lines marked: no OpenGL here, pictures skipped")
else:
    # --- The face's line drawn again over the hair masked inside the face (Bangs over a test rig's face).
    face_and_hair()
    compare("hair under the face's line", 1)
    # The hair's line Inside over its own fill (a test rig's Bangs).
    face_and_hair(align="INSIDE")
    compare("hair with its line Inside", 1)
    # With no line of its own.
    face_and_hair(hair_line=None)
    compare("hair with no line", 1)

    # --- A collar over the face's left line, between the face and the hair: the face's line is drawn again only on the
    # hair, not where the hair is cut away (outside the face), over the collar.
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    square("face", -6.0, 6.0, -5.0, 5.0, color=(0.9, 0.8, 0.7, 1.0), line=((0.0, 0.0, 0.0, 1.0), 0.5))
    square("collar", -6.6, -5.6, 2.0, 7.0, color=(0.1, 0.8, 0.3, 1.0))
    hair = square("hair", -7.0, 7.0, 3.0, 8.0, color=(0.3, 0.2, 0.6, 1.0), line=((0.1, 0.0, 0.2, 1.0), 0.6))
    under(hair, "face")
    compare("a collar over the face's line", 1)

    # --- A card cutting fills only or lines only: still pictured (laid on under the masks cutting fills, the lines'
    # own levels left out).
    hair = face_and_hair()
    assert ops.mask.set(index="0", cuts="FILLS") == {"FINISHED"}
    compare("the card cutting fills only", 0)
    assert ops.mask.set(index="0", cuts="LINES") == {"FINISHED"}
    compare("the card cutting lines only", 0)

    # --- In a group masked by a circle: the mark within the group's mask, a level deeper than it.
    hair = face_and_hair()
    g = new_group("head")
    into(hair, g)
    circle("spot", 2.0, 4.0, 4.0, hidden=True)
    layers.active = g
    assert ops.mask.add(sources="spot", mode="ADD") == {"FINISHED"}
    compare("in a masked group", 1)

    # --- After a layer holding more mask levels than the hair's (its levels let go of before the mark).
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    circle("a", -3.0, 0.0, 3.0, hidden=True)
    circle("b", 3.0, 0.0, 3.0, hidden=True)
    first = square("first", -8.0, 8.0, -8.0, 6.0, color=(0.2, 0.7, 0.3, 1.0))
    assert ops.mask.add(sources="a", mode="ADD") == {"FINISHED"}
    assert ops.mask.add(sources="b", mode="ADD") == {"FINISHED"}
    square("face", -6.0, 6.0, -5.0, 5.0, color=(0.9, 0.8, 0.7, 1.0), line=((0.0, 0.0, 0.0, 1.0), 0.5))
    hair = square("hair", -7.0, 7.0, 3.0, 8.0, color=(0.3, 0.2, 0.6, 1.0), line=((0.1, 0.0, 0.2, 1.0), 0.6))
    under(hair, "face")
    compare("after a layer with two masks", 1)

    # --- Soft hair stays pictured: a fill not fully opaque, a faded layer.
    face_and_hair(hair_color=(0.3, 0.2, 0.6, 0.6))
    compare("soft fill", 0)
    hair = face_and_hair()
    hair.opacity = 0.5
    compare("faded layer", 0)
_oanim.under_lines_marked(True)
print("under lines marked ok")
