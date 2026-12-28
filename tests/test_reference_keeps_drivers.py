"""A live copy whose original is driven goes on so once it is broken, its original deleted, or pasted by itself: turned, coloured, and
bent as strongly by its group's Cage; reading its own where the original read itself, and not in a channel it took over.

Run with:  OpenAnimate --background --python tests/test_reference_keeps_drivers.py
"""
import json
import math
import os
import tempfile
import zipfile

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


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


def drive(layer, path, expression, vars=(), **more):
    v = [{"name": n, "layer": of, "path": p, "component": c} for n, of, p, c in vars]
    assert ops.anim.driver_add(layer=str(layer), path=path, expression=expression, vars=json.dumps(v), **more) == DONE, path


def shown(i, of=lambda l: [round(x, 4) for x in (l.location_x, l.rotation, l.opacity)]):
    out = []
    for frame in (0, 5, 10):
        doc.frame_current = frame
        out.append(of(by_id(i)))
    doc.frame_current = 0
    return out


def bent(l):
    return [tuple(round(v, 3) for v in l.to_document(p[:2])) for p in l.evaluated()[0]]


def fresh():
    global anchor
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current, doc.auto_key = 0, True
    anchor = layers.active.id


def end(way, copy, original):
    """The copy a layer of its own, by way of `way`: its id."""
    only(original if way == "original deleted" else copy)
    if way == "broken":
        assert ops.layer.break_reference() == DONE
    elif way == "original deleted":
        assert ops.layer.delete() == DONE
    else:
        ops.layer.copy()
        assert ops.layer.paste() == DONE
        copy = layers.active.id
    assert not by_id(copy).reference_source
    return copy


# --- Turned by the frame, faded by its own turn; the copy moved by itself, where the original's place is driven too ---
for way in ("broken", "original deleted", "pasted"):
    fresh()
    art = drawing("Art", [(0, 0), (.3, 0), (.3, .4), (0, .4)])
    drive(art, "rotation", "frame*5")
    drive(art, "opacity", "1 - r/100", [("r", art, "rotation", -1)])
    drive(art, "position", "frame/50", component="0")
    doc.frame_current = 0
    only(art)
    assert ops.layer.make_reference() == DONE
    copy = layers.active.id
    by_id(copy).location_x = .7
    was = shown(copy)
    assert was == [[.7, 0, 1], [.7, 25, .75], [.7, 50, .5]], was
    copy = end(way, copy, art)
    assert shown(copy) == was, (way, was, shown(copy))
    if way != "original deleted":
        # Its own turn fades it, not the original's.
        only(art)
        assert ops.anim.driver_remove(layer=str(art), path="rotation") == DONE
        by_id(art).rotation = 0
        assert [r[1:] for r in shown(copy)] == [[0, 1], [25, .75], [50, .5]], shown(copy)

# --- Turned by where the original is, the copy moved by itself: still by that ---
fresh()
art = drawing("Art", [(0, 0), (.3, 0), (.3, .4), (0, .4)])
doc.frame_current = 10
by_id(art).location_x = 1
doc.frame_current = 0
drive(art, "rotation", "x*40", [("x", art, "position", 0)])
only(art)
assert ops.layer.make_reference() == DONE
copy = layers.active.id
by_id(copy).location_x = .7
was = [r[:2] for r in shown(copy)]
assert was[0] == [.7, 0] and was[2] == [.7, 40], was
end("broken", copy, art)
assert [r[:2] for r in shown(copy)] == was, (was, shown(copy))

