"""A pin bone is drawn as big as it is scaled: its circle stretches to an oval, Y the way its tick points and X across,
with the scale of what it hangs from in it, the same at any zoom. At scale 1 it is its Pin Size; it never gets too small
to click or fills the view, and what is clicked is the oval drawn.

Run with:  OpenAnimate --background --python tests/test_pin_scale_shown.py
"""

import math

import oanim
from oanim import _oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
ops.wm.read_homefile()
doc.frame_current = 0
ops.layer.new_bone()
rig = layers.active


def add(name, x, y, dx, dy, parent=""):
    ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(x), head_y=str(y), tail_x=str(x + dx), tail_y=str(y + dy),
                                 parent=parent) == {'FINISHED'}
    ops.armature.select_none()
    rig.select_bone(name)
    assert ops.armature.bone_convert(type="PIN") == {'FINISHED'}


def shown(name, zoom=100.0, at=(0.0, 0.0)):
    return _oanim.pin_shown(rig.id, name, zoom, at[0], at[1])


def hit(name, x, y):
    """Whether a click `x` right of and `y` below the pin's middle, in pixels, takes it."""
    return shown(name, at=(x, y))["hit"]


def close(a, b, eps=0.02):
    return abs(a - b) < eps


def sizes(name, zoom=100.0):
    s = shown(name, zoom)
    return s["radii"]


def lies(name, degrees):
    """The oval's long way lies along `degrees` on screen (y down), either end."""
    off = (math.degrees(shown(name)["turn"]) - degrees) % 180.0
    return min(off, 180.0 - off) < 0.1


# P points up, C (hung from it) up and to the right.
add("P", 0, 0, 0, 1)
add("C", 5, 0, 1, 1, parent="P")

# --- At rest: its Pin Size, round, at any zoom ---------------------------------------------------------------------------
assert all(close(r, 6.0) for r in sizes("P")) and all(close(r, 6.0) for r in sizes("P", 700.0)), shown("P")
doc.frame_current = 10
assert all(close(r, 6.0) for r in sizes("P")), shown("P")
assert hit("P", 8, 0) and not hit("P", 10, 0)

# --- Y stretches it the way it points, X across --------------------------------------------------------------------------
rig.bone_set("P", scale=(1.0, 3.0))
big, small = sizes("P")
assert close(big, 18.0) and close(small, 6.0), shown("P")
assert lies("P", 90.0), ("long the way it points: up", shown("P"))
assert all(close(a, b) for a, b in zip(sizes("P"), sizes("P", 700.0))), "the same at any zoom"
assert hit("P", 0, -20) and hit("P", 0, 20), "clicked anywhere on the oval"
assert not hit("P", 20, 0) and not hit("P", 10, 0), "and not beside it"
rig.bone_set("P", scale=(3.0, 1.0))
assert close(sizes("P")[0], 18.0) and lies("P", 0.0), ("X is across", shown("P"))
assert hit("P", 20, 0) and not hit("P", 0, 20)
rig.bone_set("P", scale=(1.0, 3.0), angle=0.0)
assert lies("P", 0.0), ("it turns with the pin", shown("P"))

# --- What it hangs from sizes it too ------------------------------------------------
rig.bone_set("P", scale=(2.0, 2.0), angle=math.pi / 2)
assert all(close(r, 12.0) for r in sizes("C")), ("scaled by its parent", shown("C"))
rig.bone_set("C", scale=(0.5, 0.5))
assert all(close(r, 6.0) for r in sizes("C")), shown("C")
rig.bone_set("C", scale=(1.0, 1.0))
rig.bone_set("P", scale=(1.0, 3.0))
assert all(close(r, 6.0) for r in sizes("C")), ("a stretch stays with its bone: nothing it carries grows", shown("C"))
rig.bone_set("P", scale=(1.0, 1.0))

# --- Its tick turns round with a negative Y; the oval is as big ------------------------------------------------------------
up = shown("P")["points"]
rig.bone_set("P", scale=(1.0, -2.0))
down = shown("P")["points"]
assert close(up[1], -1.0) and close(down[1], 1.0), (up, down)
assert close(sizes("P")[0], 12.0) and close(sizes("P")[1], 6.0), shown("P")

# --- Pin Size is its size at scale 1 --------------------------------------------------------------------------------------
rig.bone_set("P", scale=(2.0, 2.0), pin_size=2.0)
assert all(close(r, 24.0) for r in sizes("P")), shown("P")
rig.bone_set("P", pin_size=1.0)

# --- Never too small to see and click, nor all over the view ---------------------------------------------------------------
for tiny in ((0.0, 0.0), (0.001, 0.001), (1.0, 0.0)):
    rig.bone_set("P", scale=tiny)
    assert sizes("P")[1] >= 2.5 - 1e-3 and hit("P", 0, 0) and hit("P", 3, 3), (tiny, shown("P"))
rig.bone_set("P", scale=(1.0, 0.0))
assert lies("P", 0.0), ("flat along: still across", shown("P"))
for huge in ((1000.0, 1000.0), (1e25, 1e25)):
    rig.bone_set("P", scale=huge)
    assert all(close(r, 120.0) for r in sizes("P")), (huge, shown("P"))
rig.bone_set("P", scale=(1.0, 1.0), pin_size=0.2)
assert all(close(r, 1.2) for r in sizes("P")), ("a small Pin Size as small as it was", shown("P"))
rig.bone_set("P", pin_size=1.0)

print("Pin scale shown tests passed")
