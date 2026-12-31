"""Edit Frame 0 on a frame where a shape's colour has a key: an operator that gives it a colour shows it on the frame looked
at, as setting the colour there does, and takes it from what shows there. A colour with keys that isn't touched keeps them.

Run with:  OpenAnimate --background --python tests/test_color_keys_edit_frame_zero.py
"""
import oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm
DONE = {"FINISHED"}
FILL, LINE = "shapes[0].fill_color", "shapes[0].line_color"
RED, GREEN, BLUE = (.9, .1, .1, 1.0), (.1, .8, .2, 1.0), (.1, .1, .9, 1.0)


def close(a, b, eps=2e-3):
    return len(a) == len(b) and all(abs(x - y) < eps for x, y in zip(a, b))


def art():
    return layers["Art"]


def color(shape=0, what="fill"):
    return tuple(art().shape_style(shape)[what])


def pick(shape):
    ops.mesh.select_none()
    art().select_points([shape * 4 + i for i in range(4)])


def drawing(keyed=0):
    """Two squares, blue and red; shape `keyed` goes from red to green, its fill and its line, on frame 10, where Edit
    Frame 0 is on and shape 0 is picked."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current = 0
    layers.active.name = "Art"
    for x in (0.0, 1.5):
        art().add_curve([(x - .5, -.5), (x + .5, -.5), (x + .5, .5), (x - .5, .5)], closed=True, fill=True)
    art().set_shape_style(0, fill=RED, line=RED, line_width=.05)
    art().set_shape_style(1, fill=RED if keyed else BLUE, line=RED if keyed else BLUE, line_width=.02)
    ops.mesh.select_none()
    doc.frame_current = 10
    for part in ("fill", "line"):
        art().set_shape_style(keyed, **{part: GREEN})
        assert ops.anim.keyframe_toggle(layer=str(art().id), paths="shapes[%d].%s_color" % (keyed, part)) == DONE
    ops.mesh.select_none()
    doc.frame_current = 0
    doc.frame_current = 10
    wm.set_edit_mode("EDIT_FRAME_0")
    layers.active = art()
    pick(0)
    assert wm.edit_mode() == "EDIT_FRAME_0" and doc.frame_current == 10


def looked_at(want, shape=0, what="fill"):
    for again in range(2):
        assert close(color(shape, what), want), ("on 10", again, color(shape, what), want)
        doc.frame_current = 0
        doc.frame_current = 10


# --- The eyedropper, onto a keyed colour ---------------------------------------------------------------------
for what, setting in (("FILL", "fill"), ("LINE", "line")):
    drawing()
    other = color(0, "line" if setting == "fill" else "fill")
    assert ops.mesh.style_copy_from(layer=str(art().id), shape="1", what=what, target="SHAPES") == DONE
    looked_at(BLUE, 0, setting)
    looked_at(other, 0, "line" if setting == "fill" else "fill")
    # The colour given by its field there does the same to every key.
    by_drop = art().keyframes(FILL if setting == "fill" else LINE)
    drawing()
    art().set_shape_style(0, **{setting: BLUE})
    ops.mesh.select_none()
    by_field = art().keyframes(FILL if setting == "fill" else LINE)
    assert len(by_drop) == len(by_field) and all(close(a["value"], b["value"]) for a, b in zip(by_drop, by_field)), (
        by_drop, by_field)

# The colour frame 0 has already, which isn't the one shown.
drawing()
art().set_shape_style(1, fill=RED)
pick(0)
assert ops.mesh.style_copy_from(layer=str(art().id), shape="1", what="FILL", target="SHAPES") == DONE
looked_at(RED)

# --- From a keyed colour: the one that shows ---------------------------------------------------------------------
drawing(keyed=1)
keyed = art().keyframes("shapes[1].fill_color")
assert ops.mesh.style_copy_from(layer=str(art().id), shape="1", what="FILL", target="SHAPES") == DONE
looked_at(GREEN)
assert art().keyframes("shapes[1].fill_color") == keyed

# From a live copy of the layer, which shows it as well.
drawing(keyed=1)
ops.layer.select_none()
layers.active = art()
assert ops.layer.make_reference() == DONE
copy = layers.active.id
layers.active = art()
wm.set_edit_mode("EDIT_FRAME_0")
pick(0)
assert ops.mesh.style_copy_from(layer=str(copy), shape="1", what="FILL", target="SHAPES") == DONE
looked_at(GREEN)

# --- The whole look (a shape's with no material) ---------------------------------------------------------------------
drawing()
assert ops.mesh.style_copy_from(layer=str(art().id), shape="1", what="MATERIAL", target="SHAPES") == DONE
looked_at(BLUE)
looked_at(BLUE, 0, "line")

# --- Paint of the Fill Pen joins the fill that shows its colour, not one that has it on frame 0 --------------------
W, H = doc.width, doc.height
for paint, joins in ((GREEN, True), (RED, False)):
    drawing()
    count = art().shape_count
    ops.mesh.select_none()
    assert ops.wm.tool_draw(mode="FILL_PEN") == DONE
    wm.set_draw(fill_color=paint, fill_size=.1)
    samples = ";".join("%r,%r,1.0,%r,0.0,0.0" % (.3 + .01 * i, 0.0, .008 * i) for i in range(41))
    assert ops.draw.stroke(samples=samples, pixel=1.0 / H) == DONE
    assert art().shape_count == count + (0 if joins else 1), (paint, art().shape_count)
    shapes = [color(i) for i in range(art().shape_count)]
    assert sum(close(c, GREEN) for c in shapes) == 1, shapes
    doc.frame_current = 0
    doc.frame_current = 10
    assert [color(i) for i in range(art().shape_count)] == shapes, shapes
ops.wm.tool_draw(mode="FREEHAND")

# --- The Fill Bucket's fill beside a keyed one ---------------------------------------------------------------------
drawing()
count = art().shape_count
ops.mesh.select_none()
wm.set_draw(fill_color=BLUE)
assert ops.draw.fill_bucket(x=str(W // 2), y=str(H // 2)) == DONE
shapes = [color(i) for i in range(art().shape_count)]
assert any(close(c, BLUE) for c in shapes[:-1]) and any(close(c, GREEN) for c in shapes), shapes
doc.frame_current = 0
doc.frame_current = 10
assert [color(i) for i in range(art().shape_count)] == shapes, shapes

# --- What gives no colour leaves its keys as they are, and a copy made there has them too --------------------------
drawing()
was = art().keyframes(FILL), art().keyframes(LINE)
assert ops.mesh.duplicate_move() == DONE
assert (art().keyframes(FILL), art().keyframes(LINE)) == was, art().keyframes(FILL)
assert art().keyframes("shapes[2].fill_color") == was[0], art().keyframes("shapes[2].fill_color")
looked_at(GREEN)
looked_at(GREEN, 2)
# Undone in one step.
drawing()
was = art().keyframes(FILL)
assert ops.mesh.style_copy_from(layer=str(art().id), shape="1", what="FILL", target="SHAPES") == DONE
assert art().keyframes(FILL) != was and ops.ed.undo() == DONE
assert art().keyframes(FILL) == was and close(color(), GREEN), art().keyframes(FILL)
print("color keys in Edit Frame 0: ok")