# --- A group's Cage as strong as the frame says, and the colour of a drawing in it ---
for way in ("broken", "original deleted", "the drawing alone"):
    fresh()
    assert ops.layer.new_group() == DONE
    group = layers.active.id
    art = drawing("Art", [(0, 0), (.3, 0), (.3, .4), (0, .4)], group)
    cage = drawing("Cage", [(-.2, -.2), (.5, -.2), (.5, .6), (-.2, .6)], group)
    only(group)
    assert ops.object.modifier_add(type="CAGE_DEFORM") == DONE
    by_id(group).modifier_set(0, layer="Cage", shape=by_id(cage).shapes[0][0])
    doc.frame_current = 5
    by_id(cage).set_point(2, (.9, 1.1))
    doc.frame_current = 0
    drive(group, "modifiers[0].strength", "frame/10")
    drive(art, "shapes[%d].fill" % by_id(art).shape_ids[0], "frame/10", component="0")
    of = lambda l: (bent(l), round(l.shape_style(0)["fill"][0], 3))
    doc.frame_current = 1
    doc.frame_current = 0
    alone = way == "the drawing alone"
    only(art if alone else group)
    assert ops.layer.make_reference() == DONE
    copy = at = layers.active.id
    if alone:
        assert ops.layer.move_to_group(group="0") == DONE
    else:
        at = next(c.id for c in by_id(copy).children if c.name.startswith("Art"))
    was = shown(at, of)
    assert len({f for _, f in was}) == 3 and was[1][0] != was[2][0] != was[0][0], was
    end("broken" if alone else way, copy, group)
    assert shown(at, of) == was, (way, was, shown(at, of))

# --- What reads a live copy sees it as it is on that frame, not on the one before; one number of a copy driven leaves the other
# following the original, and neither is a change of the copy's own
def spinner():
    """A wheel turning and moving over frames 0 to 10, its live copy, and a dial turning."""
    fresh()
    wheel, dial, follower = (drawing(n, [(x, 0), (x + .4, 0), (x + .4, .4)]) for n, x in (("Wheel", 0), ("Dial", 2), ("Follower", 1)))
    doc.frame_current = 10
    by_id(wheel).rotation, by_id(wheel).location_x, by_id(wheel).location_y = 90, 1, .5
    by_id(dial).rotation = 4
    doc.frame_current = 0
    only(wheel)
    assert ops.layer.make_reference() == DONE
    return wheel, layers.active.id, dial, follower


wheel, copy, dial, follower = spinner()
drive(follower, "position", "r/90", [("r", copy, "rotation", -1)], component="0")
drive(follower, "opacity", "1 - f/2", [("f", follower, "position", 0)])
for f in (0, 2, 8, 5, 10, 0, 8):
    doc.frame_current = f
    turned = by_id(copy).rotation / 90
    assert abs(turned - by_id(wheel).rotation / 90) < 1e-4 and (f == 0) == (turned < .01), (f, turned)
    assert abs(by_id(follower).location_x - turned) < 1e-4, (f, turned, by_id(follower).location_x)
    assert abs(by_id(follower).opacity - (1 - turned / 2)) < 1e-4, (f, "and what reads that", by_id(follower).opacity)

for path, part in (("position", 0), ("position", 1), ("rotation", None)):
    wheel, copy, dial, follower = spinner()
    drive(copy, path, "r", [("r", dial, "rotation", -1)], **({} if part is None else {"component": str(part)}))
    for f in (0, 5, 10, 2, 8, 0):
        doc.frame_current = f
        want = [by_id(wheel).location_x, by_id(wheel).location_y, by_id(wheel).rotation]
        want[2 if part is None else part] = by_id(dial).rotation
        now = [by_id(copy).location_x, by_id(copy).location_y, by_id(copy).rotation]
        assert max(abs(a - b) for a, b in zip(want, now)) < 1e-4, (path, part, f, want, now)
    assert not by_id(copy).reference_overrides()["channels"], (path, part, "nothing of its own")
    # (Nor once something else is edited on a frame.)
    doc.frame_current = 5
    only(dial)
    assert ops.layer.duplicate() == DONE
    assert not by_id(copy).reference_overrides()["channels"], (path, part, "nothing of its own after an edit")
    # (Nor the first thing edited after the file is opened, saved with what it is driven by just moved.)
    by_id(dial).rotation = 8
    with tempfile.TemporaryDirectory() as folder:
        file = os.path.join(folder, "dial.oanim")
        assert ops.wm.save_as_mainfile(filepath=file) == DONE and ops.wm.open_mainfile(filepath=file, confirmed="1") == DONE
    only(follower)
    assert ops.layer.duplicate() == DONE
    assert not by_id(copy).reference_overrides()["channels"], (path, part, "nothing of its own once opened")
    # (Nor as its driver is given another expression.)
    assert ops.anim.driver_set(layer=str(copy), path=path, expression="r*3", **({} if part is None else {"component": str(part)})) == DONE
    only(follower)
    assert ops.layer.duplicate() == DONE
    assert not by_id(copy).reference_overrides()["channels"], (path, part, "nothing of its own as its driver changes")

