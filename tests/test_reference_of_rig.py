"""A live copy of a bone layer goes on moving with its bones once it stops being one: Break Reference, its original deleted, or copied and
pasted on its own into another project. What is in it follows bones of its own then, by weights, Parent Bone, a group's or an action
a bone plays, with a driver on a bone, from inside a group, moved aside, and with a bone layer in it.

Run with:  OpenAnimate --background --python tests/test_reference_of_rig.py
"""
import os
import re
import tempfile

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
FRAMES = (0, 4, 10, 15, 20)
svg = os.path.join(tempfile.mkdtemp(prefix="oanim_reference_of_rig_"), "s.svg")


def by_id(i):
    return next(l for l in layers.all() if l.id == i)


def find(name):
    return next(l for l in layers.all() if l.name == name)


def only(i):
    ops.layer.select_none()
    layers.active = by_id(i)
    by_id(i).selected = True


def fresh():
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current, doc.auto_key = 0, True


def bones(name, group=None, at=0.0):
    """A bone layer with two bones in a line, going up."""
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    rig = layers.active.id
    layers.active.name = name
    assert ops.armature.bone_add(name="low", head_x=str(at), head_y="0", tail_x=str(at), tail_y=".5", parent="") == DONE
    assert ops.armature.bone_add(name="high", head_x=str(at), head_y=".5", tail_x=str(at), tail_y="1", parent="low") == DONE
    put_in(rig, group)
    return rig


def put_in(child, group):
    if group and (by_id(child).parent is None or by_id(child).parent.id != group):
        only(child)
        assert ops.layer.move_to_group(group=str(group)) == DONE


def drawing(name, group, x=0.0, y=0.0):
    only(group)
    assert ops.layer.new() == DONE
    layer, made = layers.active, layers.active.id
    layer.name = name
    layer.add_curve([(x, y), (x + .3, y), (x + .3, y + .4), (x, y + .4)], closed=True, fill=True)
    layer.set_shape_style(0, fill=(1, .3, .1, 1), has_outline=False)
    put_in(made, group)
    return made


def bone(rig, name, frame, **change):
    doc.frame_current = frame
    by_id(rig).bone_set(name, **change)
    doc.frame_current = 0


def drawn():
    """Every shape an export draws, by frame, as its numbers."""
    shown = {}
    for frame in FRAMES:
        doc.frame_current = frame
        assert ops.export.svg(filepath=svg, transparent="1") == DONE
        with open(svg, encoding="utf-8") as f:
            text = f.read()
        shown[frame] = [([float(n) for n in re.findall(r"-?\d+\.?\d*(?:e-?\d+)?", t)])
                        for t in re.findall(r"<path[^>]*?(?: transform=\"[^\"]*\")?[^>]*>", text)]
    doc.frame_current = 0
    return shown


def same(a, b):
    return all(len(a[f]) == len(b[f]) and
               all(len(p) == len(q) and all(abs(u - v) < .15 for u, v in zip(p, q)) for p, q in zip(a[f], b[f]))
               for f in FRAMES)


def holds(what, build):
    for way in ("broken", "original deleted", "pasted elsewhere"):
        fresh()
        of = build()
        only(of)
        assert ops.layer.make_reference() == DONE
        copy = layers.active.id
        # Alone: the original hidden, for what the copy draws.
        by_id(of).render_visible = False
        by_id(of).visible = False
        if what.endswith("aside"):
            by_id(copy).location_x = .4
            by_id(copy).rotation = 25
            inner = next(l for l in by_id(copy).children)
            inner.location_y = .2
        doc.frame_current = 1
        doc.frame_current = 0
        was = drawn()
        assert was[0] and was[0] != was[10], (what, "the scene moves")
        if way == "broken":
            only(copy)
            assert ops.layer.break_reference() == DONE
        elif way == "original deleted":
            only(of)
            assert ops.layer.delete() == DONE
        else:
            only(copy)
            ops.layer.copy()
            fresh()
            assert ops.layer.paste() == DONE
        now = drawn()
        assert same(was, now), (what, way, was[10], now[10])
        if way != "pasted elsewhere":
            assert ops.ed.undo() == DONE
            assert ops.ed.redo() == DONE
            assert same(was, drawn()), (what, way, "undone and redone")


