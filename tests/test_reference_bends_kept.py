"""Live copies and the shapes that bend them. In one: bent as its original is, where that ignores its group's deforms, follows the
shape itself, or stands on no bone while the shape does. Broken or its original deleted: a drawing that wasn't bent (Match Original
off, made in the copy) still isn't, one with a Cage of its own takes the copied cage, and one broken by itself goes on bending; what
can't go on so (keyed aside from the shape, the shape deleted too, shapes that bend each other) is said.

Run with:  OpenAnimate --background --python tests/test_reference_bends_kept.py
"""
import math

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
FRAMES = (0, 5, 10)


def by_id(i):
    return next(l for l in layers.all() if l.id == i)


def only(i):
    ops.layer.select_none()
    layers.active = by_id(i)
    by_id(i).selected = True


def drawing(name, points, group=None):
    only(anchor)
    assert ops.layer.new() == DONE
    layer, made = layers.active, layers.active.id
    layer.name = name
    layer.add_curve(points, closed=True, fill=True)
    if group:
        only(made)
        assert ops.layer.move_to_group(group=str(group)) == DONE
    return made


def cage_on(layer, cage):
    only(layer)
    assert ops.object.modifier_add(type="CAGE_DEFORM") == DONE
    c = by_id(cage)
    by_id(layer).modifier_set(len(by_id(layer).modifiers) - 1, layer=c.name, shape=c.shapes[0][0])


def settle():
    doc.frame_current = 1
    doc.frame_current = 0


def scene(on="group", inside=True, rigged=False, bone=False):
    """A drawing and a cage bent on frame 10, the cage on their group or on the drawing: the group, drawing and cage."""
    global anchor
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current, doc.auto_key = 0, True
    anchor = layers.active.id
    assert (ops.layer.new_bone() if rigged else ops.layer.new_group()) == DONE
    group = layers.active.id
    by_id(group).name = "G"
    if bone:
        for name, x in (("B1", -.6), ("B2", 0)):
            assert ops.armature.bone_add(name=name, head_x=str(x), head_y="0", tail_x=str(x + .6), tail_y="0", parent="") == DONE
    art = drawing("Art", [(0, 0), (.3, 0), (.3, .4), (0, .4)], group)
    cage = drawing("Cage", [(-.2, -.2), (.5, -.2), (.5, .6), (-.2, .6)], group if inside else None)
    cage_on(group if on == "group" else art, cage)
    if bone:
        only(cage)
        assert ops.layer.parent_bone_set(bone="B2") == DONE
    doc.frame_current = 10
    by_id(cage).set_point(2, (.9, 1.1))
    by_id(cage).set_point(1, (.8, -.4))
    if bone:
        by_id(group).bone_set("B2", angle=.6)
    settle()
    return group, art, cage


def copied(of, out=False):
    only(of)
    assert ops.layer.make_reference() == DONE
    made = layers.active.id
    if out:
        assert ops.layer.move_to_group(group="0") == DONE
    settle()
    return made


def inside_of(top, name):
    return next(l.id for l in layers.all() if l.name.startswith(name) and l.parent and l.parent.id == top)


def shown(drawn):
    out = []
    for frame in FRAMES:
        doc.frame_current = frame
        l = by_id(drawn)
        out.append([tuple(l.to_document(p[:2])) for p in l.evaluated()[0]])
    doc.frame_current = 0
    return out


def off(a, b):
    assert [len(f) for f in a] == [len(f) for f in b], (a, b)
    return max(math.dist(p, q) for f, g in zip(a, b) for p, q in zip(f, g))


def bends(drawn):
    a = shown(drawn)
    return max(math.dist(p, q) for p, q in zip(a[0], a[-1])) > .1


def broken(i):
    global before
    only(i)
    before = oanim.wm.banner_report()[0]
    assert ops.layer.break_reference() == DONE


def said():
    """What the last break or deletion said."""
    report = oanim.wm.banner_report()
    return report[3] if report[0] != before else ""


# --- A copied group shows its drawings bent as the original's are ---
for how in ("ignores", "follows", "on no bone"):
    group, art, cage = scene(rigged=how == "on no bone", bone=how == "on no bone")
    if how == "ignores":
        by_id(art).ignore_group_deforms = True
        settle()
    elif how == "follows":
        only(art)
        assert ops.object.modifier_add(type="FOLLOW_DEFORM") == DONE
        by_id(art).modifier_set(0, layer="Cage", shape=by_id(cage).shapes[0][0])
        settle()
    was = shown(art)
    copy = copied(group) if how != "on no bone" else copied(art)
    in_copy = inside_of(copy, "Art") if how != "on no bone" else copy
    assert off(was, shown(in_copy)) < 1e-3, (how, off(was, shown(in_copy)))
    broken(copy)
    assert off(was, shown(in_copy)) < 1e-3, (how, "broken", off(was, shown(in_copy)))

