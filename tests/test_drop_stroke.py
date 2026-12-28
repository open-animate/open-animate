"""Esc while a stroke is drawn drops it (in a window, a private copy): a line, one held to a shape, the Fill
Pen, the erasers, and a brush and its eraser on a raster layer. Nothing is changed, no undo step is made, and
the next stroke draws as ever.

Run with:  OpenAnimate --background --python tests/test_drop_stroke.py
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
    work = tempfile.mkdtemp(prefix="oanim_drop_")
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

        def get(expression):
            return json.loads(go("print(json.dumps(%s))" % expression, 0.0).splitlines()[-1])

        def mouse(at, more="", wait=0.04):
            go("wm.mouse_simulate(%f, %f%s)" % (at[0], at[1], more), wait)

        def state():
            """The drawing, its pixels and the undo steps."""
            return get("[len(L.active.points), [p[:2] for p in L.active.points], L.active.shape_count, "
                       "[list(L.active.raster_pixel(x / 10, y / 200)) for x in (-1, 0, 1) for y in range(-200, 201)] "
                       "if L.active.type == 'RASTER' else 0, wm.undo_history()[1]]")

        def draw(end, hold=0.0):
            a, b = (480, 330), (760, 380)
            mouse(a)
            mouse(a, ", 0, True")
            for i in range(1, 7):
                mouse((a[0] + (b[0] - a[0]) * i / 6, a[1] + (b[1] - a[1]) * i / 6), ", None, True")
            if hold:
                time.sleep(hold)
                mouse((b[0] + 4, b[1]), ", None, True", 0.2)
            if end == "Escape":
                go("wm.key_press_simulate('Escape')", 0.15)
            # (On after it with the button still down: nothing begins again.)
            mouse((b[0] + 40, b[1] + 30), ", None, True")
            mouse((b[0] + 40, b[1] + 30), ", 0, False", 0.25)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        art = "L.active.add_primitive('CIRCLE', [(-0.5, -0.4), (0.5, 0.4)], fill=True)\nops.mesh.select_none()\n"
        ink = "ops.wm.tool_draw(mode='FREEHAND')\nops.draw.preset_load(name='Ink')"
        for what, make, tool in (
                ("a line", "", "ops.wm.tool_draw(mode='FREEHAND')"),
                ("a line held to a shape", "", "ops.wm.tool_draw(mode='FREEHAND')\nwm.set_draw(hold_shape=True)"),
                ("the Fill Pen", art, "ops.wm.tool_draw(mode='FILL_PEN')"),
                ("the Fill Eraser", art, "ops.wm.tool_draw(mode='FILL_ERASER')"),
                ("the Stroke Eraser", art, "ops.wm.tool_draw(mode='STROKE_ERASER')"),
                ("the Trimmer", art + "L.active.add_primitive('CIRCLE', [(-0.1, -0.5), (0.9, 0.3)], fill=True)\nops.mesh.select_none()\n",
                 "ops.wm.tool_draw(mode='TRIMMER')"),
                ("a brush on a raster layer", "ops.layer.new_raster()\n", ink),
                ("a raster layer's eraser", "ops.layer.new_raster()\n" + "ops.mesh.select_none()\n", ink)):
            go("ops.wm.read_homefile(confirmed='1')\n" + make, 0.4)
            go(tool, 0.4)
            hold = 1.2 if "held" in what else 0.0
            if "raster layer's eraser" in what:
                draw("")
                go("wm.set_draw(raster_erase=True)")
            before = state()
            said = get("wm.banner_report()[0]")
            draw("Escape", hold)
            assert state() == before, (what, "changed something", state()[4], before[4])
            told = get("wm.banner_report()")
            assert told[0] != said and "dropped" in told[3], (what, told)
            draw("", hold)
            after = state()
            assert after[:4] != before[:4] and after[4] == before[4] + 1, (what, "the next stroke did nothing")
            go("wm.set_draw(raster_erase=False, hold_shape=False)")
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("drop stroke: no GL, skipped")
else:
    in_a_window()
print("drop stroke tests passed")