def parent_bone(deform):
    def build():
        rig = bones("Rig")
        art = drawing("Art", rig)
        only(art)
        assert ops.layer.parent_bone_set(bone="high", deform=deform) == DONE
        bone(rig, "low", 10, angle=2.2)
        bone(rig, "high", 20, angle=.9)
        return rig
    return build


def weights():
    rig = bones("Rig")
    art = drawing("Art", rig, -.15, .3)
    only(art)
    by_id(art).select_points([0, 1, 2, 3])
    assert ops.weight.automatic() == DONE
    bone(rig, "high", 10, angle=.6)
    bone(rig, "low", 20, angle=1.9)
    return rig


def group():
    rig = bones("Rig")
    art = drawing("Art", rig)
    only(art)
    assert ops.layer.group() == DONE
    held = layers.active.id
    only(held)
    assert ops.layer.parent_bone_set(bone="low") == DONE
    bone(rig, "low", 10, angle=2.2)
    return rig


def action():
    rig = bones("Rig")
    art = drawing("Art", rig)
    only(rig)
    by_id(rig).select_bone("high")
    assert ops.anim.action_new(name="high", action_bone="1") == DONE
    doc.frame_current = 10
    by_id(rig).bone_set("high", angle=2.5)
    by_id(art).location_x = .8
    doc.frame_current = 0
    assert ops.anim.action_set(name="") == DONE
    bone(rig, "high", 10, angle=2.2)
    return rig


def driver():
    rig = bones("Rig")
    art = drawing("Art", rig)
    only(art)
    assert ops.layer.parent_bone_set(bone="high") == DONE
    assert ops.anim.driver_add(layer=str(rig), path='bones["high"].angle', expression="frame * .05") == DONE
    return rig


def in_group():
    rig = parent_bone("POINTS")()
    only(rig)
    assert ops.layer.group() == DONE
    return layers.active.id


def nested():
    rig = bones("Rig")
    inner = bones("Inner", rig, .1)
    art = drawing("Art", inner)
    only(art)
    assert ops.layer.parent_bone_set(bone="high") == DONE
    only(inner)
    by_id(inner).select_bone("low")
    assert ops.armature.bone_parent_set(bone="low", parent="low", parent_layer=str(rig)) == DONE
    bone(rig, "low", 10, angle=2.0)
    bone(inner, "high", 20, angle=.7)
    return rig


for name, build in {"points": parent_bone("POINTS"), "whole": parent_bone("LAYER"), "weights": weights, "group": group,
                    "action": action, "driver": driver, "in a group": in_group, "nested": nested,
                    "points aside": parent_bone("POINTS"), "whole aside": parent_bone("LAYER")}.items():
    holds(name, build)
    print("reference of a rig,", name + ": ok")

# --- Weighted to bones and moved aside in the copy: it goes on bending as it did, and nothing is said to look at ---
for aside in (True, False):
    fresh()
    only(weights())
    assert ops.layer.make_reference() == DONE
    copy = layers.active.id
    by_id(copy).location_x = .5
    if aside:
        by_id(copy).children[0].location_y = .2
    doc.frame_current = 1
    doc.frame_current = 0
    only(copy)
    was = drawn()
    assert ops.layer.break_reference() == DONE
    assert "check the other frames" not in oanim.wm.banner_report()[3], (aside, oanim.wm.banner_report())
    assert same(was, drawn()), aside

# --- An action, opened in the copied bone layer, is what it was in the original's, and an edit there is the copy's alone ---
fresh()
of = action()
only(of)
assert ops.layer.make_reference() == DONE
copy = layers.active.id


def in_action(rig, art):
    only(rig)
    assert ops.anim.action_set(name="high") == DONE
    shown = []
    for frame in FRAMES:
        doc.frame_current = frame
        shown.append([tuple(p[:2]) for p in by_id(art).shown()[0]])
    doc.frame_current = 0
    assert ops.anim.action_set(name="") == DONE
    return shown


def near(a, b):
    return all(abs(u - v) < 2e-3 for one, other in zip(a, b) for p, q in zip(one, other) for u, v in zip(p, q))