# --- A group with a hidden layer in it: hidden in its live copy too, whose own eye is its own
fresh()
a, b = drawing("A", [(0, 0), (1, 0), (1, 1)]), drawing("B", [(0, 0), (1, 0), (0, 1)])
only(a)
by_id(b).selected = True
assert ops.layer.group() == DONE
group = layers.active.id
by_id(b).visible = False
only(group)
assert ops.layer.make_reference() == DONE
eyes = {c.name.split(" ")[0].split(".")[0]: c.visible for c in layers.active.children}
assert layers.active.visible and eyes == {"A": True, "B": False}, eyes

# --- A copy's number 2-Way Linked with another layer's: broken, or its original deleted, it goes on by that layer's keys, which
# stay as they were; the number beside it that isn't linked goes on as the original's
def linked_copy(path, part, keyed):
    fresh()
    wheel, dial = (drawing(n, [(x, 0), (x + .4, 0), (x + .4, .4)]) for n, x in (("Wheel", 0), ("Dial", 2)))
    doc.frame_current = 10
    by_id(wheel).rotation, by_id(wheel).location_x, by_id(wheel).location_y = 40, 1, .5
    if keyed:
        by_id(dial).rotation, by_id(dial).location_x, by_id(dial).location_y = 10, .3, .2
    doc.frame_current = 0
    only(wheel)
    assert ops.layer.make_reference() == DONE
    copy, at = layers.active.id, {} if part is None else {"component": str(part)}
    drive(copy, path, "var", [("var", dial, path, -1 if part is None else part)], **at)
    assert ops.anim.driver_two_way(layer=str(copy), path=path, **at) == DONE
    return wheel, copy, dial


for path, part in (("rotation", None), ("position", 0)):
    for keyed in (True, False):
        for way, frame in (("broken", 0), ("broken", 5), ("original deleted", 0)):
            wheel, copy, dial = linked_copy(path, part, keyed)
            keys = lambda: [(k["frame"], k["value"]) for k in by_id(dial).keyframes(path)]
            both = lambda: [shown(i, lambda l: [round(v, 4) for v in (l.location_x, l.location_y, l.rotation)]) for i in (copy, dial)]
            was, had = both(), keys()
            assert was[0][2][2 if part is None else 0] == was[1][2][2 if part is None else 0] and was[0][2][1] == .5, was
            doc.frame_current = frame
            end(way, copy, wheel)
            assert both() == was and keys() == had, (path, keyed, way, frame, was, both(), had, keys())

# (Moved aside from an original that hangs from a bone, it is keyed to stay where it shows: not in what is linked.)
fresh()
assert ops.layer.new_bone() == DONE
rig = layers.active.id
assert ops.armature.bone_add(name="B", head_x="0", head_y="0", tail_x="0.5", tail_y="0", parent="") == DONE
ops.armature.select_none()
wheel, dial = (drawing(n, [(x, 0), (x + .4, 0), (x + .4, .4)], rig) for n, x in (("Wheel", 0), ("Dial", 2)))
only(wheel)
assert ops.layer.parent_bone_set(bone="B") == DONE
assert ops.layer.make_reference() == DONE
copy = layers.active.id
by_id(copy).location_x, by_id(copy).location_y = .6, .3
doc.frame_current = 10
only(rig)
by_id(rig).bone_set("B", angle=1.)
by_id(dial).rotation = 20
doc.frame_current = 0
drive(copy, "rotation", "var", [("var", dial, "rotation", -1)])
assert ops.anim.driver_two_way(layer=str(copy), path="rotation") == DONE
keys = lambda: [(k["frame"], k["value"]) for k in by_id(dial).keyframes("rotation")]
both = lambda: [shown(i, lambda l: [round(v, 3) for p in l.shown()[0] for v in p]) for i in (copy, dial)]
was, had = both(), keys()
only(copy)
assert ops.layer.break_reference() == DONE
apart = max(abs(a - b) for x, y in zip(was, both()) for f, g in zip(x, y) for a, b in zip(f, g))
assert keys() == had and len(had) == 2 and apart < .003, (had, keys(), apart)

