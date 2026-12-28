"""The Boolean modifier: a layer's shapes and other layers' made one outline, as posed, each other layer acting as a sub
shape does (its own Operation: Union, Subtract, Intersect, Exclude; Smoothing rounding only the corners where the
outlines cross; an eye; Use Parent Line). The shapes it takes in from other layers stop drawing there (merged), so
nothing is drawn twice.

Run with:  OpenAnimate --background --python tests/test_boolean_modifier.py
"""

import math
import os
import tempfile

import oanim

layers = oanim.data.layers
doc = oanim.data.document
doc.frame_current = 0


def add_square(layer, x0, y0, x1, y1):
    """A square with sharp corners (Peak), as the active layer's."""
    layers.active = layer
    before = layer.point_count
    layer.add_curve([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], closed=True, fill=True)
    layer.select_points(range(layer.point_count), False)
    layer.select_points(range(before, layer.point_count))
    assert oanim.ops.mesh.peak() == {'FINISHED'}
    layer.select_points(range(layer.point_count), False)


head = layers.active
head.name = "head"
add_square(head, -1, -1, 1, 1)
oanim.ops.layer.new()
ear = layers.active
ear.name = "ear"
add_square(ear, 0.5, 0.5, 2, 2)
layers.active = head


def shown(layer):
    """[(area, merged)] of the shapes the layer draws or hands over."""
    return [(s[4], s[3]) for s in layer.evaluated()[2]]


def boolean_index():
    return next(i for i, m in enumerate(head.modifiers) if m["type"] == "BOOLEAN")


# --- Union: one outline round both, the ear drawn once ---------------------------------------------
assert oanim.ops.object.modifier_add(type="BOOLEAN", targets="ear") == {'FINISHED'}
m = head.modifiers[boolean_index()]
assert m["targets"] == ["ear"] and m["target_settings"] == [
    {"layer": "ear", "operation": "UNION", "smoothing": 0.0, "show": True, "use_parent_line": True}], m
(area, merged), = shown(head)
assert abs(area - 6.0) < 1e-3 and not merged, ("4 + 2.25 - the 0.25 overlap", area)
(ear_area, ear_merged), = shown(ear)
assert ear_merged == "ALL" and abs(ear_area - 2.25) < 1e-3, "the ear's shape is drawn by head now, not by itself"

# The result keeps the drawings' curves: the head's own corners and the ear's are the same points as drawn.
points = head.evaluated()[0]
assert any(abs(x + 1) < 1e-4 and abs(y + 1) < 1e-4 for x, y in points), "the head's own corner"
assert any(abs(x - 2) < 1e-4 and abs(y - 2) < 1e-4 for x, y in points), "and the ear's"

# Smoothing (the ear's own) rounds the two corners where the outlines cross, and only those.
oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), target="ear", smoothing="0.3")
(area, _), = shown(head)
assert 6.0 + 1e-4 < area < 6.2, ("the two inner corners filled in a little", area)
points = head.evaluated()[0]
assert any(abs(x + 1) < 1e-4 and abs(y + 1) < 1e-4 for x, y in points), "the head's own corner stays sharp"
assert any(abs(x - 2) < 1e-4 and abs(y - 2) < 1e-4 for x, y in points), "and the ear's"
assert abs(head.modifiers[boolean_index()]["target_settings"][0]["smoothing"] - 0.3) < 1e-6

# --- Moved layers merge where they are -------------------------------------------------------------
oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), smoothing="0")
ear.location_x = 0.25
(area, _), = shown(head)
assert abs(area - (4 + 2.25 - 0.25 * 0.5)) < 1e-3, ("the overlap is half as wide now", area)
ear.location_x = 0.0

# --- A hidden layer is out of a Union; then the ear draws itself again --------------------------------
ear.visible = False
(area, _), = shown(head)
assert abs(area - 4.0) < 1e-3, area
ear.visible = True
head.visible = False
assert shown(ear)[0][1] == "", "with head hidden, nothing draws the ear for it"
head.visible = True