art, twin = by_id(of).children[0].id, by_id(copy).children[0].id
was = in_action(of, art)
only(copy)
assert ops.layer.break_reference() == DONE
assert "check the other frames" not in oanim.wm.banner_report()[3], oanim.wm.banner_report()
assert near(was, in_action(copy, twin)) and not near(was[:1], was[2:3])
only(copy)
assert ops.anim.action_set(name="high") == DONE
doc.frame_current = 10
by_id(twin).location_x = -.4
doc.frame_current = 0
assert ops.anim.action_set(name="") == DONE
assert near(was, in_action(of, art)) and not near(was, in_action(copy, twin))
# --- Symmetrize Layer on a copy whose original has no other side makes a bone layer with the bones, not one that shows nothing move ---
def places(which):
    found = {}
    for frame in FRAMES:
        doc.frame_current = frame
        found[frame] = [tuple(p[:2]) for p in by_id(which).shown()[0]]
    doc.frame_current = 0
    return found


fresh()
of = parent_bone("POINTS")()
only(of)
assert ops.layer.make_reference() == DONE
copy = layers.active.id
by_id(copy).name = "Rig_L"
was = places(by_id(copy).children[0].id)
only(copy)
assert ops.layer.symmetrize(animation="MIRROR") == DONE
turned = find("Rig_R")
assert [b["name"] for b in turned.bones] == ["low", "high"], turned.bones
now = places(turned.children[0].id)
assert max(abs(p[0] - q[0]) for p, q in zip(was[0], was[10])) > .1, "the scene moves"
for frame in FRAMES:
    assert all(abs(p[0] + q[0]) < 1e-4 and abs(p[1] - q[1]) < 1e-4 for p, q in zip(was[frame], now[frame], strict=True)), (frame, was[frame], now[frame])

# What an action bone's action moves, moved aside in the copy, stands still after the last key once the copy is broken: the keys the
# break gives it on the main timeline and those in the action are worked out one after the other, and the first ones stayed at the end.
LATER = (0, 7, 14, 26, 60, 130, 250)
for way in ("broken", "original deleted", "pasted elsewhere"):
    fresh()
    rig = bones("Rig")
    art = drawing("Art", rig, .6, .1)
    only(rig)
    by_id(rig).select_bone("low")
    assert ops.anim.action_new(name="low", action_bone="1") == DONE
    doc.frame_current = 8
    by_id(rig).bone_set("low", angle=2.4)
    by_id(art).location_y = .25
    doc.frame_current = 0
    ops.anim.action_set(name="")
    bone(rig, "low", 14, angle=2.6)
    only(rig)
    assert ops.layer.make_reference() == DONE
    copy = layers.active.id
    moved = by_id(copy).children[0].id
    by_id(moved).location_y += .2
    FRAMES = LATER
    was = places(moved)
    assert abs(was[14][0][1] - was[0][0][1]) > .1 and was[26] == was[250], "it moves, then stands still"
    if way == "pasted elsewhere":
        only(copy)
        ops.layer.copy()
        fresh()
        assert ops.layer.paste() == DONE
        moved = layers.active.children[0].id
    else:
        only(copy if way == "broken" else rig)
        assert (ops.layer.break_reference if way == "broken" else ops.layer.delete)() == DONE
    now = places(moved)
    for frame in LATER:
        assert all(abs(a - b) < 5e-3 for p, q in zip(was[frame], now[frame], strict=True) for a, b in zip(p, q)), (
            way, frame, was[frame][0], now[frame][0])
    keys = [k["frame"] for k in by_id(moved).keyframes("position")]
    assert not keys or max(keys) <= 14, (way, keys, "no key past the last one there was")

# Symmetrize Layers on a live copy, Rig_L, makes the mirror image of what it shows, whatever moves it there: a drawing moved in the
# copy, on a bone or on none, the action of a bone with a side, a bone layer inside, its bones hung from the outer ones too. Only its
# drawings and bones were mirrored, with no bones of an inner copy and no actions, and nothing kept in place.
FRAMES = (0, 4, 10, 15, 20)


def moved_in_copy(copy):
    by_id(by_id(copy).children[0].id).location_y += .2


