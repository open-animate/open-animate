"""A locked layer isn't made anew either: a modifier applied to it, or a Boolean that takes its shapes out, Convert to Frame by
Frame and back to a switch, a drawing deleted, Symmetrize onto it, a live copy's own changes dropped, pushed or added, its
sub shapes, a picture's resolution. Each says that it is locked, and makes no undo step. Of several layers picked the others
change, and what is said counts the ones left.

Run with:  OpenAnimate --background --python tests/test_locked_made_anew.py
"""

import json
import os
import tempfile
import zipfile

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
DONE, STOPPED = {'FINISHED'}, {'CANCELLED'}
folder = tempfile.TemporaryDirectory()


def saved(name=None):
    """What is saved of layer `name` (of all of them), but for what is picked, open or locked."""
    path = os.path.join(folder.name, "look.oanim")
    assert ops.wm.save_copy(filepath=path) == DONE
    with zipfile.ZipFile(path) as z:
        tree = json.loads(z.read("document.json"))["document"]["layers"]
        pictures = {n: z.read(n) for n in z.namelist() if n.startswith("raster/")}

    def plain(value):
        if isinstance(value, dict):
            return {k: plain(v) for k, v in value.items() if k not in ("selected", "expanded", "locked", "active_point")}
        return [plain(v) for v in value] if isinstance(value, list) else value

    def flat(these):
        for layer in these:
            yield layer
            yield from flat(layer.get("children", []))

    if name is None:
        return plain(tree), pictures
    return next((plain(layer) for layer in flat(tree) if layer["name"] == name), None), pictures


def square(name, x=0.0, size=0.5):
    ops.layer.select_none()
    assert ops.layer.new() == DONE
    layer = layers.active
    layer.name = name
    layer.add_curve([(x, 0), (x + size, 0), (x + size, size), (x, size)], closed=True, fill=True)
    return layer


def active(name):
    ops.layer.select_none()
    layers.active = layers[name]
    layers[name].selected = True


def refused(what, make, locked, run, said=None):
    """`run`, a layer to pick and what then changes the document `make` makes, changes nothing while layer `locked` is."""
    for lock in (True, False):
        ops.wm.read_homefile(confirmed="1")
        doc.frame_current = 0
        make()
        # (Recorded, and shown again.)
        frame = doc.frame_current
        doc.frame_current = 3
        doc.frame_current = frame
        layers[locked].locked = lock
        name, run_it = run
        active(name)
        was, steps = saved(), len(wm.undo_history()[0])
        done = run_it()
        message = wm.banner_report()[3]
        if lock:
            assert done == STOPPED, (what, done)
            assert saved() == was, (what, "changed a locked layer")
            assert (said or '"%s" is locked' % locked) in message, (what, message)
            assert len(wm.undo_history()[0]) == steps, (what, "no undo step")
        else:
            assert done == DONE and saved() != was, (what, done, message)


def on(name, run):
    return name, run


# --- Modifiers applied ----------------------------------------------------------------------------------------------------------
def modified(kind):
    def make():
        square("Art")
        assert ops.object.modifier_add(type=kind) == DONE

    return make


def cut():
    """Art's Boolean takes in Knife, whose own takes in Notch."""
    for name, x in (("Notch", 0.3), ("Knife", 0.2), ("Art", 0.0)):
        square(name, x)
    for name, target in (("Knife", "Notch"), ("Art", "Knife")):
        active(name)
        assert ops.object.modifier_add(type="BOOLEAN", targets=str(layers[target].id), operation="SUBTRACT") == DONE


def apply():
    return ops.object.modifier_apply(index="0")


refused("Apply Resample", modified("RESAMPLE"), "Art", on("Art", apply))
refused("Apply Bevel", modified("BEVEL"), "Art", on("Art", apply))
for name in ("Art", "Knife", "Notch"):
    refused("Apply Boolean", cut, name, on("Art", apply))


# --- Frame by frame -------------------------------------------------------------------------------------------------------------
def frames():
    ops.layer.select_none()
    assert ops.layer.new_fbf_vector() == DONE
    layers.active.name = "Art"
    layers["Art"].add_curve([(0, 0), (0.5, 0), (0.5, 0.5)], closed=True, fill=True)
    doc.frame_current = 6
    active("Art")
    assert ops.fbf.drawing_new(mode="DUPLICATE") == DONE


def switch():
    square("Other", 1.0)
    square("Art")
    layers["Other"].selected = True
    assert ops.layer.wrap_in_switch() == DONE
    layers["Art"].parent.name = "Switch"


refused("Convert to Frame by Frame", lambda: square("Art"), "Art", on("Art", ops.layer.convert_to_fbf))
refused("a switch's", switch, "Art", on("Switch", ops.layer.convert_to_fbf))
refused("Convert to Switch", frames, "Art", on("Art", ops.layer.convert_to_switch))
refused("Delete Drawing", frames, "Art", on("Art", ops.fbf.drawing_delete))


# --- Symmetrize -----------------------------------------------------------------------------------------------------------------
def pair():
    square("Ear_L", -1.0, 0.4)
    square("Ear_R", 0.6, 0.7)


def group_pair():
    square("Ear_L", -1.0, 0.4)
    active("Ear_L")
    assert ops.layer.group() == DONE
    layers.active.name = "Head_L"
    active("Head_L")
    assert ops.layer.symmetrize() == DONE
    layers["Ear_L"].set_point(0, (-1.1, -0.1))


def middle():
    square("Nose", -0.2, 0.4)
    layers["Nose"].set_point(2, (0.25, 0.45))


