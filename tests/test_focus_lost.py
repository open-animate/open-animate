"""The window losing the focus with the mouse's button held (another window coming up mid-drag) ends the drag where the
mouse is, as letting go does: a Fill Eraser stroke, a line, a scaled layer and a box select land once and nothing follows
the mouse after. A file dropped while something is being moved opens once it is let go of, and Esc in a drag that
recorded while playing leaves the recorded keys as a step of their own.

The drags need frames drawn between moves: run in a window (where there is GL), this starts a private copy of the same
build and drives it over remote control.

Run with:  OpenAnimate --background --python tests/test_focus_lost.py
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
    work = tempfile.mkdtemp(prefix="oanim_focus_lost_")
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

        names = lambda: get("[l.name for l in L.all()]")
        points = lambda: get("[l.point_count for l in L.all() if l.type == 'VECTOR']")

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

        def drag_lost(a, b):
            """Dragged from a to b, the focus lost there: the steps and points then, and after the mouse moves on."""
            before = steps()
            mouse(a)
            mouse(a, 0, True)
            for i in range(1, 5):
                mouse((a[0] + (b[0] - a[0]) * i / 4, a[1] + (b[1] - a[1]) * i / 4), None, True, wait=0.05)
            go("_oanim.focus_simulate(False)", 0.4)
            made, had = steps() - before, points()
            go("_oanim.focus_simulate(True)", 0.1)
            mouse((b[0] + 40, b[1] - 60), None, True)
            mouse((b[0] + 90, b[1] - 20), None, True, ", ctrl=True")
            assert (steps() - before, points()) == (made, had), ("after the focus is lost", made, had, steps() - before, points())
            return made

        # --- R and S on a layer in a group that is moved and turned: its Location gets no key of rounding's.
        for name, path in (("R", "rotation"), ("S", "scale")):
            scene("doc = oanim.data.document\ndoc.auto_key = True\nlayer.name = 'One'\nops.layer.group()\n"
                  "g = L.active\ng.location_x, g.location_y, g.rotation = .3, .1, 30\nL.active = L['One']\n"
                  "ops.wm.tool_transform_layer()\ndoc.frame_current = 12")
            mouse(at(1.6, .3))
            mouse(at(1.5, .3))
            go("wm.key_press_simulate(%r)" % name, 0.3)
            for to in ((1.4, .8), (1.2, 1.2), (2.1, 1.5)):
                mouse(at(*to))
            mouse(at(2.1, 1.5), 0, True)
            mouse(at(2.1, 1.5), 0, False, wait=0.3)
            keyed = lambda p: get("[k['frame'] for k in L['One'].keyframes(%r)]" % p)
            assert keyed(path) == [0, 12] and keyed("position") == [], (name, keyed(path), keyed("position"))

        # --- and S on two layers in a turned group keys no Shear.
        for turn in (17, 25, 60):
            scene("doc.auto_key = True\nlayer.name = 'One'\nops.layer.new()\nL.active.name = 'Two'\n"
                  "L.active.add_curve([(1.5, -1), (2, -1), (2, 0)], closed=True, fill=True)\nops.mesh.select_none()\n"
                  "pick = lambda: [setattr(l, 'selected', l.name in ('One', 'Two')) for l in L.all()]\npick()\nops.layer.group()\n"
                  "L.active.rotation = %d\nL.active = L['One']\npick()\nops.wm.tool_transform_layer()\ndoc.frame_current = 12" % turn)
            mouse(at(1.6, .3))
            mouse(at(1.5, .3))
            for name in ("S", "2", "Return"):
                go("wm.key_press_simulate(%r)" % name, 0.3)
            keyed = lambda p: get("[[k['frame'] for k in L[n].keyframes(%r)] for n in ('One', 'Two')]" % p)
            assert keyed("scale") == [[0, 12]] * 2 and keyed("shear") == [[]] * 2, (turn, keyed("scale"), keyed("shear"))

        scene("ops.wm.tool_draw(mode='FILL_ERASER')")
        made = drag_lost(at(-0.4, -0.2), at(0.3, 0.1))
        assert made == 1, ("the Fill Eraser's stroke", made, scale, left, high)
        scene("ops.wm.tool_draw(mode='FREEHAND')")
        assert drag_lost(at(-0.5, -0.5), at(0.5, 0.2)) == 1, "a line"
        assert points()[0] > 4
        scene("ops.wm.tool_transform_layer()")
        assert drag_lost(at(1, 1), at(0.6, 0.6)) == 1, "a layer's scale"
        assert all(abs(v) < 10 for p in get("wm.points_shown(layer)") for v in p), get("wm.points_shown(layer)")
        go("ops.wm.read_homefile(confirmed='1')\nL.active.add_curve([(-0.6, 0.0), (-0.2, 0.0), (0.2, 0.0), (0.6, 0.0)])\n"
           "ops.mesh.select_none()\nops.wm.tool_select()", 0.5)
        assert drag_lost(at(-0.8, 0.4), at(0.0, -0.4)) == 1, "a box select"
        assert get("[bool(p[2]) for p in layer.points]") == [True, True, False, False], get("layer.points")

        # A file dropped while G runs: opened as it ends, and what moved doesn't come back over it.
        other = os.path.join(work, "other.oanim")
        go("ops.wm.read_homefile(confirmed='1')\nL.active.name = 'Other'\nops.wm.save_as_mainfile(filepath=%r)" % other, 0.3)
        for end in ("RET", "ESC"):
            scene("ops.wm.tool_select()\nops.mesh.select_all()\nlayer.name = 'Moved'")
            mouse(at(1, 1))
            mouse(at(1, 1), 0, True)
            mouse(at(1, 1), 0, False, wait=0.3)
            go("ops.wm.save_as_mainfile(filepath=%r)" % os.path.join(work, "moved.oanim"), 0.2)
            go("wm.key_press_simulate('G')", 0.3)
            assert oa_remote.call(session, "get_state")["result"]["transforming"], (steps(), get("layer.points"), get("wm.tool()"))
            mouse(at(0.8, 0.8))
            go("wm.drop_simulate(%r, 300, 300)" % other, 0.4)
            assert names() == ["Moved"], ("opened under what is moving", names())
            go("wm.key_press_simulate(%r)" % {"RET": "Return", "ESC": "Escape"}[end], 0.6)
            if end == "ESC":
                assert names() == ["Other"], names()
            else:
                # (Moved for good: it asks about the unsaved changes first.)
                assert names() == ["Moved"], names()
                go("wm.key_press_simulate('Escape')", 0.4)

        # One that isn't there says so at once: nothing to save first.
        scene("layer.name = 'Kept'\nops.mesh.select_all()\nops.mesh.translate(move_x='0.1')")
        go("wm.drop_simulate(%r, 300, 300)" % os.path.join(work, "not there.oanim"), 0.4)
        assert names() == ["Kept"] and not get("_oanim.menu_open()"), "asked to save for a file that isn't there"

        # Nor does a folder, which can't be opened: it says so.
        folder = os.path.join(work, "a folder.oanim")
        os.mkdir(folder)
        go("wm.drop_simulate(%r, 300, 300)" % folder, 0.6)
        assert proc.poll() is None, "a folder dropped closed the app"
        assert names() == ["Kept"] and not get("_oanim.menu_open()"), "asked to save for a folder"

        # A layer dragged by its box while playing: undone back to where the recording began.
        scene("doc.auto_key = True\ndoc.frame_current = 0\nlayer.location_x = 0.01\nops.wm.tool_transform_layer()\n"
              "doc.frame_current = 12")
        middle, was = at(0.2, 0.2), steps()
        mouse(middle)
        mouse(middle, 0, True)
        mouse((middle[0] + 10, middle[1] + 6), None, True)
        go("ops.screen.animation_play()", 0.05)
        for i in range(6):
            mouse((middle[0] + 14 + 4 * i, middle[1] + 9 + 3 * i), None, True, wait=0.05)
        mouse((middle[0] + 40, middle[1] + 30), 0, False, wait=0.2)
        go("ops.screen.animation_cancel()", 0.2)
        assert steps() - was == 1, steps() - was
        go("doc.frame_current = 40", 0.2)
        go("ops.ed.undo()", 0.3)
        assert get("doc.frame_current") == 12, get("doc.frame_current")

        # Esc in a drag that recorded: its keys are one step, which undo takes back alone.
        scene("ops.wm.tool_select()\ndoc.frame_current = 1\nlayer.keyframe_insert('points[0].pos', 1)\n"
                   "ops.mesh.select_none()")
        keys = lambda: get("len(layer.keyframes('points[2].pos'))")
        corner, was, had = at(1, 1), steps(), keys()
        mouse(corner)
        mouse(corner, 0, True)
        mouse((corner[0] - 8, corner[1] + 8), None, True)
        go("ops.screen.animation_play()", 0.05)
        for i in range(6):
            mouse((corner[0] - 12 - 5 * i, corner[1] + 12 + 5 * i), None, True, wait=0.05)
        go("wm.key_press_simulate('Escape')", 0.1)
        mouse(corner, 0, False, wait=0.2)
        go("ops.screen.animation_cancel()", 0.2)
        recorded, made = keys(), steps() - was
        assert recorded > had + 1, (recorded, had)
        assert get("wm.undo_history()[0][-1]") == "Record", get("wm.undo_history()[0][-3:]")
        go("ops.ed.undo()", 0.3)
        assert (keys(), steps() - was) == (had, made - 1), (keys(), had, steps() - was, made)
        go("ops.ed.redo()", 0.3)
        assert keys() == recorded, (keys(), recorded)
        # With Auto Keying off nothing is recorded: no step, which undo would take back for nothing.
        go("doc.auto_key = False")
        go("doc.frame_current = 1", 0.3)
        was, had = steps(), keys()
        mouse(corner)
        mouse(corner, 0, True)
        mouse((corner[0] - 8, corner[1] + 8), None, True)
        picked = steps() - was
        go("ops.screen.animation_play()", 0.05)
        for i in range(6):
            mouse((corner[0] - 12 - 5 * i, corner[1] + 12 + 5 * i), None, True, wait=0.05)
        go("wm.key_press_simulate('Escape')", 0.1)
        mouse(corner, 0, False, wait=0.2)
        go("ops.screen.animation_cancel()", 0.2)
        assert (keys(), steps() - was) == (had, picked), (keys(), had, steps() - was, picked)
        assert get("wm.undo_history()[0][-1]") != "Record" or picked == 0, get("wm.undo_history()[0][-3:]")
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("focus_lost: no GL, the drag skipped")
else:
    in_a_window()
print("focus_lost: ok")
