"""Folding a group in the Layers editor is how the list is looked at: undo and redo leave it.

Run with:  OpenAnimate --background --python tests/test_undo_keeps_folds.py
"""

import oanim

doc, L, ops = oanim.data.document, oanim.data.layers, oanim.ops
OK, NO = {"FINISHED"}, {"CANCELLED"}

# --- Folded, then an edit undone and redone
ops.wm.read_homefile(confirmed="1")
assert ops.layer.new_group() == OK
group = L.active
group.expanded = True
ops.layer.new()
ops.mesh.primitive_circle_add()
face = L.active.id


def open_now():
    return next(l for l in L.all() if l.id == group.id).expanded


def step():
    return oanim.wm.undo_history()[1]


for fold in (False, True):
    group.expanded = fold
    L.active = next(l for l in L.all() if l.id == face)
    ops.mesh.select_all()
    assert ops.mesh.translate(move_x="0.1") == OK
    for undo in (ops.ed.undo, ops.ed.redo, ops.ed.undo):
        assert undo() == OK
        assert open_now() == fold, (fold, undo)
# Alone, it is no edit: what changes nothing after it pushes no step.
at = step()
group.expanded = not open_now()
ops.mesh.translate(move_x="0")
assert step() == at
# Nor with a command that goes through and leaves all as it was (Select All, all of it picked).
ops.mesh.select_all()
at = step()
for _ in range(2):
    group.expanded = not open_now()
    assert ops.mesh.select_all() == OK
    assert step() == at, "a fold made a step of its own"

print("ok")
