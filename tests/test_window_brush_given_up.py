"""Brush Settings on several picked lines, each with a brush of its own (in a window, a private copy): a number, its dynamics or
a colour dragged and given up with Esc or a right click gives every line its own back, with no undo step.

Run with:  OpenAnimate --background --python tests/test_window_brush_given_up.py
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
    work = tempfile.mkdtemp(prefix="oanim_brush_given_up_")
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
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.03)

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)
            time.sleep(0.08)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.12)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        def drag(a, by, end, held=lambda: None):
            """Dragged from `a` (`held` called at its end), and let go of, or first put back with Esc or a right click."""
            mouse(*a)
            mouse(*a)
            mouse(*a, ", 0, True")
            for t in (.3, .6, 1):
                mouse(a[0] + by[0] * t, a[1] + by[1] * t, ", None, True")
            b = (a[0] + by[0], a[1] + by[1])
            held()
            if end == "Escape":
                key("Escape")
            elif end == "right":
                mouse(*b, ", 1, True")
                mouse(*b, ", 1, False")
            mouse(*b, ", 0, False")
            time.sleep(0.2)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        def lines(*brushes):
            """A new file with a line for each (preset, settings), one under the other, all picked, the last the active one."""
            go("ops.wm.read_homefile(confirmed='1')", 0.3)
            for i, (preset, settings) in enumerate(brushes):
                go("ops.draw.preset_load(name=%r)\nwm.set_draw(line_width=.06, line_color=(.1, .1, .1, 1))\n"
                   "for k, v in %r.items(): ops.brush.setting_set(setting=k, value=str(v), target='TOOL')\n"
                   "ops.draw.stroke(samples=';'.join('%%r,%r,1.0,%%r' %% (-1.2 + .1 * i, .02 * i) for i in range(25)),\n"
                   "                pixel=2 / doc.height, live='0')" % (preset, settings, .5 - i))
            go("ops.wm.tool_select(); ops.mesh.select_all(); wm.properties_tab('SHAPE')", 0.5)

        def brushes():
            return get("[L.active.shape_brush(i) for i in range(L.active.shape_count)]")

        def changed(was, now):
            """What each line's brush has that it had not, by name."""
            return [{k: b.get(k) for k in {**a, **b} if a.get(k) != b.get(k)} for a, b in zip(was, now)]

        def place(name, across=.5):
            x0, y0, x1, y1 = get("_oanim.color_picker()")["places"][name]
            return x0 + (x1 - x0) * across, (y0 + y1) / 2

        COLOR = "layerColorR", "layerColorG", "layerColorB"

        def layer_color(r, g, b, **more):
            return {"layerColorOn": 1, **dict(zip(COLOR, (r, g, b))), **more}

        def red_dragged():
            a, b = place("track:Red", .9), place("track:Red", .3)
            drag(a, (b[0] - a[0], 0), "")

        # --- A number, its dynamics and a dynamics curve dragged, and given up
        def pressed(low):
            """Roundness by the pen's pressure, from `low` up."""
            return json.dumps({"thickness": {"pressure": {"min": low, "max": 1.0}}})

        TWO = (("Ink", layer_color(.1, .8, .2, roundness=.8, dynamics=pressed(.2))),
               ("Pencil", layer_color(.9, .5, .2, roundness=.37, dynamics=pressed(.6))))

        def settings(section):
            """Brush Settings on both lines, at the section `section` down its list; the window's corner."""
            lines(*TWO)
            go("wm.properties_tab('DOCUMENT')\n_oanim.brush_settings_advanced_set(True)\nwm.brush_settings_open()", 0.5)
            x, y = get("list(_oanim.brush_window_places()['window'])")[:2]
            click(x + 85, y + section)
            time.sleep(0.2)
            return x, y

        def given_up(what, at, by, end):
            was, before, held = brushes(), steps(), []
            drag(at, by, end, lambda: held.extend(changed(was, brushes())))
            assert held[0] and held[1], (what, "nothing dragged")
            assert changed(was, brushes()) == [{}, {}] and steps() == before, (what, end, changed(was, brushes()), steps())

        x, y = settings(363)
        # (Where Roundness is down the section, under a gallery of as many tips as there are.)
        for row in range(int(y) + 337, int(y) + 541, 12):
            was, held = brushes(), []
            # (Dragged beside a field, the window goes along: it is asked where it is.)
            x = get("_oanim.brush_window_places()['window'][0]")
            drag((x + 470, row), (20, 0), "", lambda: held.extend(changed(was, brushes())))
            if held[1]:
                go("ops.ed.undo()", 0.3)
            if held[1].keys() == {"roundness"}:
                break
        else:
            raise AssertionError("no Roundness in the section")
        for end in ("Escape", "right"):
            given_up("Roundness", (x + 470, row), (60, 0), end)
        click(x + 553, row)
        time.sleep(0.3)
        lowest = x + 576, row - 116
        given_up("Lowest", lowest, (30, 0), "Escape")
        given_up("the curve", (x + 619, row - 101), (0, -40), "right")

        # --- One dragged and kept, then the next given up in the same popover: only that one goes back
        was = brushes()
        drag(lowest, (30, 0), "")
        now = brushes()
        assert [set(c) for c in changed(was, now)] == [{"dynamics"}] * 2 and steps()[-1] == "Brush", (changed(was, now), steps())
        given_up("Lowest again", lowest, (-40, 0), "Escape")
        key("Escape")

        # --- Its Layer Color, given up with Esc; a code typed in the picker and let go of leaves the colour dragged before it
        settings(426)
        was, before = brushes(), steps()
        click(*place("swatch:##layer_color"))
        click(*place("page:HSVRGB"))
        red_dragged()
        assert all(changed(was, brushes())), "nothing dragged"
        key("Escape")
        assert changed(was, brushes()) == [{}, {}] and steps() == before, (changed(was, brushes()), steps())
        click(*place("swatch:##layer_color"))
        red_dragged()
        picked = brushes()
        # (The colour whole on both, not its red alone on the other one's.)
        assert set(changed(was, picked)[1]) == {"layerColorR"} and set(changed(was, picked)[0]) <= set(COLOR), changed(was, picked)
        assert len({tuple(b[c] for c in COLOR) for b in picked}) == 1, ("a mix of both colours", changed(was, picked))
        click(*place("hex"))
        go("wm.text_simulate('#0000FF')", 0.15)
        key("Escape")
        assert get("_oanim.color_picker()")["open"] and changed(picked, brushes()) == [{}, {}], changed(picked, brushes())
        click(*place("original"))
        assert changed(was, brushes()) == [{}, {}], changed(was, brushes())
        key("Escape")
        assert steps() == before, steps()

        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window brush given up: no GL, skipped")
else:
    in_a_window()
print("window brush given up: ok")
