"""Closing the area the window's layout hangs on gives its room to the others as any area's does, no empty hole left beside
them; a file saved with such a hole opens without it.
Run: OpenAnimate --background --python tests/test_window_main_area_closes.py
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile

import _oanim


def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_window_main_area_")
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

        def mouse(x, y, more=""):
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.06)

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)
            time.sleep(0.15)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.25)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        def saved():
            path = os.path.join(work, "now.oanim")
            go("ops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                return json.loads(z.read("document.json"))

        def menu(x, y, down):
            """The menu a right click opens there, its item `down` pixels from the top picked (from the end: negative)."""
            click(x, y, 1)
            time.sleep(0.2)
            box = get("_oanim.menu_open()")
            assert box, "no menu"
            click(box[0] + 40, box[1] + down if down > 0 else box[3] + down)
            time.sleep(0.4)

        def listed():
            return saved()["document"]["workspaces"]["list"]

        def nodes(node):
            return [x for p in node["parts"] for x in nodes(p)] if "parts" in node else [node["areas"]]

        def opened(layout, areas):
            """A file whose window is laid out so, opened."""
            path = os.path.join(work, "laid.oanim")
            go("ops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                files = {n: z.read(n) for n in z.namelist()}
            data = json.loads(files["document.json"])
            data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
                {"name": "Layout", "kind": "LAYOUT", "areas": [{"id": i, "type": t} for i, t in areas.items()],
                 "layout": layout, "floating": []}]}
            files["document.json"] = json.dumps(data).encode()
            with zipfile.ZipFile(path, "w") as z:
                for n, d in files.items():
                    z.writestr(n, d)
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 0.8)

        go("ops.wm.read_homefile(confirmed='1')", 0.6)
        both = {1: "VIEWPORT", 2: "VIEWPORT", 3: "TIMELINE"}
        parts = {"split": "Y", "ratio": 0.7, "parts": [
            {"split": "X", "ratio": 0.5, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]}, {"areas": [3]}]}

        # --- The first of two viewports closed: the second takes its room
        opened(parts, both)
        assert nodes(listed()[0]["layout"]) == [[1], [2], [3]], listed()[0]["layout"]
        menu(10, 40, -14)
        assert [x["id"] for x in listed()[0]["areas"]] == [2, 3], listed()[0]["areas"]
        left = listed()[0]["layout"]
        assert nodes(left) == [[2], [3]] and abs(left["ratio"] - 0.7) < 0.05, left

        # --- It is the main one now: closed in turn, the timeline has the window; opened again, the same
        menu(10, 40, -14)
        assert nodes(listed()[0]["layout"]) == [[3]], listed()[0]["layout"]
        path = os.path.join(work, "one.oanim")
        go("ops.wm.save_as_mainfile(filepath=%r)" % path)
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 0.8)
        now = listed()[0]
        assert [x["type"] for x in now["areas"]] == ["TIMELINE"] and len(nodes(now["layout"])) == 1, now["layout"]

        # --- A file saved with the hole, beside areas that are split themselves
        opened({"split": "X", "ratio": 0.5, "parts": [{"areas": [], "central": True}, {
            "split": "Y", "ratio": 0.7, "parts": [{"areas": [2]}, {"areas": [3]}]}]},
               {2: "VIEWPORT", 3: "TIMELINE"})
        left = listed()[0]["layout"]
        assert len(nodes(left)) == 2 and all(nodes(left)) and left["split"] == "Y", left

        # --- A workspace duplicated and gone to: neither loses an area
        opened(parts, both)
        menu(277, 10, 56)
        time.sleep(0.4)
        assert nodes(listed()[0]["layout"]) == [[1], [2], [3]], listed()[0]["layout"]
        assert len(nodes(listed()[1]["layout"])) == 3, listed()[1]["layout"]
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window main area closes: no GL, skipped")
else:
    in_a_window()
print("window main area closes: ok")
