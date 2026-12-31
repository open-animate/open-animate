"""A colour picked in the picker and another frame gone to while it is open (in a window, a private copy): what was picked is a
step of its own on the frame it was picked on, as if the picker had closed there, and Esc then takes back only what is picked
after it. So with a colour that has keys, one that has none and a live copy's; a theme's colour, no part of the document, is
still put back whole.
Run with:  OpenAnimate --background --python tests/test_picker_frame_left.py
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
    work = tempfile.mkdtemp(prefix="oanim_picker_frame_")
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

        def go(code, wait=0.06):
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
            time.sleep(0.1)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.15)

        def steps():
            return get("wm.undo_history()[1]")

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        FILL = "shapes[0].fill_color"
        CANVAS = 560, 420

        def picker():
            return get("_oanim.color_picker()")

        def at(name, across=.5):
            x0, y0, x1, y1 = picker()["places"][name]
            return x0 + (x1 - x0) * across, (y0 + y1) / 2

        def pick(track, share):
            mouse(*at(track, .5))
            mouse(*at(track, .5), ", 0, True")
            mouse(*at(track, share), ", None, True")
            mouse(*at(track, share), ", 0, False")
            time.sleep(0.1)

        def opened(name="swatch:##color"):
            click(*at(name))
            assert picker()["open"], "a click on the swatch opens it"
            if picker()["page"] != "HSVRGB":
                click(*at("page:HSVRGB"))

        def step_on():
            """Right, over the canvas: the next frame, the picker still open."""
            mouse(*CANVAS)
            key("Right")
            assert picker()["open"], "the picker stays open"

        def fill(name="A", frame=None):
            if frame is not None:
                go("doc.frame_current = %d" % frame, 0.1)
            return [round(v, 3) for v in get("list(L[%r].shape_style(0)['fill'])" % name)][:3]

        def keys():
            return get("[k['frame'] for k in L['A'].keyframes(%r)]" % FILL)

        def saved_mark():
            return get("oanim.data.is_dirty")

        def start(keyed, copy=False):
            key("Escape")
            go("ops.wm.read_homefile(confirmed='1')\ndoc.auto_key = True\nA = L.active\nA.name = 'A'\n"
               "A.add_curve([(-1, -.3), (.2, -.3), (.2, .3), (-1, .3)], closed=True, fill=True)\n"
               "A.set_shape_style(0, fill=(.8, .3, .2, 1))\n", 0.4)
            if keyed:
                go("A = L['A']\nops.anim.keyframe_toggle(layer=str(A.id), paths=%r)\ndoc.frame_current = 24\n"
                   "A.set_shape_style(0, fill=(.1, .9, .4, 1))" % FILL, 0.2)
            if copy:
                go("doc.frame_current = 0\nL.active = L['A']\nops.layer.make_reference()\nL.active.name = 'Copy'", 0.2)
            go("doc.frame_current = 7\nops.wm.tool_select()\nops.mesh.select_all()\nwm.properties_tab('SHAPE')", 0.3)
            go("ops.wm.save_as_mainfile(filepath=%r)" % os.path.join(work, "a.oanim"), 0.3)

        # --- A colour with keys: picked on frame 7, then the next frame gone to
        start(True)
        was, on_8, at_first = fill(frame=7), fill(frame=8), steps()
        go("doc.frame_current = 7", 0.1)
        opened()
        pick("track:Red", .1)
        picked = fill()
        assert abs(picked[0] - .1) < .05 and picked != was, (picked, was)
        step_on()
        assert steps() == at_first + 1, ("one step as the frame is left", steps(), at_first)
        assert keys() == [0, 7, 24] and saved_mark(), (keys(), saved_mark())
        shown = fill()
        key("Escape")
        assert not picker()["open"] and steps() == at_first + 1 and keys() == [0, 7, 24], (steps(), at_first, keys())
        assert fill() == shown and fill(frame=7) == picked, (fill(), shown, picked)
        # (Undone on the frame it was made on.)
        go("doc.frame_current = 12\nops.ed.undo()", 0.2)
        assert get("doc.frame_current") == 7 and fill() == was and keys() == [0, 24], (get("doc.frame_current"), fill(), keys())
        assert fill(frame=8) == on_8
        go("ops.ed.redo()", 0.2)
        assert keys() == [0, 7, 24] and fill(frame=7) == picked, (keys(), fill())

        # --- Picked on again there: Esc takes back that alone; a click outside keeps it, one step more
        for end in ("Escape", "outside"):
            start(True)
            at_first = steps()
            opened()
            pick("track:Red", .1)
            picked = fill()
            step_on()
            shown = fill()
            pick("track:Blue", .9)
            again = fill()
            assert again != shown, again
            key("Escape") if end == "Escape" else click(*CANVAS)
            assert not picker()["open"]
            if end == "Escape":
                assert (steps(), keys(), fill()) == (at_first + 1, [0, 7, 24], shown), (steps(), at_first, keys(), fill(), shown)
            else:
                assert (steps(), keys(), fill()) == (at_first + 2, [0, 7, 8, 24], again), (steps(), at_first, keys(), fill())
            assert fill(frame=7) == picked, (end, fill(), picked)

        # --- No keys, and the same colour on both frames: the same
        start(False)
        at_first = steps()
        opened()
        pick("track:Red", .1)
        picked = fill()
        step_on()
        assert steps() == at_first + 1, (steps(), at_first)
        pick("track:Blue", .9)
        assert fill() != picked
        key("Escape")
        assert steps() == at_first + 1 and fill() == picked, (steps(), at_first, fill(), picked)

        # --- The frame gone to from a script, and by playing it
        for way in ("script", "play"):
            start(True)
            at_first = steps()
            opened()
            pick("track:Red", .1)
            picked = fill()
            mouse(*CANVAS)
            if way == "script":
                go("doc.frame_current = 12", 0.3)
            else:
                key("Space")
                time.sleep(0.3)
                key("Space")
            # (A script's own frames make no step: it comes as the picker closes.)
            assert get("doc.frame_current") != 7, way
            assert steps() == at_first + (way == "play"), (way, steps(), at_first)
            key("Escape")
            assert steps() == at_first + 1 and keys() == [0, 7, 24] and fill(frame=7) == picked, (way, steps(), keys(), fill())

        # --- Dragged while it plays: over the frames it is held on, one step once it is let go of
        start(True)
        at_first = steps()
        opened()
        mouse(*CANVAS)
        key("Space")
        mouse(*at("track:Red", .5))
        mouse(*at("track:Red", .5), ", 0, True")
        for share in (.4, .3, .2, .1):
            mouse(*at("track:Red", share), ", None, True")
        time.sleep(0.2)
        assert steps() == at_first, "none while it is held"
        mouse(*at("track:Red", .1), ", 0, False")
        mouse(*CANVAS)
        key("Space")
        click(*CANVAS)
        assert not picker()["open"] and steps() == at_first + 1 and len(keys()) > 2, (steps(), at_first, keys())
        go("ops.ed.undo()", 0.2)
        assert keys() == [0, 24], keys()

        # --- A live copy of one with keys: recoloured by the pick, not by what the next frame shows
        start(True, True)
        first, at_first = [fill("A", f) for f in (0, 24)], steps()
        go("doc.frame_current = 7", 0.1)
        opened()
        pick("track:Red", .1)
        picked = fill("Copy")
        assert picked != fill("A"), picked
        step_on()
        assert steps() == at_first + 1, (steps(), at_first)
        key("Escape")
        assert steps() == at_first + 1 and fill("Copy", 7) == picked, (steps(), at_first, fill("Copy"), picked)
        assert [fill("A", f) for f in (0, 24)] == first
        go("ops.ed.undo()", 0.2)
        for f in (0, 7, 24):
            assert fill("Copy", f) == fill("A", f), ("undone, it follows the original", f, fill("Copy"), fill("A"))

        # --- A theme's colour is no part of the document: a frame gone to is nothing to it
        go("_oanim.preferences_window_open('themes', '')", 0.8)
        for _ in range(40):
            y = picker()["places"]["swatch:##meaning.good"][1]
            if 250 < y < 700:
                break
            go("wm.mouse_simulate(980, 500, wheel=%g)" % (-min(8, (y - 450) / 60) if y > 450 else min(8, (450 - y) / 60)), .12)
        good = lambda: get("'%06X' % _oanim.theme_color('meaning.good')")
        before, at_first = good(), steps()
        opened("swatch:##meaning.good")
        pick("track:Red", .9)
        assert good() != before
        go("ops.screen.frame_offset_forward()", 0.3)
        assert picker()["open"] and steps() == at_first, (picker()["open"], steps(), at_first)
        key("Escape")
        assert good() == before, (good(), before)
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("picker frame left: no GL, skipped")
else:
    in_a_window()
print("picker frame left: ok")
