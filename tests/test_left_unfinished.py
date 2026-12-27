"""Things left half way (in a window, a private copy): a colour picked with its picker still open is an unsaved change and
goes back with Esc even after a save; F's size put back when another tool takes over; Transform Pixels' box undone back to
from another tool; Extrude and Duplicate on a gradient's stop refused at once.
Run: OpenAnimate --background --python tests/test_left_unfinished.py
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
    work = tempfile.mkdtemp(prefix="oanim_unfinished_")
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

        def click(x, y):
            for more in ("", ", 0, True", ", 0, False"):
                mouse(x, y, more)

        def drag(a, b):
            mouse(*a)
            mouse(*a, ", 0, True")
            mouse((a[0] + b[0]) / 2, (a[1] + b[1]) / 2, ", None, True")
            mouse(*b, ", None, True")
            mouse(*b, ", 0, False")

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.25)

        def at(name, across=.5):
            x0, y0, x1, y1 = get("_oanim.color_picker()")["places"][name]
            return x0 + (x1 - x0) * across, (y0 + y1) / 2

        def color():
            return tuple(get("list(_oanim.document_background())"))

        def unsaved():
            return get("list(_oanim.file_state())")[1]

        def steps():
            return get("list(wm.undo_history())")

        def picked():
            """The background's red dragged, the picker left open."""
            click(*at("swatch:##color"))
            assert get("_oanim.color_picker()")["open"]
            click(*at("page:HSVRGB"))
            was = color()
            drag(at("track:Red", .9), at("track:Red", .2 if was[0] > .5 else .8))
            assert color() != was
            return was

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        go("ops.wm.read_homefile(confirmed='1')", 0.6)
        middle = (600, 400)

        # --- Opening another file with a picked colour not settled asks first
        other = os.path.join(work, "other.oanim")
        go("ops.wm.save_copy(filepath=%r)" % other)
        go("ops.wm.read_homefile(confirmed='1')\nL.active.add_curve([(0, 0), (.2, 0)])\nops.mesh.select_all()", 0.5)
        mine = os.path.join(work, "mine.oanim")
        go("ops.wm.save_as_mainfile(filepath=%r)" % mine, 0.4)
        assert not unsaved()
        picked()
        now = color()
        go("ops.wm.open_mainfile(filepath=%r)" % other, 0.4)
        assert get("list(_oanim.file_state())")[0] == mine and color() == now, "opened over the colour"
        key("Escape")

        # --- Saved with the picker open, then Esc: the colour goes back, as a change not saved
        go("ops.wm.read_homefile(confirmed='1')", 0.5)
        go("ops.wm.save_as_mainfile(filepath=%r)" % mine, 0.4)
        was = picked()
        go("ops.wm.save_mainfile()", 0.4)
        assert not unsaved(), "just saved"
        key("Escape")
        assert not get("_oanim.color_picker()")["open"] and color() == was and unsaved(), (color(), was, unsaved())

        # --- Another edit made while it is open holds the colour: Esc is a step, undone and redone to the same
        go("ops.wm.read_homefile(confirmed='1')", 0.5)
        was = picked()
        go("ops.layer.new()", 0.3)
        key("Escape")
        assert color() == was
        go("ops.ed.undo()", 0.2)
        go("ops.ed.redo()", 0.2)
        assert color() == was, (color(), was)

        # --- Esc with no step made meanwhile makes none
        n = len(steps()[0])
        picked()
        key("Escape")
        assert color() == was and len(steps()[0]) == n, steps()

        # --- F's size, left by another tool: put back, and the next stroke draws
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')", 0.5)
        size = get("wm.draw_settings()['line_width']")
        mouse(*middle)
        key("F")
        mouse(middle[0] + 30, middle[1])
        mouse(middle[0] + 60, middle[1])
        assert get("wm.draw_settings()['line_width']") > size * 1.5, "F sizes it"
        key("T")
        assert get("wm.draw_settings()['line_width']") == size
        go("ops.wm.tool_draw(mode='FREEHAND')", 0.3)
        n = get("len(L.active.points)")
        drag((middle[0] - 80, middle[1] + 60), (middle[0] + 80, middle[1] + 60))
        assert get("len(L.active.points)") > n, "the first press draws"
        assert get("wm.draw_settings()['line_width']") == size

        # --- Transform Pixels applied by taking the brush: undone, its box is worked on again, and undo goes on back
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new_raster()\nops.wm.tool_draw(mode='FREEHAND')", 0.5)
        drag((middle[0] - 80, middle[1]), (middle[0] + 80, middle[1] + 40))
        go("ops.raster.transform_start()", 0.3)
        go("ops.raster.transform_nudge_right_far()", 0.3)
        go("ops.wm.tool_draw(mode='FREEHAND')", 0.4)
        names, applied = steps()
        assert names[applied] == "Apply Transform", names
        for back in range(1, 4):
            go("ops.ed.undo()", 0.4)
            assert steps()[1] == applied - back, (steps(), back)
        for on in range(2, -1, -1):
            go("ops.ed.redo()", 0.4)
            assert steps()[1] == applied - on, (steps(), on)

        # --- E and Shift D on a gradient's stop: said at once, nothing to drag, no step
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new_gradient()\nops.wm.tool_select()\n"
           "ops.mesh.select_all()", 0.5)
        mouse(*middle)
        n, there = len(steps()[0]), get("L.active.points")
        for name, held in (("E", {}), ("D", {"shift": True})):
            mouse(*middle)
            said = get("wm.banner_report()")[0]
            key(name, **held)
            banner = get("wm.banner_report()")
            assert banner[0] != said and "stops" in banner[3], (name, said, banner)
            mouse(middle[0] + 60, middle[1] + 60)
            assert get("L.active.points") == there, name
            key("Return")
            assert get("L.active.points") == there and len(steps()[0]) == n, (name, steps())
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("left unfinished: no GL, skipped")
else:
    in_a_window()
print("left unfinished: ok")
