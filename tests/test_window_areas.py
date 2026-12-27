"""Areas (a private copy): one floating alone keeps its place and size when the file is opened, its workspace duplicated or it is split;
a new one is a size to work in; Reset Layout hides none; and deleting another workspace leaves the tool.
Run: OpenAnimate --background --python tests/test_window_areas.py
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
    work = tempfile.mkdtemp(prefix="oanim_window_areas_")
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

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.25)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        def drag(a, by, end):
            """Dragged from `a`, and let go of, or first put back with Esc or a right click."""
            mouse(*a)
            mouse(*a)
            mouse(*a, ", 0, True")
            for t in (.3, .6, 1):
                mouse(a[0] + by[0] * t, a[1] + by[1] * t, ", None, True")
            b = (a[0] + by[0], a[1] + by[1])
            if end == "Escape":
                key("Escape")
            elif end == "right":
                mouse(*b, ", 1, True")
                mouse(*b, ", 1, False")
            mouse(*b, ", 0, False")
            time.sleep(0.2)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        def saved():
            path = os.path.join(work, "now.oanim")
            go("ops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                return json.loads(z.read("document.json"))

        def find(tree, name):
            """Every value kept under `name`, anywhere in a saved file."""
            if isinstance(tree, dict):
                return [v for k, v in tree.items() if k == name] + [x for v in tree.values() for x in find(v, name)]
            return [x for v in tree for x in find(v, name)] if isinstance(tree, list) else []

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

        def floats(i=0):
            return [[round(v) for v in f["position"] + f["size"]] for f in listed()[i].get("floating", [])]

        def nodes(node):
            return [x for p in node["parts"] for x in nodes(p)] if "parts" in node else [node["areas"]]

        # --- An area floating alone: opened, duplicated with its workspace, split
        go("ops.wm.read_homefile(confirmed='1')", 0.6)
        path = os.path.join(work, "floating.oanim")
        go("ops.wm.save_copy(filepath=%r)" % path)
        with zipfile.ZipFile(path) as z:
            files = {n: z.read(n) for n in z.namelist()}
        data = json.loads(files["document.json"])
        data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
            {"name": "Layout", "kind": "LAYOUT", "areas": [{"id": 1, "type": "VIEWPORT"}, {"id": 2, "type": "LAYERS"}],
             "layout": {"areas": [1], "central": True},
             "floating": [{"position": [300.0, 200.0], "size": [400.0, 300.0], "layout": {"areas": [2]}}]}]}
        files["document.json"] = json.dumps(data).encode()
        with zipfile.ZipFile(path, "w") as z:
            for n, d in files.items():
                z.writestr(n, d)
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 0.8)
        assert floats() == [[300, 200, 400, 300]], floats()
        menu(277, 10, 56)
        time.sleep(0.5)
        assert floats(0) == floats(1) == [[300, 200, 400, 300]], (floats(0), floats(1))
        menu(310, 210, 39)
        time.sleep(0.5)
        assert floats(1) == [[300, 200, 400, 300]], floats(1)
        assert [p["areas"] for p in listed()[1]["floating"][0]["layout"]["parts"]], listed()[1]["floating"]

        # --- New Area opens at a size to work in; Reset Layout shows every area
        go("ops.wm.read_homefile(confirmed='1')", 0.6)
        click(167, 12)
        mouse(200, 40)
        time.sleep(0.4)
        mouse(300, 42)
        mouse(450, 40)
        click(450, 40)
        time.sleep(0.5)
        (_, _, w, h), = floats()
        assert w > 300 and h > 200, floats()
        click(167, 12)
        click(200, 57)
        time.sleep(0.6)
        parts = nodes(listed()[0]["layout"])
        assert not floats() and len(parts) == 6 and all(len(p) == 1 for p in parts), parts

        # --- Another workspace deleted leaves the tool in hand
        go("ops.wm.read_homefile(confirmed='1')", 0.5)
        menu(277, 10, 56)
        time.sleep(0.4)
        go("ops.wm.tool_draw(mode='FREEHAND')", 0.3)
        menu(277, 10, 73)
        time.sleep(0.4)
        assert [w["name"] for w in listed()][0] == "Basic.001" and get("wm.tool()") == "DRAW", (get("wm.tool()"), listed())
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window areas: no GL, skipped")
else:
    in_a_window()
print("window areas: ok")
