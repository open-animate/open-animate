"""A shape that becomes part of another takes along what names it: a Boolean's picked shapes, a deform's shape and what it is
limited to, a bone's Limit to Shape, and what a driver reads, on the layer and on its live copies. Joined by Join Fills, the
Fill Pen, Merge and a sub shape applied; the driver and the copy's own colour of a fill the joined shape took go with it.
Undo puts all of it back.

Run with:  OpenAnimate --background --python tests/test_shape_joins_followed.py
"""

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
DONE = {'FINISHED'}


def box(layer, x0, y0, x1, y1, fill=True):
    layer.add_curve([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], closed=True, fill=fill)


def new_layer(name):
    assert ops.layer.new() == DONE
    layers.active.name = name
    return layers[name]


def edit(name):
    """Works on `name`, nothing on it picked."""
    ops.layer.select_none()
    layers.active = layers[name]
    ops.mesh.select_none()
    return layers[name]


def scene():
    """Holes: a knob (its first shape) and a bar over it. Face, with a Boolean that cuts the bar out of it."""
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    layers.active.name = "Face"
    box(layers["Face"], -0.8, -0.6, 0.8, 0.6)
    holes = new_layer("Holes")
    box(holes, -0.1, -0.5, 0.1, -0.3)
    box(holes, -0.6, -0.1, 0.6, 0.15)
    edit("Face")
    assert ops.object.modifier_add(type="BOOLEAN") == DONE
    bar = holes.shapes[1][0]
    assert ops.object.modifier_boolean_set(index="0", pick="Holes", pick_shape=bar) == DONE
    assert ops.object.modifier_boolean_set(index="0", target="Holes", operation="SUBTRACT") == DONE
    return layers["Holes"]


def cut_out():
    """Whether the bar's two ends are cut out of the face."""
    face = layers["Face"]
    return [not any(face.evaluated_shape(s, at)["contains"] for s in range(face.shape_count)) for at in ((-0.45, 0.0), (0.45, 0.0))]


def join_fills():
    edit("Holes")
    ops.mesh.select_all()
    assert ops.mesh.join_fills() == DONE


def fill_pen():
    edit("Holes")
    ops.wm.tool_draw(mode="FILL_PEN")
    wm.set_draw(line_width=0.06, fill_size=0.06, stabilize_window=0, join_fills=True,
                fill_color=layers["Holes"].shape_style(0)["fill"])
    rows = ["0.0,%r,1.0,%r" % (-0.4 + 0.45 * i / 40, 0.008 * i) for i in range(41)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=repr(2 / 1080)) == DONE


def merge():
    holes = edit("Holes")
    holes.select_points([2, 5])
    assert ops.mesh.merge() == DONE


def sub_shape():
    holes = edit("Holes")
    knob, bar = holes.shapes[0][0], holes.shapes[1][0]
    assert ops.mesh.shape_parent_set(shape=bar, parent=knob) == DONE
    assert ops.mesh.shape_apply(shape=bar) == DONE


# --- However it is joined, the Boolean goes on cutting ------------------------------------------------------------------
for join in (join_fills, fill_pen, merge, sub_shape):
    holes = scene()
    assert cut_out() == [True, True], join.__name__
    knob, bar = holes.shape_ids
    join()
    holes = layers["Holes"]
    assert bar not in holes.shape_ids and knob in holes.shape_ids, (join.__name__, holes.shape_ids)
    names = layers["Face"].modifiers[0]["target_shapes"]["Holes"]
    assert names == [holes.shapes[holes.shape_ids.index(knob)][0]], (join.__name__, "names the one shape it is part of", names)
    assert cut_out() == [True, True], (join.__name__, "still cuts the bar out")
    assert ops.ed.undo() == DONE
    if join is sub_shape:
        assert ops.ed.undo() == DONE
    assert layers["Holes"].shape_ids == [knob, bar] and cut_out() == [True, True], (join.__name__, "undone")

# --- On another frame, Edit Frame 0 on --------------------------------------------------------------------------------
scene()
doc.frame_current = 5
wm.set_edit_mode("EDIT_FRAME_0")
join_fills()
doc.frame_current = 0
assert layers["Holes"].shape_count == 1 and cut_out() == [True, True], "joined on frame 5"

