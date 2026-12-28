"""Frame-by-frame groups (anim/frame_by_frame.hh): their layers share one timing; drawing actions reach every one; a layer
moved out keeps a copy of the timing, one moved in must have one drawing or the same timing; what a group can't hold is
refused; copies, undo, save and open.

Run with:  OpenAnimate --background --python tests/test_frame_groups.py
"""

import os
import tempfile

import oanim

ops, wm = oanim.ops, oanim.wm
FIN, NO = {'FINISHED'}, {'CANCELLED'}


def fresh():
    global doc, layers
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_key = True
    doc.frame_current = 0
    ops.draw.preset_load(name="Ink")


def go(frame):
    doc.frame_current = frame


def stroke(y):
    rows = ["%f,%f,0.6,%f" % (-0.3 + 0.6 * i / 39, y, i / 100) for i in range(40)]
    return ops.draw.stroke(samples=";".join(rows), pixel=2.0 / 1080)


def blocks(layer):
    return [(b["start"], b["length"], b["drawing"]) for b in layer.exposures]


def height(layer):
    return round(layer.points[0][1], 2) if layer.point_count else None


def named(name):
    return [l for l in layers.all() if l.name == name][0]


def shown(layer, frames):
    out = []
    for f in frames:
        go(f)
        out.append(height(layer))
    return out


# --- A group with two layers: New makes the drawing in both ------------------------------------------------------------
fresh()
assert ops.layer.new_fbf_group() == FIN
group = layers.active
assert ops.layer.new_fbf_vector() == FIN
line = layers.active
line.name = "Line"
assert line.parent.id == group.id, "added in the group picked"
assert ops.layer.new_fbf_vector() == FIN
colour = layers.active
colour.name = "Colour"
assert colour.parent.id == group.id
go(1)
layers.active = line
assert stroke(0.1) == FIN
assert blocks(group) == blocks(line) == blocks(colour) == [(1, None, 1)]
layers.active = colour
wm.set_edit_mode("EDIT_FRAME_0")
assert stroke(0.2) == FIN
assert len(group.drawings) == 1, "the drawing shown, not another"
assert ops.fbf.drawing_new() == FIN
assert doc.frame_current == 3 and blocks(line) == [(1, 2, 1), (3, None, 2)]
assert line.point_count == colour.point_count == 0
assert stroke(-0.2) == FIN
layers.active = line
wm.set_edit_mode("EDIT_FRAME_0")
assert stroke(-0.1) == FIN
assert shown(line, (1, 3, 9)) == [0.1, -0.1, -0.1] and shown(colour, (1, 3)) == [0.2, -0.2]
# Duplicate copies every layer's artwork.
layers.active = group
assert ops.fbf.drawing_new(mode="DUPLICATE", frame="3", here="0") == FIN
assert doc.frame_current == 5 and height(line) == -0.1 and height(colour) == -0.2
timing = blocks(group)

# --- A layer added later is empty in every drawing; a plain one goes above the group --------------------------------------
layers.active = line
assert ops.layer.new_fbf_vector() == FIN
extra = layers.active
assert extra.parent.id == group.id and blocks(extra) == timing
assert shown(extra, (1, 3, 5)) == [None] * 3
assert ops.layer.delete() == FIN
layers.active = line
assert ops.layer.new() == FIN
plain = layers.active
plain.name = "Plain"
assert plain.parent is None
plain.add_curve([(-0.5, 0.35), (0.5, 0.35)])
assert ops.layer.move_to_group(group=str(group.id)) == NO and plain.parent is None

# --- Out: a copy of the timing, its own from then on ------------------------------------------------------------------------
layers.active = line
assert ops.layer.move_to_group(group="0") == FIN
line = named("Line")
assert line.parent is None and blocks(line) == timing
assert shown(line, (1, 3, 5)) == [0.1, -0.1, -0.1]
layers.active = line
line.exposure_set(1, length=6)
assert blocks(line) != timing and blocks(group) == timing
# In again: refused with the frames that differ, then allowed when they match.
assert ops.layer.move_to_group(group=str(group.id)) == NO
assert named("Line").parent is None
assert ops.ed.undo() == FIN
line = named("Line")
group = [l for l in layers.all() if l.type == "GROUP"][0]
layers.active = line
assert ops.layer.move_to_group(group=str(group.id)) == FIN
line = named("Line")
assert line.parent.id == group.id and len(group.drawings) == 3
assert shown(line, (1, 3, 5)) == [0.1, -0.1, -0.1]