# --- The eye: off, the ear does nothing and draws itself ----------------------------------------------
assert oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), target="ear", show="0") == {'FINISHED'}
(area, _), = shown(head)
assert abs(area - 4.0) < 1e-3, area
assert shown(ear)[0][1] == "", "its eye closed, the ear draws itself"
oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), target="ear", show="1")

# --- Use Parent Line off: the ear's stretch of the result draws with the ear's own line -----------------------
assert [m for _, m in shown(head)] == [""], "on: the head's line all round"
assert oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), target="ear", use_parent_line="0") ==     {'FINISHED'}
assert head.modifiers[boolean_index()]["target_settings"][0]["use_parent_line"] is False
assert [m for _, m in shown(head)] == ["", "FILL"], ("a line of the ear's own along its stretch", shown(head))
oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), target="ear", use_parent_line="1")
assert len(shown(head)) == 1

# --- Subtract, Intersect and Exclude: the ear cuts (hidden or not) ---------------------------------------
oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), operation="SUBTRACT")
(area, _), = shown(head)
assert abs(area - 3.75) < 1e-3, area
ear.visible = False
(area, _), = shown(head)
assert abs(area - 3.75) < 1e-3, "a cutter cuts while hidden, as a mask shape does"
ear.visible = True
assert shown(ear)[0][1] == "ALL", "the cutter isn't drawn"
oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), operation="INTERSECT")
(area, _), = shown(head)
assert abs(area - 0.25) < 1e-3, area
oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), operation="EXCLUDE")
inside = [head.evaluated_shape(0, p)["contains"] for p in ((0.0, 0.0), (0.75, 0.75), (1.5, 1.5))]
assert inside == [True, False, True], ("both but where they overlap", inside)
assert oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), operation="MIX") == {'CANCELLED'}
oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), operation="UNION")

# --- Picking shapes: only those merge; the rest draw as they were ----------------------------------------
add_square(ear, 3, 3, 4, 4)
layers.active = head
ear_shapes = [s[0] for s in ear.evaluated()[2]]
first = ear_shapes[0]
assert oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), target="ear", target_shapes=first) == {'FINISHED'}
assert head.modifiers[boolean_index()]["target_shapes"] == {"ear": [first]}
assert [s[1] for s in shown(ear)] == ["ALL", ""], "the other square still draws on the ear layer"
(area, _), = shown(head)
assert abs(area - 6.0) < 1e-3, area

# --- What a merge takes: what its own shape draws. An outline-only layer takes the ear's line, the ear
# keeps drawing its fill; a fill-only layer takes its fill. A Boolean on each joins both, their corners alike. --------
oanim.ops.layer.new()
outline = layers.active
outline.name = "outline"
add_square(outline, -1, -1, 1, 1)
outline.set_shape_style(0, has_fill=False)
layers.active = outline
assert oanim.ops.object.modifier_add(type="BOOLEAN", targets="ear") == {'FINISHED'}
oanim.ops.object.modifier_boolean_set(index=str(len(outline.modifiers) - 1), target="ear", target_shapes=first)
oanim.ops.object.modifier_boolean_set(index=str(len(outline.modifiers) - 1), smoothing="0.1")
assert shown(ear)[0][1] == "ALL", "head's full merge still takes it all"
layers.active = head
oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), smoothing="0.1")
(outline_area, _), = shown(outline)
(area, _), = shown(head)
assert 6.0 < outline_area and abs(area - outline_area) < 1e-6, ("the same outline, its corners alike", area, outline_area)
# Corners Only was taken out: asked for, it's refused.
assert oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), corners_only="1") == {'CANCELLED'}
assert "corners_only" not in head.modifiers[boolean_index()]
oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), smoothing="0")
layers.active = outline
assert oanim.ops.layer.delete() == {'FINISHED'}
layers.active = head

