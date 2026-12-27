"""Mirror X is each layer's own and saved with it: opening a file turns it on for the layers that had it, a new file's
starts off. A file from when it was the whole document's (mirror_editing) opens with it on for every layer if it was on,
and is saved the new way; its Mirror Y (taken out) is left unread.

Run with:  OpenAnimate --background --python tests/test_mirror_saved.py
"""

import json
import pathlib
import tempfile
import zipfile

import oanim

ops = oanim.ops
wm = oanim.wm
folder = pathlib.Path(tempfile.mkdtemp(prefix="oanim_mirror_"))


def document_json(path):
    with zipfile.ZipFile(path) as z:
        for name in z.namelist():
            if name.endswith(".json"):
                j = json.loads(z.read(name))
                if "document" in j:
                    return j["document"]
    raise AssertionError("no document in " + str(path))


def rewritten(src_path, dst_path, change):
    """A copy of a saved file with its document's JSON changed by `change`."""
    with zipfile.ZipFile(src_path) as src, zipfile.ZipFile(dst_path, "w") as dst:
        for item in src.infolist():
            data = src.read(item.filename)
            if item.filename.endswith(".json"):
                j = json.loads(data)
                if "document" in j:
                    change(j["document"])
                    data = json.dumps(j).encode()
            dst.writestr(item, data)


def layers_json(path):
    out = {}

    def walk(layers):
        for l in layers:
            out[l["name"]] = l
            walk(l.get("children", []))

    walk(document_json(path)["layers"])
    return out


def ons():
    return {l.name: l.mirror_x for l in oanim.data.layers.all()}


layers = oanim.data.layers
layers.active.name = "Face"
assert ops.layer.new() == {'FINISHED'}
layers.active.name = "Scenery"
assert ons() == {"Face": False, "Scenery": False}
layers.active = next(l for l in layers.all() if l.name == "Face")
assert ops.layer.mirror_x_set() == {'FINISHED'}
assert ons() == {"Face": True, "Scenery": False}
assert wm.mirror_editing() is True, "the active layer's"
on = str(folder / "on.oanim")
assert ops.wm.save_as_mainfile(filepath=on) == {'FINISHED'}
assert layers_json(on)["Face"].get("mirror_x") is True and not layers_json(on)["Scenery"].get("mirror_x")
assert "mirror_editing" not in document_json(on)

# A new file: off.
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
assert not any(ons().values())
off = str(folder / "off.oanim")
assert ops.wm.save_as_mainfile(filepath=off) == {'FINISHED'}

# Opening each brings its own back.
assert ops.wm.open_mainfile(filepath=on, confirmed="1") == {'FINISHED'}
assert ons() == {"Face": True, "Scenery": False}
assert ops.wm.open_mainfile(filepath=off, confirmed="1") == {'FINISHED'}
assert not any(ons().values())


def as_old(value):
    def change(d):
        for l in d["layers"]:
            l.pop("mirror_x", None)
        if value is not None:
            d["mirror_editing"] = value
    return change


# From when it was the document's: on for every layer, saved the new way.
old = folder / "old.oanim"
rewritten(on, old, as_old({"x": True, "y": True}))
assert ops.wm.open_mainfile(filepath=str(old), confirmed="1") == {'FINISHED'}
assert ons() == {"Face": True, "Scenery": True}
assert ops.wm.save_mainfile() == {'FINISHED'}
assert "mirror_editing" not in document_json(old)
assert all(l["mirror_x"] is True for l in layers_json(old).values())
for value in ({"x": False}, None):
    rewritten(on, old, as_old(value))
    assert ops.wm.open_mainfile(filepath=str(old), confirmed="1") == {'FINISHED'}
    assert not any(ons().values()), value

# Layers inside groups too.
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
inside = layers.active
inside.name = "Inside"
assert ops.layer.new_group() == {'FINISHED'}
group = layers.active
layers.active = inside
assert ops.layer.move_to_group(group=str(group.id)) == {'FINISHED'}
assert ops.wm.save_as_mainfile(filepath=on) == {'FINISHED'}
assert "Inside" not in [l["name"] for l in document_json(on)["layers"]]
rewritten(on, old, as_old({"x": True}))
assert ops.wm.open_mainfile(filepath=str(old), confirmed="1") == {'FINISHED'}
assert ons()["Inside"] is True

print("mirror_saved: ok")