refused("Symmetrize", pair, "Ear_R", on("Ear_L", ops.layer.symmetrize))
refused("Symmetrize a group", group_pair, "Ear_R", on("Head_L", ops.layer.symmetrize))
refused("Symmetrize a middle one", middle, "Nose", on("Nose", ops.layer.symmetrize))


# --- A live copy ----------------------------------------------------------------------------------------------------------------
def copy():
    square("Art")
    assert ops.layer.make_reference() == DONE
    layers.active.name = "Copy"
    assert ops.layer.reference_set(edit_points="1") == DONE
    layers["Copy"].set_point(0, (-0.4, -0.3))
    layers["Copy"].set_shape_style(0, fill=(0, 1, 0, 1))
    assert layers["Copy"].shape_style(0)["fill"][1] == 1


def copy_unused():
    copy()
    active("Art")
    layers["Art"].select_points([0])
    assert ops.mesh.delete_points() == DONE


refused("Reset to Original", copy, "Copy", on("Copy", lambda: ops.layer.reference_revert(kind="ALL")))
refused("Push to Original", copy, "Copy", on("Copy", lambda: ops.layer.reference_apply(kind="ALL")))
refused("Hide Shape", copy, "Copy",
        on("Copy", lambda: ops.layer.reference_hide_shape(shape=str(layers["Art"].shape_ids[0]), hide="1")))
refused("Swap Colour", copy, "Copy", on("Copy", lambda: ops.layer.reference_swap_color(**{"from": "0,1,0", "to": "1,0,1"})))
refused("Remove Unused", copy_unused, "Copy", on("Copy", ops.layer.reference_remove_unused))


# --- Sub shapes -----------------------------------------------------------------------------------------------------------------
def shapes(under):
    def make():
        square("Art").add_curve([(0.3, 0.3), (0.7, 0.3), (0.7, 0.7), (0.3, 0.7)], closed=True, fill=True)
        if under:
            first, second = layers["Art"].shape_ids
            assert ops.mesh.shape_parent_set(shape=str(second), parent=str(first)) == DONE

    return make


def shape(operator, **options):
    def runs():
        first, second = [str(i) for i in layers["Art"].shape_ids]
        return getattr(ops.mesh, operator)(shape=second, **{k: first if v is None else v for k, v in options.items()})

    return on("Art", runs)


refused("under a shape", shapes(False), "Art", shape("shape_parent_set", parent=None))
refused("moved", shapes(False), "Art", shape("shape_move", target=None, place="BELOW"))
refused("its Operation", shapes(True), "Art", shape("shape_op_set", op="SUBTRACT"))
refused("its Smoothing", shapes(True), "Art", shape("shape_smoothing_set", value="0.1"))
refused("its eye", shapes(True), "Art", shape("shape_show_set"))
refused("applied", shapes(True), "Art", shape("shape_apply"))


# --- A picture's resolution -----------------------------------------------------------------------------------------------------
def picture(percent=None):
    def make():
        assert ops.layer.new_raster() == DONE
        layers.active.name = "Art"
        oanim._oanim.layer_raster_fill(layers["Art"].id, -40, -40, 80, 80, 1.0, 0.0, 0.0, 1.0)
        assert not percent or ops.raster.resolution_set(percent=percent) == DONE

    return make


refused("Resolution", picture(), "Art", on("Art", lambda: ops.raster.resolution_set(percent="50")))
refused("Match Camera", picture("50"), "Art", on("Art", ops.raster.match_camera))


# --- Several picked: the others change, and the ones left are counted --------------------------------------------------------------
def three(run, *names):
    """The first of `names` stays unlocked."""
    active(names[0])
    for name in names[1:]:
        layers[name].selected = True
        layers[name].locked = True
    was = [saved(name)[0] for name in names]
    assert run() == DONE
    message = wm.banner_report()[3]
    now = [saved(name)[0] for name in names]
    assert now[0] != was[0] and now[1:] == was[1:], [a == b for a, b in zip(was, now)]
    left = len(names) - 1
    assert ("1 locked layer was left as it was" if left == 1 else "%d locked layers were left as they were" % left) in message, message


for count in (2, 3):
    ops.wm.read_homefile(confirmed="1")
    names = ["A", "B", "C"][:count]
    for i, name in enumerate(names):
        square(name, i * 0.6)
    three(ops.layer.convert_to_fbf, *names)
    assert layers["A"].frame_by_frame and not layers["B"].frame_by_frame
    for name in names[1:]:
        layers[name].locked = False
        active(name)
        assert ops.layer.convert_to_fbf() == DONE
    three(ops.layer.convert_to_switch, *names)

ops.wm.read_homefile(confirmed="1")
pair()
square("Eye_L", -0.5, 0.2)
square("Eye_R", 0.4, 0.3)
layers["Ear_R"].locked = True
active("Ear_L")
layers["Eye_L"].selected = True
was = saved("Ear_R")[0], saved("Eye_R")[0]
assert ops.layer.symmetrize() == DONE
message = wm.banner_report()[3]
assert saved("Ear_R")[0] == was[0] and saved("Eye_R")[0] != was[1] and layers["Ear_R"].locked
assert "remade Eye_R" in message and "1 locked layer was left as it was" in message, message

# --- All of several locked: none change, and it says how many --------------------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
for name, x in (("A", 0.0), ("B", 0.6)):
    square(name, x)
    layers[name].locked = True
active("A")
layers["B"].selected = True
was, steps = saved(), len(wm.undo_history()[0])
assert ops.layer.convert_to_fbf() == STOPPED
message = wm.banner_report()[3]
assert "2 locked layers were left as they were" in message, message
assert saved() == was and len(wm.undo_history()[0]) == steps

print("locked made anew: ok")