# --- The own Shapes eyedropper (pick_own=): a shape clicked joins the picks ------------------------------------
i = str(boolean_index())
own_name = head.evaluated()[2][0][0]
assert oanim.ops.object.modifier_boolean_set(index=i, pick_own=own_name) == {'FINISHED'}
assert head.modifiers[boolean_index()]["shapes"] == [own_name], "taking all, just the one clicked"
assert oanim.ops.object.modifier_boolean_set(index=i, pick_own=own_name) == {'FINISHED'}
assert head.modifiers[boolean_index()]["shapes"] == [own_name], "clicked again, still once"
assert oanim.ops.object.modifier_boolean_set(index=i, pick_own="nope") == {'CANCELLED'}
assert oanim.ops.object.modifier_boolean_set(index=i, shapes="") == {'FINISHED'}
assert head.modifiers[boolean_index()]["shapes"] == []

# --- Two layers merging each other stop there (no endless loop) ----------------------------------------
layers.active = ear
assert oanim.ops.object.modifier_add(type="BOOLEAN", targets="head") == {'FINISHED'}
assert len(head.evaluated()[2]) >= 1 and len(ear.evaluated()[2]) >= 1
oanim.ops.object.modifier_remove(index=str(len(ear.modifiers) - 1))
layers.active = head

# --- A target's Smoothing is keyed on its own path ---------------------------------------------------------
key_path = "modifiers[%d].targets[0].smoothing" % boolean_index()
oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), smoothing="0.05")
assert oanim.ops.anim.keyframe_toggle(layer=str(head.id), paths=key_path) == {'FINISHED'}
doc.frame_current = 10
oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), smoothing="0.25")
head.keyframe_insert(key_path)
assert [k["frame"] for k in head.keyframes(key_path)] == [0, 10], head.keyframes(key_path)
doc.frame_current = 5
between = head.modifiers[boolean_index()]["target_settings"][0]["smoothing"]
assert 0.05 + 1e-4 < between < 0.25 - 1e-4, ("keyed, it animates", between)
doc.frame_current = 0

# --- Saved and opened -----------------------------------------------------------------------------------
path = os.path.join(tempfile.mkdtemp(), "merge.oanim")
assert oanim.ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
assert oanim.ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
head = next(l for l in layers.all() if l.name == "head")
ear = next(l for l in layers.all() if l.name == "ear")
m = head.modifiers[boolean_index()]
ts = m["target_settings"][0]
assert (m["targets"], ts["operation"], abs(ts["smoothing"] - 0.05) < 1e-6) == (["ear"], "UNION", True), m
assert m["target_shapes"] == {"ear": [first]}
assert m["name"] == "Boolean"

# A file from when it was called Merge opens with a Boolean (its default name renamed too).
import json, zipfile
old = os.path.join(os.path.dirname(path), "old.oanim")
with zipfile.ZipFile(path) as zin, zipfile.ZipFile(old, "w", zipfile.ZIP_DEFLATED) as zout:
    for item in zin.infolist():
        data = zin.read(item.filename)
        if item.filename == "document.json":
            d = json.loads(data)
            renamed = 0

            def walk(o):
                global renamed
                if isinstance(o, dict):
                    if o.get("type") == "BOOLEAN" and o.get("name") == "Boolean":
                        o["type"], o["name"] = "MERGE", "Merge"
                        # Before 2026-12-08: one Operation and Smoothing (keyed) for every target.
                        for t in o["targets"]:
                            if "smoothing_keys" in t:
                                o["smoothing_keys"] = t["smoothing_keys"]
                            for k in ("operation", "smoothing", "smoothing_keys", "show", "use_parent_line"):
                                t.pop(k, None)
                        assert "smoothing_keys" in o, "keyed above"
                        o["operation"], o["smoothing"] = "SUBTRACT", 0.05
                        o["corners_only"] = True  # taken out 2026-12-08: opens as a plain Boolean
                        renamed += 1
                    for v in o.values():
                        walk(v)
                elif isinstance(o, list):
                    for v in o:
                        walk(v)
            walk(d)
            assert renamed == 1, renamed
            data = json.dumps(d).encode()
        zout.writestr(item, data)
