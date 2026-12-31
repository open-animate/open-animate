"""A Joint Patch's shape goes along when the patch's two layers are duplicated or copied without it: the copies'
patch has a shape of its own, with its keys, wherever the shape was. An id from elsewhere never names a
layer of the project pasted into.

Run with:  OpenAnimate --background --python tests/test_joint_patch_copies.py
"""

import oanim

mask, layer = oanim.ops.mask, oanim.ops.layer
layers, doc = oanim.data.layers, oanim.data.document
DONE = {'FINISHED'}


def fresh():
    global layers, doc
    assert oanim.ops.wm.read_homefile(confirmed="1") == DONE
    layers, doc = oanim.data.layers, oanim.data.document
    doc.frame_current = 0


def patches():
    return oanim.data.joint_patches


def find(name):
    return next(l for l in layers.all() if l.name == name)


def names():
    return sorted(l.name for l in layers.all())


def pick(*picked):
    for l in layers.all():
        l.selected = l.name in picked
    layers.active = find(picked[-1])


def box(name, corner, other):
    layer.new()
    l = layers.active
    l.name = name
    assert l.add_primitive("BOX", [corner, other], fill=True)
    return l


def two():
    """A bar with a post over it, joined only inside a shape over the bar's right end."""
    fresh()
    box("bar", (-1.0, -0.2), (0.1, 0.2))
    box("post", (-0.1, -1.0), (0.3, 0.5))
    box("small", (-0.4, 0.0), (0.4, 0.6))
    assert mask.joint_add(layers="bar|post", crease="SHAPE", shape="small") == DONE
    assert_joined("post", 0.0)


def assert_joined(name, x):
    """The post's left edge is hidden inside the shape, there below it."""
    post = find(name)
    assert not post.line_shows(x - 0.1, 0.1), f"{name} is joined inside the shape"
    assert post.line_shows(x - 0.1, -0.1), f"{name} is whole outside it"


def copied(patch):
    """The copies' patch has a shape of its own; its name."""
    own = patch["shape"]
    assert patch["crease"] == "SHAPE" and own and own != "small", patch
    return own


# --- Duplicated without the shape picked, and with it: one shape each, once ---------------------------------------------
for picked in (("bar", "post"), ("bar", "small", "post")):
    two()
    before = names()
    pick(*picked)
    assert layer.duplicate() == DONE
    assert len(layers.all()) == len(before) + 3, names()
    first, second = patches()
    assert first["shape"] == "small", first
    own = copied(second)
    # The copies moved aside, the shape with them.
    for name in (*second["layers"], own):
        find(name).location_x += 3.0
    assert_joined(second["layers"][1], 3.0)
    assert_joined("post", 0.0)
    while len(patches()) > 1:
        oanim.ops.ed.undo()
    assert names() == before and patches()[0]["shape"] == "small", names()
    assert_joined("post", 0.0)

# Only one of the two: no patch, and no shape.
two()
pick("post")
assert layer.duplicate() == DONE
assert len(patches()) == 1 and len(layers.all()) == 5, names()

# --- Both in a group with the shape outside it: the group's copy has one ------------------------------------------------
two()
pick("bar", "post")
assert layer.group() == DONE
group = layers.active.name
pick(group)
assert layer.duplicate() == DONE
second = patches()[1]
for name in (layers.active.name, copied(second)):
    find(name).location_x += 3.0
assert_joined(second["layers"][1], 3.0)

# --- Copied and pasted, here and in another project where the shape's id is another layer's -----------------------------
two()
pick("bar", "post")
assert layer.copy() == DONE and layer.paste() == DONE
assert len(patches()) == 2
copied(patches()[1])
shape_id = find("small").id

fresh()
for k in range(6):
    box(f"mine {k}", (-3.0 + 0.2 * k, -2.0), (-2.9 + 0.2 * k, -1.9))
assert any(l.id == shape_id for l in layers.all()), "a layer of this one has the id"
assert layer.paste() == DONE
p, = patches()
assert p["shape"] == "small" and find("small").id != shape_id, p
assert_joined("post", 0.0)

# --- Its keys go along --------------------------------------------------------------------------------------------------
two()
small = find("small")
doc.frame_current = 10
assert oanim.ops.anim.keyframe_toggle(layer=str(small.id), paths="position") == DONE
small.location_y = -0.6
doc.frame_current = 0
pick("bar", "post")
assert layer.copy() == DONE and layer.paste() == DONE
own = find(copied(patches()[1]))
assert own.id != small.id
doc.frame_current = 10
assert abs(own.location_y + 0.6) < 1e-5, own.location_y
doc.frame_current = 0
assert abs(own.location_y) < 1e-5, own.location_y

print("joint patch copies ok")
