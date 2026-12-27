"""Moved to a monitor of another scale, the interface takes that one's: its text and buttons, the areas beside the viewport
and the windows floating over them all as much bigger, and back as they were on the way back. Brush Settings opens at a
size that goes with the scale.

That needs a window: run in one (where there is GL), this starts a private copy of the same build and drives it over
remote control. OANIM_PICTURES names a folder to keep a picture of each scale in.

Run with:  OpenAnimate --background --python tests/test_display_scale.py
"""
import base64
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
    work = tempfile.mkdtemp(prefix="oanim_display_scale_")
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
        go("ops.wm.read_homefile(confirmed='1')", 0.6)
        unit = oa_remote.call(session, "screenshot", max_size=8000)["result"]["scale"]

        def area(name):
            """An area's size, in the interface's units."""
            shot = oa_remote.call(session, "screenshot", area=name, max_size=8000)["result"]
            return shot["width"] / unit, shot["height"] / unit

        def moved(scale):
            go("_oanim.display_scale_simulate(%f)" % scale, 0.8)

        def picture(name):
            if os.environ.get("OANIM_PICTURES"):
                with open(os.path.join(os.environ["OANIM_PICTURES"], name), "wb") as f:
                    f.write(base64.b64decode(oa_remote.call(session, "screenshot", max_size=2560)["result"]["png"]))

        def brushes():
            x0, y0, x1, y1 = get("_oanim.brush_window_places()")["window"]
            return x1 - x0, y1 - y0

        def near(a, b, by=3):
            return abs(a - b) <= by

        def sizes():
            return area("Properties"), area("Layers"), area("Timeline")

        monitor, interface = get("_oanim.interface_scales()")
        most = get("list(_oanim.window_size())")
        by = 1.25
        before = sizes()
        moved(monitor * by)
        assert near(get("_oanim.interface_scales()")[1], interface * by, 1e-3), get("_oanim.interface_scales()")
        bigger = sizes()
        for (w, h), (w2, h2) in zip(before[:2], bigger[:2]):
            assert near(w2, w * by), ("the areas beside the viewport as much wider", before, bigger)
        assert near(bigger[2][1], before[2][1] * by), ("the timeline as much taller", before, bigger)

        # --- Brush Settings opened there goes with the scale, and with the way back
        go("wm.brush_settings_open('TOOL', 'SETTINGS')", 0.6)
        picture("scale_bigger.png")
        room = [680 * interface * by, 645 * interface * by]
        now = brushes()
        assert near(now[0], min(room[0], most[0])) and near(now[1], min(room[1], most[1]), 30), (now, room, most)
        moved(monitor)
        picture("scale_back.png")
        assert near(get("_oanim.interface_scales()")[1], interface, 1e-3)
        after = brushes()
        assert near(after[0], now[0] / by) and near(after[1], now[1] / by), ("a floating window too", now, after)
        for (w, h), (w2, h2) in zip(before, sizes()):
            assert near(w, w2) and near(h, h2), ("back as they were", before, sizes())
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("display scale: no GL, skipped")
else:
    in_a_window()
print("display scale: ok")
