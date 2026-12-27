"""Links let go of, and made again: Unlink on a 2-Way Linked field keeps its motion in every timeline, each key playing as it
did, and so does linking that keeps the driven side's keys; linking leaves one side's motion in every timeline; Unlink on a linked switch keeps the drawing held where it has
none of the name picked, in every timeline; a linked drawing renamed first thing after opening is renamed in its partners;
and Auto-link by Name links bones again whose swap was to a drawing deleted since.

Run with:  OpenAnimate --background --python tests/test_links_let_go.py
"""

import json
import pathlib
import tempfile
import zipfile

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_links_"))


def new():
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    doc.frame_current = 0


def goto(frame):
    doc.frame_current = frame


def bone(layer, name):
    return next(b for b in layer.bones if b["name"] == name)


def by(identity):
    return next(l for l in layers.all() if l.id == identity)


def timeline(name, rig):
    layers.active = rig
    goto(0)
    assert ops.anim.action_set(name=name, layer=str(rig.id)) == FIN or name == oanim.data.document.action


# --- Unlink: the driven bone's motion in the main timeline and in an action, whichever is open
for opened in ("", "Wave"):
    new()
    ops.layer.new_bone()
    rig = layers.active
    for i, name in enumerate(("Left", "Right", "Other")):
        assert ops.armature.bone_add(name=name, head_x=str(i), head_y="0", tail_x=str(i), tail_y="1", parent="") == FIN
    rest = bone(rig, "Left")["angle"]
    goto(10)
    rig.bone_set("Left", angle=rest + .5)
    goto(0)
    rig.select_bone("Other")
    assert ops.anim.action_new(name="Wave") == FIN
    goto(10)
    rig.bone_set("Left", angle=rest - .7)
    timeline("", rig)
    link = dict(layer=str(rig.id), path='bones["Right"].angle')
    assert ops.anim.driver_add(vars=json.dumps([{"name": "v", "layer": rig.id, "path": 'bones["Left"].angle', "component": -1}]),
                               expression="v", **link) == FIN
    assert ops.anim.driver_two_way(**link) == FIN

    def turns():
        out = {}
        for name in ("", "Wave"):
            timeline(name, rig)
            for frame in (4, 10, 20):
                goto(frame)
                out[name, frame] = bone(rig, "Right")["angle"] - rest
        timeline("", rig)
        return out

    was = turns()
    assert abs(was["", 10] - .5) < 1e-4 and abs(was["Wave", 10] + .7) < 1e-4, was
    timeline(opened, rig)
    assert ops.anim.driver_unlink(**link) == FIN
    now = turns()
    assert all(abs(now[k] - was[k]) < 1e-4 for k in was), (opened, was, now)
    timeline("", rig)
    assert ops.wm.save_as_mainfile(filepath=str(folder / "unlinked.oanim")) == FIN
    assert ops.wm.open_mainfile(filepath=str(folder / "unlinked.oanim"), confirmed="1") == FIN
    rig = layers.active
    now = turns()
    assert all(abs(now[k] - was[k]) < 1e-4 for k in was), ("reopened", opened, was, now)

# --- And each key goes on playing as it did, linked keeping the driven side's keys too; one number of two as well
for interp in ("SMOOTH", "EASE_IN", "STEP"):
    for how in ("unlink", "keep"):
        for path, component in (("rotation", -1), ("location", 1)):
            new()
            made = {}
            for name in ("Dial", "Head"):
                ops.layer.new()
                layers.active.name = name
                made[name] = layers.active
            head, dial = made["Head"], made["Dial"]
            on = dial if how == "unlink" else head
            goto(10)
            if path == "rotation":
                on.rotation = 40.0
            else:
                on.location_y = 4.0
            goto(0)
            real = "position" if path == "location" else path
            for frame in (0, 10):
                on.keyframe_set(real, frame, interp=interp)
            goto(3)
            goto(0)

            def values():
                out = []
                for frame in (2, 5, 8, 14):
                    goto(frame)
                    out.append(head.rotation if path == "rotation" else head.location_y)
                goto(0)
                return out

            link = dict(layer=str(head.id), path=real, component=str(component))
            variables = json.dumps([{"name": "v", "layer": dial.id, "path": real, "component": component}])
            was = values()
            assert ops.anim.driver_add(vars=variables, expression="v", **link) == FIN
            assert ops.anim.driver_two_way(**link, **({"keep": "TARGET"} if how == "keep" else {})) == FIN
            if how == "unlink":
                was = values()
                assert ops.anim.driver_unlink(**link) == FIN
            now = values()
            assert abs(was[-1]) > 1 and all(abs(a - b) < 1e-3 for a, b in zip(was, now)), (interp, how, path, was, now)


