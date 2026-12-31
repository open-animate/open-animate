"""In Edit Frame 0 on another frame the Fill Bucket and Trim at Line Art go by the lines as they show there: a ring that is a live
copy with keys of its own closes the area where it stands on that frame, one that fades in there stops the paint, and one
faded out by then doesn't. A fill put on another layer lies along lines a deform bends there.

Run with:  OpenAnimate --background --python tests/test_edit_frame_zero_line_art.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
DONE = {'FINISHED'}
FRAME = 10


def active(name):
    ops.layer.select_none()
    layers.active = layers[name]
    return layers[name]


def ring(kind):
    """A ring round (.4, .1) on frame 10, .7 wide."""
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    layers.active.name = "Ring"
    copied, moved = kind.startswith("copy"), kind in ("moved", "copy moved")
    x = -.5 if moved or kind == "copy points" else .4
    layer = layers["Ring"]
    layer.add_primitive("CIRCLE", [(x - .35, -.25), (x + .35, .45)], fill=False)
    layer.set_shape_style(0, has_outline=True, line=(0, 0, 0, 1), line_width=.04)
    if copied:
        assert ops.layer.make_reference() == DONE
        layers.active.name = "Copy"
        layers["Ring"].visible = False
    name = "Copy" if copied else "Ring"
    layers[name].line_art = True
    if kind in ("fades in", "fades out"):  # (painted: without a window only raster layers are read by All Layers)
        layer.name = "Drawn"
        layer.visible = False
        assert ops.layer.new_raster() == DONE
        layers.active.name = "Ring"
        ops.wm.tool_draw(mode="FREEHAND")
        wm.set_draw(line_color=(0, 0, 0, 1), line_width=.04, stabilize_window=0, stay_inside_line_art=False)
        around = [(x + .35 * math.cos(i * math.pi / 60), .1 + .35 * math.sin(i * math.pi / 60)) for i in range(125)]
        rows = ["%r,%r,1.0,%r" % (u, v, .008 * i) for i, (u, v) in enumerate(around)]
        assert ops.draw.stroke(samples=";".join(rows), pixel=repr(2 / 1080)) == DONE
        layers[name].opacity = 0 if kind == "fades in" else 1
    doc.frame_current = FRAME
    if moved:
        layers[name].location_x = .9
    elif kind == "copy points":
        assert ops.layer.reference_set(edit_points="1") == DONE
        for i, p in enumerate(layers["Copy"].shown()[0]):
            layers["Copy"].set_point(i, (p[0] + .9, p[1]))
    elif kind in ("fades in", "fades out"):
        layers[name].opacity = 1 if kind == "fades in" else 0
    doc.frame_current = 0


def painted(kind, target):
    """Whether a click in the ring on frame 10 paints there, and outside it."""
    ring(kind)
    active("Copy" if kind.startswith("copy") else "Ring")
    assert (ops.layer.new_raster() if target == "raster" else ops.layer.new()) == DONE
    layers.active.name = "Paint"
    doc.frame_current = FRAME
    assert wm.set_edit_mode("EDIT_FRAME_0") is not False
    active("Paint")
    wm.set_draw(line_color=(1, 0, 0, 1), fill_color=(1, 0, 0, 1))
    half = doc.height / 2
    done = ops.draw.fill_bucket(x=str(int(doc.width / 2 + .4 * half)), y=str(int(half - .1 * half)), sample="ALL" if kind.startswith("fades") else "LINE_ART",
                                close_gaps="0")
    assert done == DONE, (kind, target, done, wm.banner_report()[3])
    if target == "raster":
        return [layers["Paint"].raster_pixel(x, .1)[3] > .5 for x in (.4, -.9)]
    xs = [p[0] for p in layers["Paint"].shown()[0]]
    return [min(xs) < .4 < max(xs), min(xs) < -.9]


for kind in ("moved", "copy moved", "copy points", "fades in", "fades out"):
    for target in ("raster", "vector"):
        if target == "raster" or not kind.startswith("fades"):
            inside, outside = painted(kind, target)
            assert inside and outside == (kind == "fades out"), (kind, target, inside, outside)

# --- Lines a deform bends: the fill put on another layer goes along them as they are drawn there -----------------------------
def off_line(fill, line):
    return max(min(math.dist(p, q) for q in line) for p in fill)


for shape, keyed in (("BOX", False), ("CIRCLE", False), ("CIRCLE", True)):
    for up in (0, .2, .3):
        ops.wm.read_homefile(confirmed="1")
        doc.frame_current = 0
        doc.auto_key = True
        layers.active.name = "Ring"
        layers["Ring"].add_primitive(shape, [(-.5, -.25), (.5, .25)], fill=False)
        layers["Ring"].set_shape_style(0, has_outline=True, line=(0, 0, 0, 1), line_width=.03)
        layers["Ring"].line_art = True
        if keyed:  # (its handles turned and longer on the frame, and back past it)
            doc.frame_current = FRAME
            for i, (_, a, b) in enumerate(layers["Ring"].curve_handles(0)):
                p = layers["Ring"].points[layers["Ring"].curve_points(0)[i]]
                layers["Ring"].move_handle(0, i, "OUT", (p[0] + 1.2 * (b[0] - p[0]) + .02, p[1] + 1.2 * (b[1] - p[1])))
            doc.frame_current = 20
            doc.frame_current = 0
        assert ops.layer.new() == DONE
        layers.active.name = "Bend"
        layers["Bend"].add_curve([(-1, 0), (-.4, 0), (.4, 0), (1, 0)], closed=False, fill=False)
        layers["Bend"].visible = False
        active("Ring")
        assert ops.object.modifier_add(type="CURVE_DEFORM") == DONE
        layers["Ring"].modifier_set(len(layers["Ring"].modifiers) - 1, layer="Bend", shape=layers["Bend"].shapes[0][0])
        doc.frame_current = FRAME
        for i, x in ((1, -.4), (2, .4)):
            layers["Bend"].set_point(i, (x, up))
        doc.frame_current = 0
        assert ops.layer.new() == DONE
        layers.active.name = "Paint"
        doc.frame_current = FRAME
        wm.set_edit_mode("EDIT_FRAME_0")
        active("Paint")
        half = doc.height / 2
        assert ops.draw.fill_bucket(x=str(int(doc.width / 2)), y=str(int(half - .95 * up * half)), sample="LINE_ART",
                                    close_gaps="0") == DONE, (shape, up, wm.banner_report()[3])
        off = off_line(layers["Paint"].evaluated_outline(0)[0], layers["Ring"].evaluated_outline(0, 64)[0])
        # (Its edge under the line: half the line's width.)
        assert off < .015, ("a fill off a bent line", shape, keyed, up, off)

# --- Trim at Line Art: a line drawn from inside the ring ends at it, and so does one trimmed afterwards ---------------------
for kind in ("moved", "copy moved", "copy points"):
    for as_drawn in (True, False):
        ring(kind)
        active("Copy" if kind.startswith("copy") else "Ring")
        assert ops.layer.new() == DONE
        layers.active.name = "Lines"
        doc.frame_current = FRAME
        wm.set_edit_mode("EDIT_FRAME_0")
        active("Lines")
        ops.wm.tool_draw(mode="FREEHAND")
        wm.set_draw(stay_inside_line_art=as_drawn, line_width=.01, stabilize_window=0)
        rows = ["%r,.1,1.0,%r" % (.4 + .7 * i / 40, .008 * i) for i in range(41)]
        assert ops.draw.stroke(samples=";".join(rows), pixel=repr(2 / 1080)) == DONE
        if not as_drawn:
            ops.mesh.select_all()
            assert ops.mesh.trim_to_line_art() == DONE, (kind, "trimmed afterwards")
        end = max(p[0] for p in layers["Lines"].shown()[0])
        assert .7 < end < .8, (kind, as_drawn, end)

print("edit frame 0, line art: ok")
