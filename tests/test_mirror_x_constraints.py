"""Mirror X on bones, posed: with constraints on both sides, and with Move Without Children, the other side ends as the mirror
image of the one edited. A limb that only went along with the bone edited leaves the other side's its own pose.

Run with:  OpenAnimate --background --python tests/test_mirror_x_constraints.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
OK = {'FINISHED'}


def layer(name):
    return next(l for l in layers.all() if l.name == name)


def rig(bones):
    """A new document with these bones: (name, head, tail, parent)."""
    assert ops.wm.read_homefile(confirmed="1") == OK
    doc.frame_current = 0
    doc.auto_key = True
    assert ops.layer.new_bone() == OK
    layers.active.name = "Rig"
    for name, a, b, parent in bones:
        ops.armature.bone_add(name=name, head_x=str(a[0]), head_y=str(a[1]), tail_x=str(b[0]), tail_y=str(b[1]),
                              parent=parent)
        ops.armature.select_none()


def sides(bones):
    return [(n + s, (a[0] * k, a[1]), (b[0] * k, b[1]), p and p + s) for s, k in (("_L", 1), ("_R", -1))
            for n, a, b, p in bones]


def pick(*names):
    layers.active = layer("Rig")
    ops.armature.select_none()
    for n in names:
        layer("Rig").select_bone(n, extend=True)


def shown():
    return {b["name"]: [tuple(b["head"][:2]), tuple(b["tail"][:2])] for b in layer("Rig").bones}


def apart(a, b):
    return max(math.dist(p, q) for p, q in zip(a, b))


def uneven():
    now = shown()
    return {n: round(apart([(-x, y) for x, y in now[n]], now[n[:-2] + "_R"]), 4) for n in now
            if n.endswith("_L") and apart([(-x, y) for x, y in now[n]], now[n[:-2] + "_R"]) > 2e-3}


def mirror_on():
    assert ops.layer.mirror_x_set(layer=str(layer("Rig").id), on="1") == OK


LEG = [("Thigh", (.3, 1), (.8, .2), ""), ("Shin", (.8, .2), (.7, -.8), "Thigh"), ("Foot", (.7, -.8), (1.1, -.9), "Shin")]

# --- Each side's constraints act on it once -------------------------------------------------------------------------------
for kind in ("COPY_ROTATION", "COPY_LOCATION", "TRACK_TO", "STRETCH_TO", "CHILD_OF"):
    for edit in ("translate", "rotate"):
        rig(sides([("Src", (.5, 2), (1, 2.3), ""), ("Hand", (1, 0), (1.5, .2), "")]))
        for s in ("_L", "_R"):
            pick("Hand" + s)
            assert ops.armature.constraint_add(type=kind, bone="Hand" + s) == OK
            layer("Rig").bone_constraint_set("Hand" + s, 0, target="Src" + s, influence=.6)
        doc.frame_current = 10
        now = {b["name"]: b["angle"] for b in layer("Rig").bones}
        for n, t in (("Src", .7), ("Hand", -.4)):
            layer("Rig").bone_set(n + "_L", angle=now[n + "_L"] + t)
            layer("Rig").bone_set(n + "_R", angle=now[n + "_R"] - t)
        doc.frame_current = 0
        doc.frame_current = 10
        assert not uneven(), (kind, uneven())
        turned = [k["value"] for k in layer("Rig").keyframes('bones["Hand_R"].angle')]
        mirror_on()
        pick("Hand_L")
        was = shown()["Hand_R"]
        if edit == "translate":
            assert ops.armature.translate(move_x=".2", move_y=".1", without_children="0") == OK
            assert [k["value"] for k in layer("Rig").keyframes('bones["Hand_R"].angle')] == turned, (kind, "moved, not turned")
        else:
            assert ops.armature.rotate(angle="20", without_children="0") == OK
        assert apart(shown()["Hand_R"], was) > .02, (kind, edit, "the other side goes along")
        assert not uneven(), (kind, edit, uneven())

# --- Without their children: the other side's stay as this side's do ------------------------------------------------------
for edit, options in (("rotate", dict(angle="30", without_children="1")), ("translate", dict(move_x=".2", without_children="1")),
                      ("resize", dict(scale="1.4", without_children="1")), ("transform", dict(scale_x="1.4")),
                      ("rotate", dict(angle="30", without_children="0"))):
    rig(sides(LEG))
    doc.frame_current = 10
    mirror_on()
    pick("Thigh_L")
    was = shown()
    assert getattr(ops.armature, edit)(**options) == OK
    now = shown()
    assert apart(now["Thigh_R"], was["Thigh_R"]) > .05 and not uneven(), (edit, options, uneven())
    if options.get("without_children") != "0":
        for n in ("Shin_R", "Foot_R"):
            assert apart(now[n], was[n]) < 2e-3, (edit, n, was[n], now[n])

# --- An arm that only goes along with its shoulder leaves the other its own pose -----------------------------------------
ARM = [("Clav", (.1, 1), (.4, 1.1), "Chest"), ("Up", (.4, 1.1), (.9, .7), "Clav"), ("Fore", (.9, .7), (1.3, .3), "Up")]
OPTIONS = {"rotate": dict(angle="7"), "translate": dict(move_x=".1", move_y=".05"), "resize": dict(scale="1.2")}


def arms():
    bones = [("Chest", (0, .4), (0, 1), "")] + [(n, a, b, p.replace("Chest_L", "Chest").replace("Chest_R", "Chest"))
                                                for n, a, b, p in sides(ARM)]
    rig(bones)
    doc.frame_current = 10
    layer("Rig").bone_set("Up_R", angle=now_of("Up_R") + .8)
    layer("Rig").bone_set("Fore_R", angle=now_of("Fore_R") - .6)
    layer("Rig").bone_set("Fore_L", angle=now_of("Fore_L") + .3)
    doc.frame_current = 9
    doc.frame_current = 10


def now_of(n):
    return next(b["angle"] for b in layer("Rig").bones if b["name"] == n)


for edit, options in OPTIONS.items():
    # What each side does without Mirror X: the left edited, and the right as if it were edited the mirrored way.
    ways = {}
    for mirror in (False, True):
        arms()
        own = {n: now_of(n) for n in ("Up_R", "Fore_R", "Up_L", "Fore_L")}
        was = shown()
        if mirror:
            mirror_on()
            pick("Clav_L")
            assert getattr(ops.armature, edit)(**options, without_children="0") == OK
        else:
            pick("Clav_L")
            assert getattr(ops.armature, edit)(**options, without_children="0") == OK
            pick("Clav_R")
            back = dict(options, **({"angle": "-7"} if edit == "rotate" else {"move_x": "-.1"} if edit == "translate" else {}))
            assert getattr(ops.armature, edit)(**back, without_children="0") == OK
        ways[mirror] = shown()
        for n, a in own.items():
            assert abs(now_of(n) - a) < 1e-4, (edit, mirror, n, "keeps its own angle", a, now_of(n))
        assert apart(was["Fore_R"], shown()["Fore_R"]) > .02, (edit, "goes along with its shoulder")
    for n in ways[True]:
        assert apart(ways[True][n], ways[False][n]) < 1e-3, (edit, n, ways[True][n], ways[False][n])

# The arm's own bone edited still gives the other side its image, picked with the shoulder or alone.
for names in (("Up_L",), ("Clav_L", "Up_L", "Fore_L")):
    arms()
    mirror_on()
    pick(*names)
    assert ops.armature.rotate(angle="7", without_children="0") == OK
    assert "Up_L" not in uneven(), (names, uneven())

print("mirror x constraints: ok")
