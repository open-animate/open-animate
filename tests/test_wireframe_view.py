"""Wireframe, the third Viewport Shading mode: Shift Z shows it and again what was there before, Z opens the pie of the
three, Alt Z is the overlays'. Saved with the file, left alone by undo. It shows the layers the renderer would, Media
and raster ones as pictures; a layer that isn't being edited has thin wires in one colour whatever is picked in it, or with
Random Wire Colors in a colour of its own."""
import os
import tempfile

import _oanim
import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
STILL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "media", "still.png")
BLACK = (0.0, 0.0, 0.0)


def mode():
    return wm.shading()["mode"]


ops.wm.read_homefile(confirmed="1")
doc.frame_current = 0

# --- The operators and their keys ---------------------------------------------------------------------------------
assert mode() == "SOLID" and wm.shading()["random_wire_colors"] is False
for m in ("WIREFRAME", "RENDERED", "SOLID"):
    assert ops.view.shading_set(mode=m) == {'FINISHED'} and mode() == m
assert ops.view.shading_set(mode="BOXES") == {'CANCELLED'} and mode() == "SOLID", "an unknown mode changes nothing"
assert ops.view.shading_set() == {'CANCELLED'} and mode() == "SOLID"
for m in ("SOLID", "RENDERED"):
    wm.set_shading("mode", m)
    assert wm.event_simulate("Z", shift=True, area="Viewport") and mode() == "WIREFRAME"
    assert wm.event_simulate("Z", shift=True, area="Viewport") and mode() == m, "back as it was"
# Setting the mode it is in doesn't lose the one before.
wm.set_shading("mode", "RENDERED")
wm.set_shading("mode", "WIREFRAME")
wm.set_shading("mode", "WIREFRAME")
assert ops.view.wireframe_toggle() == {'FINISHED'} and mode() == "RENDERED"
keys = oanim.keymap.items()
assert ("Viewport", "view.shading_pie", "Z") in keys
assert {i for k, i, label in keys if k == "Viewport" and label.replace("+", " ") == "Alt Z"} == {"view.overlays_toggle"}
assert {i for k, i, label in keys if k == "Viewport" and label.replace("+", " ") == "Shift Z"} == \
    {"view.wireframe_toggle"}
assert not any(i == "view.shading_toggle" for _, i, _ in keys), "the flip is on no key"

# --- Saved with the file, and what Shift Z goes back to: opened, Shift Z goes to Solid from Wireframe ---------------
path = os.path.join(tempfile.mkdtemp(prefix="oanim_wire_"), "wire.oanim")
wm.set_shading("mode", "SOLID")
wm.set_shading("mode", "WIREFRAME")
wm.set_shading("random_wire_colors", True)
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
assert mode() == "SOLID" and not wm.shading()["random_wire_colors"], "a new project starts in Solid"
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
assert mode() == "WIREFRAME" and wm.shading()["random_wire_colors"] is True
ops.view.wireframe_toggle()
assert mode() == "SOLID", "what was before is saved"
wm.set_shading("random_wire_colors", False)
assert ops.view.shading_set(mode="SOLID") == {'FINISHED'}
assert ops.view.shading_toggle() == {'FINISHED'} and mode() == "RENDERED"
assert ops.view.shading_toggle() == {'FINISHED'} and mode() == "SOLID"

# --- Undo and redo leave how it is shown alone, and changing it is unsaved but no step -----------------------------
ops.layer.new()
art = layers.active
art.add_curve([(-1.0, 0.0), (1.0, 0.0)])
ops.mesh.select_all()
ops.layer.new()
wm.set_shading("mode", "WIREFRAME")
wm.set_shading("random_wire_colors", True)
count = len(layers.all())
assert ops.ed.undo() == {'FINISHED'} and len(layers.all()) == count - 1
assert mode() == "WIREFRAME" and wm.shading()["random_wire_colors"], "undo keeps the view"
wm.set_shading("mode", "RENDERED")
assert ops.ed.redo() == {'FINISHED'} and len(layers.all()) == count
assert mode() == "RENDERED", "so does redo"
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'} and not oanim.data.is_dirty
ops.view.shading_set(mode="SOLID")
assert oanim.data.is_dirty, "saved with the file, so unsaved now"
assert ops.ed.undo() == {'FINISHED'} and len(layers.all()) == count - 1, "a view change is no undo step"
wm.set_shading("random_wire_colors", False)

