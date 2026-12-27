"""The animation sweep of 2026-12-07: each `# --- ` section builds its own scene and checks one fixed bug.

1. A main action edited in two pushes joined into one undo step (a pen drag carried on) keeps a fix's pose.
2. The Motion Path tool's Move keeps to the fix lock, as G does.
3. Paste keeps to the fix lock: no shapes go into a fix's drawing on a frame it blends nothing on.
4. anim.motion_path_move keys no frame past the last one the playhead reaches.
5. Python's bone_set refuses nan and inf, setting nothing.
"""
import oanim
from oanim import _oanim

ops, layers, wm = oanim.ops, oanim.data.layers, oanim.wm
doc = oanim.data.document
KEY_FRAME_LAST = 1048574


class Push(oanim.types.Operator):
    """An undo step of whatever was set from Python before it (as a field drag pushes)."""
    idname = "test.fix_path_push"
    label = "Push"

    def execute(self, context):
        layers.active.name = layers.active.name
        return {"FINISHED"}


oanim.utils.register_class(Push)


def close(a, b, eps=1e-3):
    return all(abs(x - y) < eps for x, y in zip(a, b))


def rig_scene():
    """A bone layer with a 2 Axis Controller (Bone: Right and Up actions moving a drawing's points 0 and 1) and the
    drawing inside it. Returns (fresh rig, the drawing, point(i), mainline(), settle(), knob(x, y))."""
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    doc.auto_key = True
    ops.layer.new_bone()
    rig = layers.active
    rig.name = "Rig"
    ops.armature.bone_add(name="Bone", head_x="3.0", head_y="3.0", tail_x="3.5", tail_y="3.0")
    ops.armature.select_none()
    ops.armature.bone_add(name="arm", head_x="0.0", head_y="-2.0", tail_x="1.0", tail_y="-2.0")
    ops.layer.new()
    face = layers.active
    face.add_curve([(0.0, 0.0), (1.0, 0.0), (2.0, 0.0)])
    ops.layer.move_to_group(group=str(rig.id))
    layers.active = rig

    def fresh():
        return next(l for l in layers.all() if l.id == rig.id)

    def face_now():
        return next(l for l in layers.all() if l.id == face.id)

    def point(i):
        return tuple(face_now().shown()[0][i])

    def mainline():
        assert ops.anim.action_set(name="") in ({"FINISHED"}, {"CANCELLED"})
        doc.frame_current = 0

    def settle():
        doc.frame_current = doc.frame_current + 1
        doc.frame_current = doc.frame_current - 1

    def knob(x, y, frame=5):
        doc.frame_current = frame
        fresh().select_bone("Bone")
        fresh().bone_set("Bone", knob=(x, y))
        settle()

    for name, i, moved in (("Bone Right", 0, (2.0, 0.0)), ("Bone Up", 1, (1.0, 1.0))):
        assert ops.anim.action_new(name=name) == {"FINISHED"} and doc.action == name
        doc.frame_current = 24
        face_now().set_point(i, moved)
        doc.frame_current = 25
        mainline()
    fresh().select_bone("Bone")
    assert ops.armature.bone_convert(type="CONTROLLER_2D") == {"FINISHED"}
    assert ops.armature.controller_side(side="RIGHT", action="Bone Right") == {"FINISHED"}
    assert ops.armature.controller_side(side="UP", action="Bone Up") == {"FINISHED"}
    return fresh, face, face_now, point, mainline, settle, knob


def locked_fix():
    """A fix made at rest (it plays at no pose), shown on frame 1, where its drawing's points are locked."""
    fresh, face, face_now, point, mainline, settle, knob = rig_scene()
    knob(0.0, 0.0)
    fresh().select_bone("Bone")
    assert ops.armature.bone_fix_new() == {"FINISHED"}
    return fresh, face, face_now, point, settle


# --- 1. Two pushes joined into one step keep a fix's pose
fresh, face, face_now, point, mainline, settle, knob = rig_scene()
# A fix made at Up and Right: point 1 moved past Up on frame 30.
knob(0.0, 24.0)
fresh().select_bone("Bone")
assert ops.armature.bone_fix_new() == {"FINISHED"}
doc.frame_current = 30
fresh().bone_set("Bone", knob=(24.0, 24.0))
settle()
face_now().set_point(1, (1.3, 1.4))
settle()
mainline()
knob(24.0, 24.0)
posed = point(1)
assert close(posed, (1.3, 1.4)), posed
mainline()


def edit_up(*ys, join=False):
    assert ops.anim.action_set(name="Bone Up") == {"FINISHED"}
    doc.frame_current = 24
    for n, y in enumerate(ys):
        if n and join:
            _oanim.undo_join_next()
        face_now().set_point(1, (1.0, y))
        assert ops.test.fix_path_push() == {"FINISHED"}
    mainline()


