"""Clicks that end a move (a private copy). G or S on keys and points is kept by a click and called off by a right click wherever
the mouse is by then: no button, row or menu of another editor under it takes the click too, nor the right click that lets go of a
card or calls off Find Colours Under Pointer. The same for a brush being sized with F and the timing scaled with Alt S. A number field
or a colour left while something else goes on (playing, another workspace): Esc leaves no key, and a colour picked has its own step.
Run: OpenAnimate --background --python tests/test_window_move_clicks.py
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
    work = tempfile.mkdtemp(prefix="oanim_window_move_clicks_")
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

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)
            time.sleep(0.15)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.25)

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.25)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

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

        def saved():
            path = os.path.join(work, "now.oanim")
            go("ops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                return json.loads(z.read("document.json"))

        # --- G and S on the timeline's keys, the mouse gone over another editor by the click
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new(); L.active.name = 'Ball'\n"
           "L.active.add_curve([(0, 0), (.3, 0), (.3, .3)], closed=True, fill=True)\ndoc.auto_key = True\n"
           "doc.frame_current = 20; L.active.location_x = 1\ndoc.frame_current = 0\nops.wm.tool_select()\n"
           "ops.wm.save_as_mainfile(filepath=%r)" % os.path.join(work, "ball.oanim"), 0.6)
        state = lambda: get("[wm.tool(), L.active.name, [l.visible for l in L.all()], _oanim.menu_open()]")
        VIEW, EYE, TOOL, ROW = (400, 500), (1534, 113), (30, 174), (1410, 113)
        for name, place, button in (("G", VIEW, 0), ("G", EYE, 0), ("S", TOOL, 0), ("S", VIEW, 1), ("G", ROW, 1)):
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % os.path.join(work, "ball.oanim"), 0.3)
            click(264, 794)
            was, before = state(), steps()
            key(name)
            mouse(330, 794)
            mouse(*place)
            click(*place, button)
            new = steps()[len(before):]
            assert new == ([] if button else ["Move Keys" if name == "G" else "Scale Keys"]), (name, place, button, new)
            assert state() == was, (name, place, button, was, state())

        # --- A card let go of by a right click over another editor
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nfor kind in ('MIRROR', 'RESAMPLE'):\n"
           "    ops.object.modifier_add(type='RESAMPLE')\nwm.properties_tab('MODIFIERS')" % os.path.join(work, "ball.oanim"), 0.6)
        for place in (VIEW, ROW):
            was, before = state(), steps()
            drag((1575, 398), (place[0] - 1575, place[1] - 398), "right")
            assert steps() == before and state() == was, (place, was, state(), steps())

        # --- G on points in the viewport, the mouse let out of it (Continuous Grab off, the copy's own setting)
        go("p = json.loads(_oanim.preferences_json()); p['continuous_grab'] = False; _oanim.preferences_load_json(json.dumps(p))")
        for place, button in ((EYE, 0), (ROW, 1)):
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nops.mesh.select_all()" % os.path.join(work, "ball.oanim"), 0.5)
            mouse(700, 320)
            was, before = state(), steps()
            key("G")
            mouse(900, 300)
            mouse(*place)
            click(*place, button)
            time.sleep(0.2)
            assert steps()[len(before):] == ([] if button else ["Move"]), (place, button, steps())
            assert state() == was, (place, button, was, state())

        # --- F on a brush and Alt S on the timing, the mouse gone over Properties or a layer's row by the click
        SHOWN, OPACITY, LAYER = (1477, 511), (1516, 602), (1408, 92)
        for name in ("F", "Alt S"):
            go("ops.wm.read_homefile(confirmed='1')\nL.active.add_curve([(0, 0), (.3, 0), (.3, .3)], closed=True, fill=True)\n"
               "wm.properties_tab('LAYER')\nops.wm.tool_select()", 0.4)
            if name == "Alt S":
                go("doc.auto_key = True\nfor f, x in ((10, -.5), (30, .5)):\n    doc.frame_current = f; L.active.location_x = x\n"
                   "doc.frame_current = 12; doc.motion_paths = True; ops.wm.tool_motion_path()\n"
                   "ops.anim.motion_path_select(layer=str(L.active.id), frame='20')", 0.6)
            else:
                go("ops.wm.tool_draw(mode='FREEHAND')", 0.3)
            look = lambda: get("[[l.visible for l in L.all()], [l.name for l in L.all() if l.selected], L.active.opacity, _oanim.menu_open()]")
            for place, button in ((SHOWN, 0), (SHOWN, 1), (LAYER, 1), (OPACITY, None)):
                if name == "Alt S":
                    x0, _, _, y1, first, step = get("[list(p) for p in _oanim.timeline_places()][0]")
                    at = (x0 + (30 - first) / step, y1 + 15)
                    mouse(*at)
                    mouse(*at)
                    key("S", alt=True)
                else:
                    at = (500, 300)
                    mouse(*at)
                    key("F")
                mouse(at[0] + 40, at[1])
                mouse(at[0] + 50, at[1])
                was, before = look(), steps()
                mouse(*place)
                mouse(place[0] + 1, place[1])
                if button is None:
                    key("-")
                else:
                    click(place[0] + 1, place[1], button)
                new = steps()[len(before):]
                assert new in ([], ["Scale Path Spacing"]) and look() == was, (name, place, button, new, was, look())
                assert (new == []) == (button != 0 or name == "F"), (name, place, button, new)
                key("Escape")

        # --- F on a brush, then a key that takes another tool or hides the overlays: its size as it was, and clicks work again
        path = ("doc.auto_key = True\nfor f, x in ((10, -.5), (30, .5)):\n    doc.frame_current = f; L.active.location_x = x\n"
                "doc.frame_current = 12; doc.motion_paths = True; ops.wm.tool_motion_path()\n"
                "ops.anim.motion_path_brush_set(brush='GRAB')")
        for tool, leave, held in ((path, "T", {}), (path, "Z", {"alt": True}), ("ops.wm.tool_sculpt()", "K", {})):
            go("ops.wm.read_homefile(confirmed='1')\nL.active.add_curve([(0, 0), (.3, 0), (.3, .3)], closed=True, fill=True)\n"
               "wm.properties_tab('LAYER')\n" + tool, 0.6)
            mouse(500, 300)
            mouse(501, 300)
            key("F")
            mouse(530, 300)
            mouse(540, 300)
            key(leave, **held)
            time.sleep(0.2)
            click(*SHOWN)
            time.sleep(0.2)
            assert get("L.active.visible") is False, ("a click after F and", leave, tool[:30])
            if held:
                key("Z", alt=True)

        # --- G on a key of a motion path with one number typed: the other way it stays, whatever the mouse did
        go("ops.wm.read_homefile(confirmed='1')\nL.active.add_curve([(0, 0), (.3, 0), (.3, .3)])\nops.mesh.select_none()\n" + path +
           "\nops.anim.motion_path_brush_set(brush='EDIT')\nops.anim.motion_path_select(layer=str(L.active.id), frame='30')", 0.6)
        at_30 = lambda: get("[list(k['value']) for k in L.active.keyframes('position') if k['frame'] == 30][0]")
        was = at_30()
        mouse(500, 300)
        mouse(501, 300)
        key("G")
        mouse(520, 420)
        mouse(521, 420)
        key("1")
        key("Return")
        now = at_30()
        assert abs(now[0] - was[0] - 1) < 1e-3 and abs(now[1] - was[1]) < 1e-3, ("moved by the number typed alone", was, now)

        # --- The timing chart on an IK End's path: a click on a tick picks it there, as on a bone's own
        for path in ("head", "ik"):
            bones = ("ops.armature.bone_add(name='u', head_x='0', head_y='0', tail_x='1.2', tail_y='0', parent='')\n"
                     "ops.armature.bone_add(name='b', head_x='1.2', head_y='0', tail_x='2.4', tail_y='.1', parent='u')\n"
                     "ops.armature.ik_end_add(bone='b')\n" if path == "ik" else
                     "ops.armature.bone_add(name='b', head_x='0', head_y='0', tail_x='.3', tail_y='0', parent='')\n")
            pose = ("L.active.bone_set('u', angle=x * .5); L.active.bone_set('b', angle=y * .9)" if path == "ik" else
                    "L.active.bone_set('b', position=(x, y))")
            go("ops.wm.read_homefile(confirmed='1')\nops.layer.new_bone(); L.active.name = 'Arm'\n" + bones +
               "doc.auto_key = True\nfor f, x, y in ((10, -1.5, -.8), (20, 0, .8), (32, 1.5, -.6), (44, 1.6, .9)):\n"
               "    doc.frame_current = f; " + pose + "\ndoc.frame_current = 5; L.active.select_bone('b')\n"
               "doc.motion_paths = True; ops.wm.tool_motion_path(); ops.anim.motion_path_brush_set(brush='EDIT_TIMING')", 0.8)
            assert "FINISHED" in go("print(ops.anim.motion_path_select(frame='15', layer=str(L.active.id), bone='b', "
                                    "%s='1'))" % path, 0.6)
            assert get("len(wm.timing_chart_rows())") == 1, path
            stretch = get("[t for z in wm.motion_path_timing() for t in z['stretches'] if t['start'] == 32][0]")
            tick = 32 + (stretch["end"] - 32) * stretch["progress"][38 - 32]
            x0, _, _, y1, first, step = get("[list(p) for p in _oanim.timeline_places()][0]")
            click(x0 + (tick - first) / step, y1 + 15)
            picked = get("[d['frame'] for d in wm.motion_path_dots()]")
            assert picked == [38], (path, picked)

        # --- Find Colours Under Pointer called off with a right click: no menu of what is under it, nothing picked
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new()\n_oanim.preferences_window_open('themes', '')", 0.8)
        for place in ((300, 300), (1408, 113)):
            click(1161, 208)
            assert get("_oanim.colour_sample_on()")
            was, before = state(), steps()
            click(*place, 1)
            assert not get("_oanim.colour_sample_on()")
            assert (state(), steps()) == (was, before), (place, was, state(), steps())
            key("Escape")
        click(1168, 180)

        # --- An animated Opacity while it plays: opened, typed in or dragged, then Esc: no key, no step
        go("ops.wm.read_homefile(confirmed='1')\nL.active.add_curve([(0, 0), (.3, 0), (.3, .3)])\nwm.properties_tab('LAYER')\n"
           "doc.auto_key = True\nfor f, v in ((1, .9), (20, .4), (40, .8)):\n    doc.frame_current = f; L.active.opacity = v\n"
           "ops.anim.previewrange_set(frame_start='1', frame_end='40'); doc.frame_current = 5\nops.mesh.select_all()", 0.6)
        keys = lambda: get("[[k['frame'], round(k['value'], 3)] for k in L.active.keyframes('opacity')]")
        was, before = keys(), steps()
        for how in ("opened", "typed", "dragged", "kept"):
            mouse(400, 300)
            go("ops.screen.animation_play()", 0.3)
            if how == "dragged":
                drag(OPACITY, (-60, 0), "Escape")
            else:
                click(*OPACITY)
                if how != "opened":
                    key("A", ctrl=True)
                    key("F13")
                    type_in("0.5")
                time.sleep(0.3)
                key("Return" if how == "kept" else "Escape")
            go("ops.screen.animation_cancel()", 0.3)
            if how != "kept":
                assert (keys(), steps()) == (was, before), (how, keys(), steps()[len(before):])
        assert len(keys()) == len(was) + 1 and steps() == before + ["Change Opacity"], (keys(), steps())

        # --- A colour picked, then another workspace with the picker still open: a step of its own
        go("ops.wm.read_homefile(confirmed='1')\nL.active.add_curve([(0, 0), (.3, 0), (.3, .3)])\nops.mesh.select_all()\n"
           "wm.properties_tab('DOCUMENT')", 0.6)
        colour = lambda: get("[round(v, 3) for v in _oanim.document_background()]")
        was, before = colour(), steps()
        click(1486, 523)
        place = get("_oanim.color_picker()['places']['square']")
        click(place[0] + (place[2] - place[0]) * .8, place[1] + (place[3] - place[1]) * .3)
        picked = colour()
        assert picked != was
        key("PageDown", ctrl=True)
        time.sleep(0.5)
        assert steps() == before + ["Color"], steps()
        go("ops.ed.undo()", 0.3)
        assert colour() == was, (colour(), was)
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window move clicks: no GL, skipped")
else:
    in_a_window()
print("window move clicks: ok")