# --- A copy's driver that can't be worked out any more (what it read deleted, a mistake typed) lets go of its number: the copy
# follows its original in it again, on every frame, with nothing of its own; and is driven again once it can be
for how in ("deleted", "mistyped"):
    for path, part in (("position", 0), ("rotation", None)):
        wheel, copy, dial, follower = spinner()
        at = {} if part is None else {"component": str(part)}
        drive(copy, path, "r", [("r", dial, "rotation", -1)], **at)
        doc.frame_current = 10
        if how == "deleted":
            only(dial)
            assert ops.layer.delete() == DONE
        else:
            drive(copy, path, "r+*", [("r", dial, "rotation", -1)], **at)
        place = lambda i: [by_id(i).location_x, by_id(i).location_y, by_id(i).rotation]
        for f in (10, 0, 2, 5, 10, 0):
            doc.frame_current = f
            assert max(abs(a - b) for a, b in zip(place(copy), place(wheel))) < 1e-4, (how, path, f, place(wheel), place(copy))
        assert not by_id(copy).reference_overrides()["channels"], (how, path)
        doc.frame_current = 10
        assert ops.ed.undo() == DONE
        doc.frame_current = 5
        assert abs((by_id(copy).rotation if part is None else by_id(copy).location_x) - by_id(dial).rotation) < 1e-4, (how, path)

# --- Drivers reading through several live copies in a row: right on the frame gone to, however many there are, in any order made
def copied(i):
    only(i)
    assert ops.layer.make_reference() == DONE
    return layers.active.id


for forward in (True, False):
    wheel, copy, dial, follower = spinner()
    chain = [drawing("Link %d" % n, [(n, 1), (n + .4, 1), (n + .4, 1.4)]) for n in range(4)]
    copies = [copied(i) for i in chain]
    links = [(chain[0], copy, "rotation", -1, "r/90")]
    links += [(chain[n], copies[n - 1], "position", 0, "r*2") for n in range(1, 4)]
    links.append((follower, copies[3], "position", 0, "r"))
    for target, source, path, part, expression in links if forward else reversed(links):
        drive(target, "position", expression, [("r", source, path, part)], component="0")
    for f in (0, 2, 10, 5, 8, 0, 10):
        doc.frame_current = f
        turned = by_id(wheel).rotation / 90
        now = [by_id(i).location_x for i in chain + [follower]]
        want = [turned, turned * 2, turned * 4, turned * 8, turned * 8]
        assert (f == 0) == (turned < .01) and max(abs(a - b) for a, b in zip(now, want)) < 1e-3, (forward, f, want, now)

# --- And in a circle, where there is no answer: the frame is shown all the same
wheel, copy, dial, follower = spinner()
other = copied(follower)
for target, source in ((follower, copy), (wheel, other)):
    drive(target, "position", "r + 1", [("r", source, "position", 0)], component="0")
for f in (0, 5, 10, 0):
    doc.frame_current = f
    assert math.isfinite(by_id(wheel).location_x), f

