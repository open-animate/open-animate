"""The Preferences window's own undo (in a window, a private copy): settings changed one straight after the other, going from
field to field with Tab or a click, are a step each, and one given up is none.

Run with:  OpenAnimate --background --python tests/test_window_preferences_undo.py
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

import _oanim

def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_preferences_undo_")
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

        # --- Two settings, straight from one to the next: Ctrl Z takes back the last alone, then the first
        TEXT, GREYED, WEIGHT, SPACING = (1000, 615), (1000, 640), (1000, 689), (1000, 713)
        go("_oanim.preferences_window_open('themes', '')", 0.8)

        def theme():
            return json.loads(go("print(_oanim.preferences_json())", 0))["theme"]

        def changed(was, now):
            """The settings that differ (a colour's name, or the setting's)."""
            flat = [{**{k: v for k, v in t.items() if k != "named"}, **t["named"]} for t in (was, now)]
            return {k for k in {**flat[0], **flat[1]} if flat[0].get(k) != flat[1].get(k)}

        def typed(text):
            key("A", ctrl=True)
            key("F13")  # (Ctrl let go of.)
            go("wm.text_simulate(%r)" % text, 0.12)

        def undone():
            mouse(1000, 208)
            key("Z", ctrl=True)
            key("F13")
            return theme()

        def swatch(at):
            return 854, at[1]

        def red(at, across):
            """`at`'s picker opened, Red pressed at `across` after another place (one change), and a click outside."""
            click(*swatch(at))
            places = get("_oanim.color_picker()")["places"]
            x0, y0, x1, y1 = places["track:Red"]
            for part in (.55, across):
                click(x0 + (x1 - x0) * part, (y0 + y1) / 2)
            click(500, 600)

        def code(at, text):
            click(*at)
            typed(text)

        click(*swatch(TEXT))
        x0, y0, x1, y1 = get("_oanim.color_picker()")["places"]["page:HSVRGB"]
        click((x0 + x1) / 2, (y0 + y1) / 2)
        key("Escape")

        def tab(**held):
            key("Tab", **held)
            key("F13")

        for what, first, on, second in (
                ("codes, Tab", lambda: code(TEXT, "#AA1122"), tab, lambda: typed("#22AA33")),
                ("codes, a click", lambda: code(TEXT, "#AA1122"), None, lambda: code(GREYED, "#22AA33")),
                ("numbers, Tab", lambda: code(WEIGHT, "600"), tab, lambda: typed("4")),
                ("numbers, Shift Tab", lambda: code(SPACING, "4"), lambda: tab(shift=True), lambda: typed("600")),
                ("two drags", lambda: drag(SPACING, (40, 0), ""), None, lambda: drag(WEIGHT, (40, 0), "")),
                ("two pickers", lambda: red(TEXT, .3), None, lambda: red(GREYED, .8))):
            time.sleep(0.5)
            was = theme()
            first()
            if on:
                on()
            second()
            key("Return")
            both = theme()
            back = undone()
            again = undone()
            assert len(changed(was, both)) == 2, (what, changed(was, both))
            assert len(changed(back, both)) == 1 and len(changed(was, back)) == 1, (what, changed(back, both), changed(was, back))
            assert again == was, (what, changed(was, again))

        # --- One given up, then the next: a single step
        time.sleep(0.5)
        was = theme()
        code(TEXT, "#AA1122")
        key("Escape")
        code(GREYED, "#22AA33")
        key("Return")
        assert len(changed(was, theme())) == 1, changed(was, theme())
        assert undone() == was, changed(was, theme())

        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window preferences undo: no GL, skipped")
else:
    in_a_window()
print("window preferences undo: ok")
