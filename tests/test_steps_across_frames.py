"""Undo where an edit crosses frames. A point of a frame-by-frame drawing dragged in Pose, or while playing and cancelled,
changes nothing and makes no step. Pixels lifted for Transform Pixels are applied when another frame is gone to, and
undone back on frame 0, a step at a time.

The drags need frames drawn between moves: run in a window (where there is GL), this starts a private copy of the same
build and drives it over remote control.

Run with:  OpenAnimate --background --python tests/test_steps_across_frames.py
"""

import _oanim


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
    work = tempfile.mkdtemp(prefix="oanim_steps_across_")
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
                                "L = oanim.data.layers\nlayer = L.active\n" + code)
            time.sleep(wait)
            return out.strip()

        def get(expression):
            return json.loads(go("import json\nprint(json.dumps(%s))" % expression, 0.0))

        def mouse(at, button=None, down=True, keys="", wait=0.1):
            go("wm.mouse_simulate(%f, %f, %r, %r%s)" % (at[0], at[1], button, down, keys), wait)

        steps = lambda: get("wm.undo_history()[1]")

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        def drag(a, b):
            mouse(a)
            mouse(a, 0, True)
            for i in range(1, 5):
                mouse((a[0] + (b[0] - a[0]) * i / 4, a[1] + (b[1] - a[1]) * i / 4), None, True)
            mouse(b, 0, False, wait=0.3)

        # Where the document's places are on the screen, by a box drawn between two of them.
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_shape(shape='BOX')", 0.5)
        p, q = (500, 300), (650, 450)
        mouse(p)
        mouse(p, 0, True)
        mouse((600, 400), None, True)
        mouse(q, None, True)
        mouse(q, 0, False, wait=0.4)
        box = get("[list(p.pos) if hasattr(p, 'pos') else list(p)[:2] for p in layer.points]")
        left, right, low, high = min(x for x, _ in box), max(x for x, _ in box), min(y for _, y in box), max(y for _, y in box)
        scale = (q[0] - p[0]) / (right - left)
        at = lambda x, y: (p[0] + (x - left) * scale, p[1] + (high - y) * scale)

        def scene(extra=""):
            go("ops.wm.read_homefile(confirmed='1')\nlayer = L.active\n"
               "layer.add_curve([(-1, -1), (1, -1), (1, 1), (-1, 1)], closed=True, fill=True)\n"
               "ops.mesh.select_none()\n" + extra, 0.5)
            return at

        # A frame-by-frame drawing's point moved in Pose, or while playing and cancelled: nothing changed, no step.
        frames = ("ops.wm.tool_select()\nops.layer.convert_to_fbf()\ndoc.frame_current = 13\nops.fbf.drawing_new()\n"
                  "doc.frame_current = 6\nwm.set_edit_mode('POSE')")
        for end, playing in (("Return", False), ("Escape", True)):
            scene(frames)
            mouse(at(1, 1))
            mouse(at(1, 1), 0, True)
            mouse(at(1, 1), 0, False, wait=0.3)
            was = steps()
            if playing:
                go("ops.screen.animation_play()", 0.05)
            go("wm.key_press_simulate('G')", 0.1)
            for i in range(12 if playing else 3):
                mouse((at(1, 1)[0] + 5 * i, at(1, 1)[1] + 3 * i), wait=0.05)
            go("wm.key_press_simulate(%r)" % end, 0.2)
            go("ops.screen.animation_cancel()", 0.2)
            assert steps() == was, (end, get("wm.undo_history()[0][-2:]"))

        # Pixels lifted, then another frame gone to: applied there, and undone back on frame 0, step by step.
        scene("ops.layer.new_raster()")
        go("ops.wm.tool_draw(mode='FREEHAND')\nops.draw.preset_load(name='Ink')", 0.3)
        drag(at(-0.6, -0.4), at(0.6, 0.3))
        go("ops.wm.tool_select()\nops.raster.select_all()\nops.raster.transform_start()", 0.4)
        go("doc.frame_current = 12", 0.4)
        assert get("wm.undo_history()[0][-1]") == "Apply Transform", get("wm.undo_history()[0][-3:]")
        was = steps()
        for undone in (1, 2):
            go("ops.ed.undo()", 0.4)
            assert (steps(), get("doc.frame_current")) == (was - undone, 0), (undone, steps(), was, get("doc.frame_current"))
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("steps_across_frames: no GL, the drag skipped")
else:
    in_a_window()
print("steps_across_frames: ok")
