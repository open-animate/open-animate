"""Shapes pasted with their keys and Keep Place on a posed frame, between two drawings on one bone that follow it in different
ways (as a whole, or bent by its points), show where they were copied from and go on moving with the bone: they had the bone's
move twice, or not at all. Move to Layer does the same.

Run with:  OpenAnimate --background --python tests/test_paste_shapes_other_bones_way.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
DONE = {'FINISHED'}
SHAPE = [(0.0, -0.2), (0.6, -0.1), (1.2, -0.2), (1.2, 0.2), (0.6, 0.3)]


def named(n):
    return next(l for l in layers.all() if l.name == n)


for source, target in (("LAYER", "POINTS"), ("POINTS", "LAYER"), ("LAYER", "LAYER"), ("POINTS", "POINTS")):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    ops.layer.new_bone()
    rig = layers.active
    rig.name = "Rig"
    ops.armature.select_none()
    assert ops.armature.bone_add(name="Arm", head_x="-.5", head_y="0", tail_x="1", tail_y="0", parent="") == DONE
    for name, points, way in (("From", SHAPE, source), ("To", [(0, -.5), (.6, -.6), (1.2, -.5)], target)):
        layers.active = rig
        ops.layer.new()
        l = layers.active
        if l.parent is None:
            ops.layer.move_to_group(group=str(rig.id))
            l = layers.active
        l.name = name
        l.add_curve(points, closed=True, fill=True)
        assert ops.layer.parent_bone_set(bone="Arm", deform=way) == DONE

    def shown(name):
        return [p[:2] for p in named(name).shown()[0]][-len(SHAPE):]

    doc.frame_current = 20
    rig.bone_set("Arm", angle=.6)
    was = {}
    for f in (10, 20, 0):
        doc.frame_current = f
        was[f] = shown("From")
    doc.frame_current = 10
    layers.active = named("From")
    ops.mesh.select_none()
    ops.mesh.select_all()
    assert ops.mesh.copy() == DONE
    layers.active = named("To")
    assert ops.mesh.paste(keyframes="1", keep_look="1") == DONE
    for f in (10, 20, 0):
        doc.frame_current = f
        far = max(math.dist(p, q) for p, q in zip(was[f], shown("To")))
        assert far < 1e-3, (source, target, f, far)

# From one that follows the bone as a whole into one with weights of its own, on another bone: what is pasted goes on with its bone.
ops.wm.read_homefile(confirmed="1")
doc.frame_current = 0
doc.auto_key = True
ops.layer.new_bone()
rig = layers.active
for bone, y in (("Arm", "0"), ("Still", "1")):
    ops.armature.select_none()
    assert ops.armature.bone_add(name=bone, head_x="-.5", head_y=y, tail_x="1", tail_y=y, parent="") == DONE
for name in ("From", "To"):
    layers.active = rig
    ops.layer.new()
    if layers.active.parent is None:
        ops.layer.move_to_group(group=str(rig.id))
    layers.active.name = name
    layers.active.add_curve(SHAPE, closed=True, fill=True)
    if name == "From":
        assert ops.layer.parent_bone_set(bone="Arm") == DONE
to = named("To")
to.weight_paint((0.5, 0.0), 9.0, "Still")
doc.frame_current = 20
rig.bone_set("Arm", angle=.6)
was = [p[:2] for p in named("From").shown()[0]]
layers.active = named("From")
ops.mesh.select_none()
ops.mesh.select_all()
assert ops.mesh.copy() == DONE
layers.active = to
assert ops.mesh.paste(keyframes="1", keep_look="1") == DONE
now = [p[:2] for p in named("To").shown()[0]][-len(SHAPE):]
assert max(math.dist(p, q) for p, q in zip(was, now)) < 1e-3, (was, now)

# From a drawing no bone moves, copied on a posed frame, into one hung from the bone, in a group hung from it, or bent along the
# chain (Deform: Curve): where it was copied from, with its keys and without.
for way in ("LAYER", "POINTS", "group", "CURVE"):
    for keyframes in "10":
        for mode in ("POSE", "EDIT_FRAME_0"):
            for keyed in (False, True):
                ops.wm.read_homefile(confirmed="1")
                doc.frame_current = 0
                doc.auto_key = True
                layers.active.name = "From"
                named("From").add_curve([(-.3, .1), (0, .25), (.3, .05)])
                ops.layer.select_none()
                ops.layer.new_bone()
                layers.active.name = "Rig"
                for bone, x, parent in (("Up", -.6, ""), ("Lo", 0, "Up")):
                    assert ops.armature.bone_add(name=bone, head_x=str(x), head_y="0", tail_x=str(x + .6), tail_y="0", parent=parent) == DONE
                    ops.armature.select_none()
                assert ops.armature.bone_relations_set(bone="Lo", connected="1") == DONE
                ops.layer.new()
                layers.active.name = "To"
                if layers.active.parent is None:
                    ops.layer.move_to_group(group=str(named("Rig").id))
                layers.active = named("To")
                if way == "group":
                    ops.layer.group()
                assert ops.layer.parent_bone_set(bone="Up" if way == "CURVE" else "Lo", deform="LAYER" if way == "group" else way) == DONE
                if way == "CURVE":
                    assert ops.layer.parent_bone_set(extend_to="Lo") == DONE
                doc.frame_current = 10
                named("Rig").bone_set("Up", angle=.4)
                named("Rig").bone_set("Lo", angle=.5)
                layers.active = named("From")
                if keyed:
                    ops.mesh.select_none()
                    named("From").select_points([1])
                    assert ops.mesh.translate(move_x=".05", move_y="-.08") == DONE
                oanim.wm.set_edit_mode(mode)
                was = [p[:2] for p in named("From").shown()[0]]
                ops.mesh.select_all()
                assert ops.mesh.copy() == DONE
                layers.active = named("To")
                oanim.wm.set_edit_mode(mode)
                assert ops.mesh.paste(keyframes=keyframes, keep_look="1") == DONE
                doc.frame_current = 5
                doc.frame_current = 10
                now = [p[:2] for p in named("To").shown()[0]][-3:]
                far = max(math.dist(p, q) for p, q in zip(was, now))
                assert far < 4e-3, (way, keyframes, mode, keyed, far)



def posed_rig(*drawings):
    """An arm of two bones, and `drawings` (name, points, deform on Lo or None) in its bone layer."""
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    ops.layer.select_none()
    ops.layer.new_bone()
    layers.active.name = "Rig"
    for bone, x, parent in (("Up", -.6, ""), ("Lo", 0, "Up")):
        assert ops.armature.bone_add(name=bone, head_x=str(x), head_y="0", tail_x=str(x + .6), tail_y="0", parent=parent) == DONE
        ops.armature.select_none()
    for name, points, deform in drawings:
        ops.layer.select_none()
        ops.layer.new()
        layers.active.name = name
        if named(name).parent is None:
            ops.layer.move_to_group(group=str(named("Rig").id))
        layers.active = named(name)
        if points:
            named(name).add_curve(points)
        if deform == "weights":
            ops.mesh.select_all()
            named("Rig").select_bone("Up")
            named("Rig").select_bone("Lo", extend=True)
            assert ops.weight.automatic() == DONE
            ops.armature.select_none()
        elif deform:
            if deform == "group":
                ops.layer.group()
            assert ops.layer.parent_bone_set(bone="Lo", deform="LAYER" if deform == "group" else deform) == DONE
        ops.mesh.select_none()
    ops.layer.select_none()


def pasted_off(mode, keyframes):
    """Copies From on frame 10, pastes it into To: how far off it shows."""
    layers.active = named("From")
    oanim.wm.set_edit_mode(mode)
    was = [p[:2] for p in named("From").shown()[0]]
    ops.mesh.select_all()
    assert ops.mesh.copy() == DONE
    ops.mesh.select_none()
    ops.layer.select_none()
    layers.active = named("To")
    oanim.wm.set_edit_mode(mode)
    assert ops.mesh.paste(keyframes=keyframes, keep_look="1") == DONE
    doc.frame_current = 5
    doc.frame_current = 10
    return max(math.dist(p, q[:2]) for p, q in zip(was, named("To").shown()[0][-len(was):]))


# From a drawing hung from an arm bone, or bent by weights, into one with weights and into a new, empty one: the bones its weights
# bring move that from then on.
LINE = [(-.1, .1), (.2, .25), (.4, .05)]
for way in ("LAYER", "group", "weights"):
    for into in ([(-.45, -.35), (0, -.45), (.45, -.35)], None):
        for keyframes in "10":
            for mode in ("POSE", "EDIT_FRAME_0"):
                posed_rig(("To", into, "weights" if into else None), ("From", LINE, way))
                doc.frame_current = 10
                named("Rig").bone_set("Up", angle=.4)
                named("Rig").bone_set("Lo", angle=.5)
                off = pasted_off(mode, keyframes)
                assert off < 4e-3, (way, "empty" if not into else "weights", keyframes, mode, off)

# With an action open, from a drawing no bone moves, a point of it keyed there.
for way in ("LAYER", "POINTS", "CURVE"):
    posed_rig(("To", None, way), ("From", LINE, None))
    layers.active = named("Rig")
    named("Rig").select_bone("Up")
    assert ops.anim.action_new(name="Act") == DONE
    doc.frame_current = 10
    named("Rig").bone_set("Up", angle=.4)
    named("Rig").bone_set("Lo", angle=.5)
    layers.active = named("From")
    named("From").select_points([1])
    assert ops.mesh.translate(move_x=".05", move_y="-.1") == DONE
    off = pasted_off("POSE", "1")
    assert off < 4e-3, ("in an action", way, off)

# Bent along a bone turned over (Deform: Curve): its handles where they showed too, not only its points.
for size in ((1, -1), (1, 1)):
    for mode in ("POSE", "EDIT_FRAME_0"):
        posed_rig(("To", None, "CURVE"))
        layers.active = next(l for l in layers.all() if l.parent is None and l.type != "BONE")
        layers.active.name = "From"
        named("From").add_curve(LINE)
        doc.frame_current = 10
        named("Rig").bone_set("Up", angle=.4)
        named("Rig").bone_set("Lo", angle=.5, scale=size)
        was = named("From").shown()[1][-1][0]
        assert pasted_off(mode, "0") < 4e-3, (size, mode)
        now = named("To").shown()[1][-1][0]
        off = max(math.dist(a[k], b[k]) for a, b in zip(was, now) for k in (1, 2))
        assert off < 4e-3, (size, mode, "its handles", off)

# Into a layer seen edge-on, and out of one: no, nothing changed (it would all end in one place).
for flat in ("To", "From"):
    for how in ("move", "paste", "paste with keys"):
        ops.wm.read_homefile(confirmed="1")
        doc.frame_current = 0
        doc.auto_key = True
        layers.active.name = "From"
        named("From").add_curve(SHAPE, closed=True, fill=True)
        ops.layer.new()
        layers.active.name = "To"
        doc.frame_current = 10
        named(flat).scale_x = 0
        doc.frame_current = 9
        doc.frame_current = 10
        layers.active = named("From")
        ops.layer.select_none()
        ops.mesh.select_all()
        if how == "move":
            result = ops.mesh.move_to_layer(target="To")
        else:
            assert ops.mesh.copy() == DONE
            layers.active = named("To")
            result = ops.mesh.paste(keyframes="1" if "keys" in how else "0")
        if flat == "To" or how == "move":
            assert result == {'CANCELLED'}, (flat, how, result)
            assert named("From").point_count == len(SHAPE) and named("To").point_count == 0, (flat, how)

# --- Moved between them in Edit Frame 0: where it showed, on every frame -------------------------------------------------------
def card(bend, other):
    """"From" and "To" on the bone "Arm", bent by `bend` and `other`."""
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current, doc.auto_key = 0, True
    ops.layer.new_bone()
    rig = layers.active
    rig.name = "Rig"
    assert ops.armature.bone_add(name="Arm", head_x="-.5", head_y="0", tail_x="1", tail_y="0", parent="") == DONE
    for name, points, way in (("From", SHAPE, bend), ("To", [(0, -.5), (.6, -.6), (1.2, -.5)], other)):
        layers.active = rig
        ops.layer.new()
        if layers.active.parent is None:
            ops.layer.move_to_group(group=str(rig.id))
        layers.active.name = name
        layers.active.add_curve(points, closed=True, fill=True)
        if way:
            assert ops.layer.parent_bone_set(bone="Arm", deform=way) == DONE
    return rig


for source, target in (("LAYER", "POINTS"), ("POINTS", "LAYER")):
    rig = card(source, target)
    doc.frame_current = 10
    rig.bone_set("Arm", angle=.6)
    was = {}
    for f in (0, 10, 20):
        doc.frame_current = f
        was[f] = [p[:2] for p in named("From").shown()[0]]
    doc.frame_current = 10
    ops.layer.select_none()
    layers.active = named("From")
    oanim.wm.set_edit_mode("EDIT_FRAME_0")
    ops.mesh.select_all()
    assert ops.mesh.move_to_layer(target="To") == DONE
    for f in (0, 10, 20):
        doc.frame_current = f
        now = [p[:2] for p in named("To").shown()[0]][-len(SHAPE):]
        assert max(math.dist(p, q) for p, q in zip(was[f], now)) < 2e-3, (source, target, f, was[f], now)

# --- Copied where its bone stands edge-on (a Scale of 0) and pasted with its keys: whole on the frames the bone shows its face -----
for size in (0, .02):
    rig = card("LAYER", None)
    doc.frame_current = 10
    rig.bone_set("Arm", scale=(size, 1))
    ops.layer.select_none()
    layers.active = named("From")
    ops.mesh.select_all()
    assert ops.mesh.copy() == DONE
    layers.active = named("To")
    assert ops.mesh.paste(keyframes="1") == DONE
    doc.frame_current = 0
    now = [p[:2] for p in named("To").shown()[0]][-len(SHAPE):]
    assert max(math.dist(p, q) for p, q in zip(SHAPE, now)) < 1e-3, (size, now)

# --- A handle past the joint of a chain whose second bone is turned over and longer lands where it is put ------------------------
ops.wm.read_homefile(confirmed="1")
doc.frame_current, doc.auto_key = 0, True
ops.layer.new_bone()
rig = layers.active
for name, x, parent in (("Up", -.6, ""), ("Lo", 0, "Up")):
    assert ops.armature.bone_add(name=name, head_x=str(x), head_y="0", tail_x=str(x + .6), tail_y="0", parent=parent) == DONE
ops.armature.select_none()
assert ops.armature.bone_relations_set(bone="Lo", connected="1") == DONE
ops.layer.new()
if layers.active.parent is None:
    ops.layer.move_to_group(group=str(rig.id))
layers.active.name = "Art"
art = layers.active
art.add_curve([(-.5 + i * .1, .28) for i in range(10)], closed=False)
assert ops.layer.parent_bone_set(bone="Up", deform="CURVE") == DONE and ops.layer.parent_bone_set(extend_to="Lo") == DONE
for size in ((1.3, -.7), (1.3, -1), (1.5, -1)):
    doc.frame_current = 10
    rig.bone_set("Up", angle=.3)
    rig.bone_set("Lo", angle=.3, scale=size)
    layers.active = art
    oanim.wm.set_edit_mode("POSE")
    ops.mesh.select_none()

    def end(i, side):
        return art.to_document(art.evaluated_handles(0, shown=True)[i][1 if side == "IN" else 2])[:2]

    for i in range(1, 9):
        for side in ("IN", "OUT"):
            at, p = end(i, side), art.shown()[0][i]
            want = (p[0] + 1.3 * (at[0] - p[0]) + .01, p[1] + 1.3 * (at[1] - p[1]) + .02)
            art.place_handle(0, i, side, want)
            assert math.dist(end(i, side), want) < 2e-3, (size, i, side, want, end(i, side))
            ops.mesh.select_all()
            assert ops.ed.undo() == DONE
            doc.frame_current = 10

print("test_paste_shapes_other_bones_way: all passed")