assert oanim.ops.wm.open_mainfile(filepath=old, confirmed="1") == {'FINISHED'}
head = next(l for l in layers.all() if l.name == "head")
ear = next(l for l in layers.all() if l.name == "ear")
m = head.modifiers[boolean_index()]
assert (m["type"], m["name"], m["targets"]) == ("BOOLEAN", "Boolean", ["ear"]), m
ts = dict(m["target_settings"][0])
assert abs(ts.pop("smoothing") - 0.05) < 1e-6 and ts == {
    "layer": "ear", "operation": "SUBTRACT", "show": True, "use_parent_line": True},     ("each target takes the old Operation and Smoothing", m)
assert "corners_only" not in m
doc.frame_current = 5
assert abs(head.modifiers[boolean_index()]["target_settings"][0]["smoothing"] - between) < 1e-5, "and its keys"
doc.frame_current = 0
oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), operation="UNION")

# --- Apply (Setup only): the outline becomes head's, the ear's merged square leaves it ----------------
layers.active = head
oanim.ops.object.modifier_boolean_set(index=str(boolean_index()), smoothing="0")
doc.frame_current = 5
assert oanim.ops.object.modifier_apply(index=str(boolean_index())) == {'CANCELLED'}
doc.frame_current = 0
assert oanim.ops.object.modifier_apply(index=str(boolean_index())) == {'FINISHED'}
assert not any(mod["type"] == "BOOLEAN" for mod in head.modifiers)
assert [round(a, 3) for a, _ in shown(head)] == [6.0], shown(head)
assert [s[1] for s in shown(ear)] == [""] and abs(shown(ear)[0][0] - 1.0) < 1e-3, "only the other square left"
oanim.ops.ed.undo()
assert any(mod["type"] == "BOOLEAN" for mod in head.modifiers), "undo brings it back"

# --- The eyedropper (pick=, pick_shape=): a clicked shape and its layer go in -------------------------
oanim.ops.layer.new()
cheek = layers.active
cheek.name = "cheek"
add_square(cheek, -1.5, -0.5, -0.8, 0.5)
add_square(cheek, -1.5, -2.0, -0.5, -1.2)
cheek.add_curve([(5.0, 5.0), (6.0, 5.0), (6.0, 6.0)])
names = [s[0] for s in cheek.evaluated()[2]]
layers.active = head
i = str(boolean_index())
assert oanim.ops.object.modifier_boolean_set(index=i, pick="cheek", pick_shape=names[0]) == {'FINISHED'}
m = head.modifiers[boolean_index()]
assert m["targets"] == ["ear", "cheek"] and m["target_shapes"]["cheek"] == [names[0]], m
assert oanim.ops.object.modifier_boolean_set(index=i, pick="cheek", pick_shape=names[1]) == {'FINISHED'}
assert head.modifiers[boolean_index()]["target_shapes"]["cheek"] == [names[0], names[1]], "a second shape joins its picks"
assert oanim.ops.object.modifier_boolean_set(index=i, pick="cheek", pick_shape=names[2]) == {'CANCELLED'},     "an open line can't merge"
assert oanim.ops.object.modifier_boolean_set(index=i, pick="head", pick_shape="S1") == {'CANCELLED'}
# Clicked on a layer taking all its shapes: just the shape clicked, not all of them.
assert oanim.ops.object.modifier_boolean_set(index=i, target="cheek", target_shapes="") == {'FINISHED'}
assert head.modifiers[boolean_index()]["target_shapes"]["cheek"] == []
assert oanim.ops.object.modifier_boolean_set(index=i, pick="cheek", pick_shape=names[1]) == {'FINISHED'}
assert head.modifiers[boolean_index()]["target_shapes"]["cheek"] == [names[1]], "the shape clicked, not all"
# Picked on the ear's row: the cheek takes its place.
assert oanim.ops.object.modifier_boolean_set(index=i, pick="cheek", pick_shape=names[0], replace=str(ear.id)) ==     {'FINISHED'}
assert head.modifiers[boolean_index()]["targets"] == ["cheek"], head.modifiers[boolean_index()]

