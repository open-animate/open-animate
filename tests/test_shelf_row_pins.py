"""The Asset Shelf's rows pinned one by one: each row has its own pin, a pinned row shows first whatever is
selected, then the rows that fit the selection (each once), in Switches and in Poses.

Run with:  OpenAnimate --background --python tests/test_shelf_row_pins.py
"""

import oanim
import _oanim

doc = oanim.data.document
layers = oanim.data.layers
ops = oanim.ops
doc.frame_current = 0


def switch_of(names, name):
    """A switch named `name` round new layers named `names`."""
    for l in layers.all():
        l.selected = False
    for n in names:
        ops.layer.new()
        l = layers.active
        l.name = n
        l.add_curve([(-0.5, -0.5), (0.5, -0.5), (0.5, 0.5)], closed=True, fill=True)
        l.selected = True
    assert ops.layer.wrap_in_switch() == {'FINISHED'}
    sw = layers.active
    sw.name = name
    return sw


def child(sw, name):
    return next(c for c in sw.children if c.name == name)


def names(ids):
    by_id = {l.id: l.name for l in layers.all()}
    return [by_id[i] for i in ids]


# --- Switches: pinned rows first, then what fits the work -----------------------------------------------------------------
mouth = switch_of(["O", "A"], "Mouth")
eyes = switch_of(["Open", "Shut"], "Eyes")
layers.active = child(mouth, "O")
assert names(_oanim.switch_shelf_rows()) == ["Mouth"], "the active layer's switch"
assert names(_oanim.switch_shelf_rows([eyes.id])) == ["Eyes", "Mouth"], "the pinned row first, then what fits"
assert names(_oanim.switch_shelf_rows([mouth.id])) == ["Mouth"], "a row pinned and fitting shows once"
assert names(_oanim.switch_shelf_rows([eyes.id, mouth.id])) == ["Eyes", "Mouth"], "in the order pinned"
layers.active = child(eyes, "Shut")
assert names(_oanim.switch_shelf_rows([mouth.id])) == ["Mouth", "Eyes"], "a pinned row stays when the selection moves"
assert names(_oanim.switch_shelf_rows()) == ["Eyes"], "unpinned, it follows the selection"
assert names(_oanim.switch_shelf_rows([child(mouth, "A").id])) == ["Eyes"], "a pin on what is no switch shows no row"

# --- Poses: a pinned collection's row first, shown with nothing it holds selected -----------------------------------------
for name, coll in (("hand", "Hands"), ("foot", "Feet")):
    ops.layer.new()
    l = layers.active
    l.name = name
    l.add_curve([(0.0, 0.0), (1.0, 0.0), (1.0, 1.0)], closed=False)
    ops.mesh.select_all()
    assert ops.poselib.pose_new(name=name + " pose", new_collection=coll) == {'FINISHED'}
coll = {p["name"]: p["collection_id"] for p in _oanim.poses()}
hands, feet = coll["hand pose"], coll["foot pose"]


def rows(search="", pinned=()):
    return [name for name, ids in _oanim.pose_shelf_rows(search, list(pinned))]


layers.active = next(l for l in layers.all() if l.name == "foot")
assert rows() == ["Feet"], rows()
assert rows(pinned=[hands]) == ["Hands", "Feet"], rows(pinned=[hands])
assert rows(pinned=[feet]) == ["Feet"], "pinned and selected: once"
assert rows("hand", [feet]) == ["Hands"], "while searching, the pinned row with no match goes; the search finds the rest"
assert rows("foot", [hands]) == ["Feet"], rows("foot", [hands])
assert rows(pinned=[hands, 987654321]) == ["Hands", "Unsorted", "Feet"], "a collection gone is Unsorted"

# --- Switches cards: a pinned card dragged moves only among the pinned ones ------------------------------------------------
a, b, c, loose = 11, 22, 33, 44
assert _oanim.shelf_pin_move([a, b, c], c, a) == [c, a, b], "dropped above the first"
assert _oanim.shelf_pin_move([a, b, c], a, c, after=True) == [b, c, a], "dropped below the last"
assert _oanim.shelf_pin_move([a, b, c], a, b, after=True) == [b, a, c], "dropped below its neighbour"
assert _oanim.shelf_pin_move([a, b, c], b, b) == [a, b, c], "dropped on itself, nothing moves"
assert _oanim.shelf_pin_move([a, b, c], loose, a) == [a, b, c], "an unpinned card can't be moved"
assert _oanim.shelf_pin_move([a, b, c], a, loose) == [a, b, c], "nor dropped onto an unpinned one"