# --- What the layer's own cards, a bone, a driver and a live copy name ------------------------------------------------------
holes = scene()
knob, bar = holes.shape_ids
bar_name = holes.shapes[1][0]
edit("Holes")
assert ops.layer.make_reference() == DONE
copy = layers.active
copy.name = "Copy"
face = edit("Face")
# The Face's: a deform that follows the bar, its limit, and the copy's bar as a Boolean target.
assert ops.object.modifier_add(type="FOLLOW_DEFORM") == DONE
face.modifier_set(1, layer="Holes", shape=bar_name)
assert ops.object.modifier_boolean_set(index="0", pick="Copy", pick_shape=bar_name) == DONE
holes = edit("Holes")
assert ops.object.modifier_add(type="FOLLOW_DEFORM") == DONE
holes.modifier_set(0, layer="Face", shape=layers["Face"].shapes[0][0], limit="SHAPE", limit_shape=bar_name)
assert holes.modifiers[0]["limit_shape"] == bar_name and layers["Face"].modifiers[1]["shape"] == bar_name
# A width driven by the bar's place.
width = "shapes[%d].line_width" % layers["Face"].shape_ids[0]
FACE, HOLES = str(layers["Face"].id), str(layers["Holes"].id)
ops.anim.driver_copy_new(layer=HOLES, path="shapes[%d].position" % bar, component="0")
assert ops.anim.driver_paste(layer=FACE, path=width) == DONE
# A bone held to the bar.
assert ops.layer.new_bone() == DONE
rig = layers.active
rig.name = "Rig"
ops.armature.bone_add(name="pupil", head_x="0", head_y="0", tail_x="0", tail_y=".1", parent="")
rig.select_bone("pupil")
assert ops.armature.constraint_add(type="LIMIT_SHAPE", bone="pupil") == DONE
rig.bone_constraint_set("pupil", 0, shape_layer="Holes", shape=bar)
assert rig.bone_constraints("pupil")[0]["shape"] == bar, rig.bone_constraints("pupil")

join_fills()
holes, face = layers["Holes"], layers["Face"]
one = holes.shapes[0][0]
assert holes.shape_ids == [knob] and one != bar_name, holes.shapes
assert face.modifiers[1]["shape"] == one, face.modifiers[1]
assert face.modifiers[0]["target_shapes"] == {"Holes": [one], "Copy": [one]}, face.modifiers[0]["target_shapes"]
assert holes.modifiers[0]["limit_shape"] == one, holes.modifiers[0]
assert layers["Rig"].bone_constraints("pupil")[0]["shape"] == knob, layers["Rig"].bone_constraints("pupil")
driver = next(d for d in oanim.data.drivers if d["target"]["path"] == width)
assert not driver["error"] and driver["vars"][0]["source"]["path"] == "shapes[%d].position" % knob, driver

# --- A fill the joined shape took brings its driver and a copy's own colour ----------------------------------------------
ops.wm.read_homefile(confirmed="1")
doc.frame_current = 0
layers.active.name = "Art"
art = layers["Art"]
art.add_curve([(-0.5, 0.0), (0.0, 0.0)], fill=False)
box(art, 0.05, 0.0, 0.5, 0.4)
line, patch = art.shape_ids
assert ops.layer.make_reference() == DONE
layers.active.name = "Copy"
layers["Copy"].set_shape_style(1, fill=(0.1, 0.7, 0.2, 1.0))
assert ops.anim.driver_add(layer=str(art.id), path="shapes[%d].fill" % patch, expression="0.5") == DONE
edit("Art").select_points([1, 2])
assert ops.mesh.merge() == DONE
art = layers["Art"]
assert art.shape_ids == [line] and art.shape_style(0)["has_fill"], (art.shape_ids, art.shape_style(0))
assert {d["target"]["path"] for d in oanim.data.drivers} == {"shapes[%d].fill" % line}, oanim.data.drivers
seen = layers["Copy"].shape_style(0)["fill"]
assert max(abs(a - b) for a, b in zip(seen, (0.1, 0.7, 0.2, 1.0))) < 1e-5, ("the copy keeps its own colour", seen)

# --- Frame by frame: a drawing with the two shapes still apart keeps showing as it did ---------------------------------------


def frames(cut_there):
    """Face with a Boolean that cuts Art's bar out of it, and Art's drawings: the first from frame 1, the next a copy of it
    (the knob taken out of that one with `cut_there`)."""
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    layers.active.name = "Face"
    box(layers["Face"], -0.8, -0.6, 0.8, 0.6)
    doc.frame_current = 1
    assert ops.layer.new_fbf_vector() == DONE
    layers.active.name = "Art"
    box(layers["Art"], -0.1, -0.5, 0.1, -0.3)
    box(layers["Art"], -0.6, -0.1, 0.6, 0.15)
    assert ops.fbf.drawing_new(mode="DUPLICATE") == DONE
    second = doc.frame_current
    if cut_there:
        edit("Art").select_points([0, 1, 2, 3])
        assert ops.mesh.delete_points() == DONE
    doc.frame_current = 1
    edit("Face")
    bar = layers["Art"].shapes[1][0]
    assert ops.object.modifier_add(type="BOOLEAN") == DONE
    assert ops.object.modifier_boolean_set(index="0", pick="Art", pick_shape=bar) == DONE
    assert ops.object.modifier_boolean_set(index="0", target="Art", operation="SUBTRACT") == DONE
    assert cut_out() == [True, True]
    edit("Art")
    ops.mesh.select_all()
    assert ops.mesh.join_fills() == DONE and layers["Art"].shape_count == 1
    return second


def knob_cut(frame):
    doc.frame_current = frame
    face = layers["Face"]
    return not any(face.evaluated_shape(s, (0.0, -0.4))["contains"] for s in range(face.shape_count))


second = frames(True)
assert cut_out() == [True, True], "the drawing joined"
doc.frame_current = second
assert layers["Art"].shape_count == 1 and cut_out() == [True, True], "the other, with the bar alone, still names it"
second = frames(False)
assert not knob_cut(second) and cut_out() == [True, True], "the other drawing's knob was never picked"

print("shape joins followed: ok")
