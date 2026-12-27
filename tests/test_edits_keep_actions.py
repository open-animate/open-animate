"""What an edit does to the timelines not open: points added follow their neighbours in every action and on the main timeline
(positions and widths, and where an action bone's action plays), a switch turned into frame-by-frame inside an action
shows what it did, and Ungroup and Apply Resample see keys an action holds.

Run with:  OpenAnimate --background --python tests/test_edits_keep_actions.py
"""

import math
import os
import tempfile

import oanim
from oanim import _oanim

ops, wm = oanim.ops, oanim.wm
FIN, NO = {"FINISHED"}, {"CANCELLED"}
DIR = tempfile.mkdtemp()


def fresh():
    global doc, layers
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc, layers = oanim.data.document, oanim.data.layers
    doc.auto_key, doc.auto_freeze_keys, doc.frame_current = True, False, 0


def reopen():
    path = os.path.join(DIR, "again.oanim")
    assert ops.wm.save_copy(filepath=path) == FIN and ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN


def go(frame):
    doc.frame_current = frame


def timeline(name=""):
    if name != (doc.action or ""):
        assert ops.anim.action_set(name=name, layer=str(layers["Rig"].id)) == FIN


def bone(name, head, tail, parent=""):
    assert ops.armature.bone_add(name=name, head_x=repr(head[0]), head_y=repr(head[1]), tail_x=repr(tail[0]),
                                 tail_y=repr(tail[1]), parent=parent) == FIN
    ops.armature.select_none()


def rig():
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Rig"
    return layers["Rig"]


def angle(name):
    return next(b for b in layers["Rig"].bones if b["name"] == name)["angle"]


def turn(name, by):
    layers["Rig"].bone_set(name, angle=angle(name) + by)


def tail(name):
    return next(b for b in layers["Rig"].bones if b["name"] == name)["tail"]


def into_rig(name):
    if layers[name].parent is None:
        assert ops.layer.move_to_group(group=str(layers["Rig"].id)) == FIN
    return layers[name]


def drawing(name, points):
    layers.active = layers["Rig"]
    assert ops.layer.new() == FIN
    layers.active.name = name
    layers.active.add_curve(points, closed=True, fill=True)
    return into_rig(name)


def new_action(name="Act", **kw):
    layers.active = layers["Rig"]
    layers["Rig"].select_bone("B")
    assert ops.anim.action_new(name=name, **kw) == FIN


def box(x, y, w=0.4):
    return [(x, y), (x + w, y), (x + w, y + w), (x, y + w)]


def near(a, b, off=2e-3):
    return all(abs(p - q) < off for p, q in zip(a, b))



def raised(name=""):
    """How far each point of the drawing goes up by frame 8 on a timeline."""
    timeline(name)
    go(0)
    was = [p[1] for p in layers["Art"].points]
    go(8)
    now = [p[1] for p in layers["Art"].points]
    go(0)
    timeline()
    return [b - a for a, b in zip(was, now)]


def raise_all(by, radius=None):
    go(8)
    art = layers.active = layers["Art"]
    for i in range(art.point_count):
        p = art.points[i]
        art.set_point(i, (p[0], p[1] + by))
    if radius:
        ops.mesh.select_all()
        assert ops.mesh.points_mean_set(what="WIDTH", value=str(radius)) == FIN
    assert ops.wm.save_copy(filepath=os.path.join(DIR, "keys.oanim")) == FIN
    go(0)


def widths(name=""):
    timeline(name)
    go(8)
    out = [row[2] for row in layers["Art"].shape_widths(0)]
    go(0)
    timeline()
    return out


