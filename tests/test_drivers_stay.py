"""Drivers stay with what they were put on: a Boolean modifier's target and a mask's area, reordered or with one above it taken
out; run in the order they read each other, through a material and an action's Frame, so a frame shows the same from
wherever it is reached; linking both ways that keeps the driven side's keys brings both numbers of a position, in every
timeline; a wrong letter in an expression is named whole; and a sub shape's Smoothing has a key button that works.

Run with:  OpenAnimate --background --python tests/test_drivers_stay.py
"""

import json
import pathlib
import tempfile

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_drivers_stay_"))


def new():
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    doc.frame_current = 0


def goto(frame):
    doc.frame_current = frame


def box(x, y, size):
    return [(x, y), (x + size, y), (x + size, y + size), (x, y + size)]


def draw(name, points):
    ops.layer.new()
    layer = layers.active
    layer.name = name
    layer.key_whole_drawing = False
    layer.add_curve(points, closed=True, fill=True)
    return layer


def by(name):
    return next(l for l in layers.all() if l.name == name)


def near(a, b, off=1e-3):
    return abs(a - b) <= off


def reopen():
    path = str(folder / "stay.oanim")
    assert ops.wm.save_as_mainfile(filepath=path) == FIN
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN


# --- A Boolean modifier's target: its driver goes with it
new()
a, b, c = draw("A", box(0, 0, .5)), draw("B", box(.3, .1, .5)), draw("C", box(.4, .3, .5))
layers.active = a
assert ops.object.modifier_add(type="BOOLEAN", targets="B|C", operation="UNION") == FIN
assert ops.anim.driver_add(layer=str(a.id), path="modifiers[0].targets[1].smoothing", expression="frame/100") == FIN


def smoothings():
    return {t["layer"]: t["smoothing"] for t in by("A").modifiers[0]["target_settings"]}


goto(5)
assert near(smoothings()["C"], .05) and near(smoothings()["B"], 0), smoothings()
assert ops.object.modifier_boolean_set(index="0", targets="C|B") == FIN
goto(10)
assert near(smoothings()["C"], .1) and near(smoothings()["B"], 0), smoothings()
assert ops.object.modifier_boolean_set(index="0", targets="C") == FIN
goto(12)
assert near(smoothings()["C"], .12), smoothings()
ops.ed.undo()
goto(14)
assert near(smoothings()["C"], .14) and near(smoothings()["B"], 0), smoothings()
ops.ed.undo()
goto(16)
assert near(smoothings()["C"], .16) and near(smoothings()["B"], 0), smoothings()
assert ops.object.modifier_boolean_set(index="0", targets="C|B") == FIN
reopen()
goto(18)
assert near(smoothings()["C"], .18) and near(smoothings()["B"], 0), smoothings()
layers.active = by("A")
assert ops.object.modifier_boolean_set(index="0", targets="B") == FIN
goto(20)
assert near(smoothings()["B"], 0) and not oanim.data.drivers, (smoothings(), oanim.data.drivers)

# --- A mask's area: the same, and a shared area used twice keeps the two apart
new()
a, b, c = draw("A", box(0, 0, .5)), draw("B", box(.3, .1, .5)), draw("C", box(.4, .3, .5))
layers.active = a
assert ops.mask.add(sources="B") == FIN
assert ops.mask.add(sources="C", card="0") == FIN
assert ops.anim.driver_add(layer=str(a.id), path="masks[0].steps[1].grow", expression="frame") == FIN


def grows():
    return {s["layers"][0]: s["grow"] for s in by("A").masks[0]["steps"]}


goto(5)
assert near(grows()["C"], 5) and near(grows()["B"], 0), grows()
assert ops.mask.move(index="0", step="1", to="0") == FIN
goto(10)
assert near(grows()["C"], 10) and near(grows()["B"], 0), grows()
ops.ed.undo()
goto(11)
assert near(grows()["C"], 11) and near(grows()["B"], 0), grows()
assert ops.mask.remove(index="0", step="0") == FIN
goto(12)
assert near(grows()["C"], 12), grows()

