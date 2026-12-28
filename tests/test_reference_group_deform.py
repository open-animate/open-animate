"""A live copy goes on being bent by the deforms of the groups its original is in once it stops being one: of the group copied, its cage
copied with it (moved aside too) or left outside, of a bone layer, and of the group a drawing copied by itself is in. By Break Reference,
its original deleted, or pasted on its own.

Run with:  OpenAnimate --background --python tests/test_reference_group_deform.py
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


def fresh():
    global anchor
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current, doc.auto_key = 0, True
    anchor = layers.active.id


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


def scene(cage_inside=True, rigged=False):
    fresh()
    assert (ops.layer.new_bone() if rigged else ops.layer.new_group()) == DONE
    group = layers.active.id
    by_id(group).name = "G"
    art = drawing("Art", [(0, 0), (.3, 0), (.3, .4), (0, .4)], group)
    cage = drawing("Cage", [(-.2, -.2), (.5, -.2), (.5, .6), (-.2, .6)], group if cage_inside else None)
    only(group)
    assert ops.object.modifier_add(type="CAGE_DEFORM") == DONE
    c = by_id(cage)
    by_id(group).modifier_set(0, layer=c.name, shape=c.shapes[0][0])
    doc.frame_current = 10
    by_id(cage).set_point(2, (.9, 1.1))
    by_id(cage).set_point(1, (.8, -.4))
    doc.frame_current = 0
    return group, art


def art_in(top):
    inside = [by_id(top)]
    for l in inside:
        inside += list(l.children) if l.type != "VECTOR" else []
    return next(l.id for l in inside if l.name.startswith("Art"))


def shown(top):
    out = []
    for frame in FRAMES:
        doc.frame_current = frame
        l = by_id(art_in(top))
        out.append([tuple(l.to_document(p[:2])) for p in l.evaluated()[0]])
    doc.frame_current = 0
    return out


for what, inside, rigged, aside, alone in (
        ("group", True, False, False, False), ("group aside", True, False, True, False), ("cage outside", False, False, False, False),
        ("bone layer", True, True, False, False), ("drawing", True, False, False, True)):
    for way in ("broken", "original deleted", "pasted"):
        if way == "pasted" and not (inside and not alone):
            continue  # (its cage stays behind)
        if way == "original deleted" and alone:
            continue  # (the same)
        group, art = scene(inside, rigged)
        of = art if alone else group
        only(of)
        assert ops.layer.make_reference() == DONE
        copy = layers.active.id
        if alone:
            only(copy)
            assert ops.layer.move_to_group(group="0") == DONE
            assert by_id(copy).parent is None
        if aside:
            by_id(copy).location_x = .7
            by_id(copy).rotation = 30
        doc.frame_current = 1
        doc.frame_current = 0
        was = shown(copy)
        assert max(math.dist(a, b) for a, b in zip(was[0], was[-1])) > .1, (what, "it bends")
        if not alone:
            # It shows the original's bend, from where it is itself.
            turn = math.radians(30 if aside else 0)
            want = [(x * math.cos(turn) - y * math.sin(turn) + (.7 if aside else 0), x * math.sin(turn) + y * math.cos(turn))
                    for x, y in shown(group)[-1]]
            assert max(map(math.dist, want, was[-1])) < 1e-3, (what, "as the original bends", want, was[-1])
        only(of if way == "original deleted" else copy)
        if way == "broken":
            assert ops.layer.break_reference() == DONE
        elif way == "original deleted":
            assert ops.layer.delete() == DONE
        else:
            ops.layer.copy()
            fresh()
            assert ops.layer.paste() == DONE
            copy = layers.active.id
        now = shown(copy)
        assert [len(f) for f in was] == [len(f) for f in now], (what, way)
        off = max(math.dist(a, b) for f, g in zip(was, now) for a, b in zip(f, g))
        assert off < 1e-3, (what, way, off)

# --- Moved aside, its original's cage left behind: broken, it isn't bent, and says so ---
group, art = scene(cage_inside=False)
only(group)
assert ops.layer.make_reference() == DONE
copy = layers.active.id
by_id(copy).location_x = .7
doc.frame_current = 1
doc.frame_current = 0
only(copy)
assert ops.layer.break_reference() == DONE
assert "isn't bent" in oanim.wm.banner_report()[3], oanim.wm.banner_report()
assert len(by_id(copy).modifiers) == 0

print("reference group deform: ok")
