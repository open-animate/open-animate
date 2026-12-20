"""The Shape card with several shapes picked: what it changes on the shape it shows (Fill and Outline, Fill Rule, its
colours, Line Width) every other picked shape takes too, in every layer being edited, as one undo step; only the setting
changed (the others keep their own colours), never an unpicked shape or a sub shape (no look of its own). Mid-drag the
others follow as it moves.

Run with:  OpenAnimate --background --python tests/test_shape_card_spread.py
"""

import oanim

ops = oanim.ops
layers = oanim.data.layers
wm = oanim.wm


def close(a, b, eps=1e-5):
    return all(abs(x - y) < eps for x, y in zip(a, b))


def square(layer, x0, size=0.4):
    x1 = x0 + size
    layer.add_curve([(x0, 0.0), (x1, 0.0), (x1, size), (x0, size)], closed=True, fill=True)


def scene(count=3):
    """A layer of `count` squares, each its own line colour, shapes 0 and 1 picked."""
    assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
    layer = layers.active
    for i in range(count):
        square(layer, -1.0 + i * 0.6)
        layer.set_shape_style(i, line=(0.1 * i, 0.2, 0.3, 1.0))
    ops.mesh.select_none()
    layer.select_points([0, 1, 2, 3, 4, 5, 6, 7])
    return layer


def style(layer, i):
    return layer.shape_style(i)


# --- A colour set on the card's shape: the other picked shape takes it, the unpicked one doesn't; one undo step
layer = scene()
line_before = [style(layer, i)["line"] for i in range(3)]
fill_before = style(layer, 2)["fill"]
steps = len(wm.undo_history()[0])
assert wm.shape_card_edit(layer, 0, "fill", (1.0, 0.0, 0.0, 1.0))
assert close(style(layer, 0)["fill"], (1, 0, 0, 1)) and close(style(layer, 1)["fill"], (1, 0, 0, 1)), "both picked"
assert close(style(layer, 2)["fill"], fill_before), "the unpicked one keeps its own"
assert [style(layer, i)["line"] for i in range(3)] == line_before, "only the setting changed: lines kept"
assert len(wm.undo_history()[0]) == steps + 1
ops.ed.undo()
assert close(style(layer, 1)["fill"], fill_before), "undone together"
ops.ed.redo()
assert close(style(layer, 1)["fill"], (1, 0, 0, 1))

# --- Fill and Outline, Fill Rule, Line Width the same way
layer = scene()
assert wm.shape_card_edit(layer, 1, "has_outline", 0)
assert not style(layer, 0)["has_outline"] and not style(layer, 1)["has_outline"] and style(layer, 2)["has_outline"]
assert wm.shape_card_edit(layer, 1, "line_width", 0.05)
assert abs(style(layer, 0)["line_width"] - 0.05) < 1e-6 and abs(style(layer, 2)["line_width"] - 0.05) > 1e-4
assert wm.shape_card_edit(layer, 1, "fill_rule", 1)
assert style(layer, 0)["fill_rule"] == "EVEN_ODD" and style(layer, 2)["fill_rule"] == "LOOPS"

# --- Mid-drag (no push yet): the others follow as it moves; the push then holds them all
layer = scene()
assert wm.shape_card_edit(layer, 0, "line", (0.0, 1.0, 0.0, 1.0), push=False)
assert close(style(layer, 1)["line"], (0, 1, 0, 1)), "shown on them all as it moves"
assert wm.shape_card_edit(layer, 0, "line", (0.0, 0.0, 1.0, 1.0))
assert close(style(layer, 1)["line"], (0, 0, 1, 1))
ops.ed.undo()
assert close(style(layer, 1)["line"], (0.1, 0.2, 0.3, 1.0)), style(layer, 1)["line"]

# --- Across the picked layers
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
first = layers.active
square(first, -1.0)
ops.layer.new()
second = layers.active
square(second, 0.0)
for l in layers.all():
    l.select = l.name in (first.name, second.name)
ops.mesh.select_none()
first.select_points([0, 1, 2, 3])
second.select_points([0, 1, 2, 3])
assert wm.shape_card_edit(second, 0, "fill", (0.0, 0.0, 1.0, 1.0))
assert close(first.shape_style(0)["fill"], (0, 0, 1, 1)), "the other picked layer's shape too"

# --- A sub shape has no look of its own: left as it is
layer = scene()
ops.mesh.select_none()
ids = list(layer.shape_ids)
assert ops.mesh.shape_parent_set(shape=str(ids[2]), parent=str(ids[1])) == {'FINISHED'}
at = {sid: i for i, sid in enumerate(layer.shape_ids)}
sub_fill = style(layer, at[ids[2]])["fill"]
layer.select_points(list(range(12)))
assert wm.shape_card_edit(layer, at[ids[0]], "fill", (1.0, 1.0, 0.0, 1.0))
assert close(style(layer, at[ids[1]])["fill"], (1, 1, 0, 1))
assert close(style(layer, at[ids[2]])["fill"], sub_fill), "the sub shape keeps its own"

# --- One shape picked: nothing else changes
layer = scene()
ops.mesh.select_none()
layer.select_points([0, 1, 2, 3])
other = style(layer, 1)["fill"]
assert wm.shape_card_edit(layer, 0, "fill", (0.0, 1.0, 1.0, 1.0))
assert close(style(layer, 1)["fill"], other)

print("shape_card_spread: ok")