# --- One reading a shape's red, the shape on a material since, itself driven: the red first
new()
a, b = draw("A", box(0, 0, .5)), draw("B", box(.3, .1, .5))
red = "shapes[%d].fill" % a.shape_ids[0]
reads = json.dumps([{"name": "v", "layer": a.id, "path": red, "component": 0}])
assert ops.anim.driver_add(layer=str(b.id), path="opacity", vars=reads, expression="v") == FIN
assert ops.anim.driver_add(layer=str(a.id), path=red, component="0", expression="frame/100") == FIN
layers.active = a
a.set_active_shape(0)
ops.mesh.select_all()
assert ops.material.new(name="M") == FIN
for frame in (20, 50, 20, 80, 20):
    goto(frame)
    assert near(b.opacity, frame / 100), (frame, b.opacity)

# --- One on an action's Frame: the bones it moves are on that frame at once
new()
ops.layer.new_bone()
rig = layers.active
for i, name in enumerate(("One", "Two")):
    assert ops.armature.bone_add(name=name, head_x=str(i), head_y="0", tail_x=str(i), tail_y="1", parent="") == FIN


def turn(name):
    return next(x for x in rig.bones if x["name"] == name)["angle"]


rest = turn("Two")
rig.select_bone("One")
assert ops.anim.action_new(name="Act") == FIN
goto(8)
rig.bone_set("Two", angle=rest + .8)
goto(0)
assert ops.anim.action_set(name="", layer=str(rig.id)) == FIN
goto(5)
assert ops.anim.action_play_set(name="Act", layer=str(rig.id), frame="4") == FIN
goto(0)
assert ops.anim.driver_add(layer=str(rig.id), path='actions["Act"].frame', expression="frame/3") == FIN
seen = {}
for frame in (3, 24, 3, 12, 3, 24, 12):
    goto(frame)
    seen.setdefault(frame, []).append(turn("Two") - rest)
assert all(near(x, v[0]) for v in seen.values() for x in v), seen
assert near(seen[24][0], .8) and 0 < seen[3][0] < seen[12][0] < .8, seen
# The action renamed: the driver goes with it, and so does one that reads its Frame.
rig.select_bone("One")
assert ops.anim.driver_add(layer=str(rig.id), path='bones["One"].angle', expression="v/10", vars=json.dumps(
    [{"name": "v", "layer": rig.id, "path": 'actions["Act"].frame', "component": -1}])) == FIN
goto(12)
read = turn("One")
assert abs(read - rest) > .1, (read, rest)
goto(0)
assert ops.anim.action_rename(name="Act", to="Wave", layer=str(rig.id)) == FIN
for frame in (24, 3, 12):
    goto(frame)
    assert near(turn("Two") - rest, seen[frame][0]), (frame, turn("Two") - rest, seen)
assert near(turn("One"), read), (read, turn("One"))
goto(0)

# --- Linked both ways, the driven side's keys kept: both numbers, as they played, in the action not open too
new()
ops.layer.new_bone()
rig = layers.active
for i, name in enumerate(("One", "Two", "Other")):
    assert ops.armature.bone_add(name=name, head_x=str(i), head_y="0", tail_x=str(i), tail_y="1", parent="") == FIN


def place(name):
    return next(x for x in rig.bones if x["name"] == name)["position"]


start = {name: place(name) for name in ("One", "Two")}


def put(name, frame, x, y):
    goto(frame)
    rig.bone_set(name, position=(start[name][0] + x, start[name][1] + y))


def timeline(name):
    layers.active = rig
    goto(0)
    assert ops.anim.action_set(name=name, layer=str(rig.id)) == FIN or name == doc.action


for frame, x in ((10, .5), (20, 0), (30, .5)):
    put("One", frame, x, -x)
for frame, x in ((5, .2), (25, .8)):
    put("Two", frame, x, x / 2)
rig.select_bone("Other")
goto(0)
assert ops.anim.action_new(name="Wave") == FIN
put("Two", 10, .3, .6)
timeline("")


