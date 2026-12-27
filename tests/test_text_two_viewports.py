"""Text typed on the canvas with two viewports open, as only a window shows it (a private copy): the viewport it began in has
the caret and the keys until it ends, by Esc, by a click in the other or by that viewport being closed.

Run: OpenAnimate --background --python tests/test_text_two_viewports.py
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
    work = tempfile.mkdtemp(prefix="oanim_text_two_")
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
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.035)

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)
            time.sleep(0.08)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.07)
            if held:
                # (Its Ctrl or Shift is held until another event says it is not.)
                go("wm.key_press_simulate('Left Shift')", 0.05)

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.07)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        body = lambda: get("L.active.text_body")
        runs = lambda setting: get("[[r['text'], r[%r]] for r in L.active.text_runs]" % setting)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        def lay(*views):
            """A file opened with these two viewports side by side, a Text tab, and another workspace with no viewport."""
            path = os.path.join(work, "laid.oanim")
            go("ops.wm.read_homefile(confirmed='1')\nops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                files = {n: z.read(n) for n in z.namelist()}
            data = json.loads(files["document.json"])
            data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
                {"name": "Layout", "kind": "LAYOUT", "floating": [],
                 "areas": [dict({"id": i + 1, "type": "VIEWPORT"}, **v) for i, v in enumerate(views)] +
                          [{"id": 3, "type": "PROPERTIES"}],
                 "layout": {"split": "X", "ratio": 0.75, "parts": [
                     {"split": "X", "ratio": 0.5, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]},
                     {"areas": [3]}]}},
                {"name": "Other", "kind": "LAYOUT", "floating": [], "areas": [{"id": 4, "type": "PROPERTIES"}],
                 "layout": {"areas": [4], "central": True}}]}
            files["document.json"] = json.dumps(data).encode()
            with zipfile.ZipFile(path, "w") as z:
                for name, text in files.items():
                    z.writestr(name, text)
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 0.4)
            new()

        def new():
            """One text alone, the Edit Text tool on, the Text tab shown."""
            go("ops.wm.tool_edit_text()\nfor l in L.all():\n    if l.type == 'TEXT':\n        L.active = l\n        ops.layer.delete()\n"
               "ops.layer.select_none()\nops.layer.new_text(text='Hello world', size='0.5', x='-1', y='0.3')", 0.25)
            go("ops.wm.tool_edit_text()\nwm.properties_tab('TEXT')", 0.25)

        def drag(x, y, to):
            mouse(x, y)
            mouse(x, y, ", 0, True")
            for i in (1, 2, 3):
                mouse(x + (to - x) * i / 3, y, ", None, True")
            mouse(to, y, ", 0, False")
            time.sleep(0.1)

        # Of each viewport: a place in the text, one off it, where "Hello" begins and ends, a side handle and a unit's pixels.
        camera = {"at": (480, 455), "off": (300, 720), "hello": (162, 335), "handle": (545, 455), "unit": 146.4}
        beside = dict(camera, at=(1080, 455), off=(900, 720), hello=(762, 935), handle=(1145, 455))
        far = {"at": (420, 455), "off": (300, 720), "hello": (188, 330), "handle": (500, 455), "unit": 120.0}
        near = {"at": (1010, 510), "off": (900, 760), "hello": (712, 1185), "handle": (699, 505), "unit": 400.0}
        both_ways = lambda a, b: ((a, b), (b, a))
        for views, places in ((({"camera_view": True},) * 2, both_ways(camera, beside)),
                              (({"zoom": 120.0, "center": [0.0, 0.0]}, {"zoom": 400.0, "center": [-0.5, 0.1]}),
                               both_ways(far, near))):
            lay(*views)
            for here, there in places:
                n = len(steps())
                # Typed, and ended by Esc: one step, taken back by one Ctrl Z.
                click(*here["at"])
                for letter in "abc":
                    type_in(letter)
                typed = body()
                assert len(typed) == len("Hello world") + 3 and "abc" in typed and len(steps()) == n, (here, typed, steps()[n:])
                key("Escape")
                assert steps()[n:] == ["Edit Text"] and body() == typed, (here, steps()[n:])
                key("Z", ctrl=True)
                assert body() == "Hello world" and len(steps()) == n, (here, body(), steps()[n:])
                # Letters picked by keys, then by the mouse, and what is typed in their place; Ctrl Z there steps back.
                go("ops.wm.tool_edit_text()")
                click(*here["at"])
                key("Home")
                for _ in range(5):
                    key("Right", shift=True)
                type_in("Jolly")
                assert body() == "Jolly world", (here, body())
                key("Z", ctrl=True)
                assert body() == "Hello world", (here, body())
                drag(here["hello"][0], here["at"][1], here["hello"][1])
                type_in("Bye")
                assert body() in ("Bye world", "Byeworld"), (here, body())
                # A click in the other viewport, off the text: done, and nothing more is typed.
                click(*there["off"])
                assert len(steps()) == n + 1 and steps()[-1] == "Edit Text", (here, steps()[n:])
                typed = body()
                type_in("x")
                assert body() == typed and len(steps()) == n + 1, (here, body(), steps()[n:])
                # On the text there: done here, and typing there.
                click(*here["at"])
                type_in("i")
                click(there["hello"][0], there["at"][1])
                assert len(steps()) == n + 2 and body().count("i") == 1, (here, steps()[n:], body())
                type_in("j")
                assert body().startswith("j"), (here, body())
                key("Escape")
                assert steps()[n:] == ["Edit Text"] * 3, (here, steps()[n:])
                # A side handle dragged goes where the mouse is in its own viewport.
                new()
                n = len(steps())
                x, y = here["handle"]
                inward = 80 if here is near else -80
                drag(x, y, x + inward)
                width = get("L.active.text_box_width")
                assert abs(width - (2.678 - 80 / here["unit"])) < 0.03, (here, width)
                assert steps()[n:] == ["Text Box Width"], (here, steps()[n:])
                new()

        # Its viewport closed (the grip's menu): done, and the one left types.
        n = len(steps())
        click(*near["at"])
        type_in("k")
        click(614, 39, 1)
        menu = get("_oanim.menu_open()")
        click(menu[0] + 40, menu[3] - 14)
        time.sleep(0.3)
        assert steps()[n:] == ["Edit Text"] and "k" in body(), (steps()[n:], body())
        click(600, 455)
        type_in("m")
        assert "m" in body() and "k" in body(), body()
        # Another workspace shown, by a script as it is typed: done, and the keys are the app's again.
        go("ops.screen.workspace_cycle_next()", 0.4)
        assert steps()[n:] == ["Edit Text"] * 2, steps()[n:]
        key("Z", ctrl=True)
        assert "m" not in body() and steps()[n:] == ["Edit Text"], (body(), steps()[n:])
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("text two viewports: no GL, skipped")
else:
    in_a_window()
print("text two viewports: ok")
