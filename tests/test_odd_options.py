"""Operators given something that isn't there, or is out of range, refuse it and change nothing.

Run with:  OpenAnimate --background --python tests/test_odd_options.py
"""
import json
import os
import tempfile
import zipfile

import oanim

doc, L, ops = oanim.data.document, oanim.data.layers, oanim.ops
OK, NO = {"FINISHED"}, {"CANCELLED"}


def fresh():
    ops.wm.read_homefile(confirmed="1")


def saved():
    """The document as a save would keep it."""
    with tempfile.TemporaryDirectory() as folder:
        path = os.path.join(folder, "now.oanim")
        assert ops.wm.save_copy(filepath=path) == OK
        with zipfile.ZipFile(path) as z:
            return json.loads(z.read("document.json"))["document"]


# --- A point group that isn't there
fresh()
ops.layer.new()
ops.mesh.primitive_circle_add()
for name in ("A", "B"):
    assert ops.mesh.point_group_add(name=name) == OK
    ops.mesh.select_all()
    assert ops.mesh.point_group_assign() == OK
calls = [(op, kw) for op in ("assign", "unassign", "copy", "select", "deselect", "remove", "set")
         for kw in ({"group": "Nope"}, {"index": "2"}, {"index": "-1"})]
calls += [("move", {"group": "Nope", "direction": d}) for d in ("1", "-1")]
for op, kw in calls:
    assert getattr(ops.mesh, "point_group_" + op)(**kw) == NO, (op, kw)
assert ops.mesh.point_group_copy(group="A") == OK and ops.mesh.point_group_select(group="B") == OK

# --- Timeline Filters refused leaves every filter as it was
fresh()
assert ops.anim.timeline_filter(show="ANIMATED", search="arm") == OK
was = saved()
assert was["timeline_search"] == "arm"
for kw in ({"show": "ALL", "kinds": "NOPE"}, {"clear": "1", "show": "NOPE"}):
    assert ops.anim.timeline_filter(**kw) == NO, kw
    assert saved() == was, (kw, was.get("timeline_show"), saved().get("timeline_show"))
# (And taken, each is set.)
for show, number in (("CHANGED", 1), ("ALL", 2), ("ANIMATED", 0)):
    assert ops.anim.timeline_filter(show=show) == OK
    assert saved()["timeline_show"] == number, (show, saved()["timeline_show"])

# --- Saving over a file that can't be replaced says why
fresh()
with tempfile.TemporaryDirectory() as folder:
    path = os.path.join(folder, "locked.oanim")
    assert ops.wm.save_as_mainfile(filepath=path) == OK
    os.chmod(path, 0o444)
    assert ops.wm.save_mainfile() == NO
    said = str(oanim.wm.banner_report())
    os.chmod(path, 0o666)
    assert "Could not replace" in said, said
    assert "successfully" not in said, said
    # A folder of that name: found only as the file is put in place, the reason the system's, and nothing left behind.
    path = os.path.join(folder, "taken.oanim")
    os.mkdir(path)
    assert ops.wm.save_copy(filepath=path) == NO
    said = str(oanim.wm.banner_report())
    assert "Could not replace" in said and "success" not in said.lower(), said
    assert sorted(os.listdir(folder)) == ["locked.oanim", "taken.oanim"], os.listdir(folder)

# --- A place in a damaged file too far off for a number is where it would be without one
fresh()
L.active.add_primitive("BOX", [(0, 0), (1, 1)], fill=True)
oanim.data.camera.position = (0.25, 0.0)
with tempfile.TemporaryDirectory() as folder:
    good, bad = os.path.join(folder, "good.oanim"), os.path.join(folder, "bad.oanim")
    assert ops.wm.save_copy(filepath=good) == OK
    with zipfile.ZipFile(good) as a, zipfile.ZipFile(bad, "w") as b:
        for n in a.namelist():
            data = a.read(n)
            if n == "document.json":
                d = json.loads(data)
                d["document"]["camera"]["position"] = [1e39, 0.5]
                d["document"]["background"] = [1e39, 0, 0, 1]
                data = json.dumps(d)
            b.writestr(n, data)
    assert ops.wm.open_mainfile(filepath=bad) == OK
    assert tuple(oanim.data.camera.position) == (0.0, 0.0), oanim.data.camera.position
    with tempfile.TemporaryDirectory() as again:
        path = os.path.join(again, "again.oanim")
        assert ops.wm.save_copy(filepath=path) == OK
        with zipfile.ZipFile(path) as z:
            color = json.loads(z.read("document.json"))["document"]["background"]
    assert None not in color and max(color) <= 1.0, color

# --- Options an operator reads are options it takes
fresh()
shape = L.active
assert ops.layer.bone_collection_toggle(layer=shape.id, collection="Faces", on=True) == OK
assert ops.layer.bone_collection_toggle(layer=shape.id, collection="Faces", on=False) == OK
assert ops.layer.bone_collection_toggle(layers=str(shape.id), collection="Faces") == OK
assert ops.media.reload(layer=shape.id) in (OK, NO)
assert ops.anim.driver_select_linked(layer=shape.id, path="opacity") == NO
ops.mask.join_lines(layers=shape.name, layer=shape.name)

print("ok")