# --- A shape drawn (or flipped) the other way round joins, rather than cutting the overlap out --------
oanim.ops.layer.new()
left = layers.active
left.name = "left"
add_square(left, 10, 0, 12, 2)
oanim.ops.layer.new()
right = layers.active
right.name = "right"
layers.active = right
right.add_curve([(11, 0), (11, 2), (14, 2), (14, 0)], closed=True, fill=True)  # clockwise
right.select_points(range(right.point_count))
assert oanim.ops.mesh.peak() == {'FINISHED'}
layers.active = left
assert oanim.ops.object.modifier_add(type="BOOLEAN", targets="right") == {'FINISHED'}
assert [round(s[4], 3) for s in left.evaluated()[2]] == [8.0], ("one shape, 4 + 6 - the 2 they share",
                                                                   left.evaluated()[2])

# The merged shape looks as its shape does now: a new colour shows at once, though the outlines
# haven't changed (what was worked out for them is kept).
left.set_shape_style(0, fill=(0.2, 0.4, 0.6, 1.0))
fill = left.evaluated()[2][0][5]
assert all(abs(a - b) < 1e-4 for a, b in zip(fill, (0.2, 0.4, 0.6, 1.0))), fill
left.set_shape_style(0, fill=(0.9, 0.1, 0.1, 1.0))
fill = left.evaluated()[2][0][5]
assert all(abs(a - b) < 1e-4 for a, b in zip(fill, (0.9, 0.1, 0.1, 1.0))), fill
assert [round(s[4], 3) for s in left.evaluated()[2]] == [8.0]

# --- The stack runs top to bottom, the Boolean at its place in it ----------------------------------
oanim.ops.wm.read_homefile(confirmed="1")
layers = oanim.data.layers
own = layers.active
own.add_curve([(0, 0), (2, 0), (2, 2), (0, 2)], closed=True, fill=True)
own.select_points(range(4))
oanim.ops.mesh.peak()
oanim.ops.layer.new()
other = layers.active
other.name = "other"
other.add_curve([(1, 1), (3, 1), (3, 3), (1, 3)], closed=True, fill=True)
other.select_points(range(4))
oanim.ops.mesh.peak()
layers.active = own
assert oanim.ops.object.modifier_add(type="BOOLEAN", targets="other") == {'FINISHED'}
assert oanim.ops.object.modifier_add(type="BEVEL") == {'FINISHED'}
assert [m["type"] for m in own.modifiers] == ["BOOLEAN", "BEVEL"], "new modifiers go at the bottom"
own.modifier_set(1, amount=0.1, limit="NONE", show_viewport=False)
joined = len(own.evaluated()[0])
own.modifier_set(1, show_viewport=True)
# Bevel below: every point of the joined outline is cut in two.
points, _, shapes = own.evaluated()
assert len(points) == 2 * joined, (len(points), joined)
below = shapes[0][4]
# Bevel above: only the layer's own square is cut, then joined: a different outline.
assert oanim.ops.object.modifier_move_to(index="1", to="0") == {'FINISHED'}
points, _, shapes = own.evaluated()
assert len(points) != 2 * joined and abs(shapes[0][4] - below) > 1e-3, (len(points), shapes[0][4], below)

# --- A Boolean that leaves nothing isn't applied, and changes nothing -------------------------------
for operation, place in (("SUBTRACT", (-1, -1, 1, 1)), ("INTERSECT", (3, 3, 4, 4))):
    oanim.ops.wm.read_homefile(confirmed="1")
    layers = oanim.data.layers
    own = layers.active
    add_square(own, -.5, -.5, .5, .5)
    oanim.ops.layer.new()
    layers.active.name = "cutter"
    add_square(layers.active, *place)
    layers.active = own
    assert oanim.ops.object.modifier_add(type="BOOLEAN", targets="cutter") == {'FINISHED'}
    assert oanim.ops.object.modifier_boolean_set(index="0", target="cutter", operation=operation) == {'FINISHED'}
    was = (own.shape_count, own.curve_count, own.point_count, len(own.modifiers))
    assert oanim.ops.object.modifier_apply(index="0") == {'CANCELLED'}
    now = (own.shape_count, own.curve_count, own.point_count, len(own.modifiers))
    assert now == was, ("a Boolean not applied changed the drawing", operation, was, now)
    assert "leaves nothing" in oanim.wm.banner_report()[3], oanim.wm.banner_report()

