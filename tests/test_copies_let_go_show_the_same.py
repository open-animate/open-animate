"""A live copy of a group goes on showing as it did on every frame once it is broken, its original deleted, or it is pasted alone:
turned over groups, groups on bones and drawings moved about in it included. What can't is said, and nothing is said where all
shows the same.

Run with:  OpenAnimate --background --python tests/test_copies_let_go_show_the_same.py
"""

import json
import math
import os
import tempfile

import oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm
FIN = {"FINISHED"}
path = os.path.join(tempfile.mkdtemp(prefix="oanim_let_go_"), "scene.oanim")


def go(frame):
    doc.frame_current = frame


def the(which):
    return next(layer for layer in layers.all() if layer.id == which)


def alone(*which):
    for layer in layers.all():
        layer.selected = layer.id in which
    layers.active = the(which[0])


def into(which, group=None):
    alone(which)
    assert ops.layer.move_to_group(group=str(group) if group else "0") == FIN


def square(name, x=0.0, y=0.0, wide=.4):
    ops.layer.select_none()
    assert ops.layer.new() == FIN
    layer = layers.active
    layer.name = name
    layer.add_curve([(x, y), (x + wide, y), (x + wide * .8, y + wide), (x, y + wide * .7)], closed=True, fill=True)
    if layer.parent is not None:
        into(layer.id)
    return layer.id


def group(name, *inside):
    alone(*inside)
    assert ops.layer.group() == FIN
    layers.active.name = name
    return layers.active.id


def new():
    assert ops.wm.read_homefile(confirmed="1") == FIN
    go(0)
    doc.auto_key = True
    ops.anim.keys_deselect_all()
    ops.anim.keys_interpolation_set(interp="LINEAR", hold="0", interval="1")


def bones(*turned):
    """A bone layer with a chain of three, turned so by frame 10."""
    ops.layer.select_none()
    assert ops.layer.new_bone() == FIN
    rig = layers.active.id
    for i in range(3):
        assert ops.armature.bone_add(name=f"B{i + 1}", head_x=str(i * .5), head_y="0", tail_x=str(i * .5 + .5), tail_y="0",
                                     parent=f"B{i}" if i else "") == FIN
        ops.armature.select_none()
    go(10)
    for i, angle in enumerate(turned):
        the(rig).bone_set(f"B{i + 1}", angle=angle)
    go(0)
    return rig


def on_bone(which, bone, deform="LAYER"):
    alone(which)
    assert ops.layer.parent_bone_set(bone=bone, deform=deform) == FIN


def driven_by_turn(which, leader, channel, expression, component=None):
    reads = {"name": "r", "layer": leader, "path": "rotation", "component": -1}
    more = {} if component is None else {"component": str(component)}
    assert ops.anim.driver_add(layer=str(which), path=channel, expression=expression, vars=json.dumps([reads]), **more) == FIN


def copy_of(which, name="copy"):
    alone(which)
    assert ops.layer.make_reference() == FIN
    layers.active.name = name
    return layers.active.id


def inside(which, name):
    for child in the(which).children:
        found = child.id if child.name == name else inside(child.id, name)
        if found:
            return found
    return None


def reopen():
    go(0)
    assert ops.wm.save_copy(filepath=path) == FIN
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN


def film(which, frames=range(0, 13)):
    out = {}
    for frame in frames:
        go(frame)
        for layer in which:
            out[frame, layer] = [p[:2] for p in the(layer).shown()[0]]
    go(0)
    return out


def apart(was, now):
    """Where what is shown isn't as it was: [(frame, layer, how far)]."""
    out = []
    for key, points in was.items():
        off = max(math.dist(p, q) for p, q in zip(points, now[key], strict=True))
        if off > 3e-3:
            out.append((*key, round(off, 3)))
    return out


def enumerate_keys(shows):
    return (((frame, 0), points) for frame, points in enumerate(shows))


def drawings():
    return [layer.id for layer in layers.all() if layer.point_count]


def let_go(how, copy, original):
    """Breaks the copy or deletes its original: (what shows elsewhere since, what was said)."""
    reopen()
    left = [d for d in drawings() if how == "break" or not inside_of(d, original)]
    was = film(left)
    serial = wm.banner_report()[0]
    alone(copy if how == "break" else original)
    assert (ops.layer.break_reference() if how == "break" else ops.layer.delete()) == FIN
    said = wm.banner_report()
    return apart(was, film(left)), said[3] if said[0] != serial else ""


