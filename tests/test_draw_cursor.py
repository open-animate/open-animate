"""The Draw tool's cursor: with Brush Outline on, the brush's own takes the place of the mouse's arrow (four ticks round a
brush too thin for a circle), and neither shows while a line is drawn; with it off the arrow stays.

Where it shows (over the drawing, not over the header or a panel, on vector and raster layers) needs frames drawn: run in a
window (where there is GL), this starts a private copy of the same build and drives it over remote control.

Run with:  OpenAnimate --background --python tests/test_draw_cursor.py
"""

import _oanim
import oanim

wm = oanim.wm

wide, thin = _oanim.brush_cursor(20.0, False), _oanim.brush_cursor(0.4, False)
assert wide[0] and wide[1] > 0, ("the circle in the arrow's place", wide)
assert thin[0] and thin[1] > 0, ("a thin brush still has a cursor", thin)
assert _oanim.brush_cursor(20.0, True) == (True, 0), "neither while a line is drawn"
wm.set_draw(cursor_circle=False)
assert _oanim.brush_cursor(20.0, False) == (False, 0), "no circle: the arrow stays"
wm.set_draw(cursor_circle=True)


def in_a_window():
    import json
    import os
    import shutil
    import subprocess
    import sys
    import tempfile
    import time
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_draw_cursor_")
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
            out = oa_remote.run(session, "import oanim, _oanim\nwm, ops, doc = oanim.wm, oanim.ops, oanim.data.document\n"
                                "layer = oanim.data.layers.active\n" + code)
            time.sleep(wait)
            return out.strip()

        def get(expression):
            return json.loads(go("import json\nprint(json.dumps(%s))" % expression, 0.0))

        def mouse(at, button=None, down=True, keys="", wait=0.1):
            go("wm.mouse_simulate(%f, %f, %r, %r%s)" % (at[0], at[1], button, down, keys), wait)

        shown = lambda: go("print(wm.cursor_shown())", 0.0)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw()", 0.5)
        over = (700, 400)
        # The panel right of the view: just past where the brush's cursor ends.
        mouse(over, wait=0.3)
        edge = next(x for x in range(over[0], 8000, 40) if (mouse((x, over[1]), wait=0.12), shown())[1] != "hidden")
        assert edge > over[0] + 100, edge
        panel = (edge + 20, over[1])
        for kind in ("vector", "raster"):
            if kind == "raster":
                go("ops.layer.new_raster()", 0.3)
                go("ops.wm.tool_draw()", 0.3)
            mouse(over, wait=0.3)
            assert shown() == "hidden", (kind, go("print(wm.tool())"), shown())
            mouse(over, 0, True)
            for i in range(1, 6):
                mouse((over[0] + 20 * i, over[1]), None, True)
            assert shown() == "hidden", (kind, "while drawing", shown())
            mouse((over[0] + 100, over[1]), 0, False, wait=0.3)
            assert shown() == "hidden", (kind, "after the line", shown())
            mouse(panel, wait=0.3)
            assert shown() != "hidden", (kind, "over a panel")
            mouse(over, wait=0.2)
            go("wm.set_draw(cursor_circle=False)", 0.2)
            assert shown() != "hidden", (kind, "Brush Outline off")
            go("wm.set_draw(cursor_circle=True)", 0.2)
            go("ops.wm.tool_select()", 0.3)
            assert shown() != "hidden", (kind, "another tool")
            go("ops.wm.tool_draw()", 0.3)
        # Up over the header, the arrow for its buttons, whatever is under it.
        up = [y for y in range(20, 200, 6) if (mouse((over[0], y), wait=0.12), shown())[1] != "hidden"]
        assert up and up == list(range(20, up[-1] + 1, 6)) and up[-1] < 180, ("the header down to one height", up)
        # Away from the setup frame nothing can be drawn.
        go("doc.frame_current = 5", 0.3)
        mouse(over, wait=0.3)
        assert shown() != "hidden", "off the setup frame"
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("draw_cursor: no GL, the window part skipped")
else:
    in_a_window()
    print("draw_cursor: in a window")
print("draw_cursor: ok")
