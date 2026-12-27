"""Snap (Shift S) with bone ends picked on frame 0, where a bone's base or tip can be picked alone: the selection is
the picked ends, each joint once (a connected child's base is its parent's tip). Cursor to Selected goes to their
average; Selection to Cursor puts each picked end on the cursor, a bone with both ends picked moving whole, its base
on the cursor (a connected chain of them together, by the top one's base); Keep Offset moves every picked end by the
same amount, their average onto the cursor; Selection to Grid sends each end to its nearest grid point; the active
bone's picked end is the active element. Posing, bones are picked whole and snap by their bases, as before.

Run with:  OpenAnimate --background --python tests/test_snap_bone_ends.py
"""

import oanim

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops
wm = oanim.wm


def close(a, b, eps=1e-4):
    return all(abs(x - y) < eps for x, y in zip(a, b))


ops.wm.read_homefile(confirmed="1")
doc.frame_current = 0
assert ops.layer.new_bone() == {'FINISHED'}
rig = layers.active
ops.armature.bone_add(name="q", head_x="0", head_y="-1", tail_x="1", tail_y="-1", parent="")
ops.armature.bone_add(name="p", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="")


def bone(name):
    return next(b for b in rig.bones if b["name"] == name)


# c: extruded from p's tip (E), connected, its tip moved to (1, 1).
rig.select_bone("p", part="TAIL")
assert wm.event_simulate("E", area="Viewport")
c = next(b for b in rig.bones if b["name"] not in ("p", "q"))
C = c["name"]  # renaming by script has no undo step of its own, so undo would take it back
# Moved by an operator (an undo step), so the undos below come back to it.
assert ops.armature.translate(move_x=str(1.0 - c["tail"][0]), move_y=str(1.0 - c["tail"][1])) == {'FINISHED'}
assert close(bone(C)["head"], (1.0, 0.0)) and close(bone(C)["tail"], (1.0, 1.0)), bone(C)

assert bone(C)["connected"], "c hangs from p's tip"
names, _ = wm.undo_history()

# --- A tip alone: the cursor goes to it, and it to the cursor; the base stays ------------------------------------------
rig.select_bone("q", part="TAIL")
assert ops.view.snap_cursor_to_selected() == {'FINISHED'}
assert close(wm.cursor(), (1.0, -1.0)), ("the tip, not the base", wm.cursor())
assert ops.view.snap_cursor_to_active() == {'FINISHED'}
assert close(wm.cursor(), (1.0, -1.0)), ("the active bone's picked end", wm.cursor())
wm.set_cursor((2.0, -2.0))
_, before = wm.undo_history()
assert ops.view.snap_selected_to_cursor() == {'FINISHED'}
assert close(bone("q")["tail"], (2.0, -2.0)) and close(bone("q")["head"], (0.0, -1.0)), bone("q")
_, after = wm.undo_history()
assert after == before + 1, "one undo step"
ops.ed.undo()
assert close(bone("q")["tail"], (1.0, -1.0)), bone("q")

# --- A base alone: it goes to the cursor, the tip stays -----------------------------------------------------------------
rig.select_bone("q", part="HEAD")
wm.set_cursor((-1.0, -2.0))
assert ops.view.snap_selected_to_cursor() == {'FINISHED'}
assert close(bone("q")["head"], (-1.0, -2.0)) and close(bone("q")["tail"], (1.0, -1.0)), bone("q")
ops.ed.undo()

# --- A shared joint picked: counted once, and both bones keep meeting there ----------------------------------------------
rig.select_bone("p", part="TAIL")
rig.select_bone("q", extend=True, part="TAIL")
assert ops.view.snap_cursor_to_selected() == {'FINISHED'}
assert close(wm.cursor(), (1.0, -0.5)), ("p's tip and q's tip, c's base the same joint", wm.cursor())
wm.set_cursor((3.0, 3.0))
assert ops.view.snap_selected_to_cursor() == {'FINISHED'}
assert close(bone("p")["tail"], (3.0, 3.0)) and close(bone(C)["head"], (3.0, 3.0)), (bone("p"), bone(C))
assert close(bone("q")["tail"], (3.0, 3.0)) and close(bone("p")["head"], (0.0, 0.0)), (bone("q"), bone("p"))
assert close(bone(C)["tail"], (1.0, 1.0)), ("c's own tip wasn't picked", bone(C))
ops.ed.undo()