def inside_of(which, group_id):
    layer = the(which)
    while layer is not None and layer.id != group_id:
        layer = layer.parent
    return layer is not None


# --- A drawing sized by keys in a group turned over, moved to another group in the copy: whole on every frame, between its keys too --------
for how in ("break", "delete"):
    for last in (10, 11, 20):
        new()
        rig = bones(0, 0, 0)
        first, second = square("first"), square("second", .6)
        plain, turned_over = group("plain", first), group("turned over", second)
        outer = group("outer", plain, turned_over)
        into(outer, rig)
        the(turned_over).scale_x = -1
        go(last)
        the(second).scale_x = 1.3
        go(0)
        alone(rig)
        assert ops.anim.action_new(name="Act") == FIN
        go(8)
        the(rig).bone_set("B2", angle=.3)
        go(0)
        alone(rig)
        assert ops.anim.action_set(name="") == FIN
        copy = copy_of(outer)
        into(inside(copy, "second"), inside(copy, "plain"))
        assert let_go(how, copy, outer) == ([], ""), (how, last)


# --- And one its own keys turn over, in a rig with an action: with the two keys it had, none that flips it and spins it round to show the same -----
for how in ("break", "delete"):
    for last in (4, 6):
        new()
        rig = bones(0, 0, 0)
        first, second = square("first"), square("second", .6)
        plain, turned_over = group("plain", first), group("turned over", second)
        outer = group("outer", plain, turned_over)
        into(outer, rig)
        the(turned_over).scale_x = -1
        the(second).scale_x = .6
        go(last)
        the(second).scale_x = -1
        go(0)
        alone(rig)
        assert ops.anim.action_new(name="Act") == FIN
        go(10)
        the(rig).bone_set("B2", angle=.3)
        go(0)
        alone(rig)
        assert ops.anim.action_set(name="") == FIN
        copy = copy_of(outer)
        into(inside(copy, "second"), inside(copy, "plain"))
        moved = inside(copy, "second")
        assert let_go(how, copy, outer) == ([], ""), (how, last)
        turns = []
        for frame in range(last + 1):
            go(frame)
            turns.append(the(moved).rotation)
        assert max(turns) - min(turns) < 1e-3, ("spun round", how, last, turns)
        go(0)


# --- Moved about in the copy, in groups on bones, sized unevenly, or beside a drawing of its own: broken alone or its original deleted, the
# same ------------------------------------------------------------------------------------------------------------------------------------
def moved_beside_a_bone(parts, copy_made):
    on_bone(parts["in1"], "B1")
    copy = copy_made()
    into(inside(copy, "b2"), inside(copy, "in1"))


def drawn_in_a_sized_group(parts, copy_made):
    on_bone(parts["in1"], "B2")
    copy = copy_made()
    the(inside(copy, "in1")).scale_x = 1.5
    into(square("drawn", -.3, -.3, .2), inside(copy, "in1"))


def bent_in_a_sized_group(parts, copy_made):
    on_bone(parts["b2"], "B2", "POINTS")
    the(parts["in1"]).scale_x = .6
    copy = copy_made()
    into(inside(copy, "in2"), inside(copy, "in1"))


def moved_twice(parts, copy_made):
    on_bone(parts["in2"], "B2", "POINTS")
    copy = copy_made()
    into(inside(copy, "b1"), inside(copy, "in2"))
    into(inside(copy, "in2"), inside(copy, "in1"))


def two_groups(rigged=True):
    parts = {"rig": bones(.4, .5, -.7)} if rigged else {}
    parts["b1"], parts["b2"] = square("b1"), square("b2", .6)
    parts["in1"], parts["in2"] = group("in1", parts["b1"]), group("in2", parts["b2"])
    parts["outer"] = group("outer", parts["in1"], parts["in2"])
    if rigged:
        into(parts["outer"], parts["rig"])
    return parts


for how in ("break", "delete"):
    for scene in (moved_beside_a_bone, drawn_in_a_sized_group, bent_in_a_sized_group, moved_twice):
        new()
        parts = two_groups()

        def copy_made():
            parts["copy"] = copy_of(parts["outer"])
            return parts["copy"]

        scene(parts, copy_made)
        assert let_go(how, parts["copy"], parts["outer"]) == ([], ""), (how, scene.__name__)