# --- One drawing goes in as a copy for each of the group's --------------------------------------------------------------------
go(0)
layers.active = named("Plain")
assert ops.layer.convert_to_fbf() == FIN
assert ops.layer.move_to_group(group=str(group.id)) == FIN
plain = named("Plain")
assert blocks(plain) == timing and shown(plain, (1, 3, 5)) == [0.35] * 3
go(3)
layers.active = plain
wm.set_edit_mode("EDIT_FRAME_0")
plain.set_point(0, (-0.5, 0.45))
ops.mesh.select_none()
assert shown(plain, (1, 3, 5)) == [0.35, 0.45, 0.35], "each copy is its own"

# --- The whole group copied and saved ---------------------------------------------------------------------------------------------
before = {n: shown(named(n), (1, 3, 5)) for n in ("Line", "Colour", "Plain")}
path = os.path.join(tempfile.mkdtemp(), "group.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == FIN
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
doc, layers = oanim.data.document, oanim.data.layers
assert {n: shown(named(n), (1, 3, 5)) for n in before} == before
group = named("Line").parent
assert len(group.drawings) == 3 and blocks(group) == timing
layers.active = group
assert ops.layer.duplicate() == FIN
copy = layers.active
assert copy.id != group.id and len(copy.drawings) == 3 and blocks(copy) == timing
assert [shown(l, (1, 3, 5)) for l in copy.children] == [shown(l, (1, 3, 5)) for l in group.children]
# One of its layers copied on its own, pasted outside: it goes on showing what it did.
layers.active = named("Colour")
assert ops.layer.copy() == FIN
ops.layer.new()
layers.active.name = "Out"
ops.layer.move_to_group(group="0")
assert ops.layer.paste() == FIN
pasted = layers.active
if pasted.parent is None:
    assert blocks(pasted) == timing and shown(pasted, (1, 3, 5)) == before["Colour"]

# --- Group as Frame by Frame ------------------------------------------------------------------------------------------------------
fresh()
for name, y in (("A", 0.1), ("B", 0.2)):
    ops.layer.new_fbf_vector()
    layers.active.name = name
    go(1)
    assert stroke(y) == FIN
    assert ops.fbf.drawing_new() == FIN
    assert stroke(-y) == FIN
a, b = named("A"), named("B")
a.selected = b.selected = True
b.exposure_set(1, length=4)
layers.active = b
assert ops.layer.group_as_fbf() == NO and b.parent is None
b.exposure_set(1, length=2)
assert ops.layer.group_as_fbf() == FIN
a, b = named("A"), named("B")
assert a.parent.id == b.parent.id and a.parent.frame_by_frame and len(a.parent.drawings) == 2
assert shown(a, (1, 3)) == [0.1, -0.1] and shown(b, (1, 3)) == [0.2, -0.2]
# In a Frame by Frame group that moves, fades or follows a bone, a drawing would come out of it and lose that: refused.
for what in ("location_x", "opacity"):
    fresh()
    ops.layer.new_fbf_group()
    layers.active.name = "Around"
    ops.layer.new_fbf_vector()
    layers.active.name = "In"
    assert named("In").parent.name == "Around"
    setattr(named("Around"), what, 0.5)
    layers.active = named("In")
    was = len(layers.all())
    assert ops.layer.group_as_fbf() == NO, what
    assert named("In").parent.name == "Around" and len(layers.all()) == was, what
    # Around it as it is, nothing is lost: the new group goes above it.
    setattr(named("Around"), what, 0.0 if what == "location_x" else 1.0)
    assert ops.layer.group_as_fbf() == FIN and named("In").parent.name != "Around", what
# Clipped layers grouped so clip as the group, once; with what they clip to, or above a clipped layer, the group clips to nothing.
for picked, clips in (("AB", True), ("BaseAB", False)):
    fresh()
    for name in ("Base", "A", "B"):
        ops.layer.new_fbf_vector()
        layers.active.name = name
        go(1)
        assert stroke(0.1) == FIN
        if name != "Base":
            assert ops.mask.clip_to_below(layer=name, set="1") == FIN
    for name in ("Base", "A", "B"):
        named(name).selected = name in picked
    layers.active = named("B")
    assert ops.layer.group_as_fbf() == FIN
    around = named("B").parent
    assert around.frame_by_frame and around.clip_to_below == clips, (picked, around.clip_to_below)
    assert named("A").clip_to_below == named("B").clip_to_below == (not clips), picked
print("frame groups: ok")
