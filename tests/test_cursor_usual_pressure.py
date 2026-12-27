"""The Draw tool's cursor at the size the user's own hand draws: the usual pressure learned from their pen strokes
(wm/pen_usual.cc), what a brush makes of it (brush_outline_size), and, in a window, the cursor at that size while the pen
moves it and at the brush's full size once the mouse does.

Run with:  OpenAnimate --background --python tests/test_cursor_usual_pressure.py
"""

import json

import _oanim
import oanim

wm, ops = oanim.wm, oanim.ops

# --- What is learned ----------------------------------------------------------------------------------------------------
usual = _oanim.pen_usual_pressure
line = lambda pressures, step=5.0: [(i * step, 0.0, p) for i, p in enumerate(pressures)]
assert abs(usual() - 0.45) < 1e-6, ("before any stroke", usual())
# A dot, or a line too short to tell, teaches nothing; nor does a pen that stays in place pressing hard.
assert abs(usual([[(0.0, 0.0, 1.0)] * 40, line([1.0] * 3, 2.0)]) - 0.45) < 1e-6
# One heavy stroke hardly moves it; as many as there were to begin with, and it is theirs.
assert abs(usual([line([0.9] * 20)]) - 0.45) < 1e-6
assert abs(usual([line([0.3] * 20)] * 12) - 0.3) < 1e-6
# A stroke counts by the middle of its length: its soft ends and a long pause pressing hard don't.
swell = [0.0, 0.1, 0.2] + [0.6] * 20 + [0.2, 0.1, 0.0]
assert abs(usual([line(swell) + [(125.0, 0.0, 1.0)] * 50] * 25) - 0.6) < 1e-5, usual()
# Only the last strokes count.
assert abs(usual([line([0.5] * 20)] * 25) - 0.5) < 1e-6


# --- What a brush makes of it --------------------------------------------------------------------------------------------
def dynamics(**of):
    assert ops.brush.setting_set(setting="dynamics", value=json.dumps(of), target="TOOL") == {"FINISHED"}


size = _oanim.brush_outline_size
dynamics(size={"pressure": {"min": 0.2, "max": 1.0}})
assert abs(size(0.5) - 0.6) < 1e-5 and abs(size(1.0) - 1.0) < 1e-6, (size(0.5), size(1.0))
dynamics(size={"pressure": {"min": 0.0, "max": 1.0}, "random": {"min": 0.5, "max": 1.0}})
assert abs(size(0.5) - 0.375) < 1e-5, ("a random size's middle", size(0.5))
dynamics(opacity={"pressure": {"min": 0.0, "max": 1.0}})
assert size(0.3) == 1.0, "a size that doesn't follow the pressure is the brush's"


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
    work = tempfile.mkdtemp(prefix="oanim_usual_pressure_")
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
            out = oa_remote.run(session, "import oanim, _oanim, json\nwm, ops = oanim.wm, oanim.ops\n" + code)
            time.sleep(wait)
            return out.strip()

        drawn = lambda: json.loads(go("print(json.dumps(_oanim.brush_cursor_last()))", 0.0))
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw()", 0.5)
        go("wm.set_draw(line_width=0.2)\nops.brush.setting_set(setting='dynamics', target='TOOL', "
           "value=json.dumps({'size': {'pressure': {'min': 0.0, 'max': 1.0}}}))", 0.3)
        for kind in ("vector", "raster"):
            if kind == "raster":
                go("ops.layer.new_raster()", 0.3)
                go("ops.wm.tool_draw()", 0.3)
                go("wm.set_draw(line_width=0.2)\nops.brush.setting_set(setting='dynamics', target='TOOL', "
                   "value=json.dumps({'size': {'pressure': {'min': 0.0, 'max': 1.0}}}))", 0.3)
            press = 0.3 if kind == "vector" else 0.7
            go("wm.mouse_simulate(600, 500, None, True)", 0.2)
            go("wm.mouse_simulate(640, 500, None, True)", 0.2)
            full = drawn()
            assert full > 20.0, (kind, "the mouse: the brush's full size", full)
            for k in range(13 if kind == "vector" else 25):
                y = 380 + 6 * k
                pen = lambda i: "pen=[(%r, %r, %r)]" % (500.0 + 10 * i, float(y), press)
                go("wm.mouse_simulate(500, %d, 0, True, %s)" % (y, pen(0)), 0.03)
                for i in range(1, 7):
                    go("wm.mouse_simulate(%d, %d, None, True, %s)" % (500 + 10 * i, y, pen(i)), 0.02)
                go("wm.mouse_simulate(560, %d, 0, False, %s)" % (y, pen(6)), 0.04)
            time.sleep(0.4)
            learned = float(go("print(_oanim.pen_usual_pressure())", 0.0))
            assert abs(learned - press) < 0.02, (kind, "learned from the strokes", learned, press)
            assert abs(drawn() / full - press) < 0.03, (kind, "the pen's cursor", drawn(), full, press)
            # The mouse moves: its full size again.
            go("wm.mouse_simulate(700, 520, None, True)", 0.2)
            assert abs(drawn() - full) < 0.5, (kind, "the mouse after the pen", drawn(), full)
        kept = [os.path.join(d, "pen-pressure.txt") for d, _, names in os.walk(env["LOCALAPPDATA"])
                if "pen-pressure.txt" in names]
        assert len(kept) == 1 and len(open(kept[0]).read().split()) == 25, ("kept for the next start", kept)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("cursor_usual_pressure: no GL, the window part skipped")
else:
    in_a_window()
    print("cursor_usual_pressure: in a window")
print("cursor_usual_pressure: ok")