# --- Shapes with sub shapes of their own: the target's go in with it as the Boolean is applied, and leave with it; the layer's own
# second shape keeps its, before and after
for sub in ("UNION", "SUBTRACT", "EXCLUDE"):
    for operation in ("UNION", "SUBTRACT", "INTERSECT", "EXCLUDE"):
        for whose in ("target", "own"):
            lives = []
            for applied_first in (True, False):
                oanim.ops.wm.read_homefile(confirmed="1")
                layers = oanim.data.layers
                own = layers.active
                add_square(own, -.6, -.5, .1, .5)
                if whose == "own":
                    add_square(own, .0, -.9, .6, -.2)
                    add_square(own, .5, -.6, .9, -.4)
                oanim.ops.layer.new()
                other = layers.active
                other.name = "Ear"
                add_square(other, -.2, -.3, .43, .27)
                if whose == "target":
                    add_square(other, .03, .11, .61, .41)
                tree = own if whose == "own" else other
                layers.active = tree
                ids = [str(s[0]) for s in tree.shapes][-2:]
                assert oanim.ops.mesh.shape_parent_set(shape=ids[1], parent=ids[0]) == {'FINISHED'}
                if sub != "UNION":
                    assert oanim.ops.mesh.shape_op_set(shape=ids[1], op=sub) == {'FINISHED'}
                if applied_first:
                    assert oanim.ops.mesh.shape_apply(shape=ids[1]) == {'FINISHED'}
                layers.active = own
                assert oanim.ops.object.modifier_add(type="BOOLEAN", targets="Ear") == {'FINISHED'}
                if operation != "UNION":
                    assert oanim.ops.object.modifier_boolean_set(index="0", target="Ear", operation=operation) == {'FINISHED'}
                lives.append(sum(s[4] for s in own.evaluated()[2] if not s[3]))
            what = (sub, operation, whose, lives)
            assert abs(lives[0] - lives[1]) < 1e-3, (what, "as with the sub shape applied first")
            assert oanim.ops.object.modifier_apply(index="0") == {'FINISHED'}, what
            now = sum(s[4] for s in own.evaluated()[2] if not s[3])
            assert abs(now - lives[1]) < 1e-3, (what, "applied", now)
            assert len(other.shapes) == 0, (what, "left in Ear", other.shapes)



def drawing(name, *boxes, scale=1.0):
    """A layer of boxes, the second a sub shape of the first."""
    if name != "Head":
        oanim.ops.layer.select_none()
        assert oanim.ops.layer.new() == {'FINISHED'}
    layer = oanim.data.layers.active
    layer.name = name
    for x0, y0, x1, y1 in boxes:
        add_square(layer, x0 / scale, y0 / scale, x1 / scale, y1 / scale)
    if len(boxes) > 1:
        a, b = [str(s[0]) for s in layer.shapes]
        assert oanim.ops.mesh.shape_parent_set(shape=b, parent=a) == {'FINISHED'}
    layer.scale_x = layer.scale_y = scale
    return layer


def area(layer):
    return sum(s[4] for s in layer.evaluated()[2] if not s[3]) * layer.scale_x * layer.scale_y


def boolean(own, targets, operation):
    oanim.ops.layer.select_none()
    oanim.data.layers.active = own
    assert oanim.ops.object.modifier_add(type="BOOLEAN", targets=targets) == {'FINISHED'}
    index = [i for i, m in enumerate(own.modifiers) if m["type"] == "BOOLEAN"][-1]
    if operation != "UNION":
        assert oanim.ops.object.modifier_boolean_set(index=str(index), operation=operation) == {'FINISHED'}
    return str(index)