# --- Keep Offset: every picked end by the same amount, their average onto the cursor ------------------------------------
rig.select_bone("q", part="TAIL")
rig.select_bone("p", extend=True, part="HEAD")
wm.set_cursor((2.0, 2.0))
assert ops.view.snap_selected_to_cursor(use_offset="1") == {'FINISHED'}
# The average (0.5, -0.5) goes to (2, 2): both ends by (1.5, 2.5).
assert close(bone("q")["tail"], (2.5, 1.5)) and close(bone("p")["head"], (1.5, 2.5)), (bone("q"), bone("p"))
assert close(bone("q")["head"], (0.0, -1.0)) and close(bone("p")["tail"], (1.0, 0.0)), (bone("q"), bone("p"))
ops.ed.undo()

# --- A whole bone: its base on the cursor, its length and way kept ------------------------------------------------------
rig.select_bone("q")
wm.set_cursor((0.5, 2.0))
assert ops.view.snap_selected_to_cursor() == {'FINISHED'}
assert close(bone("q")["head"], (0.5, 2.0)) and close(bone("q")["tail"], (1.5, 2.0)), bone("q")
ops.ed.undo()

# --- A connected chain picked whole: together, by the top one's base ----------------------------------------------------
rig.select_bone("p")
rig.select_bone(C, extend=True)
wm.set_cursor((-2.0, 1.0))
assert ops.view.snap_selected_to_cursor() == {'FINISHED'}
assert close(bone("p")["head"], (-2.0, 1.0)) and close(bone("p")["tail"], (-1.0, 1.0)), bone("p")
assert close(bone(C)["head"], (-1.0, 1.0)) and close(bone(C)["tail"], (-1.0, 2.0)), bone(C)
ops.ed.undo()

# --- Selection to Grid: each picked end to its nearest grid point -------------------------------------------------------
rig.select_bone("q", part="TAIL")
assert ops.armature.translate(move_x="0.03", move_y="0.04") == {'FINISHED'}
assert close(bone("q")["tail"], (1.03, -0.96)), bone("q")
assert ops.view.snap_selected_to_grid() == {'FINISHED'}
assert close(bone("q")["tail"], (1.0, -1.0)) and close(bone("q")["head"], (0.0, -1.0)), bone("q")
ops.ed.undo()
# Two ends off the grid by different amounts: each goes to its own grid point (moved by their middle as one, one of
# them would stay off it).
rig.select_bone("p", part="HEAD")
assert ops.armature.translate(move_x="-0.04", move_y="0.02") == {'FINISHED'}
rig.select_bone("q", extend=True, part="TAIL")
assert ops.view.snap_selected_to_grid() == {'FINISHED'}
assert close(bone("q")["tail"], (1.0, -1.0)) and close(bone("p")["head"], (0.0, 0.0)), (bone("p"), bone("q"))
ops.ed.undo()
ops.ed.undo()
ops.ed.undo()

# --- Selection to Active: onto the active bone's picked end -------------------------------------------------------------
rig.select_bone("p", part="HEAD")
rig.select_bone("q", extend=True, part="TAIL")
assert ops.view.snap_cursor_to_active() == {'FINISHED'}
assert close(wm.cursor(), (1.0, -1.0)), ("q, the active bone, by its picked tip", wm.cursor())
assert ops.view.snap_selected_to_active() == {'FINISHED'}
assert close(bone("p")["head"], (1.0, -1.0)) and close(bone("q")["tail"], (1.0, -1.0)), (bone("p"), bone("q"))
ops.ed.undo()

# --- Posing: bones picked whole, snapped by their bases as before -------------------------------------------------------
doc.frame_current = 5
rig.select_bone("q")
assert ops.view.snap_cursor_to_selected() == {'FINISHED'}
assert close(wm.cursor(), (0.0, -1.0)), ("posing: the base", wm.cursor())

print("snap bone ends: ok")
