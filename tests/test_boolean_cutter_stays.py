"""Apply on a Boolean takes the shapes it used out of their layers, but not those another Boolean still uses, on another
layer or the same one: those stay, hidden by that Boolean as before, which goes on cutting, and it says so. Applied last,
the other takes them.

Run with:  OpenAnimate --background --python tests/test_boolean_cutter_stays.py
"""

import _oanim
import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}


def box(name, x0, y0, x1, y1, outline=False):
    assert ops.layer.new() == FIN
    layer = layers.active
    layer.name = name
    layer.add_primitive("BOX", [(x0, y0), (x1, y1)], fill=True)
    layer.set_shape_style(0, has_outline=outline)
    ops.mesh.select_none()
    return layer


def boolean(name, operation="SUBTRACT"):
    layers.active = layers[name]
    assert ops.object.modifier_add(type="BOOLEAN", targets="Cutter", operation=operation) == FIN


def apply(name, index=0):
    layers.active = layers[name]
    before = wm.banner_report()[0]
    assert ops.object.modifier_apply(index=str(index)) == FIN
    told = wm.banner_report()
    return told[3] if told[0] != before else ""


def shown(name):
    """[(area to a thousandth, what of it others draw)] of the shapes a layer shows."""
    return [(round(s[4], 3), s[3]) for s in layers[name].evaluated()[2]]


def scene(outline=False):
    assert ops.wm.read_homefile(confirmed="1") == FIN
    box("One", -0.8, -0.5, -0.1, 0.5, outline)
    box("Two", 0.1, -0.5, 0.8, 0.5, outline)
    box("Cutter", -0.4, -0.2, 0.4, 0.2)


# --- Used by two layers -------------------------------------------------------------------------------------------------
scene()
boolean("One")
boolean("Two")
was = shown("One"), shown("Two"), shown("Cutter")
assert was[2] == [(0.32, "FILL")] or was[2] == [(0.32, "ALL")], was
steps = wm.undo_history()[1]
told = apply("One")
assert told == 'Applied. "Cutter" stays: the Boolean on "Two" uses it too', told
assert layers["Cutter"].shape_count == 1, "the cutter was taken away"
assert layers["Cutter"].shape_style(0)["has_fill"], "without its fill it would be gone once Two lets go of it"
assert (shown("One"), shown("Two"), shown("Cutter")) == was, ("the picture changed", shown("Two"), shown("Cutter"), was)
assert wm.undo_history()[1] == steps + 1
assert apply("Two") == "" and layers["Cutter"].shape_count == 0, "used by none now: gone"
assert shown("Two") == was[1]
ops.ed.undo()
ops.ed.undo()
assert (shown("One"), shown("Two"), shown("Cutter")) == was

# --- Used by two Booleans on one layer (the second does nothing more to the picture, but still has its cutter) -------------
scene()
boolean("One")
boolean("One", "INTERSECT")
layers.active = layers["One"]
was = shown("One")
told = apply("One")
assert told == 'Applied. "Cutter" stays: the Boolean on "One" uses it too', told
assert layers["Cutter"].shape_count == 1 and shown("One") == was, (shown("One"), was)

# --- One that is off, or whose eye for it is closed, doesn't use it ---------------------------------------------------------
scene()
boolean("One")
boolean("Two")
assert ops.object.modifier_boolean_set(index="0", target="Cutter", show="0") == FIN
assert apply("One") == "" and layers["Cutter"].shape_count == 0

# --- What the other doesn't draw leaves all the same: a cutter with a line, used by a fill and by a line alone. -------------
scene(outline=True)
layers["Cutter"].set_shape_style(0, has_outline=True)
layers["Two"].set_shape_style(0, has_fill=False)
boolean("One")
boolean("Two")
was = shown("Two")
apply("One")
style = layers["Cutter"].shape_style(0)
assert (style["has_fill"], style["has_outline"]) == (False, True), "its fill, which One took, showed again"
assert shown("Two") == was and shown("Cutter")[0][1] in ("ALL", "LINE"), shown("Cutter")

# --- Nothing left of it to draw, but still used: only its fill, taken by One, and Two, a line alone, cut by its outline. ------
scene()
layers["Two"].set_shape_style(0, has_outline=True, has_fill=False)
boolean("One")
boolean("Two")
was = shown("Two")
assert "stays" in apply("One") and layers["Cutter"].shape_count == 1, "the cutter was taken away"
assert shown("Two") == was, (shown("Two"), was)

# --- Where the cutter moves, the warning that other frames may look different is said too, as with a cutter only it uses ------
for others in (0, 1):
    scene()
    doc.auto_key, doc.frame_current = True, 10
    layers["Cutter"].location_x = 0.3
    doc.frame_current = 0
    boolean("One")
    if others:
        boolean("Two")
    told = apply("One")
    assert told.startswith("Applied as on frame 0: the frames where the layers move may look different now"), told
    assert told.endswith('. "Cutter" stays: the Boolean on "Two" uses it too') == bool(others), told

# --- Of two targets the second can't be applied (its own cutter is locked): all as it was, each layer where it was in memory ---
scene()
boolean("Two")
box("Locked", 0.6, 0.0, 1.0, 0.4)
layers.active = layers["Two"]
assert ops.object.modifier_add(type="BOOLEAN", targets="Locked", operation="SUBTRACT") == FIN
box("Three", -0.6, -0.4, 0.0, 0.0)
boolean("Three")
box("Whole", -1.0, -1.0, 1.0, 1.0)
layers.active = layers["Whole"]
assert ops.object.modifier_add(type="BOOLEAN", targets="Three|Two", operation="SUBTRACT") == FIN
layers["Locked"].locked = True
layers.active = layers["Whole"]
held = [(l.id, _oanim.layer_address(l.id)) for l in layers.all()]
was = [(l.name, len(l.points), len(l.modifiers)) for l in layers.all()]
assert ops.object.modifier_apply(index="0") == {"CANCELLED"}
assert [(l.name, len(l.points), len(l.modifiers)) for l in layers.all()] == was
assert [(l.id, _oanim.layer_address(l.id)) for l in layers.all()] == held

print("boolean cutter stays tests passed")