# --- Subdivide with keys on the main timeline and in an action, whichever is open ------------------------------------------
for opened in ("", "Act"):
    fresh()
    rig()
    bone("B", (0, 0), (0.5, 0))
    drawing("Art", box(0, 0))
    raise_all(0.6, 2.0)
    new_action()
    raise_all(0.3, 3.0)
    timeline()
    reopen()
    timeline(opened)
    layers.active = layers["Art"]
    ops.mesh.select_none()
    layers["Art"].select_points([2, 3])
    was = layers["Art"].point_count
    assert ops.mesh.subdivide() == FIN and layers["Art"].point_count == was + 1
    timeline()
    assert near(raised(), [0.6] * 5) and near(raised("Act"), [0.3] * 5), (opened, raised(), raised("Act"))
    main, act = widths(), widths("Act")
    assert max(main) - min(main) < 1e-3 and max(act) - min(act) < 1e-3, (opened, main, act)
    assert abs(act[0] - 1.5 * main[0]) < 1e-3, (main, act)
    # Saved and opened again, and undone.
    reopen()
    assert near(raised(), [0.6] * 5) and near(raised("Act"), [0.3] * 5)

# --- An action bone's action plays into a point added on another frame, which stays where it was put -----------------------
for frame in (0, 5):
    fresh()
    rig()
    bone("B", (-0.3, 0), (-0.6, 0.2))
    drawing("Art", box(0, 0))
    new_action("B", action_bone="1")
    go(8)
    turn("B", -1)
    raise_all(0.6)
    timeline()
    go(5)
    turn("B", -1)
    go(0)
    reopen()
    go(frame)
    layers.active = layers["Art"]
    ops.mesh.select_none()
    layers["Art"].select_points([2, 3])
    assert ops.mesh.subdivide() == FIN
    here = layers["Art"].shown()[0][4][1]
    go(0)
    at_rest = layers["Art"].shown()[0][4][1]
    go(5)
    played = layers["Art"].shown()[0][4][1]
    assert abs(played - at_rest - 0.6) < 2e-3, (frame, at_rest, played)
    assert abs(here - (at_rest if frame == 0 else played)) < 1e-4, (frame, here, at_rest, played)

# --- A switch turned into Frame by Frame with an action open ----------------------------------------------------------------
fresh()
rig()
bone("B", (0, 0), (0.5, 0))
layers.active = layers["Rig"]
assert ops.layer.new_switch() == FIN
layers.active.name = "Mouth"
into_rig("Mouth")
for name, x in (("Open", 0), ("Shut", 0.6)):
    layers.active = layers["Mouth"]
    ops.layer.new()
    layers.active.name = name
    layers[name].add_curve(box(x, 0), closed=True, fill=True)
    if layers[name].parent is None or layers[name].parent.name != "Mouth":
        assert ops.layer.move_to_group(group=str(layers["Mouth"].id)) == FIN
for frame, name in ((0, "Open"), (6, "Shut")):
    go(frame)
    ops.layer.switch_set(layer=str(layers["Mouth"].id), child=name)
go(0)
new_action()
go(8)
turn("B", 0.4)
go(0)
layers.active = layers["Mouth"]
assert ops.layer.convert_to_fbf() == FIN and doc.action == "Act"
for name in ("Act", ""):
    timeline(name)
    go(0)
    assert layers["Mouth"].point_count == 4 and layers["Mouth"].points[0][0] == 0.0, name
go(6)
assert abs(layers["Mouth"].points[0][0] - 0.6) < 1e-6

# --- Ungroup: what the group does only in an action would be lost ------------------------------------------------------------
for what, value in (("opacity", 0.5), ("location_y", 0.5), ("rotation", 0.5)):
    fresh()
    rig()
    bone("B", (0, 0), (0.5, 0))
    layers.active = layers["Rig"]
    assert ops.layer.new_group() == FIN
    layers.active.name = "Hand"
    into_rig("Hand")
    new_action()
    go(8)
    setattr(layers["Hand"], what, value)
    assert ops.wm.save_copy(filepath=os.path.join(DIR, "keys.oanim")) == FIN
    go(0)
    timeline()
    layers.active = layers["Hand"]
    assert ops.layer.ungroup() == NO, what
    assert "Hand" in [l.name for l in layers.all()]

# --- Apply Resample: points keyed only in an action ---------------------------------------------------------------------------
fresh()
rig()
bone("B", (0, 0), (0.5, 0))
drawing("Art", box(0, 0))
new_action()
raise_all(0.5)
timeline()
layers.active = layers["Art"]
assert ops.object.modifier_add(type="RESAMPLE") == FIN
assert ops.object.modifier_apply(index="0") == NO and layers["Art"].point_count == 4
print("edits keep actions: ok")