# --- Out of the bone layer, whose action bends them: they can't be keyed in that, which is said, and are on the main timeline all the same
for how in ("break", "delete"):
    new()
    parts = two_groups()
    moved_beside_a_bone(parts, lambda: parts.setdefault("copy", copy_of(parts["outer"])))
    into(parts["copy"])
    alone(parts["rig"])
    assert ops.anim.action_new(name="Act") == FIN
    go(8)
    the(parts["rig"]).bone_set("B1", angle=.9)
    the(parts["b1"]).set_point(1, (.7, -.3))
    the(parts["b2"]).set_point(1, (1.2, -.3))
    go(0)
    alone(parts["rig"])
    assert ops.anim.action_set(name="") == FIN
    off, said = let_go(how, parts["copy"], parts["outer"])
    assert off == [] and "check the other frames" in said, (how, off, said)

# --- Driven: where its driver puts it elsewhere it is said, by its name, and where it doesn't nothing is --------------------------------
for how in ("break", "delete"):
    new()
    leader = square("leader", 3)
    go(10)
    the(leader).rotation = 40
    go(0)
    deep = group("deep", square("b3", -.6, .2))
    outer = group("outer", group("in1", square("b1"), deep))
    driven_by_turn(deep, leader, "position", "r*.02", 0)
    copy = copy_of(outer)
    the(inside(copy, "deep")).rotation = 20
    the(inside(copy, "in1")).rotation = 20
    off, said = let_go(how, copy, outer)
    assert off and '"deep" goes where its driver puts it now' in said and "check the other frames" in said, (how, off, said)
    for turned in (40, 0):
        new()
        leader = square("leader", 3)
        go(10)
        the(leader).rotation = turned
        go(0)
        parts = two_groups()
        on_bone(parts["in2"], "B3", "POINTS")
        copy = copy_of(parts["outer"])
        the(copy).location_x, the(copy).location_y = .4, .2
        driven_by_turn(inside(copy, "in2"), leader, "rotation", "r")
        assert let_go(how, copy, parts["outer"]) == ([], ""), (how, turned)

# --- A plain group ungrouped, or one gone that a drawing in the copy was moved into: what copied it stands still, and nothing is said -----
for what in ("outer", "in1", "moved", "copied again"):
    new()
    parts = two_groups(False)
    copy = copy_of(parts["outer"])
    if what == "moved":
        into(inside(copy, "b1"), inside(copy, "in2"))
    elif what == "copied again":
        into(square("drawn", -.5), inside(copy, "in1"))
        copy_of(copy, "again")
    reopen()
    gone = {"moved": "in2", "copied again": "outer"}.get(what, what)
    left = [d for d in drawings() if what in ("outer", "in1") or not inside_of(d, parts[gone])]
    was, serial = film(left), wm.banner_report()[0]
    alone(parts[gone])
    assert (ops.layer.ungroup() if gone == what else ops.layer.delete()) == FIN
    assert apart(was, film(left)) == [], what
    assert wm.banner_report()[0] == serial or "check the other frames" not in wm.banner_report()[3], (what, wm.banner_report())

# --- Copied and pasted alone, into another project or here once its original is gone: as it showed ----------------------------------------
for change in ("put in the copy", "placed"):
    for where in ("another project", "here"):
        new()
        parts = two_groups(False)
        the(parts["in1"]).location_y = .3
        copy = copy_of(parts["outer"])
        if change == "placed":
            the(inside(copy, "b1")).location_x = .5
        else:
            into(inside(copy, "b1"), copy)
        reopen()
        was = film([inside(copy, "b1")])
        alone(copy)
        assert ops.layer.copy() == FIN
        if where == "another project":
            new()
        else:
            alone(parts["outer"])
            assert ops.layer.delete() == FIN
        there = {layer.id for layer in layers.all()}
        assert ops.layer.paste() == FIN
        pasted = next(d for d in drawings() if d not in there and the(d).name.startswith("b1"))
        now = {key: points for key, points in zip(was, film([pasted]).values(), strict=True)}
        assert apart(was, now) == [], (change, where)