# --- A target whose own sub shape leaves nothing of it on some frame: kept where both are, nothing is left then, not all of it
for sub in ("INTERSECT", "SUBTRACT"):
    oanim.ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.auto_key = True
    head = drawing("Head", (-.8, -.5, .8, .5))
    ear = drawing("Ear", (-.3, -.3, .3, .3), (.0, -.35, .7, .35) if sub == "INTERSECT" else (.1, -.35, 1.0, .35))
    assert oanim.ops.mesh.shape_op_set(shape=str(ear.shapes[1][0]), op=sub) == {'FINISHED'}
    doc.frame_current = 21
    ear.select_points(ear.curve_points(1))
    oanim.ops.mesh.translate(move_x="1" if sub == "INTERSECT" else "-.5", move_y="0")
    oanim.ops.mesh.select_none()
    boolean(head, "Ear", "INTERSECT")
    left = []
    for f in range(0, 31):
        doc.frame_current = f
        left.append(area(head))
    assert left[0] > .1 and left[-1] < 1e-6 and all(b < a + 1e-6 for a, b in zip(left[1:], left[2:])), (sub, left)

# --- Applied, a target goes in as it shows: with its own Boolean, and its sub shape's Smoothing at the size it has there
for inner in ("UNION", "SUBTRACT", "INTERSECT"):
    for outer in ("UNION", "SUBTRACT"):
        oanim.ops.wm.read_homefile(confirmed="1")
        head = drawing("Head", (-.6, -.5, .11, .5))
        ear = drawing("Ear", (-.1, -.3, .3, .27))
        tip = drawing("Tip", (.05, -.1, .5, .13))
        boolean(ear, "Tip", inner)
        index = boolean(head, "Ear", outer)
        was = area(head)
        assert oanim.ops.object.modifier_apply(index=index) == {'FINISHED'}, (inner, outer)
        assert abs(area(head) - was) < 1e-4, (inner, outer, was, area(head))
for own, other in ((1.0, 2.0), (1.0, .5), (2.0, .5)):
    oanim.ops.wm.read_homefile(confirmed="1")
    head = drawing("Head", (-.9, -.6, .9, .6), scale=own)
    ear = drawing("Ear", (-.5, -.3, .5, .3), (-.2, -.05, .23, .5), scale=other)
    hole = str(ear.shapes[1][0])
    assert oanim.ops.mesh.shape_op_set(shape=hole, op="SUBTRACT") == {'FINISHED'}
    assert oanim.ops.mesh.shape_smoothing_set(shape=hole, value=str(.1 / other)) == {'FINISHED'}
    index = boolean(head, "Ear", "INTERSECT")
    was = area(head)
    assert .4 < was < .6, was
    assert oanim.ops.object.modifier_apply(index=index) == {'FINISHED'}, (own, other)
    assert abs(area(head) - was) < 1e-4, (own, other, was, area(head))

# --- A target used twice: by the Boolean applied and by another target's own, it still goes in; one a hidden target alone uses shows
# by itself, and stays
def covered(layer):
    """The places of a grid the layer's fills cover, as they show."""
    looks = range(len(layer.evaluated()[2]))
    return {(x, y) for x in range(-14, 15) for y in range(-12, 13)
            if any(layer.evaluated_shape(i, (x / 20 + .013, y / 20 + .017))["contains"] for i in looks)}


for op, inner, outer, hide in (("SUBTRACT", "SUBTRACT", "SUBTRACT", False), ("UNION", "SUBTRACT", "SUBTRACT", False),
                               (None, "UNION", "SUBTRACT", True), (None, "SUBTRACT", "SUBTRACT", True)):
    oanim.ops.wm.read_homefile(confirmed="1")
    head = drawing("Head", (-.6, -.5, .21, .5))
    ear = drawing("Ear", (-.1, -.3, .3, .27))
    tip = drawing("Tip", (.1, -.1, .5, .13))
    boolean(ear, "Tip", inner)
    index = boolean(head, "Tip|Ear" if op else "Ear", outer)
    if op:
        assert oanim.ops.object.modifier_boolean_set(index=index, target="Tip", operation=op) == {'FINISHED'}
    ear.visible = not hide
    was = covered(head)
    assert oanim.ops.object.modifier_apply(index=index) == {'FINISHED'}, (op, inner, hide)
    assert covered(head) == was, (op, inner, hide, len(was), len(covered(head)))
    assert len(tip.shapes) == (1 if hide else 0) and len(ear.shapes) == 0, (op, inner, hide, tip.shapes, ear.shapes)
    oanim.ops.ed.undo()
    assert len(tip.shapes) == len(ear.shapes) == 1 and covered(head) == was, (op, inner, hide, "undone")

