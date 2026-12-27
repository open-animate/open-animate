"""Selectable (the Layers editor's arrow): a layer with it off isn't picked by clicks in the viewport (layer.select_at
by place, as Alt-click and the Select Layer tool use it): the click goes through to the layer below. A group with it
off passes that to everything inside. The Layers editor (select_at by name) still picks it. A click on the arrow is
one undo step, and the setting is saved.

Run with:  OpenAnimate --background --python tests/test_layer_selectable.py
"""

import os
import tempfile

import oanim

layers = oanim.data.layers
ops = oanim.ops


def square(name, x0, y0, x1, y1):
    ops.layer.new()
    l = layers.active
    l.name = name
    l.add_curve([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], closed=True, fill=True)
    return l


def find(name):
    return next(l for l in layers.all() if l.name == name)


def pick(x, y):
    return ops.layer.select_at(x=str(x), y=str(y))


ops.wm.read_homefile(confirmed="1")
back = square("back", -1.0, -1.0, 1.0, 1.0)
front = square("front", -0.5, -0.5, 0.5, 0.5)
assert front.selectable and back.selectable, "new layers are selectable"

# Not selectable: a click on it goes through to the layer below.
find("front").selectable = False
layers.active = find("back")
assert pick(0.0, 0.0) == {'CANCELLED'}, "the layer below is the one picked already"
layers.active = find("front")
assert pick(0.0, 0.0) == {'FINISHED'} and layers.active.name == "back", "through the front to the back"
# Nothing selectable there: nothing is picked and the selection stays.
find("back").selectable = False
layers.active = find("front")
assert pick(0.0, 0.0) == {'CANCELLED'} and layers.active.name == "front"
assert pick(0.8, 0.8) == {'CANCELLED'}
# The Layers editor (by name) still picks it.
layers.active = find("back")
assert ops.layer.select_at(layer="front") == {'FINISHED'} and layers.active.name == "front"
find("back").selectable = True

# A group that isn't selectable passes it to what is inside.
find("front").selectable = True
layers.active = find("front")
assert ops.layer.group() == {'FINISHED'}
group = layers.active
assert [c.name for c in group.children] == ["front"], "front in the group"
group.selectable = False
layers.active = find("back")
assert pick(0.0, 0.0) == {'CANCELLED'}, "front is inside a group that isn't selectable: back stays picked"
group.selectable = True
assert pick(0.0, 0.0) == {'FINISHED'} and layers.active.name == "front"

# Saved and read back.
find("back").selectable = False
path = os.path.join(tempfile.mkdtemp(prefix="oanim_selectable_"), "s.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {'FINISHED'}
assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {'FINISHED'}
assert not find("back").selectable and find("front").selectable

print("layer_selectable: ok")
