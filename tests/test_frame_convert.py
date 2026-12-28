"""Frame-by-frame layers and switches turned into each other (anim/frame_convert.hh): every frame shows the same after, there
and back; names, marks and settings kept; what can't be turned is refused and left as it was.

Run with:  OpenAnimate --background --python tests/test_frame_convert.py
"""

import os
import tempfile

import oanim
from oanim import _oanim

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


# --- A switch whose keys show a drawing deleted since shows its default there, and goes on doing so -----------------------------
def switch_of(*names):
    """A switch "S" of drawings a step apart, each named and picked on frames 0, 5, 10..."""
    fresh()
    assert ops.layer.new_switch() == FIN
    layers.active.name = "S"
    sid = layers.active.id
    for i, name in enumerate(names):
        ops.layer.select_none()
        layers.active = named("S")
        assert ops.layer.new() == FIN
        layers.active.name = name
        x = i * 0.5
        named(name).add_curve([(x, 0), (x + 0.3, 0), (x + 0.3, 0.3), (x, 0.3)], closed=True, fill=True)
        if named(name).parent is None or named(name).parent.id != sid:
            assert ops.layer.move_to_group(group=str(sid)) == FIN
    for i, name in enumerate(names):
        doc.frame_current = i * 5
        assert ops.layer.switch_set(layer=str(sid), child=name) == FIN
    doc.frame_current = 0
    return sid


def only(name):
    ops.layer.select_none()
    layers.active = named(name)
    named(name).selected = True


def lefts(name):
    """The left side of what `name` shows on frames 0, 5 and 10."""
    out = []
    for f in (0, 5, 10):
        doc.frame_current = f
        xs = [p[0] for layer in [named(name)] + list(named(name).children) for p in layer.points]
        out.append(round(min(xs), 2) if xs else None)
    doc.frame_current = 0
    return out


switch_of("A", "B", "C")
only("C")
assert ops.layer.delete() == FIN
only("S")
assert ops.layer.convert_to_fbf() == FIN
assert lefts("S") == [0.0, 0.5, 0.0], lefts("S")

# --- Drawings grouped one by one: the switch's keys show the groups, and are converted, replaced and kept as theirs -------------
for wrap in ("group", "wrap_in_switch", "wrap_in_bone_group"):
    for gone in ("delete", "move out"):
        sid = switch_of("A", "B", "C")
        only("B")
        assert getattr(ops.layer, wrap)() == FIN
        around = named("B").parent.name
        ops.layer.select_none()
        layers.active = named("B")
        assert ops.layer.new() == FIN
        layers.active.name = "B2"
        assert named("B2").parent.name == around
        only("B")
        assert (ops.layer.delete() if gone == "delete" else ops.layer.move_to_group(group="0")) == FIN
        doc.frame_current = 5
        assert named("S").switch_active == around, (wrap, gone, named("S").switch_active)
        assert ops.ed.undo() == FIN
        doc.frame_current = 5
        assert named("S").switch_active == around
