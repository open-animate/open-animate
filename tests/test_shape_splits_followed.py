"""A shape split in two goes on as it did, both parts of it: a Boolean's picked shapes name both, a live copy's own look is on
both, and what drove the shape's colours, width and place drives both. By Separate Fills and by a point deleted that two halves
share. Undo and redo take all of it along, joining them again leaves one, and of a frame-by-frame layer's other drawings none
has a shape named that wasn't.

Run with:  OpenAnimate --background --python tests/test_shape_splits_followed.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
DONE = {'FINISHED'}
RED, GREEN = (1.0, 0.1, 0.1, 1.0), (0.1, 0.7, 0.2, 1.0)


def edit(name):
    ops.layer.select_none()
    layers.active = layers[name]
    ops.mesh.select_none()
    return layers[name]


def stroke(a, b, mode, width):
    ops.wm.tool_draw(mode=mode)
    wm.set_draw(line_width=width, fill_size=width, stabilize_window=0)
    rows = ["%r,%r,1.0,%r" % (a[0] + (b[0] - a[0]) * i / 40, a[1] + (b[1] - a[1]) * i / 40, 0.008 * i) for i in range(41)]
    return ops.draw.stroke(samples=";".join(rows), pixel=repr(2 / 1080))


def bar(layer):
    layer.add_curve([(-0.6, -0.1), (0.6, -0.1), (0.6, 0.15), (-0.6, 0.15)], closed=True, fill=True)


def bow(layer):
    """Two halves that meet in one point, one shape."""
    first = layer.point_count
    layer.add_curve([(-0.6, -0.15), (-0.05, -0.15), (0.0, 0.0), (-0.05, 0.15), (-0.6, 0.15)], closed=True, fill=True)
    layer.add_curve([(0.6, 0.15), (0.05, 0.15), (0.0, 0.0), (0.05, -0.15), (0.6, -0.15)], closed=True, fill=True)
    ops.mesh.select_none()
    layer.select_points([first + 2, first + 7])
    assert ops.mesh.merge() == DONE


def separate_fills():
    edit("Holes")
    assert stroke((0.0, -0.32), (0.0, 0.35), "FILL_ERASER", 0.05) == DONE
    ops.mesh.select_all()
    assert ops.mesh.separate_fills() == DONE


def delete_point():
    holes = edit("Holes")
    holes.select_points([i for i, p in enumerate(holes.points) if math.hypot(p[0], p[1]) < 0.01])
    assert ops.mesh.delete_points() == DONE


def scene(draw):
    """Holes: a knob and a shape over it. Face: a Boolean that cuts that shape, picked, out of it, on Holes and on its copy."""
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    layers.active.name = "Face"
    layers["Face"].add_curve([(-0.8, -0.6), (0.8, -0.6), (0.8, 0.6), (-0.8, 0.6)], closed=True, fill=True)
    assert ops.layer.new() == DONE
    layers.active.name = "Holes"
    layers["Holes"].add_curve([(-0.1, -0.9), (0.1, -0.9), (0.1, -0.7), (-0.1, -0.7)], closed=True, fill=True)
    draw(layers["Holes"])
    assert layers["Holes"].shape_count == 2
    assert ops.layer.make_reference() == DONE
    layers.active.name = "Copy"
    layers["Copy"].set_shape_style(1, fill=RED, line_width=0.03)
    assert near(layers["Copy"].shape_style(1)["fill"], RED)
    assert ops.layer.make_reference() == DONE
    layers.active.name = "Second"
    assert layers["Second"].shape_style(1)["fill"] != GREEN
    layers["Second"].set_shape_style(1, fill=GREEN)
    edit("Face")
    assert ops.object.modifier_add(type="BOOLEAN") == DONE
    for name in ("Holes", "Copy"):
        assert ops.object.modifier_boolean_set(index="0", pick=name, pick_shape=layers["Holes"].shapes[1][0]) == DONE
        assert ops.object.modifier_boolean_set(index="0", target=name, operation="SUBTRACT") == DONE
    holes = str(layers["Holes"].id)
    start = "shapes[%d]." % layers["Holes"].shape_ids[1]
    assert ops.anim.driver_add(layer=holes, path=start + "fill", component="0", expression="frame/20") == DONE
    assert ops.anim.driver_add(layer=holes, path=start + "line_width", expression="frame") == DONE
    assert ops.anim.driver_add(layer=holes, path=start + "position", component="1", expression="frame/50") == DONE
    assert ops.anim.driver_add(layer=str(layers["Copy"].id), path=start + "line", component="1", expression="frame/20") == DONE


def cut_out():
    face = layers["Face"]
    return [not any(face.evaluated_shape(s, at)["contains"] for s in range(face.shape_count)) for at in ((-0.45, 0.0), (0.45, 0.0))]


def driven():
    return sorted(d["target"]["path"] for d in oanim.data.drivers)


def near(a, b):
    return max(abs(x - y) for x, y in zip(a, b)) < 1e-4


for draw, split in ((bar, separate_fills), (bow, delete_point)):
    name = split.__name__
    scene(draw)
    assert cut_out() == [True, True], name
    split()
    holes = layers["Holes"]
    assert holes.shape_count == 3, (name, holes.shapes)
    knob, one, two = holes.shape_ids
    names = [s[0] for s in holes.shapes]

    def as_split():
        face, holes = layers["Face"], layers["Holes"]
        assert holes.shape_ids == [knob, one, two], (name, holes.shape_ids)
        picked = face.modifiers[0]["target_shapes"]
        assert {k: sorted(v) for k, v in picked.items()} == {k: sorted(names[1:]) for k in ("Holes", "Copy")}, (name, picked)
        assert cut_out() == [True, True], (name, "both halves are cut out")
        for layer, fill in (("Copy", RED), ("Second", GREEN)):
            for s in (1, 2):
                assert near(layers[layer].shape_style(s)["fill"], fill), (name, layer, s, layers[layer].shape_style(s)["fill"])
        assert abs(layers["Copy"].shape_style(2)["line_width"] - 0.03) < 1e-6, (name, "the copy's own width")
        assert len(driven()) == 8 and sum("[%d]" % two in p for p in driven()) == 4, (name, driven())

    as_split()
    # Driven, both halves alike.
    rest = [p[1] for p in layers["Holes"].points]
    doc.frame_current = 10
    holes = layers["Holes"]
    styles = [holes.shape_style(s) for s in (1, 2)]
    assert all(abs(s["fill"][0] - 0.5) < 1e-4 for s in styles) and near(styles[0]["fill"], styles[1]["fill"]), (name, styles)
    assert abs(styles[0]["line_width"] - 10 / 540) < 1e-5 and styles[0]["line_width"] == styles[1]["line_width"], (name, styles)
    up = [p[1] - y for p, y in zip(holes.points, rest)]
    assert all(abs(u - (0.2 if i >= 4 else 0.0)) < 1e-4 for i, u in enumerate(up)), (name, "both moved up", up)
    doc.frame_current = 0
    assert not any(d["error"] for d in oanim.data.drivers), oanim.data.drivers
    # Undone and done again.
    assert ops.ed.undo() == DONE
    assert layers["Holes"].shape_ids == [knob, one] and cut_out() == [True, True] and len(driven()) == 4, (name, "undone")
    assert layers["Face"].modifiers[0]["target_shapes"]["Holes"] == [names[1]], name
    assert ops.ed.redo() == DONE
    as_split()
    # One again: named once, driven once.
    holes = edit("Holes")
    holes.select_points(list(range(4, holes.point_count)))
    assert ops.mesh.join_fills() == DONE and layers["Holes"].shape_ids == [knob, one], (name, layers["Holes"].shape_ids)
    assert layers["Face"].modifiers[0]["target_shapes"] == {"Holes": [names[1]], "Copy": [names[1]]}, name
    assert cut_out() == [True, True] and len(driven()) == 4, (name, driven())

# --- Frame by frame: the other drawings show what they did, and what is drawn on them later isn't named ----------------------------
def knobs(shift):
    """Shapes one after another, points and all numbered in turn: one of them is the id asked for, by one `shift` or another."""
    for i in range(12):
        more = [(0.1 - 0.02 * k, -0.3) for k in range(shift if i == 0 else 0)]
        layers["Holes"].add_curve([(-0.1, -0.5), (0.1, -0.5), (0.1, -0.3)] + more + [(-0.1, -0.3)], closed=True, fill=True)


def knob_cut():
    face = layers["Face"]
    return not any(face.evaluated_shape(s, (0.0, -0.4))["contains"] for s in range(face.shape_count))


for shift in range(5):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    layers.active.name = "Face"
    layers["Face"].add_curve([(-0.8, -0.6), (0.8, -0.6), (0.8, 0.6), (-0.8, 0.6)], closed=True, fill=True)
    doc.frame_current = 1
    assert ops.layer.new_fbf_vector() == DONE
    layers.active.name = "Holes"
    bar(layers["Holes"])
    picked = layers["Holes"].shapes[0][0]
    starts = [1]
    for _ in range(2):
        assert ops.fbf.drawing_new(mode="DUPLICATE") == DONE
        starts.append(doc.frame_current)
    doc.frame_current = 1
    edit("Face")
    assert ops.object.modifier_add(type="BOOLEAN") == DONE
    assert ops.object.modifier_boolean_set(index="0", pick="Holes", pick_shape=picked) == DONE
    assert ops.object.modifier_boolean_set(index="0", target="Holes", operation="SUBTRACT") == DONE
    # Shapes on the second drawing, one of which has the id the first drawing gives out next.
    doc.frame_current = starts[1]
    edit("Holes")
    knobs(shift)
    assert not knob_cut()
    doc.frame_current = 1
    separate_fills()
    assert layers["Holes"].shape_count == 2 and cut_out() == [True, True], (shift, "both halves, on the drawing cut")
    doc.frame_current = starts[1]
    assert cut_out() == [True, True] and not knob_cut(), (shift, "the second drawing's knobs were never picked")
    doc.frame_current = starts[2]
    edit("Holes")
    knobs((shift + 1) % 5)
    doc.frame_current = 0
    doc.frame_current = starts[2]
    assert cut_out() == [True, True] and not knob_cut(), (shift, "nor those drawn on the third since")

print("shape splits followed: ok")
