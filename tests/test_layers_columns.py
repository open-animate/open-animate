"""A new Layers editor shows the star, the eye and the camera columns; a file saved with every column showing opens with them all,
and one with some hidden opens as it was.

Run with:  OpenAnimate --background --python tests/test_layers_columns.py
"""
import json
import os
import tempfile
import zipfile

import _oanim
import oanim

EVERY, NEW = 31, 1 | 2 | 8


def with_columns(source, path, columns):
    """A copy of the file `source` whose Layers editors have `columns` written (None: none written, as when all show)."""
    with zipfile.ZipFile(source) as z, zipfile.ZipFile(path, "w") as out:
        for n in z.namelist():
            data = z.read(n)
            if n == "document.json":
                whole = json.loads(data)
                found = 0
                for space in whole["document"]["workspaces"]["list"]:
                    for area in space["areas"]:
                        area.pop("restrict", None)
                        if area["type"] == "LAYERS":
                            found += 1
                            if columns is not None:
                                area["restrict"] = columns
                assert found, "no Layers editor in the file"
                data = json.dumps(whole).encode()
            out.writestr(n, data)


def columns_in(path):
    """What each Layers editor of a saved file shows."""
    with zipfile.ZipFile(path) as z:
        spaces = json.loads(z.read("document.json"))["document"]["workspaces"]["list"]
    return {a.get("restrict", EVERY) for s in spaces for a in s["areas"] if a["type"] == "LAYERS"}


def in_a_window():
    import json
    import os
    import shutil
    import subprocess
    import sys
    import tempfile
    import time
    import zipfile
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_columns_")
    session = os.path.join(work, "private.json")
    start = os.path.join(work, "start.py")
    with open(start, "w") as f:
        f.write("import json, os, _oanim\nport = _oanim.remote_start(0)\n"
                "json.dump({'pid': os.getpid(), 'port': port, 'token': _oanim.remote_token()}, open(%r, 'w'))\n"
                % session)
    env = oa_remote.private_env(LOCALAPPDATA=os.path.join(work, "appdata"))
    os.makedirs(env["LOCALAPPDATA"])
    proc = subprocess.Popen([sys.executable, "--python", start], env=env, cwd=work, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
    try:
        for _ in range(120):
            if os.path.exists(session) and os.path.getsize(session) > 0:
                break
            assert proc.poll() is None, "the private copy closed"
            time.sleep(0.5)
        time.sleep(0.5)
        oa_remote.move_to_left_monitor(json.load(open(session))["pid"])

        def go(code, wait=0.0):
            out = oa_remote.run(session, "import oanim, _oanim, json\n" + code)
            time.sleep(wait)
            return out

        go("oanim.ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 0.5)
        new, old, some, out = (os.path.join(work, n + ".oanim") for n in ("new", "old", "some", "out"))

        def saved(path):
            go("oanim.ops.wm.save_as_mainfile(filepath=%r)" % path, 0.5)
            return columns_in(path)

        assert saved(new) == {NEW}, ("a new Layers editor", saved(new))
        with_columns(new, old, None)
        with_columns(new, some, 5)
        for path, want in ((old, EVERY), (some, 5)):
            go("oanim.ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 1.0)
            assert saved(out) == {want}, (path, want, saved(out))
        go("oanim.ops.wm.read_homefile(confirmed='1')", 1.0)
        assert saved(out) == {NEW}, ("File > New", saved(out))
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


# The file's side of it, with no window: a Layers editor with none written shows them all, and is written that way.
folder = tempfile.mkdtemp(prefix="oanim_columns_")
plain, made = os.path.join(folder, "plain.oanim"), os.path.join(folder, "made.oanim")
assert oanim.ops.wm.save_as_mainfile(filepath=plain) == {'FINISHED'}
with zipfile.ZipFile(plain) as z:
    whole = json.loads(z.read("document.json"))
whole["document"]["workspaces"] = {"active": 0, "list": [{"name": "Layout", "kind": "LAYOUT", "areas": [
    {"id": 1, "type": "LAYERS"}, {"id": 2, "type": "LAYERS", "restrict": NEW}]}]}
with zipfile.ZipFile(made, "w") as z:
    z.writestr("document.json", json.dumps(whole))
assert oanim.ops.wm.open_mainfile(filepath=made, confirmed="1") == {'FINISHED'}
areas = oanim.wm.workspaces()["list"][0]["areas"]
assert "restrict" not in areas[0] and areas[1]["restrict"] == NEW, areas

if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("layers_columns: no GL, its window part skipped")
else:
    in_a_window()
print("layers_columns: ok")