# Opened again in between, it still knows; ungrouped, the drawing itself shows again.
sid = switch_of("A", "B", "C")
only("B")
assert ops.layer.group() == FIN
around = named("B").parent.name
layers.active = named("B")
assert ops.layer.new() == FIN
path = os.path.join(tempfile.mkdtemp(prefix="oanim_frame_convert_"), "grouped.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == FIN and ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
doc, layers = oanim.data.document, oanim.data.layers
only("B")
assert ops.layer.delete() == FIN
doc.frame_current = 5
assert named("S").switch_active == around, named("S").switch_active
# A drawing that is a group, grouped once more: opened again in between, and then ungrouped, deleted or moved out.
for gone in ("ungroup", "delete", "move out"):
    sid = switch_of("A", "B", "C")
    only("B")
    assert ops.layer.group() == FIN
    layers.active.name = "Lips"
    only("Lips")
    assert ops.layer.group() == FIN
    layers.active.name = "Mouth"
    layers.active = named("Lips")
    ops.layer.select_none()
    assert ops.layer.new() == FIN
    if layers.active.parent.name != "Mouth":
        assert ops.layer.move_to_group(group=str(named("Mouth").id)) == FIN
    doc.frame_current = 5
    doc.frame_current = 0
    path = os.path.join(tempfile.mkdtemp(prefix="oanim_frame_convert_"), "twice.oanim")
    assert ops.wm.save_as_mainfile(filepath=path) == FIN and ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    # (Picked with no command between, which would find it out by itself.)
    for l in layers.all():
        l.selected = l.name == "Lips"
    layers.active = named("Lips")
    assert (ops.layer.ungroup() if gone == "ungroup" else
            ops.layer.delete() if gone == "delete" else ops.layer.move_to_group(group="0")) == FIN
    doc.frame_current = 0
    doc.frame_current = 5
    assert named("S").switch_active == "Mouth", (gone, named("S").switch_active)
sid = switch_of("A", "B", "C")
only("B")
assert ops.layer.group() == FIN
only(named("B").parent.name)
assert ops.layer.ungroup() == FIN
doc.frame_current = 5
assert named("S").switch_active == "B", named("S").switch_active
sid = switch_of("A", "B", "C")
for name in "ABC":
    only(name)
    assert ops.layer.group() == FIN
only("S")
assert ops.layer.convert_to_fbf() == FIN
assert lefts("S") == [0.0, 0.5, 1.0], lefts("S")
sid = switch_of("A", "B", "C")
only("B")
assert ops.layer.group() == FIN
assert ops.layer.switch_replace_keys(layer=str(sid), **{"from": named("B").parent.name}, child="A") == FIN
doc.frame_current = 5
assert named("S").switch_active == "A"


# --- Frame-by-frame drawings that mask another layer, made a switch: only the one shown goes on masking -------------------------
def masked(kind="SHAPE", other_hidden=False, group=False):
    fresh()
    assert ops.layer.new_fbf_vector() == FIN
    layers.active.name = "One"
    stroke(0.1)
    doc.frame_current = 5
    layers.active = named("One")
    assert ops.fbf.drawing_new() == FIN
    stroke(0.2)
    doc.frame_current = 0
    for name in ("Other", "Paper"):
        ops.layer.new()
        layers.active.name = name
        layers.active.add_curve([(-0.5, 0), (0.5, 0), (0.5, 0.5)], closed=True, fill=True)
    named("Other").visible = not other_hidden
    if group:
        for name in ("One", "Other"):
            named(name).selected = True
        layers.active = named("One")
        named("Paper").selected = False
        assert ops.layer.group() == FIN
        layers.active.name = "Both"
        assert named("One").parent.name == named("Other").parent.name == "Both" and not named("Paper").parent
    layers.active = named("Paper")
    assert ops.mask.add(sources="Both" if group else "One|Other", mode="SUBTRACT", kind=kind) == FIN
    only("One")
    assert ops.layer.convert_to_switch() == FIN and named("One").type == "SWITCH"
    return named("Paper").masks[0]["steps"][0]["hidden_masks"]


assert masked() is False
# One drawn by its picture shows what the switch does already; a layer named with it that masks hidden needs it on, and it is said.
assert masked(kind="ALPHA") is True
assert masked(other_hidden=True) is True
assert "drawings mask Paper at once" in _oanim.banner_report()[3], _oanim.banner_report()
# So with the group they are in named.
assert masked(group=True) is False
assert masked(group=True, other_hidden=True) is True
assert "drawings mask Paper at once" in _oanim.banner_report()[3], _oanim.banner_report()


# --- What named the switch's layers names the drawings that have their place, and masks that can't stay as they were are said ---
def steps_of(layer):
    return [s["layers"] for card in layer.masks for s in card["steps"]]


for grouped in (False, True):
    for sources, hidden, said in ((("One",), True, True), (("One", "Two"), True, True), (("One", "Two"), False, False),
                                  (("One",), False, True), (("Pick",), False, False)):
        fresh()
        layers.active.name = "Paper"
        assert stroke(.5) == FIN
        for name, y in (("One", -.2), ("Two", .2)):
            ops.layer.select_none()
            assert ops.layer.new() == FIN
            layers.active.name = "Ink " + name if grouped else name
            assert stroke(y) == FIN
            if grouped:
                assert ops.layer.group() == FIN
                layers.active.name = name
        ops.layer.select_none()
        assert ops.layer.new_switch() == FIN
        layers.active.name = "Pick"
        for name in ("Two", "One"):
            ops.layer.select_none()
            layers.active = named(name)
            if named(name).parent is None or named(name).parent.name != "Pick":
                assert ops.layer.move_to_group(group=str(named("Pick").id)) == FIN
        inside = grouped and sources != ("Pick",)
        layers.active = named("Paper")
        assert ops.mask.add(sources="|".join("Ink " + s if inside else s for s in sources), kind="SHAPE") == FIN
        if named("Paper").masks[0]["steps"][0]["hidden_masks"] != hidden:
            assert ops.mask.set(index="0", step="0", hidden_masks="1" if hidden else "0") == FIN
        reports = _oanim.banner_report()
        ops.layer.select_none()
        layers.active = named("Pick")
        assert ops.layer.convert_to_fbf() == FIN
        pick = named("Pick")
        assert pick.frame_by_frame
        named_now = [pick.children[0].id if inside else pick.id]
        text = [pick.children[0].name if inside else "Pick"]
        assert steps_of(named("Paper")) in ([named_now], [text]), (grouped, sources, steps_of(named("Paper")), named_now)
        now = _oanim.banner_report()
        assert (now != reports and "shows masks Paper" in now[3]) == said, (grouped, sources, hidden, now)

# (An area two layers share is shared still.)
fresh()
layers.active.name = "Paper"
assert stroke(.5) == FIN
for name in ("Card", "Two", "One"):
    ops.layer.select_none()
    assert ops.layer.new() == FIN and stroke(.1) == FIN
    layers.active.name = name
ops.layer.select_none()
assert ops.layer.new_switch() == FIN
layers.active.name = "Pick"
for name in ("Two", "One"):
    ops.layer.select_none()
    layers.active = named(name)
    if named(name).parent is None:
        assert ops.layer.move_to_group(group=str(named("Pick").id)) == FIN
for name, how in (("Paper", {"action": "MAKE"}), ("Card", {"action": "LINK"})):
    layers.active = named(name)
    assert ops.mask.add(sources="One", kind="SHAPE") == FIN
    if how["action"] == "LINK":
        how["global"] = str(named("Paper").masks[0]["steps"][0]["global"])
    assert ops.mask.area_global(index="0", step="0", **how) == FIN
ops.layer.select_none()
layers.active = named("Pick")
assert ops.layer.convert_to_fbf() == FIN
areas = [named(n).masks[0]["steps"][0] for n in ("Paper", "Card")]
assert areas[0]["global"] == areas[1]["global"] != 0 and areas[0]["layers"] == areas[1]["layers"], areas
print("frame convert: ok")