# The panel that adjusts the last operation leaves it alone too.
wm.set_shading("mode", "SOLID")
ops.layer.new()
layers.active = next(l for l in layers.all() if l.type == "VECTOR" and len(l.points) == 2)
ops.mesh.select_all()
count = len(layers.active.points)
wm.set_shading("mode", "WIREFRAME")
assert ops.mesh.subdivide(number_cuts="1") == {'FINISHED'} and len(layers.active.points) == count + 1
assert wm.redo_last(number_cuts="2") == "FINISHED" and len(layers.active.points) == count + 2
assert mode() == "WIREFRAME", "adjusting an operation keeps the view"

# --- Each viewport keeps its own: the keys change the one the mouse is over -----------------------------------------
draw = lambda *a: _oanim.area_shading_draw(*a)[:2]
wm.set_shading("mode", "SOLID")
assert draw(1, 10, False, False) == ("SOLID", True), "the first drawn is the one in use"
assert draw(2, 10, False, True) == ("SOLID", False), "a split starts as a copy"
wm.event_simulate("Z", shift=True, area="Viewport")
assert draw(1, 11, True, False) == ("WIREFRAME", True) and draw(2, 11, False, False) == ("SOLID", False)
assert mode() == "WIREFRAME", "drawing another leaves the one in use's"
assert draw(1, 12, False, False) == ("WIREFRAME", True) and draw(2, 12, True, False) == ("SOLID", True)
assert mode() == "SOLID", "the mouse over the other: its mode is the keys'"
ops.view.shading_set(mode="RENDERED")
assert draw(1, 13, False, False) == ("WIREFRAME", False) and draw(2, 13, False, False) == ("RENDERED", True)
assert mode() == "RENDERED", "the mouse over neither: still the last used"
assert draw(1, 14, True, False) == ("WIREFRAME", True) and draw(2, 14, False, False) == ("RENDERED", False)
assert ops.view.wireframe_toggle() == {'FINISHED'} and mode() == "SOLID", "each its own mode before, too"
wm.set_shading("mode", "WIREFRAME")
assert draw(2, 16, False, False) == ("RENDERED", True), "the one in use closed or hidden: another takes over"
assert draw(1, 16, False, False) == ("WIREFRAME", False), "as it last drew"
wm.set_shading("mode", "SOLID")

# Its overlays too, every setting.
def over(*a):
    return _oanim.area_shading_draw(*a)[2]


def grid(*a):
    return _oanim.area_shading_draw(*a)[3]


assert wm.overlays()["show"] and over(1, 20, True, False)
assert over(2, 20, False, True), "a split starts as a copy"
wm.set_overlay("show", False)
assert not over(1, 21, True, False) and over(2, 21, False, False), "off in the one in use alone"
assert not wm.overlays()["show"], "drawing another leaves the one in use's"
wm.set_overlay("grid", True)
assert grid(1, 22, False, False) and not grid(2, 22, False, False) and wm.overlays()["grid"]
assert not over(3, 22, False, True) and grid(3, 22, False, False), "a split takes them all"
assert over(2, 23, True, False) and wm.overlays()["show"], "the mouse over the other: its own"
assert not wm.overlays()["grid"] and not grid(2, 23, False, False)
assert not over(1, 23, False, False) and wm.overlays()["show"]
ops.mesh.select_all()
assert ops.mesh.subdivide(number_cuts="1") == {'FINISHED'} and ops.ed.undo() == {'FINISHED'}
assert wm.overlays()["show"] and over(2, 24, False, False) and not over(1, 24, False, False), "undo leaves them"
assert not over(1, 25, True, False) and not wm.overlays()["show"]
wm.set_overlay("show", True)
wm.set_overlay("grid", False)
assert over(1, 26, True, False) and not grid(1, 26, False, False)

