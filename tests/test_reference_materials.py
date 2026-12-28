"""A live copy given a look of its own has it, not its original's material: made an ordinary layer by Break Reference, by deleting
its original, by pasting it or by Symmetrize, it leaves the material and every shape using it as they were.

Run with:  OpenAnimate --background --python tests/test_reference_materials.py
"""
import os
import tempfile

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}
RED, BLUE = (.9, .2, .1, 1.), (0., 0., 1., 1.)
path = os.path.join(tempfile.mkdtemp(prefix="oanim_copy_look_"), "scene.oanim")


def named(name):
    return next(l for l in layers.all() if l.name == name)


def only(name):
    ops.layer.select_none()
    layers.active = named(name)
    named(name).selected = True


def drawn(name, x, frames=False):
    ops.layer.select_none()
    assert (ops.layer.new_fbf_vector() if frames else ops.layer.new()) == DONE
    layers.active.name = name
    layers.active.add_curve([(x, 0), (x + .4, 0), (x + .4, .4), (x, .4)], closed=True, fill=True)
    named(name).set_shape_style(0, fill=RED, has_outline=True, line=(0, 0, 0, 1), line_width=.02)
    only(name)
    named(name).select_points(range(4))


def scene(frames=False, grouped=False):
    """Art and Other linked to the material Skin, and Copy, a live copy of Art (in a live copy of its group)."""
    assert ops.wm.read_homefile(confirmed="1") == DONE
    doc.frame_current = 0
    drawn("Art_L", -.9, frames)
    assert ops.material.new(name="Skin") == DONE
    drawn("Other", .2)
    assert ops.material.assign(material="Skin") == DONE
    drawn("Elsewhere", .8)
    only("Art_L")
    if grouped:
        assert ops.layer.group() == DONE
        layers.active.name = "Group"
        only("Group")
        assert ops.layer.make_reference() == DONE
        layers.active.name = "Group copy"
        named("Group copy").children[0].name = "Copy_L"
    else:
        assert ops.layer.make_reference() == DONE
        layers.active.name = "Copy_L"
    only("Copy_L")


def look(name):
    s = named(name).shape_style(0)
    return tuple(round(v, 3) for v in s["fill"][:3]) + (round(s["line_width"], 4),)


def steady(names, skin, what):
    """Each of `names` looks as it did and the one material too, on the next frame as well (an edit of it is taken a step later)."""
    for frame in (0, 1, 0):
        doc.frame_current = frame
        for name, was in names.items():
            assert look(name) == was, (what, name, was, look(name))
        now = [(m["name"], tuple(round(v, 3) for v in m["fill"][:3]), round(m["line_width"], 4)) for m in oanim.data.materials]
        assert now == skin, (what, now)


def recolour():
    named("Copy_L").set_shape_style(0, fill=BLUE)


def swap():
    assert ops.layer.reference_swap_color(**{"from": ",".join(map(str, RED)), "to": ",".join(map(str, BLUE))}) == DONE


def widen():
    named("Copy_L").set_shape_style(0, line_width=.09)


def materials():
    return [(m["name"], tuple(round(v, 3) for v in m["fill"][:3]), round(m["line_width"], 4)) for m in oanim.data.materials]


# --- Broken, its original deleted, or broken with the group's copy it is in ----------------------------------------------------
for frames in (False, True):
    for change in (recolour, swap, widen):
        for how in ("break", "delete", "group"):
            what = (frames, change.__name__, how)
            scene(frames, how == "group")
            change()
            doc.frame_current = 1
            doc.frame_current = 0
            names, skin = {n: look(n) for n in ("Art_L", "Other", "Copy_L")}, materials()
            assert names["Art_L"] == names["Other"] != names["Copy_L"], (what, names)
            only({"break": "Copy_L", "delete": "Art_L", "group": "Group copy"}[how])
            if how == "delete":
                assert ops.layer.delete() == DONE
                del names["Art_L"]
            else:
                assert ops.layer.break_reference() == DONE
            steady(names, skin, what)
            assert named("Copy_L").shape_material(0) == "" and named("Other").shape_material(0) == "Skin", what

# --- With its original's look it stays linked: a change of the material reaches it ----------------------------------------------
scene()
assert ops.layer.break_reference() == DONE
assert named("Copy_L").shape_material(0) == "Skin"
named("Other").set_shape_style(0, fill=BLUE)
doc.frame_current = 1
assert look("Copy_L") == look("Art_L") == look("Other") and look("Copy_L")[:3] == (0., 0., 1.)

# --- Copied and pasted, its shape too, or symmetrized, in a file opened again as in the one it was made in ----------------------
for opened in (False, True):
    for how in ("layer", "shape", "symmetrize"):
        what = (opened, how)
        scene()
        recolour()
        if opened:
            assert ops.wm.save_as_mainfile(filepath=path) == DONE
            assert ops.wm.open_mainfile(filepath=path, confirmed="1") == DONE
        names, skin = {n: look(n) for n in ("Art_L", "Other", "Copy_L")}, materials()
        only("Copy_L")
        before = {l.id for l in layers.all()}
        if how == "layer":
            assert ops.layer.copy() == DONE and ops.layer.paste() == DONE
        elif how == "shape":
            named("Copy_L").select_points(range(4))
            assert ops.mesh.copy() == DONE
            only("Elsewhere")
            assert ops.mesh.paste() == DONE
            s = named("Elsewhere").shape_style(1)["fill"]
            assert tuple(round(v, 3) for v in s[:3]) == (0., 0., 1.), (what, s)
        else:
            assert ops.layer.symmetrize() == DONE
        if how != "shape":
            made = [l for l in layers.all() if l.id not in before]
            assert len(made) == 1 and tuple(round(v, 3) for v in made[0].shape_style(0)["fill"][:3]) == (0., 0., 1.), what
        steady(names, skin, what)

print("test_reference_materials: OK")
