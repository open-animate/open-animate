"""The Transform boxes' pivots are part of undo: moving one, or putting it back, is a step of its own, undone and redone
for Transform Points, Transform Bones and Transform Layer, and leaves the rest of the box (its turn, its distort) and what
it holds as they are. And the boxes' cursors: 32 to a side in the system's own units, sharp where those are several
pixels.

Run with:  OpenAnimate --background --python tests/test_gizmo_pivot_undo.py
"""

import _oanim
import oanim
from oanim import ops, wm

OK = {"FINISHED"}
doc = oanim.data.document
layers = oanim.data.layers
TR, BR, RIGHT = 2, 3, 5


def near(a, b, eps=0.3):
    return all(abs(x - y) < eps for x, y in zip(a, b))


def px(x, y):
    return (400.0 + 100.0 * x, 300.0 - 100.0 * y)


def at(p, **keys):
    return dict(x=p[0], y=p[1], **keys)


def shown():
    return wm.box_gizmo([at((5.0, 5.0))])[0]


def press(start, end, cancel=False, **keys):
    wm.box_gizmo([at(start, **keys), at(start, down=True, **keys), at(end, down=True, **keys), at(end, down=True, **keys),
                  at(end, down=cancel, escape=cancel, **keys), at(end)])


def twice(p):
    wm.box_gizmo([at(p), at(p, down=True), at(p, seconds=0.05), at(p, down=True, seconds=0.05), at(p, seconds=0.05)])


def is_at(x, y, why, eps=0.3):
    p = shown()["pivot"]
    assert near(p, px(x, y), eps), (why, p, px(x, y))


def state():
    b = shown()
    return [tuple(b["pivot"])] + [tuple(h) for h in b["handles"]]


def same(a, b, eps=0.3):
    return all(near(p, q, eps) for p, q in zip(a, b))


def undo():
    assert ops.ed.undo() == OK


def redo():
    assert ops.ed.redo() == OK


def moves(middle, held):
    """The pivot dragged, put back and undone, for the box now up; `held()` is what it holds."""
    x, y = middle
    kept = held()
    is_at(x, y, "in the middle")
    press(px(x, y), px(x + 0.3, y + 0.2))
    is_at(x + 0.3, y + 0.2, "moved")
    press(px(x + 0.3, y + 0.2), px(x - 0.2, y + 0.1))
    is_at(x - 0.2, y + 0.1, "moved again")
    # Esc, and a click without a drag, make no step.
    press(px(x - 0.2, y + 0.1), px(x, y - 0.3), cancel=True)
    wm.box_gizmo([at(px(x - 0.2, y + 0.1)), at(px(x - 0.2, y + 0.1), down=True), at(px(x - 0.2, y + 0.1))])
    is_at(x - 0.2, y + 0.1, "left")
    undo()
    is_at(x + 0.3, y + 0.2, "one move undone")
    undo()
    is_at(x, y, "both undone")
    redo()
    is_at(x + 0.3, y + 0.2, "redone")
    redo()
    is_at(x - 0.2, y + 0.1, "redone too")
    twice(px(x - 0.2, y + 0.1))
    is_at(x, y, "a double click puts it back")
    undo()
    is_at(x - 0.2, y + 0.1, "and that undone")
    undo()
    undo()
    is_at(x, y, "all undone")
    assert held() == kept


# --- Transform Points ------------------------------------------------------------------------------------------------
layer = layers.active
SHAPE = [(-1.0, -0.5), (1.0, -0.5), (1.0, 0.5), (-1.0, 0.5), (0.25, 0.25)]
layer.add_curve(SHAPE)
layer.select_points(range(len(SHAPE)))


class Push(oanim.types.Operator):
    """An undo step of the document as it is."""
    idname = "test.push"
    label = "Push"

    def execute(self, context):
        return {"FINISHED"}


oanim.utils.register_class(Push)
assert ops.test.push() == OK
assert ops.wm.tool_transform_points() == OK


def points():
    return [tuple(round(v, 4) for v in p[:2]) for p in layer.points]


moves((0.0, 0.0), points)

# A turned box: the pivot's move undone leaves it turned; the turn undone squares it, the pivot where it was moved to.
square = state()
press(px(0, 0), px(0.4, 0.1))
moved = state()
press(px(1.12, 0.62), px(-0.6, 1.15))
turned, turned_points = state(), points()
assert not same(turned[1:], moved[1:]) and near(turned[0], moved[0])
press(turned[0], (turned[0][0] + 30, turned[0][1] + 20))
assert not near(state()[0], turned[0]) and same(state()[1:], turned[1:])
undo()
assert same(state(), turned) and points() == turned_points, "the box as turned, its pivot back"
undo()
assert same(state(), moved), (state(), moved)
redo()
assert same(state(), turned), "the turn redone, the box turned again"
undo()
undo()
assert same(state(), square)