# --- What the copied group didn't bend it doesn't once broken: Match Original off, and a drawing made in it ---
for how in ("Match Original off", "made in it", "another drawing's copy"):
    group, art, cage = scene()
    other = drawing("Other", [(0, 0), (.3, 0), (.3, .4), (0, .4)])
    copy = copied(group)
    by_id(copy).location_x = .5
    if how == "Match Original off":
        at = inside_of(copy, "Art")
        only(at)
        assert ops.layer.reference_set(match_original="0") == DONE
    elif how == "made in it":
        at = drawing("Own", [(0, 0), (.3, 0), (.3, .4), (0, .4)], copy)
    else:
        only(other)
        assert ops.layer.make_reference() == DONE
        at = layers.active.id
        assert ops.layer.move_to_group(group=str(copy)) == DONE
    settle()
    was = shown(at)
    assert not bends(at), how
    broken(copy)
    assert off(was, shown(at)) < 1e-3, (how, off(was, shown(at)))
    if how != "Match Original off":
        assert bends(inside_of(copy, "Art")), how

# --- One drawing of a copied group broken by itself, then the group ---
group, art, cage = scene()
copy = copied(group)
at = inside_of(copy, "Art")
was = shown(at)
broken(at)
assert off(was, shown(at)) < 1e-3 and bends(at), off(was, shown(at))
broken(copy)
assert off(was, shown(at)) < 1e-3, ("then its group", off(was, shown(at)))

# --- The Cage is the drawing's own: a copied group's goes by the cage copied with it ---
for how in ("original deleted", "moved aside"):
    group, art, cage = scene(on="drawing")
    copy = copied(group)
    if how == "moved aside":
        by_id(copy).location_x = 1.5
        settle()
    at = inside_of(copy, "Art")
    was = shown(at)
    if how == "original deleted":
        only(group)
        assert ops.layer.delete() == DONE
    else:
        broken(copy)
    assert off(was, shown(at)) < 1e-3 and bends(at), (how, off(was, shown(at)))

# --- The drawing alone, moved aside from the cage it is bent by, now or by its keys: not bent by it from there, and it says so ---
for on in ("group", "drawing"):
    for frame in (0, 10):
        group, art, cage = scene(on=on, inside=False)
        copy = copied(art, out=True)
        doc.frame_current = frame
        by_id(copy).location_x = .7
        doc.frame_current = 0
        broken(copy)
        assert "isn't bent" in said() and "stays where" in said(), (on, frame, said())
        now = shown(copy)
        still = [(x - now[0][0][0], y - now[0][0][1]) for x, y in now[0]]
        assert max(math.dist(p, (x - f[0][0], y - f[0][1])) for f in now for p, (x, y) in zip(still, f)) < 1e-3, (on, frame)

# --- The shape goes with the original ---
group, art, cage = scene()
copy = copied(art, out=True)
only(group)
before = oanim.wm.banner_report()[0]
assert ops.layer.delete() == DONE
assert "isn't bent" in said() and "goes with" in said(), said()
assert len(by_id(copy).modifiers) == 0

# --- Two shapes that bend each other: said; one, or two outside the group: nothing to say, and the same ---
for how in ("one", "two outside", "two inside"):
    group, art, cage = scene(inside=how != "two outside")
    if how != "one":
        second = drawing("Second", [(-.3, -.3), (.6, -.3), (.6, .7), (-.3, .7)], group if how == "two inside" else None)
        cage_on(group, second)
        doc.frame_current = 10
        by_id(second).set_point(0, (-.6, -.5))
        settle()
    copy = copied(art, out=True)
    was = shown(copy)
    broken(copy)
    if how == "two inside":
        assert "may bend otherwise" in said(), said()
    else:
        assert "bend" not in said() and off(was, shown(copy)) < 1e-3, (how, said(), off(was, shown(copy)))

# --- Copied without its original, aside from the cage: said as it is copied, not hidden by "Copied" ---
group, art, cage = scene(inside=False)
copy = copied(art, out=True)
by_id(copy).location_x = .7
only(copy)
assert ops.layer.copy() == DONE
assert "isn't bent" in said(), said()
only(art)
assert ops.layer.copy() == DONE
assert "Copied" in said(), said()

print("reference bends kept: ok")