edit_up(1.5)
knob(24.0, 24.0)
assert close(point(1), posed), ("one push keeps the fix's pose", posed, point(1))
mainline()
edit_up(1.7, 2.0, join=True)
knob(24.0, 24.0)
assert close(point(1), posed), f"two joined pushes moved the fix's pose: posed {posed}, now {point(1)}"

# --- 2. The Motion Path tool's Move keeps to the fix lock
fresh, face, face_now, point, settle = locked_fix()
doc.frame_current = 1
settle()
layers.active = face_now()
ops.mesh.select_all()
assert ops.mesh.translate(move_x="0.0", move_y="0.1") == {"CANCELLED"}, "G is refused here (locked)"
was = [point(i) for i in range(3)]
doc.motion_paths = True
first = 1  # point= is a point id: the drawing's first point
r = ops.anim.motion_path_move(frame="1", x="1.0", y="0.7", layer=str(face.id), point=str(first))
assert r == {"CANCELLED"} and [point(i) for i in range(3)] == was, \
    f"the Motion Path tool moved a locked point: {r}, {was} -> {[point(i) for i in range(3)]}"
r = ops.anim.motion_path_handle(frame="1", x="1.0", y="0.7", layer=str(face.id), point=str(first))
assert r == {"CANCELLED"} and [point(i) for i in range(3)] == was, f"a locked point's path handle moved: {r}"
# Off the lock (the setup frame), the same move goes.
doc.frame_current = 0
assert ops.anim.action_set(name="") in ({"FINISHED"}, {"CANCELLED"})
doc.frame_current = 10
r = ops.anim.motion_path_move(frame="10", x="1.0", y="0.7", layer=str(face.id), point=str(first))
assert r == {"FINISHED"}, f"the mainline's path move: {r}"

# --- 3. Paste keeps to the fix lock
fresh, face, face_now, point, settle = locked_fix()
layers.active = face_now()
doc.frame_current = 0
ops.mesh.select_all()
assert ops.mesh.copy() == {"FINISHED"}
doc.frame_current = 1
settle()
layers.active = face_now()
ops.mesh.select_all()
assert ops.mesh.translate(move_x="0.0", move_y="0.1") == {"CANCELLED"}, "locked here"
n0, steps0 = face_now().point_count, wm.undo_history()[1]
r = ops.mesh.paste()
assert r == {"CANCELLED"} and face_now().point_count == n0 and wm.undo_history()[1] == steps0, \
    f"Paste went into a locked fix drawing: {r}, points {n0} -> {face_now().point_count}"
# On the setup frame of the fix, where nothing is locked, it pastes.
doc.frame_current = 0
settle()
layers.active = face_now()
assert ops.mesh.paste() == {"FINISHED"} and face_now().point_count == 2 * n0

# --- 4. A path move keys no frame the playhead can't reach
assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
doc.auto_key = True
ops.layer.new()
box = layers.active
box.key_whole_drawing = False
box.add_curve([(0.0, 0.0), (0.5, 0.0)])
for frame, (x, y) in {0: (0.0, 0.0), 10: (3.0, 0.0), 20: (6.0, 3.0), 30: (9.0, 3.0)}.items():
    doc.frame_current = frame
    box.location_x, box.location_y = x, y
for l in layers:
    l.selected = l.name == box.name
doc.motion_paths = True
doc.frame_current = 15
for huge in ("2147483647", "1048575", "99999999"):
    ops.anim.motion_path_move(frame=huge, x="1", y="1", layer=str(box.id))
    last = max(k["frame"] for k in box.keyframes("position"))
    assert last <= KEY_FRAME_LAST, f"motion_path_move frame={huge} keyed frame {last}, past the playhead's last"
# --- 5. bone_set refuses nan and inf, setting nothing
fresh, face, face_now, point, mainline, settle, knob = rig_scene()
doc.frame_current = 5
for values in ({"knob": (float("nan"), 3.0)}, {"knob": (float("inf"), 0.0)}, {"angle": float("nan")},
               {"position": (1.0, float("-inf"))}, {"strength": 2.0, "angle": float("nan")}, {"angle": 1e39}):
    try:
        fresh().bone_set("Bone", **values)
    except ValueError:
        pass
    else:
        raise AssertionError(f"bone_set took {values}")
    settle()
    shown = [p for i in range(3) for p in point(i)]
    assert all(v == v and abs(v) < 1e30 for v in shown), f"bone_set {values} left the drawing at {shown}"
fresh().bone_set("Bone", knob=(3.0, 3.0))

print("test_fix_path_sweep_fixes passed")