# A distorted box stays so as its pivot moves, and as that is undone and redone; the next drag bends from the start.
press(px(1, 0.5), px(1.5, 1.0), ctrl=True)
bent, bent_points = state(), points()
press(bent[0], (bent[0][0] + 30, bent[0][1]))
away = state()
assert same(away[1:], bent[1:]) and near(away[0], (bent[0][0] + 30, bent[0][1]))
undo()
assert same(state(), bent) and points() == bent_points
redo()
assert same(state(), away) and points() == bent_points
undo()
undo()
assert same(state(), square)

# A scale from the side: the pivot goes with it, and back.
press(px(0, 0), px(0.4, 0.1))
moved = state()
press(px(1, 0), px(1.6, 0))
scaled = state()
undo()
assert same(state(), moved), (state(), moved)
redo()
assert same(state(), scaled), (state(), scaled)
undo()

# Other points picked: their own middle; the selection undone, the pivot again.
layer.select_points([2, 3, 4], False)
assert ops.test.push() == OK
is_at(0, -0.5, "another selection")
undo()
assert same(state(), moved), (state(), moved)
# And the move before that.
undo()
assert same(state(), square)

# --- Transform Bones --------------------------------------------------------------------------------------------------
doc.frame_current = 0
assert ops.layer.new_bone() == OK
rig = layers.active
ops.armature.bone_add(name="arm", head_x="-0.4", head_y="0.1", tail_x="-0.4", tail_y="1.5", parent="")
ops.armature.bone_add(name="side", head_x="1.6", head_y="0.1", tail_x="1.6", tail_y="1.1", parent="")
ops.armature.select_all()
assert ops.wm.tool_transform_bones() == OK
shown()
moves((0.6, 0.8), lambda: [(tuple(b["head"]), tuple(b["tail"])) for b in rig.bones])

# --- Transform Layer ---------------------------------------------------------------------------------------------------
layers.active = layer
assert ops.test.push() == OK
assert ops.wm.tool_transform_layer() == OK
moves((0.0, 0.0), lambda: (layer.location_x, layer.location_y, layer.rotation)
      if hasattr(layer, "location_x") else (layer.rotation, layer.scale_x))
press(px(0, 0), px(0.3, 0.2))
box = wm.layer_box()
assert wm.layer_box_drag("R", (1.0, 0.0), (0.0, 1.0)) and abs(layer.rotation) > 1.0
undo()
assert near(wm.layer_box()["pivot"], box["pivot"], 1e-3) and abs(layer.rotation) < 1e-4
undo()
is_at(0, 0, "a layer's origin")

# Several layers: the turned box stays turned as the pivot's move is undone.
assert ops.layer.new() == OK
other = layers.active
other.add_curve([(1.5, -0.5), (2.0, -0.5), (2.0, 0.5)])
for l in layers.all():
    l.selected = l.id in (layer.id, other.id)
assert ops.test.push() == OK
assert len(wm.layer_box()["layers"]) == 2
assert wm.layer_box_drag("R", (2.0, 0.0), (1.8, 0.8))
box = wm.layer_box()
assert abs(box["turn"]) > 5.0, box
assert wm.layer_box_drag("P", (0.0, 0.0), (0.2, 0.1))
now = wm.layer_box()
assert abs(now["turn"] - box["turn"]) < 1e-3 and not near(now["pivot"], box["pivot"], 0.05), (now, box)
undo()
back = wm.layer_box()
assert abs(back["turn"] - box["turn"]) < 1e-3 and near(back["pivot"], box["pivot"], 1e-3), (back, box)
undo()
assert wm.layer_box()["turn"] == 0.0

# --- The cursors' size --------------------------------------------------------------------------------------------------
# Sizes in pixels (Windows, X11): as many as the interface's scale asks for.
assert _oanim.cursor_sizes(1.0, 1.0) == [32]
assert _oanim.cursor_sizes(1.5, 1.0) == [48]
# Sizes in units of two pixels (a Mac's sharp screen): 32 of those, with the picture of every pixel beside it.
assert _oanim.cursor_sizes(2.0, 2.0) == [32, 64]
assert _oanim.cursor_sizes(1.0, 2.0) == [16, 32]
print("gizmo pivot undo: ok")
