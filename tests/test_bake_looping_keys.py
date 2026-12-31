"""Bake Dynamics on a springing bone whose own keys play over and over (a Cycle on the last): every frame baked shows what
it did, the Cycle key's own frame too, the bone's width stays as its keys had it, and past the last frame baked the bone
goes on looping, its last round over again.

Run with:  OpenAnimate --background --python tests/test_bake_looping_keys.py
"""

import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
FIN = {'FINISHED'}
END = 40


def at(frame):
    doc.frame_current = frame + 1
    doc.frame_current = frame


def rig(spots, scale=(), post=(), end=END):
    """A post (turned at `post`), and a springing flag on it keyed at `spots` (frame, turn); the last key a Cycle."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    at(0)
    doc.frame_end = end
    doc.auto_key = True
    assert ops.layer.new_bone() == FIN
    layers.active.name = "Mast"
    for name, x, y, parent in (("Post", 0, 0, ""), ("Flag", 0, 1, "Post")):
        assert ops.armature.bone_add(name=name, head_x=str(x), head_y=str(y), tail_x=str(x + (name == "Flag")), tail_y="1",
                                     parent=parent) == FIN
        ops.armature.select_none()
    assert ops.armature.constraint_add(type="DYNAMICS", bone="Flag") == FIN
    for frame, turn in spots:
        at(frame)
        layers["Mast"].bone_set("Flag", angle=turn)
    for frame, across in scale:
        at(frame)
        layers["Mast"].bone_set("Flag", scale=(across, 1.0))
    for frame, turn in post:
        at(frame)
        layers["Mast"].bone_set("Post", angle=1.5708 + turn)
    at(0)
    cycle(spots[-1][0])


def cycle(frame):
    ops.anim.keys_deselect_all()
    assert ops.anim.keys_select(layers=str(layers["Mast"].id), frame_start=str(frame), frame_end=str(frame)) == FIN
    assert ops.anim.keys_interpolation_set(interp="CYCLE") == FIN


def flag():
    return next(b for b in layers["Mast"].bones if b["name"] == "Flag")


def played(frames):
    shown = {}
    for f in frames:
        at(f)
        b = flag()
        shown[f] = tuple(b["tail"]) + (math.dist(b["head"], b["tail"]), b["scale"][0])
    at(0)
    return shown


def bake():
    at(0)
    layers.active = layers["Mast"]
    assert ops.armature.dynamics_bake(all="1") == FIN


def off(a, b):
    return {f: round(math.dist(a[f], b[f]), 4) for f in a if math.dist(a[f], b[f]) > 2e-3}


SPOTS = ((0, 0.3), (5, -0.4), (10, 0.5), (15, 0.2))
IN = range(1, END + 1)

# --- Each frame as it was, the Cycle key's own among them ----------------------------------------------------------------
rig(SPOTS)
was = played(IN)
bake()
now = played(IN)
assert not off(was, now), off(was, now)

# --- And on, its last round over again --------------------------------------------------------------------------------------
on = played(range(END + 1, END + 40))
assert all(math.dist(on[f], (now | on)[f - 15]) < 1e-3 for f in on), "past the last frame baked it goes on looping"

# --- As the springs do in a longer scene, which have settled into the loop by then ---------------------------------------------
rig(SPOTS)
doc.frame_end = END + 40
longer = played(range(END + 1, END + 40))
assert not off(longer, on), off(longer, on)

# --- The Cycle on the last frame baked, or past it (left to loop as it is) ----------------------------------------------------
rig(SPOTS, end=15)
was = played(range(1, 16))
bake()
now = played(range(1, 16))
assert not off(was, now), off(was, now)
on = played(range(16, 40))
assert all(math.dist(on[f], (now | on)[f - 15]) < 1e-3 for f in on if f - 15 > 0), "from the last frame on"
rig(SPOTS, end=12)
bake()
on = played(range(1, 40))
assert all(math.dist(on[f], on[f - 15]) < 1e-3 for f in on if f > 15), "its own Cycle, past the frames baked"

# --- A width of its own that loops too, with springs that stretch the bone -------------------------------------------------------
rig(SPOTS, scale=((5, 1.6), (10, 0.7), (15, 1.0)), post=((4, 1.2), (9, -0.8), (15, 0.0)))
layers["Mast"].bone_constraint_set("Flag", 0, scale_spring={"enabled": True, "stretch": 1.0})
was = played(IN)
assert len({round(v[2], 3) for v in was.values()}) > 5, "the springs stretch it"
bake()
now = played(IN)
assert not off(was, now), off(was, now)

print("bake looping keys: ok")