def of_arm():
    rig = bones("Rig")
    art = drawing("Art", rig, .5)
    assert ops.armature.bone_add(name="Arm_L", head_x="1", head_y="0", tail_x="1.4", tail_y="0", parent="") == DONE
    bone(rig, "Arm_L", 10, angle=.9)
    only(rig)
    by_id(rig).select_bone("Arm_L")
    assert ops.anim.action_new(name="Arm_L", action_bone="1") == DONE
    doc.frame_current = 8
    by_id(rig).bone_set("Arm_L", angle=1.)
    by_id(art).location_y = .3
    doc.frame_current = 0
    ops.anim.action_set(name="")
    return rig


def of_inner():
    rig = bones("Rig")
    inner = bones("Inner", rig, .5)
    only(inner)
    by_id(inner).select_bone("low")
    assert ops.armature.bone_parent_set(bone="low", parent="high", parent_layer=str(rig)) == DONE
    art = drawing("Art", inner, .6)
    only(art)
    assert ops.layer.parent_bone_set(bone="high", deform="POINTS") == DONE
    bone(rig, "low", 10, angle=2.2)
    bone(inner, "high", 20, angle=2.4)
    return rig


def of_sides():
    # Drawings of both sides in it, not alike: each is the image of the one it was, not of the original's on its other side.
    rig = bones("Rig")
    for name, at in (("Ear_R", -.9), ("Ear_L", .6)):
        art = drawing(name, rig, at, .1 if name == "Ear_R" else .3)
        only(art)
        assert ops.layer.parent_bone_set(bone="high", deform="LAYER") == DONE
    bone(rig, "low", 10, angle=2.2)
    return rig


def inner_drawing(which):
    which = by_id(which)
    while which.type != "VECTOR":
        which = next(c for c in which.children if c.type != "BONE" or c.children)
    return which.id


for what, build, change in (("on no bone", lambda: (lambda r: (drawing("Art", r, .5), bone(r, "low", 10, angle=2.2), r)[2])(bones("Rig")),
                             moved_in_copy),
                            ("on a bone", parent_bone("LAYER"), moved_in_copy), ("an action", of_arm, None), ("bones inside", of_inner, None),
                            ("both sides inside", of_sides, moved_in_copy)):
    fresh()
    only(build())
    assert ops.layer.make_reference() == DONE
    copy = layers.active.id
    by_id(copy).name = "Rig_L"
    if change:
        change(copy)
    shows = inner_drawing(copy)
    was = places(shows)
    for again in ("made", "remade"):
        only(copy)
        assert ops.layer.symmetrize(animation="MIRROR") == DONE
        now = places(inner_drawing(find("Rig_R").id))
        for frame in FRAMES:
            assert all(abs(p[0] + q[0]) < 5e-3 and abs(p[1] - q[1]) < 5e-3 for p, q in zip(was[frame], now[frame], strict=True)), (
                what, again, frame, was[frame][0], now[frame][0])
        assert places(shows) == was and by_id(copy).reference_source is not None, (what, again, "the copy itself stays one")

# A live copy of a switch shows what an action bone's action picks for its original, as it does the picks on the main timeline: a copy
# of the switch, of a group with it in and of the whole rig, and once broken too. One in a copied rig goes on doing so with a pick of
# its own: it holds the action's keys then, and that rig plays no actions.
COLORS = {"one": (1, 0, 0, 1), "two": (0, 1, 0, 1), "alone": (0, 0, 1, 1)}
HELD = (0, 2, 6, 12, 20, 24)


def mouths():
    """Which drawing each switch shows, by frame, as an export draws them."""
    found = {}
    for frame in HELD:
        doc.frame_current = frame
        assert ops.export.svg(filepath=svg, transparent="1") == DONE
        with open(svg, encoding="utf-8") as f:
            fills = re.findall(r'fill="(#[0-9a-fA-F]{6})"', f.read())
        names = {"#ff0000": "one", "#00ff00": "two", "#0000ff": "alone"}
        found[frame] = [names[c] for c in fills if c in names]
    doc.frame_current = 0
    return found