# --- And its shape, in a layer sized unevenly: applied, the picture is the one before
oanim.ops.wm.read_homefile(confirmed="1")
head = drawing("Head", (-.9, -.6, .9, .6))
ear = drawing("Ear", (-.5, -.3, .5, .3), (-.2, -.05, .23, .5))
hole = str(ear.shapes[1][0])
assert oanim.ops.mesh.shape_op_set(shape=hole, op="SUBTRACT") == {'FINISHED'}
assert oanim.ops.mesh.shape_smoothing_set(shape=hole, value=".1") == {'FINISHED'}
head.scale_y = 2.0
index = boolean(head, "Ear", "INTERSECT")


def near_hole():
    return {(x, y) for x in range(-60, 61) for y in range(-10, 26)
            if head.evaluated_shape(0, (x / 100 + .003, y / 100 + .003))["contains"]}


was = near_hole()
assert 1500 < len(was) < 3500, len(was)
assert oanim.ops.object.modifier_apply(index=index) == {'FINISHED'}
assert len(near_hole() ^ was) <= 2, sorted(near_hole() ^ was)

# --- On the frames where a frame-by-frame layer is blank, or has only an open line, it is nothing: Intersect with it leaves nothing,
# and a cutter isn't drawn where there is nothing for it to cut (what would join it is). A live copy of such a layer the same.
def drawn(layer):
    """The fills of the layer that draw, as places of a grid."""
    looks = [i for i in range(len(layer.evaluated()[2]))
             if not any(layer.evaluated_shape(i, (0, 0))[off] for off in ("hidden", "merged", "tree_empty"))]
    return sum(any(layer.evaluated_shape(i, (x / 20 + .013, y / 20 + .017))["contains"] for i in looks)
               for x in range(-14, 15) for y in range(-12, 13))


BLANKS = (("Ear", "INTERSECT", False), ("Ear", "INTERSECT", True), ("Ear", "SUBTRACT", False), ("Head", "SUBTRACT", False),
          ("Head", "INTERSECT", True), ("Head", "UNION", False))
for blank, op, line, copied in [(*case, copied) for copied in (False, True) for case in BLANKS]:
    oanim.ops.wm.read_homefile(confirmed="1")
    boxes = {"Head": (-.6, -.5, .21, .5), "Ear": (-.1, -.3, .5, .27)}
    made = {}
    for name, (x0, y0, x1, y1) in boxes.items():
        oanim.ops.layer.select_none()
        assert (oanim.ops.layer.new_fbf_vector if name == blank else oanim.ops.layer.new)() == {'FINISHED'}
        made[name] = layers.active
        made[name].name = name
        made[name].add_primitive("BOX", [(x0, y0), (x1, y1)], fill=True)
    head, ear = made["Head"], made["Ear"]
    doc.frame_current = 10
    layers.active = made[blank]
    assert oanim.ops.fbf.drawing_new(mode="BLANK") == {'FINISHED'}
    if line:
        made[blank].add_curve([(-.3, .1), (.1, .2)])
    doc.frame_current = 0
    if copied:
        original = made[blank].id
        assert oanim.ops.layer.make_reference() == {'FINISHED'}
        made[blank] = layers.active
        assert made[blank].id != original
        next(l for l in layers if l.id == original).visible = False
        head, ear = made["Head"], made["Ear"]
    boolean(head, "Ear", op)
    before = drawn(head)
    assert before > 0 and drawn(ear) == 0, (blank, op, line, copied, before, drawn(ear))
    doc.frame_current = 10
    whole = {"Ear": 0 if op == "INTERSECT" else 320, "Head": 0}[blank]
    assert abs(drawn(head) - whole) < 40, (blank, op, line, copied, before, drawn(head))
    assert (drawn(ear) > 0) == (blank == "Head" and op == "UNION"), (blank, op, line, copied, drawn(ear))
    doc.frame_current = 5
    assert drawn(head) == before, (blank, op, line, copied, before, drawn(head))

print("boolean_modifier: ok")
