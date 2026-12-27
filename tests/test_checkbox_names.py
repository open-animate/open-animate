"""A checkbox has its name after its box, and in a panel too narrow for that the box starts further left, in the empty
label column, so the whole name shows; it is pressed where it shows. Wide enough, the box lines up with the fields.

That is only so where panels are drawn: run in a window (where there is GL), this starts a private copy of the same build
and drives it over remote control. OANIM_PICTURES names a folder to keep a picture of each width in.

Run with:  OpenAnimate --background --python tests/test_checkbox_names.py
"""
import base64
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile

import _oanim

NAME = "Editable in Bone Group"


def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_checkbox_names_")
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

        def go(code, wait=0.1):
            out = oa_remote.run(session, "import json, oanim, _oanim\nwm, ops = oanim.wm, oanim.ops\n"
                                         "doc, L = oanim.data.document, oanim.data.layers\n" + code)
            time.sleep(wait)
            return out.strip()

        def get(expr):
            return json.loads(go("print(json.dumps(%s))" % expr, 0).splitlines()[-1])

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        go("""ops.wm.read_homefile(confirmed='1')
doc.frame_current = 0
ops.layer.new_bone()
rig = L.active.id
ops.layer.new()
ops.layer.move_to_group(group=str(rig))""", 0.6)
        path = os.path.join(work, "narrow.oanim")
        go("ops.wm.save_copy(filepath=%r)" % path)
        with zipfile.ZipFile(path) as z:
            files = {n: z.read(n) for n in z.namelist()}

        def shown(width):
            """The file opened with a Properties editor `width` wide floating alone: the checkbox's place."""
            data = json.loads(files["document.json"])
            data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
                {"name": "Layout", "kind": "LAYOUT", "areas": [{"id": 1, "type": "VIEWPORT"}, {"id": 2, "type": "PROPERTIES"}],
                 "layout": {"areas": [1], "central": True},
                 "floating": [{"position": [300.0, 60.0], "size": [float(width), 640.0], "layout": {"areas": [2]}}]}]}
            with zipfile.ZipFile(path, "w") as z:
                for n, d in files.items():
                    z.writestr(n, json.dumps(data) if n == "document.json" else d)
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 0.6)
            go("wm.properties_tab('LAYER')", 0.6)
            if os.environ.get("OANIM_PICTURES"):
                shot = oa_remote.call(session, "screenshot", max_size=2560)["result"]["png"]
                with open(os.path.join(os.environ["OANIM_PICTURES"], "checkbox_%d.png" % width), "wb") as f:
                    f.write(base64.b64decode(shot))
            places = get("_oanim.checkbox_places()")
            assert NAME in places, ("its name after its box", sorted(places))
            return places[NAME]

        box, end, right, column = shown(460)
        assert box == column and end <= right, ("wide: level with the fields", box, end, right, column)
        box, end, right, column = shown(230)
        assert column + (end - box) > right + 5, ("it wouldn't fit after the label column", box, end, right, column)
        assert box < column and end <= right + 1, ("narrow: its whole name shows", box, end, right, column)
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("checkbox names: no GL, skipped")
else:
    in_a_window()
print("checkbox names: ok")
