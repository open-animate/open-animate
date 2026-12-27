"""Shortcuts wait while a line is being drawn: Ctrl Z, the arrows or a tool's key pressed before the pen lifts change
nothing, and the line goes where it was begun (Ctrl Z took the step before back, and the line landed on another layer).
The same in every other drag with the button held.

The strokes need frames drawn between moves: run in a window (where there is GL), this starts a private copy of the same
build and drives it over remote control.

Run with:  OpenAnimate --background --python tests/test_stroke_keys_wait.py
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
    work = tempfile.mkdtemp(prefix="oanim_stroke_keys_")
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

        steps = lambda: get("wm.undo_history()[1]")

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        state = lambda: get("[[(l.name, len(l.points)) for l in oanim.data.layers.all()], layer.name, doc.frame_current, "
                            "wm.tool()]")
        # In a drag that draws no line: Sculpt. (First, before a line drawn leaves anything behind.)
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new()\nl = oanim.data.layers.active\n"
           "l.name = 'bent'\nl.add_curve([(x / 10, 0.0) for x in range(-8, 9)])\nops.layer.new()\n"
           "_oanim.layer_set_active(l.id)\nops.wm.tool_sculpt()", 0.8)
        places = lambda: get("[p[:2] for l in oanim.data.layers.all() if l.name == 'bent' for p in l.points]")
        flat = places()
        for key in ("'Z', ctrl=True", "'Right'", "'Delete'"):
            go("_oanim.layer_set_active([l for l in oanim.data.layers.all() if l.name == 'bent'][0].id)", 0.2)
            was = steps()
            at = [(620 + i * 4, 370 - i * 5) for i in range(14)]
            mouse(at[0])
            mouse(at[0], 0, True)
            for i, p in enumerate(at):
                mouse(p, None, True, wait=0.03)
                if i == 7:
                    go("wm.key_press_simulate(%s)" % key, 0.25)
                    assert get("doc.frame_current") == 0 and steps() == was, (key, "while sculpting")
            mouse(at[-1], 0, False, wait=0.4)
            assert places() != flat and steps() == was + 1, (key, "sculpted", steps() - was, places())
            go("wm.key_press_simulate('Z', ctrl=True)", 0.4)
            assert places() == flat and steps() == was, (key, "undone", steps() - was, places(), flat)
        print("sculpt", flush=True)

        for kind in ("layer.new", "layer.new_raster"):
            go("ops.wm.read_homefile(confirmed='1')\nops.%s()" % kind, 0.6)
            go("ops.wm.tool_draw(mode='FREEHAND')\nops.draw.preset_load(name='Ink')", 0.6)
            began = state()
            for key in ("'Z', ctrl=True", "'Right'", "'K'"):
                was = steps()
                at = [(450 + i * 14, 330 + 20 * (i // 4 % 3)) for i in range(20)]
                mouse(at[0])
                mouse(at[0], 0, True)
                for i, p in enumerate(at):
                    mouse(p, None, True, wait=0.03)
                    if i == 10:
                        go("wm.key_press_simulate(%s)" % key, 0.25)
                        now = state()
                        assert now[1:4] == began[1:4] and steps() == was, (kind, key, "while drawing", began, now, was, steps())
                mouse(at[-1], 0, False, wait=0.4)
                now = state()
                assert now[1:4] == began[1:4] and steps() == was + 1, (kind, key, "drawn", now)
                # Lifted, the keys work again.
                go("wm.key_press_simulate('Z', ctrl=True)", 0.4)
                assert steps() == was and state()[0] == began[0], (kind, key, "undone", state())
            print(kind, flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("stroke_keys_wait: no GL, the strokes skipped")
else:
    in_a_window()
print("stroke_keys_wait: ok")