# --- Linking: in the timelines not open one side's motion plays, the one's read from where it has keys, never the two mixed;
# and what an older file still has on the driven side there stays unplayed
def keys_file(path, change=None):
    with zipfile.ZipFile(path) as z:
        files = {n: z.read(n) for n in z.namelist()}
    data = json.loads(files["document.json"])
    if change:
        change(data)
        files["document.json"] = json.dumps(data).encode()
        with zipfile.ZipFile(path, "w") as z:
            for n, content in files.items():
                z.writestr(n, content)
    return data


def bones_in(data):
    found = {}

    def look(node):
        if isinstance(node, dict):
            if node.get("name") in ("Left", "Right") and "bones" not in node:
                found[node["name"]] = node
            for value in node.values():
                look(value)
        elif isinstance(node, list):
            for value in node:
                look(value)

    look(data)
    return found


for opened in ("", "Wave"):
    for keep in ("SOURCE", "TARGET"):
        for only_right in (False, True):
            new()
            ops.layer.new_bone()
            rig = layers.active
            for i, name in enumerate(("Left", "Right", "Other")):
                assert ops.armature.bone_add(name=name, head_x=str(i), head_y="0", tail_x=str(i), tail_y="1", parent="") == FIN
            rest = bone(rig, "Left")["angle"]
            goto(20)
            rig.bone_set("Left", angle=rest - .5)
            goto(10)
            rig.bone_set("Right", angle=rest + .4)
            goto(0)
            rig.select_bone("Other")
            assert ops.anim.action_new(name="Wave") == FIN
            if not only_right:
                goto(5)
                rig.bone_set("Left", angle=rest + .2)
            goto(10)
            rig.bone_set("Right", angle=rest + .7)
            timeline("", rig)

            def played():
                out = {}
                for name in ("", "Wave"):
                    timeline(name, rig)
                    for side in ("Left", "Right"):
                        out[name, side] = []
                        for frame in (5, 10, 15, 20):
                            goto(frame)
                            out[name, side].append(round(bone(rig, side)["angle"] - rest, 3))
                timeline("", rig)
                return out

            was = played()
            before = str(folder / "before.oanim")
            assert ops.wm.save_copy(filepath=before) == FIN
            timeline(opened, rig)
            link = dict(layer=str(rig.id), path='bones["Right"].angle')
            assert ops.anim.driver_add(vars=json.dumps([{"name": "v", "layer": rig.id, "path": 'bones["Left"].angle',
                                                         "component": -1}]), expression="v", **link) == FIN
            assert ops.anim.driver_two_way(on="1", keep=keep, **link) == FIN
            timeline("", rig)
            now = played()
            case = (opened, keep, only_right)
            other = "" if opened else "Wave"
            side = "Right" if only_right and other else "Left"
            assert now[other, "Left"] == now[other, "Right"] == was[other, side], (case, other, was, now)
            if not (only_right and opened and keep == "SOURCE"):
                side = "Left" if keep == "SOURCE" else "Right"
                assert now[opened, "Left"] == now[opened, "Right"] == was[opened, side], (case, opened, was, now)
            if opened or keep == "TARGET" or only_right:
                continue
            # As saved before the two were told apart: the driven side's keys still there, in the action.
            linked, old = str(folder / "linked.oanim"), bones_in(keys_file(before))
            assert ops.wm.save_copy(filepath=linked) == FIN
            # (They go as the two are linked: nothing plays them, and nothing would show they are there.)
            assert any("Wave" in json.dumps(v) for k, v in old["Right"].items() if "angle" in k and k.endswith("_actions"))
            now_saved = bones_in(keys_file(linked))["Right"]
            assert not any("Wave" in json.dumps(v) for k, v in now_saved.items() if "angle" in k and k.endswith("_actions")), now_saved

            def leave(data):
                right = bones_in(data)["Right"]
                name = next(k for k in old["Right"] if "angle" in k and k.endswith("_actions"))
                right[name] = old["Right"][name]

            keys_file(linked, leave)
            assert ops.wm.open_mainfile(filepath=linked, confirmed="1") == FIN
            rig = layers.active
            again = played()
            assert again == now, ("an older file", now, again)

