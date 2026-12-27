"""Frame-by-frame layers and switches turned into each other (anim/frame_convert.hh): every frame shows the same after, there
and back; names, marks and settings kept; what can't be turned is refused and left as it was.

Run with:  OpenAnimate --background --python tests/test_frame_convert.py
"""

import oanim

ops, wm = oanim.ops, oanim.wm
FIN, NO = {'FINISHED'}, {'CANCELLED'}
FRAMES = (0, 1, 2, 3, 4, 5, 7, 8, 9, 12, 13, 30)


def fresh():
    global doc, layers
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_key = True
    doc.frame_current = 0
    ops.draw.preset_load(name="Ink")


def go(frame):
    doc.frame_current = frame


def named(name):
    return [l for l in layers.all() if l.name == name][0]


def stroke(y):
    rows = ["%f,%f,0.6,%f" % (-0.3 + 0.6 * i / 39, y, i / 100) for i in range(40)]
    return ops.draw.stroke(samples=";".join(rows), pixel=2.0 / 1080)


def blocks(layer):
    return [(b["start"], b["length"], b["drawing"]) for b in layer.exposures]


def drawn(layer):
    return round(layer.points[0][1], 2) if layer.point_count else None


def seen(name):
    """What shows on each frame, a frame-by-frame layer's or a switch's: every drawing's height."""
    out = []
    for f in FRAMES:
        go(f)
        layer = named(name)
        if layer.type == "SWITCH":
            child = next((c for c in layer.children if c.name == layer.switch_active), None)
            out.append(None if child is None else [drawn(c) for c in child.children] if child.children else drawn(child))
        else:
            out.append([drawn(c) for c in layer.children] if layer.children else drawn(layer))
    empty = lambda v: v is None or v == [] or (isinstance(v, list) and all(x is None for x in v))
    return [None if empty(v) else v for v in out]


# --- A vector layer: a cycle, an empty stretch, a name and a mark ------------------------------------------------------
fresh()
assert ops.layer.new_fbf_vector() == FIN
layers.active.name = "Fire"
fire = named("Fire")
go(1)
assert stroke(0.1) == FIN
assert ops.fbf.drawing_new() == FIN and stroke(0.2) == FIN
assert ops.fbf.drawing_new() == FIN and stroke(0.3) == FIN
fire.exposure_set(5, length=2)
fire.exposure_set(7, drawing=1)
fire.exposure_set(7, length=2)
assert ops.fbf.drawing_rename(drawing="2", name="Tall") == FIN
go(0)
fire.opacity = 0.5
go(12)
assert ops.fbf.drawing_place(drawing="2") == FIN
before, timing = seen("Fire"), blocks(fire)
assert before == [None, 0.1, 0.1, 0.2, 0.2, 0.3, 0.1, 0.1, None, 0.2, 0.2, 0.2], before
go(3)
layers.active = named("Fire")
assert ops.layer.convert_to_switch() == FIN
sw = named("Fire")
assert sw.type == "SWITCH" and not sw.frame_by_frame
assert [c.name for c in sw.children] == ["Drawing 1", "Tall", "Drawing 3"], [c.name for c in sw.children]
assert all(not c.frame_by_frame and abs(c.opacity - 0.5) < 1e-6 for c in sw.children) and sw.opacity == 1.0
assert seen("Fire") == before, (seen("Fire"), before)
layers.active = named("Fire")
assert ops.layer.convert_to_fbf() == FIN
fire = named("Fire")
assert fire.frame_by_frame and fire.type == "VECTOR" and abs(fire.opacity - 0.5) < 1e-6
assert seen("Fire") == before, (seen("Fire"), before)
assert [d["name"] for d in fire.drawings] == ["Drawing 1", "Tall", "Drawing 3"]
assert blocks(fire) == timing, (blocks(fire), timing)
assert ops.ed.undo() == FIN and named("Fire").type == "SWITCH" and seen("Fire") == before
assert ops.ed.undo() == FIN and named("Fire").frame_by_frame and seen("Fire") == before

# --- A group: its drawings child groups, each layer's artwork in them ----------------------------------------------------
fresh()
assert ops.layer.new_fbf_group() == FIN
layers.active.name = "Hand"
for name, y in (("Line", 0.1), ("Colour", 0.2)):
    layers.active = named("Hand")
    assert ops.layer.new_fbf_vector() == FIN
    layers.active.name = name
