"""Several shapes or points picked and one of their numbers dragged in Properties, then Esc or a right click (in a window, a
private copy): each has its own colour, line width or opacity back, not the active one's, and no undo step is made.

Run with:  OpenAnimate --background --python tests/test_window_several_picked.py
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
    work = tempfile.mkdtemp(prefix="oanim_put_back_")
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
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.03)

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)
            time.sleep(0.08)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.12)

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.12)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        def bones():
            return get("[{k: v for k, v in b.items() if not k.startswith('select')} for b in L.active.bones]")

        def unsaved():
            return get("list(_oanim.file_state())")[1]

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

        def layout(areas, parts):
            """The file open now, opened again with its window laid out so."""
            path = os.path.join(work, "laid.oanim")
            go("ops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                files = {n: z.read(n) for n in z.namelist()}
            data = json.loads(files["document.json"])
            data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
                {"name": "Layout", "kind": "LAYOUT", "areas": areas, "layout": parts, "floating": []}]}
            files["document.json"] = json.dumps(data).encode()
            with zipfile.ZipFile(path, "w") as z:
                for name, text in files.items():
                    z.writestr(name, text)
            return path

        def drag_held(a, by, steps_=5):
            mouse(*a)
            mouse(*a)
            mouse(*a, ", 0, True")
            for t in range(1, steps_ + 1):
                mouse(a[0] + by[0] * t / steps_, a[1] + by[1] * t / steps_, ", None, True")
            return a[0] + by[0], a[1] + by[1]

        def let_go(at, how=""):
            if how == "Escape":
                key("Escape")
            elif how == "right":
                mouse(*at, ", 1, True")
                mouse(*at, ", 1, False")
            mouse(*at, ", 0, False")
            time.sleep(0.2)

        path = layout([{"id": 1, "type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 200.0}, {"id": 2, "type": "PROPERTIES"}],
                      {"split": "X", "ratio": .7, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]})
        TWO = ("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nops.layer.new(); l = L.active; l.name = 'Two'\n"
               "wm.set_draw(fill_color=(.9, .2, .2, 1), line_color=(0, 0, 0, 1), line_width=.02)\n"
               "l.add_curve([(-.6, -.2), (-.2, -.2), (-.2, .2), (-.6, .2)], closed=True, fill=True)\n"
               "wm.set_draw(fill_color=(.2, .2, .9, .5), line_color=(0, .6, 0, 1), line_width=.05)\n"
               "l.add_curve([(.2, -.2), (.6, -.2), (.6, .2), (.2, .2)], closed=True, fill=True)\n"
               "ops.wm.tool_select(); ops.mesh.select_none(); ops.mesh.select_all(); wm.properties_tab('SHAPE')" % path)
        looks = lambda: get("[[l.shape_style(i)[k] for k in ('fill', 'line', 'line_width')] for l in [L.active] for i in (0, 1)]")
        picker = lambda: get("_oanim.color_picker()")

        # --- The colour picker: a colour dragged on both, then Esc
        for x, which in ((1530, 0), (1390, 1)):
            go(TWO, 0.5)
            was, n = looks(), steps()
            click(x, 328)
            assert picker()["open"], "no colour picker"
            box = picker()["places"]["page:HSVRGB"]
            click((box[0] + box[2]) / 2, (box[1] + box[3]) / 2)
            box = picker()["places"]["track:Red"]
            y, wide = (box[1] + box[3]) / 2, box[2] - box[0]
            let_go(drag_held((box[0] + wide * .8, y), (-wide * .5, 0)))
            now = looks()
            assert now[0][which] == now[1][which] != was[0][which], (which, was, now)
            key("Escape")
            assert not picker()["open"] and looks() == was and steps() == n, (which, was, looks(), steps())

        # --- Line Width dragged on both, then let go of
        for how in ("Escape", "right", ""):
            go(TWO, 0.5)
            was, n = looks(), steps()
            at = drag_held((1460, 359), (40, 0))
            now = looks()
            assert now[0][2] == now[1][2] > .0501, now
            let_go(at, how)
            if how:
                assert looks() == was and steps() == n, (how, was, looks(), steps())
            else:
                assert looks() == now and steps() == n + ["Line Width"], (looks(), steps())

        # --- Selected Points' Opacity and Width, the points' own unlike each other
        points = lambda: [(p.get("opacity", 1.0), p.get("radius", 1.0)) for p in saved()]

        def saved():
            path = os.path.join(work, "now.oanim")
            go("ops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                layers = json.loads(z.read("document.json"))["document"]["layers"]
            return next(l for l in layers if l["name"] == "Two")["drawing"]["points"]

        for y, which in ((486, 0), (455, 1)):
            for how in ("Escape", "right"):
                go(TWO + "\nops.mesh.select_none(); l.select_points([0, 1, 2, 3])\n"
                         "ops.mesh.points_mean_set(what='OPACITY', value='.4')\nops.mesh.points_mean_set(what='WIDTH', value='.7')\n"
                         "ops.mesh.select_all()", 0.5)
                was, n = points(), steps()
                at = drag_held((1450, y), (40, 0))
                assert points()[0][which] > was[0][which] + .01, (y, was, points())
                let_go(at, how)
                assert points() == was and steps() == n, (y, how, was, points(), steps())

        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window several picked: no GL, skipped")
else:
    in_a_window()
print("window several picked: ok")