# --- One number of two linked, its own keys from before the link: they never come back, the other number's stay
for angle_keys, y_keys, keep in ((0, 0, "SOURCE"), (0, 1, "SOURCE"), (1, 0, "SOURCE"), (1, 0, "TARGET")):
    new()
    made = []
    for name in ("Dial", "Head"):
        ops.layer.new()
        layers.active.name = name
        made.append(layers.active)
    dial, head = made
    for frame, x in ((5, 40.0), (12, -30.0)):
        goto(frame)
        head.location_x = x
    if y_keys:
        goto(8)
        head.location_y = 6.0
    if angle_keys:
        for frame, turn in ((8, 60.0), (15, -50.0)):
            goto(frame)
            dial.rotation = turn
    goto(0)

    def places():
        out = []
        for frame in (0, 3, 5, 8, 10, 12, 15, 20):
            goto(frame)
            out.append((head.location_x, head.location_y, dial.rotation))
        goto(0)
        return out

    link = dict(layer=str(head.id), path="position", component="0")
    variables = json.dumps([{"name": "v", "layer": dial.id, "path": "rotation", "component": -1}])
    assert ops.anim.driver_add(vars=variables, expression="v", **link) == FIN
    assert ops.anim.driver_two_way(on="1", keep=keep, **link) == FIN
    linked = places()
    assert any(abs(p[0]) > 1 for p in linked) == bool(angle_keys), (angle_keys, y_keys, keep, linked)
    assert ops.anim.driver_unlink(**link) == FIN
    # (Y's curve leans on the X keys in the one channel with it: it is told by its own key.)
    now = places()
    apart = max(max(abs(p[0] - q[0]), abs(p[2] - q[2])) for p, q in zip(linked, now))
    assert apart < 1e-3 and abs(now[3][1] - linked[3][1]) < 1e-3, (angle_keys, y_keys, keep, apart, linked, now)

# --- A bone whose own action turns it isn't linked to another: the action's keys would be the other's, going round
for opened in ("", "tail"):
    new()
    ops.layer.new_bone()
    rig = layers.active
    rig.name = "Rig"
    ops.armature.bone_add(name="body", head_x="0", head_y="0", tail_x="0", tail_y="1")
    ops.armature.bone_add(name="tail", head_x="0", head_y="1", tail_x="0", tail_y="2")
    ops.anim.action_new(name="tail")
    goto(10)
    rig.bone_set("tail", angle=0.9)
    goto(0)
    if not opened:
        ops.anim.action_set(name="")
    link = dict(layer=str(rig.id), path='bones["tail"].angle')
    variables = json.dumps([{"name": "v", "layer": rig.id, "path": 'bones["body"].angle', "component": -1}])
    assert ops.anim.driver_add(vars=variables, expression="v", **link) == FIN
    assert ops.anim.driver_two_way(on="1", keep="TARGET", **link) == {'CANCELLED'}, ("linked in a loop", opened)