# --- What it shows: the layers shown, Media and raster ones as pictures, guides by their overlay --------------------------------------
art = next(l for l in layers.all() if l.type == "VECTOR" and len(l.points) > 1)
ops.layer.new()
other = layers.active
other.add_curve([(-1.0, 1.0), (1.0, 1.0)])
assert ops.media.add(filepath=STILL) == {'FINISHED'}
guide = layers.active
assert not guide.render_visible, "a picture starts as a guide"
ops.media.add(filepath=STILL)
film = layers.active
film.render_visible = True
assert ops.layer.new_raster() == {'FINISHED'}
paint = layers.active
wm.set_overlay("show", True)
wm.set_overlay("guides", True)
t = _oanim.wireframe_test()
assert {art.id, other.id, guide.id, film.id, paint.id} <= set(t["layers"])
assert set(t["pictures"]) == {guide.id, film.id, paint.id}, ("every picture, no drawing", t)
wm.set_overlay("show", False)
t = _oanim.wireframe_test()
assert guide.id not in t["layers"] and film.id in t["layers"], "guides are overlays"
assert set(t["pictures"]) == {film.id, paint.id}, ("the rest stay with the overlays off", t)
film.visible = False
assert _oanim.wireframe_test()["pictures"] == [paint.id], "a hidden one stays hidden"
film.visible = True
assert {art.id, other.id} <= set(t["layers"]), "the wires stay with the overlays off"
other.visible = False
assert other.id not in _oanim.wireframe_test()["layers"] and art.id in _oanim.wireframe_test()["layers"]
other.visible = True
wm.set_overlay("show", True)


# --- A layer that isn't being edited: thin, one colour, no points ---------------------------------------------------
def wires(layer, how=""):
    out = wm.overlay_colors(layer, BLACK, BLACK, 0.0, wireframe=how)
    return {w["color"] for w in out["wires"]}, {round(w["width"], 3) for w in out["wires"]}, len(out["points"])


layers.active = art
art.select_points(list(range(len(art.points))), True)
picked, widths, points = wires(art)
assert widths == {1.6} and points == len(art.points), ("edited: picked, with its points", picked, widths, points)
plain, widths, points = wires(art, "PLAIN")
assert plain == {"#919191"} and widths == {1.0} and points == 0, (plain, widths, points)
assert plain != picked

# --- Random Wire Colors: each layer its own, always the same one -----------------------------------------------------
random, widths, points = wires(art, "RANDOM")
assert len(random) == 1 and random != plain and widths == {1.0} and points == 0, (random, widths, points)
assert wires(art, "RANDOM")[0] == random, "the same every time"
colors = [next(iter(random)), next(iter(wires(other, "RANDOM")[0]))]
for _ in range(6):
    ops.layer.new()
    layers.active.add_curve([(-1.0, 0.0), (1.0, 0.0)])
    colors.append(next(iter(wires(layers.active, "RANDOM")[0])))
assert len(set(colors)) == len(colors), ("each layer's own", colors)
for c in colors:
    r, g, b = (int(c[i:i + 2], 16) for i in (1, 3, 5))
    assert max(r, g, b) - min(r, g, b) > 60, ("a colour, not a grey", c)
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
assert wires(next(l for l in layers.all() if l.id == art.id), "RANDOM")[0] == random, "and once reopened"
# A layer's own color set is its colour only without Random Wire Colors.
art = next(l for l in layers.all() if l.id == art.id)
art.color_set = "THEME04"
assert wires(art, "PLAIN")[0] not in ({"#919191"}, random) and wires(art, "RANDOM")[0] == random

# --- A rig's wires: worked out once each, exactly where an edited layer has them ------------------------------------
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
doc.frame_current = 0
ops.layer.new()
grid = layers.active
assert grid.add_primitive("GRID", [(-1, -1), (1, 1)], columns=3, rows=3)
corner = tuple(grid.points[0][:2])
ops.layer.new()
line_layer = layers.active
line_layer.add_curve([(-0.8, 0.1), (-0.2, 0.5), (0.3, -0.4), (0.9, 0.2)])
ops.layer.new()
round_layer = layers.active
assert round_layer.add_primitive("CIRCLE", [(-0.5, -0.5), (0.6, 0.4)], fill=True)
for l, options in ((line_layer, {"precision": 0.002}), (round_layer, {"resample_self": True})):
    layers.active = l
    assert ops.object.modifier_add(type="MESH_DEFORM") == {'FINISHED'}
    l.modifier_set(0, layer=grid.name, shape=grid.shapes[0][0], **options)
ops.layer.new()
layers.active.add_curve([(-1.0, 1.2), (1.0, 1.3)])  # (nothing bends it)
doc.frame_current = 12
grid.set_point(0, (corner[0] - 0.4, corner[1] + 0.3))
grid.set_point(5, (0.1, 0.2))
for frame in (12, 5, 0):
    doc.frame_current = frame
    apart, points, more = _oanim.wireframe_poses_differ()
    print("wires, frame", frame, apart, points, more)
    assert apart == 0.0, ("the same wires", frame, apart)
    if frame:
        assert points > 0 and more > 0, ("a wire takes one run of the stack; an edited layer's, more", points, more)
print("wireframe view ok")
