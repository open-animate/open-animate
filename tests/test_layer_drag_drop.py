"""Dragging layers in the Layers editor: between rows a layer lands at the rows' level
around it, except where a group ends, where the pointer's x picks it (the deepest it can be unless the pointer is left of
that group's folder); under an open group's name is into it at the top; the middle of a closed group's row is into it,
and with Open Groups on Hold (off at first) held there it opens; a group can't go inside itself. What the dragged name says matches where it lands.

Rows are 22 pixels tall from y 0, each level 17.6 pixels in from x 0 (wm.layers_drop).

Run with:  OpenAnimate --background --python tests/test_layer_drag_drop.py
"""

import oanim

ops, layers, wm = oanim.ops, oanim.data.layers, oanim.wm
H = 22.0
NAMES_X = 150.0  # over the names: the deepest level a gap can take


def level_x(depth):
    """A pointer x picking `depth` where a group ends: just right of that level's arrow."""
    return 8.0 + depth * 17.6 + 2.0


def pick(*ls):
    for l in layers.all():
        l.selected = False
    for l in ls:
        l.selected = True
    layers.active = ls[-1]


def new(name):
    ops.layer.new()
    l = layers.active
    l.name = name
    return l


def group(name, *members):
    pick(*members)
    assert ops.layer.group() == {'FINISHED'}
    g = layers.active
    g.name = name
    g.expanded = True
    return g


def scene():
    """Character [Head [Eyes, Mouth], Body, Rig], Props [Cup, Table] (closed), Background [Sky]."""
    ops.wm.read_homefile(confirmed="1")
    first = layers.active
    sky = new("Sky")
    bg = group("Background", sky)
    pick(bg)
    props = group("Props", new("Table"), new("Cup"))
    pick(props)
    rig, body, mouth, eyes = new("Rig"), new("Body"), new("Mouth"), new("Eyes")
    group("Character", rig, body, group("Head", mouth, eyes))
    pick(first)
    assert ops.layer.delete() == {'FINISHED'}
    find("Props").expanded = False
    assert rows() == ["Character", ".Head", "..Eyes", "..Mouth", ".Body", ".Rig", "Props", "Background", ".Sky"], rows()


def find(name):
    return next(l for l in layers.all() if l.name == name)


def rows():
    return ["." * depth + name for name, depth, _id in wm.layers_rows()]


def row_y(name, share):
    """y at `share` of the way down `name`'s row."""
    names = [r.lstrip(".") for r in rows()]
    return (names.index(name) + share) * H


def drag(name, x, y, apply=False):
    pick(find(name))
    return wm.layers_drop(find(name), x, y, apply)


# --- Under an open group's name: into it, at the top (it used to land under the whole group) -----------------------------
scene()
d = drag("Rig", NAMES_X, row_y("Head", 0.9))
assert d["target"] == find("Head").id and d["where"] == 0 and not d["into"], d
assert d["words"] == "into Head, at the top" and not d["leaves"] and d["valid"], d
assert d["line_y"] == row_y("Eyes", 0.0) and d["line_x"] > level_x(2) - 2.0, ("the line at Eyes' level", d)
assert drag("Rig", NAMES_X, row_y("Head", 0.9), apply=True)["moved"]
assert rows()[:5] == ["Character", ".Head", "..Rig", "..Eyes", "..Mouth"], rows()
ops.ed.undo()
assert rows()[:6] == ["Character", ".Head", "..Eyes", "..Mouth", ".Body", ".Rig"], ("one undo step", rows())

# --- Under the list: stays in the last group unless the pointer is left of its folder ----------------------------------
scene()
below = len(rows()) * H + 30.0
d = drag("Eyes", NAMES_X, below)
assert d["words"] == "out of Head into Background, at the bottom" and d["leaves"], d
d = drag("Eyes", level_x(0), below)
assert d["words"] == "out of Head, to the top level, at the bottom" and d["leaves"], d
assert d["line_x"] < level_x(1) - 2.0, ("the line at the top level", d)
assert drag("Eyes", NAMES_X, below, apply=True)["moved"]
assert rows()[-2:] == [".Sky", ".Eyes"], rows()

