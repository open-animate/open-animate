"""A live copy with Edit Points on, bent by its group's Cage: a point or a handle of it moved lands where it is let go of, as the
original's does.

Run with:  OpenAnimate --background --python tests/test_reference_points_land.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def by_id(i):
    return next(l for l in layers.all() if l.id == i)


def only(i):
    ops.layer.select_none()
    layers.active = by_id(i)
    by_id(i).selected = True


doc.frame_current, doc.auto_key = 0, True
assert ops.layer.new_group() == DONE
group = layers.active.id
ids = []
for points in ([(0, 0), (.3, 0), (.38, .25), (0, .2)], [(-.2, -.2), (.5, -.2), (.5, .6), (-.2, .6)]):
    assert ops.layer.new() == DONE
    made = layers.active.id
    by_id(made).add_curve(points, closed=True, fill=True)
    only(made)
    assert ops.layer.move_to_group(group=str(group)) == DONE
    ids.append(made)
art, cage = ids
by_id(cage).name = "Cage"
only(group)
assert ops.object.modifier_add(type="CAGE_DEFORM") == DONE
by_id(group).modifier_set(0, layer="Cage", shape=by_id(cage).shapes[0][0])
doc.frame_current = 10
by_id(cage).set_point(2, (.9, 1.1))
by_id(cage).set_point(1, (.7, -.3))
doc.frame_current = 0
only(art)
assert ops.layer.make_reference() == DONE
copy = layers.active.id
assert ops.layer.reference_set(edit_points="1") == DONE
doc.frame_current = 10


def shown(i, point):
    return by_id(i).evaluated()[0][point][:2]


# --- Points, near and far ---
for move in ((.05, .05), (.15, .1), (-.1, .1)):
    offs = []
    for i in (art, copy):
        only(i)
        by_id(i).select_points([2])
        was = shown(i, 2)
        assert ops.mesh.translate(move_x=repr(move[0]), move_y=repr(move[1])) == DONE
        now = shown(i, 2)
        offs.append(math.dist(now, (was[0] + move[0], was[1] + move[1])))
        assert ops.ed.undo() == DONE
    assert offs[0] < .01 and offs[1] < offs[0] + 1e-3, (move, offs)

# --- A handle ---
offs = []
for i in (art, copy):
    only(i)
    was = oanim.wm.handle_ends_shown(by_id(i))[2][1]
    want = (was[0] + .08, was[1] + .05)
    by_id(i).place_handle(0, 2, "OUT", want)
    offs.append(math.dist(oanim.wm.handle_ends_shown(by_id(i))[2][1], want))
assert offs[0] < .01 and offs[1] < offs[0] + 1e-3, offs

# --- Its original out of any group, only the copy in one with a Cage ---
doc.frame_current = 0
only(group)
assert ops.layer.new() == DONE
free = layers.active.id
by_id(free).add_curve([(0, 0), (.3, 0), (.38, .25), (0, .2)], closed=True, fill=True)
only(free)
if by_id(free).parent:
    assert ops.layer.move_to_group(group="0") == DONE
    only(free)
assert ops.layer.make_reference() == DONE
copy = layers.active.id
assert ops.layer.move_to_group(group=str(group)) == DONE
only(copy)
assert ops.layer.reference_set(edit_points="1") == DONE
doc.frame_current = 10
assert math.dist(shown(copy, 2), by_id(free).evaluated()[0][2][:2]) > .05, "the Cage bends the copy"
by_id(copy).select_points([2])
was = shown(copy, 2)
assert ops.mesh.translate(move_x="0.1", move_y="0.08") == DONE
assert math.dist(shown(copy, 2), (was[0] + .1, was[1] + .08)) < .01, (was, shown(copy, 2))

print("reference points land: ok")
