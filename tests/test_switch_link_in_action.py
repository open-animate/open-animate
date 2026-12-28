"""Linked switches, one inside a bone layer and one outside it, while that bone layer's action is open: linked, unlinked, or one deleted
there, each goes on showing what it did in the main timeline and in the action, as when it is done in the main timeline.

Run with:  OpenAnimate --background --python tests/test_switch_link_in_action.py
"""
import json
import os
import tempfile
import zipfile

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
FRAMES = (0, 5, 10)


def of(ident):
    return next((l for l in layers.all() if l.id == ident), None)


def act(name=""):
    doc.frame_current = 0
    ops.anim.action_set(name=name, layer=str(rig))
    assert doc.action == name


def scene(linked, own=False, keyed="LM"):
    """Switches L (in no bone layer) and M (inside the rig) of drawings p, q and r, keyed on frames 0, 5 and 10. `own`: M keyed in the
    action too. `linked`: which is picked first as they are linked, the other after ("" for not linked, those in `keyed` keyed)."""
    global rig, ids
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new_bone() == DONE
    rig = layers.active.id
    assert ops.armature.bone_add(name="B", head_x="0", head_y="0", tail_x="1", tail_y="0", parent="") == DONE
    ids = {}
    for name in "LM":
        ops.layer.select_none()
        assert ops.layer.new_switch() == DONE
        ids[name] = layers.active.id
        layers.active.name = name
        for child in "pqr":
            ops.layer.select_none()
            assert ops.layer.new() == DONE
            layers.active.name = child
            layers.active.add_curve([(0, 0), (.2, 0), (.2, .2)], closed=True, fill=True)
            assert ops.layer.move_to_group(group=str(ids[name])) == DONE
        layers.active = of(ids[name])
        assert ops.layer.move_to_group(group=str(rig) if name == "M" else "0") == DONE
    layers.active = of(rig)
    assert ops.anim.action_new(name="Act") == DONE
    if own:
        for frame, child in ((5, "r"), (10, "q")):
            doc.frame_current = frame
            assert ops.layer.switch_set(layer=str(ids["M"]), child=child) == DONE
    act()
    if linked:
        link(linked)
    for name in keyed if not linked else "L":
        for frame, child in zip(FRAMES, "pqr"):
            doc.frame_current = frame
            assert ops.layer.switch_set(layer=str(ids[name]), child=child) == DONE
    doc.frame_current = 0


def link(first):
    ops.layer.select_none()
    layers.active = of(ids[first])
    other = "M" if first == "L" else "L"
    assert ops.layer.switch_link(layers="%d,%d" % (ids[first], ids[other])) == DONE


def shown():
    out = {}
    for name in ("", "Act"):
        act(name)
        for frame in FRAMES:
            doc.frame_current = frame
            for sw in ids:
                if of(ids[sw]):
                    out[sw, name, frame] = of(ids[sw]).switch_active.split(" ")[0]
    act()
    return out


EDITS = {
    "delete L": lambda: (setattr(layers, "active", of(ids["L"])), ops.layer.delete())[1],
    "unlink L": lambda: ops.layer.switch_unlink(layer=str(ids["L"])),
    "unlink M": lambda: ops.layer.switch_unlink(layer=str(ids["M"])),
}

# --- Apart again: each shows what it showed, in both timelines (one keyed in the action itself, what it does as done in the main) ---
for first in "LM":
    for own in (False, True):
        for what, edit in EDITS.items():
            done = {}
            for timeline in ("", "Act"):
                scene(first, own)
                was = shown()
                assert [was["M", "", f] for f in FRAMES] == list("pqr"), was
                act(timeline)
                doc.frame_current = 5
                ops.layer.select_none()
                assert edit() == DONE
                done[timeline] = shown()
            assert done[""] == done["Act"], (first, own, what, done)
            assert own or not (off := {k: (was[k], v) for k, v in done["Act"].items() if v != was[k]}), (first, what, off)

# --- Linked there: as linked in the main timeline ---
for first in "LM":
    for own in (False, True):
        for keyed in ("LM", "L", "M"):
            scene("", own, keyed)
            link(first)
            was = shown()
            scene("", own, keyed)
            act("Act")
            link(first)
            now = shown()
            assert not (off := {k: (was[k], v) for k, v in now.items() if v != was[k]}), (first, own, keyed, off)

# --- The one with the group's keys gone from the rig whose action they are in: one still there has them -----------------------------------
def rig_scene(order, nested, before=""):
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current, doc.auto_key = 0, True
    layers.active.name = "base"
    named = lambda name: next(l for l in layers.all() if l.name == name)

    def put(name, group):
        ops.layer.select_none()
        layers.active = named(name)
        parent = named(name).parent
        if (parent.name if parent else "") != group:
            assert ops.layer.move_to_group(group=str(named(group).id) if group else "0") == DONE

    for rig in ("Outer", "Rig") if nested else ("Rig",):
        ops.layer.select_none()
        assert ops.layer.new_bone() == DONE
        layers.active.name = rig
        assert ops.armature.bone_add(name="B " + rig, head_x="0", head_y="0", tail_x="0", tail_y="1", parent="") == DONE
        put(rig, "Outer" if nested and rig == "Rig" else "")
    made = {}
    for name, group in (("L", "Rig"), ("M", "Rig"), ("O", "Outer" if nested else "")):
        ops.layer.select_none()
        layers.active = named("base")
        assert ops.layer.new_switch() == DONE
        layers.active.name, made[name] = name, layers.active.id
        for d in "pqr":
            ops.layer.select_none()
            layers.active = named("base")
            ops.layer.new()
            layers.active.name = d
            assert ops.layer.move_to_group(group=str(made[name])) == DONE
        assert ops.layer.switch_set(layer=str(made[name]), child="p") == DONE
        put(name, group)

    def join():
        ops.layer.select_none()
        layers.active = of(made[order[0]])
        assert ops.layer.switch_link(layers=",".join(str(made[n]) for n in order)) == DONE

    # (`before`: the one keyed in the action, before they are linked.)
    if not before:
        join()
    layers.active = named("Rig")
    named("Rig").select_bone("B Rig")
    assert ops.anim.action_new(name="Act") == DONE
    doc.frame_current = 8
    assert ops.layer.switch_set(layer=str(made[before or "L"]), child="r") == DONE
    assert ops.anim.action_set(name="") == DONE
    doc.frame_current = 0
    if before:
        join()
    return made, named("Rig").id