# --- Where a group ends, x picks the level; between rows inside a group it doesn't ------------------------------------------
scene()
d = drag("Mouth", NAMES_X, row_y("Rig", 0.8))
assert d["target"] == find("Rig").id and d["where"] == 1, d
assert d["words"] == "out of Head, in Character, at the bottom", d
d = drag("Mouth", level_x(0), row_y("Rig", 0.8))
assert d["target"] == find("Character").id and d["where"] == 1, d
assert d["words"] == "out of Head, to the top level, below Character", d
d = drag("Mouth", level_x(0), row_y("Body", 0.8))
assert d["target"] == find("Body").id and d["words"] == "out of Head, in Character, below Body", ("no level to pick", d)
d = drag("Eyes", level_x(0), row_y("Mouth", 0.8))
assert d["words"] == "out of Head, in Character, below Head", ("Head ends under Mouth: x picks, Body's level at least", d)
d = drag("Eyes", level_x(2), row_y("Mouth", 0.8))
assert d["words"] == "within Head, at the bottom", d

# --- A closed group's middle: into it, with Open Groups on Hold held there it opens; its quarters are between rows ---------------------------------
scene()
d = drag("Body", NAMES_X, row_y("Props", 0.5))
assert d["into"] and d["target"] == find("Props").id and d["closed_group"] == 0, ("off by default, nothing opens", d)
import json, _oanim
prefs = json.loads(_oanim.preferences_json())
prefs["layers_drag_open_groups"] = True
assert _oanim.preferences_load_json(json.dumps(prefs))
d = drag("Body", NAMES_X, row_y("Props", 0.5))
assert d["closed_group"] == find("Props").id, ("Open Groups on Hold: held there, it opens", d)
assert d["words"] == "out of Character into Props, at the top" and d["leaves"], d
d = drag("Body", NAMES_X, row_y("Background", 0.5))
assert d["into"] and d["closed_group"] == 0, ("an open group isn't opened", d)
d = drag("Body", level_x(0), row_y("Props", 0.1))
assert not d["into"] and d["target"] == find("Character").id and d["where"] == 1, d

# --- Above the first row: the top of the top level --------------------------------------------------------------------------
d = drag("Eyes", NAMES_X, -10.0)
assert d["target"] == find("Character").id and d["where"] == -1, d
assert d["words"] == "out of Head, to the top level, at the top", d

# --- Where it already is, and a group into itself ----------------------------------------------------------------------------
d = drag("Body", NAMES_X, row_y("Body", 0.7))
assert d["stays"] and d["words"] == "stays where it is", d
assert not drag("Body", NAMES_X, row_y("Body", 0.7), apply=True)["moved"]
d = drag("Character", NAMES_X, row_y("Eyes", 0.7))
assert not d["valid"] and d["words"] == "can't go inside itself", d
before = rows()
assert not drag("Character", NAMES_X, row_y("Eyes", 0.7), apply=True)["moved"] and rows() == before

# --- Several picked: all go, top first ----------------------------------------------------------------------------------------
scene()
pick(find("Body"), find("Rig"))
d = wm.layers_drop(find("Rig"), NAMES_X, row_y("Sky", 0.8), True)
assert d["moved"] and rows()[-3:] == [".Sky", ".Body", ".Rig"], rows()
scene()
pick(find("Body"), find("Rig"))
d = wm.layers_drop(find("Rig"), NAMES_X, row_y("Body", 0.7), False)
assert d["stays"], ("beside one of those dragged", d)

# --- Its colours are the theme's: the accent, orange leaving a group ---------------------------------------------------------
import _oanim
assert "accent.fill" in _oanim.theme_color_rule("list.drop") and "accent.fill" in _oanim.theme_color_rule("list.drop_text")
assert _oanim.theme_color("list.drop") == _oanim.theme_color("accent.fill"), "the accent already stands out on the list"
assert _oanim.theme_color("list.drop_leaves") == _oanim.theme_color("meaning.highlight.text")

print("layer drag and drop: ok")
