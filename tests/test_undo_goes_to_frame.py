"""Undo and Redo go to the frame a step was made on, so what they change is in view; a step that belongs to no frame
(a rename, what is selected, a setting) leaves the frame as it is.

Run with:  OpenAnimate --background --python tests/test_undo_goes_to_frame.py
"""

import _oanim
import oanim

scene = oanim.data.document
layers = oanim.data.layers
ed = oanim.ops.ed


def names():
    return oanim.wm.undo_history()[0]


def first():
    """Where the drawing's first point is."""
    return round(layers.active.points[0][0], 4)


a = layers.active
a.add_curve([(0.0, 0.0), (1.0, 0.0)])
scene.frame_current = 0
oanim.ops.mesh.select_all()
assert oanim.wm.undo_frames()[-1] in (0, None)

# A point moved on three frames: each step keeps its own.
for frame, by in ((0, "0.25"), (10, "1"), (20, "1")):
    scene.frame_current = frame
    assert oanim.ops.mesh.translate(move_x=by, move_y="0") == {'FINISHED'}
assert oanim.wm.undo_frames()[-3:] == [0, 10, 20], (names(), oanim.wm.undo_frames())

# Undone from another frame, each is gone to.
scene.frame_current = 35
ed.undo()
assert scene.frame_current == 20 and first() == 1.25, (scene.frame_current, first())
ed.undo()
assert scene.frame_current == 10 and first() == 0.25, (scene.frame_current, first())
ed.undo()
assert scene.frame_current == 0 and first() == 0.0, (scene.frame_current, first())

# Redo the same.
scene.frame_current = 35
ed.redo()
assert scene.frame_current == 0 and first() == 0.25, (scene.frame_current, first())
scene.frame_current = 35
ed.redo()
assert scene.frame_current == 10 and first() == 1.25, (scene.frame_current, first())
scene.frame_current = 35
ed.redo()
assert scene.frame_current == 20 and first() == 2.25, (scene.frame_current, first())

# What is selected belongs to no frame.
oanim.ops.mesh.select_none()
assert oanim.wm.undo_frames()[-1] is None, (names()[-1], oanim.wm.undo_frames()[-1])
scene.frame_current = 7
ed.undo()
assert scene.frame_current == 7, "a selection leaves the frame"
ed.redo()
assert scene.frame_current == 7
ed.undo()

# Nor does a layer added.
scene.frame_current = 20
oanim.ops.layer.new()
assert oanim.wm.undo_frames()[-1] is None, names()[-1]
scene.frame_current = 7
ed.undo()
assert scene.frame_current == 7
layers.active = a

# A recording made while playing goes back to where it began, the next step to its own.
scene.frame_current = 24
_oanim.undo_frame_next(12)
_oanim.undo_frame_next(13)
oanim.ops.mesh.select_all()
_oanim.undo_frame_next(12)
_oanim.undo_frame_next(13)
assert oanim.ops.mesh.translate(move_x="1", move_y="0") == {'FINISHED'}
assert oanim.wm.undo_frames()[-1] == 12, oanim.wm.undo_frames()
scene.frame_current = 30
assert oanim.ops.mesh.translate(move_x="1", move_y="0") == {'FINISHED'}
assert oanim.wm.undo_frames()[-1] == 30, oanim.wm.undo_frames()
ed.undo()
scene.frame_current = 30
ed.undo()
assert scene.frame_current == 12

# Auto Keying off, a pose with no key of its own is there on its frame alone: undone and redone there.
scene.auto_key = False
layers.active = a
oanim.ops.mesh.select_all()
scene.frame_current = 16
was = first()
assert oanim.ops.mesh.translate(move_x="3", move_y="0") == {'FINISHED'}
posed = first()
assert abs(posed - was) > 1 and oanim.wm.undo_frames()[-1] == 16, (was, posed, oanim.wm.undo_frames())
oanim.ops.mesh.select_none()
assert oanim.wm.undo_frames()[-1] is None, "what is picked after it still belongs to no frame"
ed.undo()
ed.undo()
assert scene.frame_current == 16 and first() == was, (scene.frame_current, first())
scene.frame_current = 35
ed.redo()
assert scene.frame_current == 16 and first() == posed, (scene.frame_current, first(), posed)

# Adjust Last Operation from another frame: the step is run again on its own, and the frame gone to stays as it was.
assert oanim.ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
scene.auto_key = True
a = layers.active
a.add_primitive("BOX", [(-0.5, -0.5), (0.5, 0.5)], fill=True)
for made_on, gone_to in ((10, 0), (0, 10)):
    scene.frame_current = made_on
    oanim.ops.mesh.select_all()
    was = {}
    for frame in (0, 10):
        scene.frame_current = frame
        was[frame] = first()
    scene.frame_current = made_on
    assert oanim.ops.mesh.translate(move_x="0.1", move_y="0") == {'FINISHED'}
    assert oanim.ops.screen.frame_setup_toggle() == {'FINISHED'} and scene.frame_current == gone_to
    assert oanim.wm.redo_last(move_x="1") == "FINISHED"
    assert scene.frame_current == made_on, (made_on, "adjusted on frame", scene.frame_current)
    for frame in (0, 10):
        scene.frame_current = frame
        # (Keys hold changes from the setup: one moved on frame 0 moves with every frame.)
        by = 1.0 if frame == 10 or made_on == 0 else 0.0
        assert abs(first() - was[frame] - by) < 1e-4, (made_on, "adjusted: frame", frame, was[frame], first())

# Nor does it take the timeline's switches back to how they were before the step: with Auto Keying switched on since the
# step before, a move adjusted is keyed on its frame, and frame 0 stays.
assert oanim.ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
layers.active.add_primitive("BOX", [(-0.5, -0.5), (0.5, 0.5)], fill=True)
oanim.ops.mesh.select_all()
scene.frame_current = 0
scene.auto_key = False
assert oanim.ops.mesh.translate(move_x="0.1", move_y="0") == {'FINISHED'}
scene.frame_current = 10
was = first()
scene.auto_key = scene.motion_paths = True
assert oanim.ops.mesh.translate(move_x="0.1", move_y="0") == {'FINISHED'}
assert oanim.wm.redo_last(move_x="0.5") == "FINISHED"
assert scene.auto_key and scene.motion_paths, "adjusting a step switches nothing back"
scene.frame_current = 0
assert abs(first() - was) < 1e-5, ("frame 0 moved with an adjusted key", was, first())
scene.frame_current = 10
assert abs(first() - was - 0.5) < 1e-5, (was, first())

print("undo goes to the frame: ok")
