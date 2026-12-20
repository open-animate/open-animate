"""Mirror editing (the viewport header's X) is saved with the file: opening it turns it on or off as it was saved; a new
file, or one saved before this, starts with it off. Mirror Y was taken out (2026-12-07): an older file's is left unread,
and nothing writes it.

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


assert wm.mirror_editing() is False
wm.set_mirror_editing(x=True)
on = str(folder / "on.oanim")
assert ops.wm.save_as_mainfile(filepath=on) == {'FINISHED'}
assert document_json(on)["mirror_editing"] == {"x": True}, ("only X is written", document_json(on)["mirror_editing"])

# A new file: off.
assert ops.wm.read_homefile(confirmed="1") == {'FINISHED'}
assert wm.mirror_editing() is False
off = str(folder / "off.oanim")
assert ops.wm.save_as_mainfile(filepath=off) == {'FINISHED'}

# Opening each brings its own back.
assert ops.wm.open_mainfile(filepath=on, confirmed="1") == {'FINISHED'}
assert wm.mirror_editing() is True
assert ops.wm.open_mainfile(filepath=off, confirmed="1") == {'FINISHED'}
assert wm.mirror_editing() is False

# A file from when Y was there, both on: X comes back, and saving it again writes no Y.
old_y = folder / "old_y.oanim"
rewritten(on, old_y, lambda d: d.__setitem__("mirror_editing", {"x": True, "y": True}))
assert ops.wm.open_mainfile(filepath=str(old_y), confirmed="1") == {'FINISHED'}
assert wm.mirror_editing() is True
assert ops.wm.save_mainfile() == {'FINISHED'}
assert document_json(old_y)["mirror_editing"] == {"x": True}, document_json(old_y)["mirror_editing"]

# A file from before this was saved (no mirror_editing in it): off.
old = folder / "old.oanim"
rewritten(on, old, lambda d: d.pop("mirror_editing"))
assert ops.wm.open_mainfile(filepath=str(old), confirmed="1") == {'FINISHED'}
assert wm.mirror_editing() is False

print("mirror_saved: ok")