go(1)
for step in (1, -1):
    if step < 0:
        assert ops.fbf.drawing_new() == FIN
    for name, y in (("Line", 0.1), ("Colour", 0.2)):
        layers.active = named(name)
        wm.set_edit_mode("EDIT_FRAME_0")
        assert stroke(y * step) == FIN
before = seen("Hand")
assert before[1] and before[3] and before[1] != before[3], before
layers.active = named("Line")
assert ops.layer.convert_to_switch() == NO, "timed by its group"
layers.active = named("Hand")
assert ops.layer.convert_to_switch() == FIN
sw = named("Hand")
assert sw.type == "SWITCH" and [c.type for c in sw.children] == ["GROUP"] * 2
assert all(len(c.children) == 2 for c in sw.children) and seen("Hand") == before
layers.active = sw
assert ops.layer.convert_to_fbf() == FIN
hand = named("Hand")
assert hand.frame_by_frame and hand.type == "GROUP" and [c.name for c in hand.children] == ["Colour", "Line"]
assert all(c.frame_by_frame for c in hand.children) and seen("Hand") == before, (seen("Hand"), before)

# --- Raster ------------------------------------------------------------------------------------------------------------
fresh()
assert ops.layer.new_fbf_raster() == FIN
layers.active.name = "Paint"
go(1)
assert stroke(0.1) == FIN
assert ops.fbf.drawing_new() == FIN and stroke(0.3) == FIN


def painted():
    out = []
    for f in (0, 1, 3):
        go(f)
        layer = named("Paint")
        if layer.type == "SWITCH":
            layer = next((c for c in layer.children if c.name == layer.switch_active), None)
        out.append([round(layer.raster_pixel(0.0, y)[3], 2) for y in (0.1, 0.3)] if layer else [0.0, 0.0])
    return out


before = painted()
assert before[1][0] > 0.5 > before[1][1] and before[2][1] > 0.5 > before[2][0], before
layers.active = named("Paint")
assert ops.layer.convert_to_switch() == FIN and painted() == before, painted()
layers.active = named("Paint")
assert ops.layer.convert_to_fbf() == FIN and named("Paint").type == "RASTER" and painted() == before, painted()

# --- What can't be ------------------------------------------------------------------------------------------------------
fresh()
for name, y in (("A", 0.1), ("B", 0.2)):
    ops.layer.new()
    layers.active.name = name
    layers.active.add_curve([(-0.5, y), (0.5, y)])
a, b = named("A"), named("B")
a.selected = b.selected = True
assert ops.layer.wrap_in_switch() == FIN
sw = layers.active
sw.name = "Pair"
named("B").rotation = 0.5
layers.active = named("Pair")
assert ops.layer.convert_to_fbf() == NO, "different transforms"
assert named("Pair").type == "SWITCH" and len(named("Pair").children) == 2
named("B").rotation = 0.0
layers.active = named("Pair")
assert ops.layer.convert_to_fbf() == FIN
assert len(named("Pair").drawings) == 2 and sorted(d["name"] for d in named("Pair").drawings) == ["A", "B"]
# A frame-by-frame layer isn't turned into a raster, vector or bone layer: that would keep one drawing.
assert ops.layer.convert_to_raster() == NO and named("Pair").frame_by_frame

# --- A frame-by-frame group refused (something references it) stays one: it isn't turned into a plain switch of its layers -----
fresh()
assert ops.layer.new_fbf_group() == FIN
layers.active.name = "Hand"
for name, y in (("Line", 0.1), ("Colour", 0.2)):
    layers.active = named("Hand")
    assert ops.layer.new_fbf_vector() == FIN
    layers.active.name = name
    assert stroke(y) == FIN
layers.active = named("Hand")
assert ops.layer.make_reference() == FIN
layers.active.name = "Copy"
before = seen("Hand")
ops.layer.select_none()
layers.active = named("Hand")
step = wm.undo_history()[1]
assert ops.layer.convert_to_switch() == NO
assert named("Hand").type == "GROUP" and named("Hand").frame_by_frame and seen("Hand") == before
assert wm.undo_history()[1] == step
print("frame convert: ok")