for of in ("switch", "group", "rig"):
    fresh()
    rig = bones("Rig")
    only(rig)
    assert ops.layer.new_switch() == DONE
    switch = layers.active.id
    put_in(switch, rig)
    for at, (name, color) in enumerate(COLORS.items()):
        by_id(drawing(name, switch, at * .5)).set_shape_style(0, fill=color, has_outline=False)
    assert ops.layer.switch_set(layer=str(switch), child="alone") == DONE
    doc.frame_current = 20
    assert ops.layer.switch_set(layer=str(switch), child="one") == DONE
    doc.frame_current = 0
    only(rig)
    by_id(rig).select_bone("low")
    assert ops.anim.action_new(name="low", action_bone="1") == DONE
    doc.frame_current = 2
    assert ops.layer.switch_set(layer=str(switch), child="two") == DONE
    doc.frame_current = 8
    by_id(rig).bone_set("low", angle=2.4)
    doc.frame_current = 0
    ops.anim.action_set(name="")
    bone(rig, "low", 10, angle=2.4)
    if of == "group":
        only(switch)
        assert ops.layer.group() == DONE
    only({"switch": switch, "group": layers.active.id, "rig": rig}[of])
    assert ops.layer.make_reference() == DONE
    copy = layers.active.id
    both = {frame: [name] * 2 for frame, name in zip(HELD, ("alone", "alone", "two", "two", "one", "one"))}
    assert mouths() == both, (of, mouths())
    inner = next(l.id for l in layers.all() if l.type == "SWITCH" and l.id != switch)
    doc.frame_current = 20
    assert ops.layer.switch_set(layer=str(inner), child="alone") == DONE
    own = mouths()
    assert all(own[f] == both[f] for f in HELD if f < 20) and all(sorted(own[f]) == ["alone", "one"] for f in (20, 24)), (of, own)
    only(copy)
    assert ops.layer.break_reference() == DONE
    assert mouths() == own, (of, "broken", mouths(), own)

# A line on a bone that is sized or stretched is as wide in a live copy as in the original: the copy's points were put where the
# original shows and its lines left as wide as they are drawn. A copy sized itself has it wider by that as well; and so it is where the
# points still are put there, the copy having a modifier of its own.
def across(show, hide):
    """How tall the line is in an export, lying along: how wide it is drawn, on frames 0 and 10."""
    wide = []
    by_id(show).render_visible, by_id(hide).render_visible = True, False
    for frame in (0, 10):
        doc.frame_current = frame
        assert ops.export.svg(filepath=svg, transparent="1") == DONE
        with open(svg, encoding="utf-8") as f:
            outline = re.findall(r'<path[^>]*?d="([^"]*)"', f.read())[-1]
        tall = [float(n) for n in re.findall(r"-?\d+\.?\d*", outline)][1::2]
        wide.append(max(tall) - min(tall))
    doc.frame_current = 0
    return wide


for of in ("rig", "drawing"):
    for change in ({"scale": 2.0}, {"scale": .5}):
        fresh()
        ops.layer.select_none()
        assert ops.layer.new_bone() == DONE
        rig = layers.active.id
        assert ops.armature.bone_add(name="low", head_x="0", head_y="0", tail_x=".5", tail_y="0", parent="") == DONE
        only(rig)
        assert ops.layer.new() == DONE
        art = layers.active.id
        by_id(art).add_curve([(0, .1), (.5, .1)], closed=False, fill=False)
        by_id(art).set_shape_style(0, has_outline=True, line_width=.06)
        put_in(art, rig)
        only(art)
        assert ops.layer.parent_bone_set(bone="low", deform="LAYER") == DONE
        bone(rig, "low", 10, **change)
        src = rig if of == "rig" else art
        only(src)
        assert ops.layer.make_reference() == DONE
        copy = layers.active.id
        shown, its = across(src, copy), across(copy, src)
        assert abs(shown[1] / shown[0] - change["scale"]) < .02, (of, change, shown)
        assert all(abs(a - b) < .2 for a, b in zip(shown, its)), (of, change, shown, its)
        if of == "drawing":
            only(copy)
            assert ops.object.modifier_add(type="BOOLEAN") == DONE
            assert all(abs(a - b) < .2 for a, b in zip(shown, across(copy, src))), ("put there", change, shown, across(copy, src))
        by_id(copy).scale_x = by_id(copy).scale_y = 2
        assert all(abs(2 * a - b) < .4 for a, b in zip(shown, across(copy, src))), ("sized itself", of, change, shown, across(copy, src))
print("reference of a rig: ok")