def moves(name):
    out = {}
    for action in ("", "Wave"):
        timeline(action)
        for frame in (5, 8, 10, 15, 20, 25, 30):
            goto(frame)
            at = place(name)
            out[action, frame] = (at[0] - start[name][0], at[1] - start[name][1])
    timeline("")
    return out


want = moves("Two")
field = dict(layer=str(rig.id), path='bones["Two"].position')
for component in ("0", "1"):
    reads = json.dumps([{"name": "v", "layer": rig.id, "path": 'bones["One"].position', "component": int(component)}])
    assert ops.anim.driver_add(vars=reads, expression="v", component=component, **field) == FIN
assert ops.anim.driver_two_way(on="1", keep="TARGET", **field) == FIN
for name in ("One", "Two"):
    got = moves(name)
    off = {k: (got[k], want[k]) for k in want if max(abs(p - q) for p, q in zip(got[k], want[k])) > 2e-3}
    assert not off, (name, off)

# (And a layer's, whose keys are on other frames than the driving layer's: none of those stay.)
new()
a, b = draw("A", box(0, 0, .5)), draw("B", box(.3, .1, .5))
for layer, places in ((a, ((10, .5, -.5), (20, 0, 0), (30, .5, -.5))), (b, ((5, .2, .2), (25, .8, .8)))):
    for frame, x, y in places:
        goto(frame)
        layer.location_x, layer.location_y = x, y


def ways(layer):
    out = []
    for frame in (3, 5, 8, 10, 15, 20, 25, 30):
        goto(frame)
        out.append((layer.location_x, layer.location_y))
    return out


want = ways(b)
goto(0)
for component in ("0", "1"):
    reads = json.dumps([{"name": "v", "layer": a.id, "path": "position", "component": int(component)}])
    assert ops.anim.driver_add(layer=str(b.id), path="position", component=component, vars=reads, expression="v") == FIN
assert ops.anim.driver_two_way(layer=str(b.id), path="position", on="1", keep="TARGET") == FIN
for layer in (a, b):
    got = ways(layer)
    assert all(near(p, q) for g, w in zip(got, want) for p, q in zip(g, w)), (layer.name, got, want)
assert [k["frame"] for k in a.keyframes("position")] == [0, 5, 25], a.keyframes("position")

# --- A letter outside ASCII in an expression: named whole, and the list of drivers still reads
new()
a = draw("A", box(0, 0, .5))
for text in ("\u00e9", "2\u00d73", "2 \u00e9\u00e9\u00e9\u00e9\u00e9\u00e9", "1 abcdef\u00e9", ".\u00e9\u00e9\u00e9\u00e9\u00e9"):
    ops.anim.driver_add(layer=str(a.id), path="rotation", expression=text)
    goto(doc.frame_current + 1)
    errors = [d["error"] for d in oanim.data.drivers]
    assert errors and errors[0], (text, errors)
    reopen()
    a = by("A")

# --- A sub shape's Smoothing: its key button puts a key and takes it, and it isn't driven by its place in the list
new()
a = draw("A", box(0, 0, 1))
a.add_curve(box(.8, .2, .5), closed=True, fill=True)
outer, inner = a.shape_ids
layers.active = a
assert ops.mesh.shape_parent_set(shape=str(inner), parent=str(outer)) == FIN
path = "shapes[%d].smoothing" % a.shape_ids.index(inner)


def keys():
    return sorted(k["frame"] for k in a.keyframes(path))


goto(4)
assert ops.anim.keyframe_toggle(layer=str(a.id), paths=path) == FIN
assert 4 in keys(), keys()
goto(8)
assert ops.mesh.shape_smoothing_set(shape=str(inner), value="0.1") == FIN
assert 8 in keys(), keys()
assert ops.anim.keyframe_toggle(layer=str(a.id), paths=path) == FIN
assert 8 not in keys() and 4 in keys(), keys()
assert ops.anim.driver_add(layer=str(a.id), path=path, expression="frame") != FIN and not oanim.data.drivers

print("test_drivers_stay: ok")