# --- One in a bone layer its original isn't in, which no bones move: pasted alone beside it they don't either -------------------------------
new()
rig = bones(.4, .5, -.7)
parts = two_groups(False)
copy = copy_of(parts["outer"])
into(copy, rig)
into(inside(copy, "b2"), inside(copy, "in1"))
reopen()
was = film([inside(copy, "b1"), inside(copy, "b2")])
alone(copy)
assert ops.layer.copy() == FIN
there = {layer.id for layer in layers.all()}
alone(copy)
assert ops.layer.paste() == FIN
pasted = {the(d).name[:2]: d for d in drawings() if d not in there}
now = film(pasted.values())
assert apart(was, {(f, d): now[f, pasted[the(d).name]] for f, d in was}) == []

# --- A corner eased through keys in its original and through others in the copy, which no one set of keys does: it is keyed more between
# them to show where it did, and nothing is said of that --------------------------------------------------------------------------------
offs = set()
for eased in (True, False):
    for how in ("break", "delete", "push"):
        new()
        if eased:
            ops.anim.keys_interpolation_set(interp="SMOOTH", hold="0", interval="1")
        art = square("art")
        for frame, x in ((4, .5), (10, -.2)):
            go(frame)
            the(art).set_point(0, (x, .1))
        go(0)
        copy = copy_of(art)
        assert ops.layer.reference_set(edit_points="1") == FIN
        for frame, x in ((7, .6), (12, .1)):
            go(frame)
            alone(copy)
            the(copy).set_point(0, (x, -.3))
        reopen()
        was, serial = list(film([copy]).values()), wm.banner_report()[0]
        alone(art if how == "delete" else copy)
        assert {"break": ops.layer.break_reference, "delete": ops.layer.delete,
                "push": lambda: ops.layer.reference_apply(kind="ALL")}[how]() == FIN
        said = wm.banner_report()
        now = list(film([copy]).values())
        off = apart(dict(enumerate_keys(was)), dict(enumerate_keys(now)))
        assert bool(off) == (said[0] != serial and "check the other frames" in said[3]), (eased, how, off, said)
        offs.add((eased, bool(off)))
assert offs == {(True, False), (False, False)}, offs

# --- A corner of a frame-by-frame drawing's copy moved in an action, from its frame 6 on: with the action open it is so on the frames the
# main timeline never plays as well, wherever its own Frame is ---------------------------------------------------------------------------
def in_the_action(rig, layer):
    alone(rig)
    assert ops.anim.action_set(name="Wave", layer=str(rig)) == FIN
    shows = list(film([layer], range(0, 12)).values())
    alone(rig)
    assert ops.anim.action_set(name="") == FIN
    return shows


for plays in (0, 3, 8):
    for how in ("break", "delete", "push"):
        new()
        ops.anim.keys_interpolation_set(interp="STEP", hold="0", interval="1")
        rig = bones(0, 0, 0)
        ops.layer.select_none()
        assert ops.layer.new_fbf_vector() == FIN
        art = layers.active.id
        the(art).add_curve([(0, 0), (.4, 0), (.4, .4), (0, .4)], closed=True, fill=True)
        into(art, rig)
        copy = copy_of(art)
        assert ops.layer.reference_set(edit_points="1") == FIN
        alone(rig)
        assert ops.anim.action_new(name="Wave") == FIN
        go(3)
        alone(art)
        assert ops.fbf.drawing_new(mode="DUPLICATE") == FIN
        go(6)
        alone(copy)
        x, y = the(copy).shown()[0][2][:2]
        the(copy).set_point(2, (x + .3, y))
        go(0)
        alone(rig)
        assert ops.anim.action_set(name="") == FIN
        if plays:
            go(2)
            assert ops.anim.action_play_set(frame=str(plays), name="Wave", layer=str(rig)) == FIN
        go(0)
        was_open, was = in_the_action(rig, copy), list(film([copy]).values())
        assert was_open[5][2] != was_open[6][2]
        alone(art if how == "delete" else copy)
        assert {"break": ops.layer.break_reference, "delete": ops.layer.delete,
                "push": lambda: ops.layer.reference_apply(kind="ALL")}[how]() == FIN
        kept = art if how == "push" else copy
        now_open, now = in_the_action(rig, kept), list(film([kept]).values())
        for before, after in ((was_open, now_open), (was, now)):
            assert apart(dict(enumerate_keys(before)), dict(enumerate_keys(after))) == [], (plays, how)

print("test_copies_let_go_show_the_same: ok")