# --- Unlink Switch: a drawing its partner has and it lacks was held over, in every timeline
def views():
    """A bone group of two views, each with a linked Mouth; the second has no "Oh". The Mouths."""
    new()
    ops.layer.new_bone()
    rig = layers.active
    assert ops.armature.bone_add(name="b", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="") == FIN
    mouths, groups = [], []
    for view, names in (("Front", ("Happy", "Sad", "Oh")), ("Side", ("Happy", "Sad"))):
        layers.active = rig
        ops.layer.new_group()
        group = layers.active
        group.name = view
        if group.parent is None:
            ops.layer.move_to_group(group=str(rig.id))
        groups.append(group.id)
        layers.active = by(group.id)
        ops.layer.new_switch()
        mouth = layers.active
        mouth.name = "Mouth"
        if mouth.parent is None or mouth.parent.id != group.id:
            ops.layer.move_to_group(group=str(group.id))
        mouths.append(mouth.id)
        for j, name in enumerate(names):
            layers.active = by(mouth.id)
            ops.layer.new()
            child = layers.active
            child.name = name
            child.add_curve([(j, 0), (j + .5, 0), (j, .5)], closed=True, fill=True)
            if child.parent is None or child.parent.id != mouth.id:
                ops.layer.move_to_group(group=str(mouth.id))
    for l in layers.all():
        l.selected = l.id in groups
    layers.active = by(groups[0])
    assert ops.layer.wrap_in_switch() == FIN
    goto(1)
    goto(0)
    assert by(mouths[0]).switch_linked, "not linked by name"
    return rig, mouths


for opened in ("", "Talk"):
    rig, mouths = views()
    pick = lambda frame, name: (goto(frame), ops.layer.switch_set(layer=str(mouths[0]), child=name))
    for frame, name in ((0, "Happy"), (5, "Sad"), (10, "Oh")):
        pick(frame, name)
    goto(0)
    layers.active = rig
    rig.select_bone("b")
    assert ops.anim.action_new(name="Talk") == FIN
    pick(5, "Sad")
    pick(10, "Oh")

    def shown():
        out = {}
        for name in ("", "Talk"):
            timeline(name, rig)
            for frame in (0, 5, 10, 15):
                goto(frame)
                out[name, frame] = by(mouths[1]).switch_active
        timeline("", rig)
        return out

    was = shown()
    assert was["", 10] == was["Talk", 15] == "Sad", was
    timeline(opened, rig)
    assert ops.layer.switch_unlink(layer=str(mouths[1])) == FIN
    assert shown() == was, (opened, was, shown())

# --- A linked drawing renamed first of all after opening: renamed in its partner
rig, mouths = views()
assert ops.wm.save_as_mainfile(filepath=str(folder / "views.oanim")) == FIN
assert ops.wm.open_mainfile(filepath=str(folder / "views.oanim"), confirmed="1") == FIN
next(c for c in by(mouths[0]).children if c.name == "Sad").name = "Grim"
goto(5)
goto(0)
assert {c.name for c in by(mouths[1]).children} == {"Happy", "Grim"}, [c.name for c in by(mouths[1]).children]

# --- Auto-link by Name, the drawing the others' bones stood in for deleted
new()
for name in ("Straight", "Bent", "Crossed"):
    ops.layer.new_bone()
    if layers.active.parent is not None:
        ops.layer.move_to_group(group="0")
    layers.active.name = name
    assert ops.armature.bone_add(name="thigh", head_x="0", head_y="0", tail_x="0", tail_y="-1", parent="") == FIN
    ops.layer.select_none()
for l in layers.all():
    l.selected = l.type == "BONE"
assert ops.layer.wrap_in_switch() == FIN
sw = layers.active
assert ops.armature.swaps_auto_link(layer=sw.name) == FIN
hub = next(c for c in sw.children if c.bones[0]["stands_in_for"] is None)
for l in layers.all():
    l.selected = l.id == hub.id
layers.active = hub
assert ops.layer.delete() == FIN
assert ops.armature.swaps_auto_link(layer=sw.name) == FIN
linked = [c.bones[0]["stands_in_for"] for c in sw.children]
assert len(linked) == 2 and sum(1 for s in linked if s) == 1, linked

print("test_links_let_go: ok")
