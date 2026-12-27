"""A layer pasted into another project with a global masking area: an area there that only has the same number is another one,
and stays apart (they became one, so changing one's Grow changed the other's mask). Back in its own project it is the same
area still, as the project has it now.

Run with:  OpenAnimate --background --python tests/test_paste_mask_areas.py
"""

import oanim

ops, layers = oanim.ops, oanim.data.layers
DONE = {'FINISHED'}


def named(n):
    return next(l for l in layers.all() if l.name == n)


def box(name, s):
    ops.layer.select_none()
    ops.layer.new()
    l = layers.active
    l.name = name
    l.add_curve([(-s, -s), (s, -s), (s, s), (-s, s)], closed=True, fill=True)


def area(top, source, name):
    layers.active = named(top)
    assert ops.mask.add(sources=source, mode="SUBTRACT") == DONE
    assert ops.mask.area_global(index="0", step="0", action="MAKE", name=name) == DONE


def step(layer):
    return layer.masks[0]["steps"][0]


def first():
    ops.wm.read_homefile(confirmed="1")
    box("Inside", 1)
    box("Head", 2)
    area("Head", "Inside", "Mouth")
    layers.active = named("Head")
    ops.layer.select_none()
    layers.active = named("Head")


first()
assert ops.layer.copy() == DONE
ops.wm.read_homefile(confirmed="1")
box("Inside", 1)
box("Lid", .5)
box("Face", 2)
area("Face", "Lid", "Eyes")
layers.active = named("Face")
ops.layer.select_none()
ops.layer.paste()
head, face = step(named("Head")), step(named("Face"))
assert head["global"] and head["global"] != face["global"], (head["global"], face["global"])
assert (head["name"], head["users"], head["layers"]) == ("Mouth", 1, ["Inside"]), head
assert (face["name"], face["users"], face["layers"]) == ("Eyes", 1, ["Lid"]), face
layers.active = named("Head")
assert ops.mask.set(index="0", step="0", grow="7") == DONE
assert step(named("Head"))["grow"] == 7 and step(named("Face"))["grow"] == 0, "each its own Grow"

# In its own project: one area, with what was done to it since the copy.
first()
assert ops.layer.copy() == DONE
assert ops.mask.set(index="0", step="0", grow="4") == DONE
ops.layer.paste()
both = [step(l) for l in layers.all() if l.masks]
assert len(both) == 2 and both[0]["global"] == both[1]["global"] and both[0]["users"] == 2, both
assert [s["grow"] for s in both] == [4, 4], both

print("test_paste_mask_areas: all passed")
