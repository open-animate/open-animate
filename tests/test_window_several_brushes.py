"""Several lines with brushes of their own picked and one of the brush's settings changed (in a window, a private copy): the
others take that setting alone, and given up with Esc or a right click each line has its own back, with no undo step.

Run with:  OpenAnimate --background --python tests/test_window_several_brushes.py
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
    work = tempfile.mkdtemp(prefix="oanim_several_brushes_")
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

        def red_picked(end):
            """The Layer Color's picker opened, Red dragged, and it closed: with Esc, or by a click outside."""
            click(*place("swatch:##layer_color"))
            click(*place("page:HSVRGB"))
            a, b = place("track:Red", .9), place("track:Red", .3)
            drag(a, (b[0] - a[0], 0), "")
            if end:
                key(end)
            else:
                click(500, 620)
            time.sleep(0.2)

        # --- The Shape card's Layer Color: the others take the colour, not the brush; Esc gives each its own back
        TWO = (("Pencil", layer_color(.1, .8, .2)), ("Ink", layer_color(.9, .5, .2, layerColorStrength=.7)))
        for end in ("Escape", ""):
            lines(*TWO)
            was, before = brushes(), steps()
            assert [b["preset"] for b in was] == ["Pencil", "Ink"], was
            red_picked(end)
            now = changed(was, brushes())
            if end:
                assert now == [{}, {}] and steps() == before, (now, steps())
            else:
                assert set(now[1]) == {"layerColorR"} and set(now[0]) <= set(COLOR), now
                assert len({tuple(b[c] for c in COLOR) for b in brushes()}) == 1, now
                assert steps() == before + ["Layer Color"], steps()

        # --- Its Reset: each line's colour back to its own brush's, and the colour alone; there also while only another of the
        # picked lines has something to reset
        lines(*TWO)
        was, before = brushes(), steps()
        for _ in range(3):
            mouse(1450, 600, ", wheel=-3")
        time.sleep(0.3)
        own = get("[[next(p['brush'][c] for l in (True, False) for p in _oanim.brush_presets(l) if p['name'] == n) for c in %r] "
                  "for n in ('Pencil', 'Ink')]" % (COLOR,))
        same = lambda: all(abs(b[c] - v) < 1e-4 for b, saved in zip(brushes(), own) for c, v in zip(COLOR, saved))
        click(*place("layer_colors_reset"))
        now = changed(was, brushes())
        assert all(set(c) <= set(COLOR) for c in now) and any(now) and same(), (now, own)
        assert steps() == before + ["Layer Color"], steps()
        # (The one shown has its brush's already.)
        go("ops.mesh.select_none(); L.active.select_points(list(range(3)))\n"
           "assert ops.brush.setting_set(setting='layerColorR', value='.123', target='SHAPE') == {'FINISHED'}\n"
           "ops.mesh.select_all()", 0.4)
        assert not same()
        click(*place("layer_colors_reset"))
        assert same(), (brushes(), own)

        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window several brushes: no GL, skipped")
else:
    in_a_window()
print("window several brushes: ok")