def in_act(sw, rig):
    layers.active = of(rig)
    assert ops.anim.action_set(name="Act", layer=str(rig)) == DONE
    out = []
    for frame in (0, 8, 12):
        doc.frame_current = frame
        out.append(of(sw).switch_active.split(" ")[0])
    assert ops.anim.action_set(name="") == DONE
    doc.frame_current = 0
    return out


for nested in (False, True):
    for order in ("LOM", "LMO"):
        for what in ("delete", "unlink", "move out", "move its group out"):
            made, rig = rig_scene(order, nested)
            assert in_act(made["M"], rig) == ["p", "r", "r"], in_act(made["M"], rig)
            ops.layer.select_none()
            layers.active = of(made["L"])
            if what == "delete":
                assert ops.layer.delete() == DONE
            elif what == "unlink":
                assert ops.layer.switch_unlink(layer=str(made["L"])) == DONE
            else:
                if what == "move its group out":
                    assert ops.layer.group() == DONE
                assert ops.layer.move_to_group(group="0") == DONE
                assert of(made["L"]).switch_active == "p"
            assert in_act(made["M"], rig) == ["p", "r", "r"], (nested, order, what, in_act(made["M"], rig))
            # (With one of them picked, all of the group still go with it.)
            doc.frame_current = 4
            assert ops.layer.switch_set(layer=str(made["M"]), child="q") == DONE
            assert of(made["M"]).switch_active == of(made["O"]).switch_active == "q", (nested, order, what)

# --- The rig moved out with it, and the group's keys in an action of the bone layer it was in too: it keeps them, for its rig's action ----------
made, rig = rig_scene("LOM", True)
outer = of(rig).parent.id
layers.active = of(outer)
of(outer).select_bone("B Outer")
assert ops.anim.action_new(name="Around") == DONE
doc.frame_current = 8
assert ops.layer.switch_set(layer=str(made["L"]), child="q") == DONE
assert ops.anim.action_set(name="") == DONE
doc.frame_current = 0
assert in_act(made["M"], rig) == ["p", "r", "r"], in_act(made["M"], rig)
ops.layer.select_none()
layers.active = of(rig)
assert ops.layer.move_to_group(group="0") == DONE
assert in_act(made["M"], rig) == ["p", "r", "r"], in_act(made["M"], rig)

# --- Its plain value is its own drawing, in an action too, keyed there before it was linked or not -------------------------------------------------------
def plain(sw):
    """The value saved for a switch, whatever its keys."""
    path = os.path.join(tempfile.gettempdir(), "oa_switch_link_in_action_%d.oanim" % os.getpid())
    assert ops.wm.save_copy(filepath=path) == DONE
    with zipfile.ZipFile(path) as z:
        data = json.loads(z.read("document.json"))
        data = data.get("document", data)
    os.remove(path)

    def find(items):
        for l in items:
            if l["id"] == sw:
                return l
            if (inside := find(l.get("children", []))):
                return inside
    return {k: v for k, v in find(data["layers"]).items() if k.startswith("switch") and "keys" not in k and "link" not in k}


for opened in (False, True):
    made, rig = rig_scene("OLM", False, before="M")
    if opened:
        layers.active = of(rig)
        assert ops.anim.action_set(name="Act", layer=str(rig)) == DONE
        doc.frame_current = 8
    assert ops.layer.switch_unlink(layer=str(made["L"])) == DONE
    now = plain(made["M"])
    assert now["switch"] == now["switch_own"], (opened, now)

# --- Unlinked with the action open, on a frame where the action picks another: the main timeline keeps what it showed -----------------------------
for keyed in (False, True):
    scene("M", keyed="" if not keyed else "LM")
    if not keyed:
        for frame in FRAMES:
            doc.frame_current = frame
            layers.active = of(ids["M"])
            ops.anim.keys_select(layers=str(ids["M"]), frame_start=str(frame), frame_end=str(frame))
            frame and ops.anim.keys_delete()
        doc.frame_current = 0
    act("Act")
    doc.frame_current = 5
    assert ops.layer.switch_set(layer=str(ids["M"]), child="r") == DONE
    act()
    was = {k: v for k, v in shown().items() if k[1] == ""}
    assert [was["L", "", f] for f in FRAMES] == (list("pqr") if keyed else ["p"] * 3), was
    act("Act")
    doc.frame_current = 5
    assert ops.layer.switch_unlink(layer=str(ids["L"])) == DONE
    now = {k: v for k, v in shown().items() if k[1] == ""}
    assert now == was, (keyed, was, now)

print("switch link in action: ok")