# --- A guide in a group (Show in Renders off), what is drawn in front of or behind another, and what drives an eye or Show in Renders:
# so in its live copy, which names its own layers
path = os.path.join(tempfile.mkdtemp(prefix="oanim_drivers_"), "scene.oanim")
for driven in (None, "visible", "props.render_visible"):
    fresh()
    base, shade, dot, inner, away = (drawing(n, [(0, 0), (1, 0), (1, 1)]) for n in ("Base", "Shade", "Dot", "Inner", "Away"))
    only(dot)
    by_id(inner).selected = True
    assert ops.layer.group() == DONE
    pack = layers.active.id
    by_id(pack).name = "Pack"
    only(pack)
    by_id(base).selected = by_id(shade).selected = True
    assert ops.layer.group() == DONE
    group = layers.active.id
    by_id(shade).render_visible = by_id(inner).render_visible = False
    for layer, frame, mode, target in ((base, 0, "FRONT", shade), (base, 5, "BEHIND", dot), (inner, 0, "BEHIND", away),
                                       (shade, 5, "FRONT", pack)):
        doc.frame_current = frame
        only(layer)
        assert ops.layer.draw_order_set(mode=mode, target=by_id(target).name) == DONE
    doc.frame_current = 0
    if driven:
        drive(base, driven, "1 if d < 1 else 0", [("d", dot, "position", 0)])
        doc.frame_current = 8
        by_id(dot).location_x = 2
        doc.frame_current = 0

    def look(top):
        """The layers of a group by name: seen and rendered or not on some frames, and what each is drawn in front of (+) or
        behind (-), at rest and by its keys."""
        doc.frame_current = 0
        assert ops.wm.save_copy(filepath=path) == DONE
        saved = {}

        def walk(layer, inside):
            for child in layer.get("children", ()):
                saved[child["id"]] = child if inside or layer["id"] == top else None
                walk(child, inside or layer["id"] == top)
        walk({"id": 0, "children": json.loads(zipfile.ZipFile(path).read("document.json"))["document"]["layers"]}, False)
        within = {i: l["name"].split(" ")[0].split(".")[0] for i, l in saved.items() if l}
        rule = lambda v: ("-" if v < 0 else "+") + within.get(abs(v), "outside %d" % abs(v)) if v else ""
        out = {name: [rule(saved[i].get("draw_order", 0)), [(k["frame"], rule(k["value"])) for k in saved[i].get("draw_order_keys", ())]]
               for i, name in within.items()}
        for doc.frame_current in (0, 4, 5, 8):
            for i, name in within.items():
                out[name].append((by_id(i).visible, by_id(i).render_visible, by_id(i).draw_order[0]))
        doc.frame_current = 0
        return out

    was = look(group)
    assert was["Base"][1] == [(0, "+Shade"), (5, "-Dot")] and was["Inner"][0] == "-outside %d" % away, was
    assert not was["Shade"][2][1] and (not driven or was["Base"][2][:2] != was["Base"][5][:2]), was
    for frame in (0, 8):
        doc.frame_current = frame
        only(group)
        assert ops.layer.make_reference() == DONE
        copy = layers.active.id
        assert look(copy) == was, (driven, frame, was, look(copy))
        # Its own from then on.
        by_id(copy).children[0].render_visible = not by_id(copy).children[0].render_visible
        assert look(group) == was, (driven, frame)
        doc.frame_current = 0
        only(copy)
        assert ops.layer.delete() == DONE

# A copy's own Opacity, Rotation or Location pushed onto an original where a driver sets that is gone, the driver winning: said, for
# Opacity as for the others. With no driver there it is the original's then, and nothing is said.
wm = oanim.wm
for path, component, own, value in (("opacity", None, "opacity", .5), ("rotation", None, "rotation", 45.0),
                                    ("position", "0", "location_x", .7), ("opacity", "none", "opacity", .5)):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current, doc.auto_key = 0, True
    ops.layer.select_none()
    assert ops.layer.new() == DONE
    of = layers.active.id
    by_id(of).add_curve([(0, 0), (.4, 0), (.4, .4), (0, .4)], closed=True, fill=True)
    if component != "none":
        assert ops.anim.driver_add(layer=str(of), path=path, expression="1 - frame * .02",
                                   **({"component": component} if component else {})) == DONE
    only(of)
    assert ops.layer.make_reference() == DONE
    copy = layers.active.id
    setattr(by_id(copy), own, value)
    only(copy)
    serial = wm.banner_report()[0]
    assert ops.layer.reference_apply(kind="ALL") == DONE
    said = wm.banner_report()
    said = said[3] if said[0] != serial else ""
    shows = [getattr(by_id(i), own) for i in (of, copy)]
    if component == "none":
        assert all(abs(v - value) < 1e-5 for v in shows) and "check the other frames" not in said, (shows, said)
    else:
        assert all(abs(v - 1) < 1e-5 for v in shows) and "doesn't show just as it did" in said, (path, shows, said)

print("reference keeps drivers: ok")
