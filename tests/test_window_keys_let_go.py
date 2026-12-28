"""Several keys picked and one of their numbers dragged in Interpolation Settings, then given up with Esc or a right click (in a
window, a private copy): each key has its own back, not the first one's, and there is no undo step.

Run with:  OpenAnimate --background --python tests/test_window_keys_let_go.py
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
    work = tempfile.mkdtemp(prefix="oanim_keys_let_go_")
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

        FRAMES = 1, 10, 20
        FIELDS = "hold", "overshoot", "elastic_amplitude", "elastic_period", "noise_amplitude", "noise_frequency", "cycle_back"

        def opened(interp, **values):
            """A file with three keys picked, each with its own of `values`, and their settings open."""
            if get("_oanim.menu_open()"):
                key("Escape")
            mouse(600, 760)
            go("ops.wm.read_homefile(confirmed='1')\nops.layer.new_group(); l = L.active\ndoc.auto_key = True\n"
               "for i, f in enumerate(%r):\n    doc.frame_current = f; l.location_x = i * .5; ops.anim.keyframe_insert()\n"
               "    l.keyframe_set('position', f, interp=%r, **{k: v[i] for k, v in %r.items()})\n"
               "ops.anim.keys_select(frame_start='1', frame_end='30')" % (FRAMES, interp, values), 0.4)
            go("ops.anim.interpolation_settings()", 0.4)

        def keys():
            return get("[{k: v for k, v in d.items() if k in %r} for d in L.active.keyframes('position') if d['frame']]" % (FIELDS,))

        def field(row):
            """The number `row` rows over Hold's, which is always as far over the popover's bottom."""
            box = get("_oanim.menu_open()")
            assert box, "Interpolation Settings isn't open"
            x0, _, x1, y1 = box
            return x0 + 126, y1 - 119 - (5 if row else 0) - 24 * row

        # --- Each number, by Esc and by a right click
        for end, interp, name, row, values in (
                ("Escape", "BACK", "hold", 0, (2, 5, 8)), ("right", "BACK", "hold", 0, (2, 5, 8)),
                ("Escape", "BACK", "overshoot", 1, (1, 2, 3)), ("Escape", "ELASTIC", "elastic_period", 1, (.2, .3, .4)),
                ("right", "ELASTIC", "elastic_amplitude", 2, (1, 2, 3)), ("Escape", "NOISY", "noise_amplitude", 2, (.1, .2, .3)),
                ("Escape", "NOISY", "noise_frequency", 1, (.2, .4, .6)), ("right", "CYCLE", "cycle_back", 1, (4, 6, 9))):
            opened(interp, **{name: values})
            was, before = keys(), steps()
            assert len({k[name] for k in was}) == 3, was
            held = []
            drag(field(row), (40, 0), end, lambda: held.extend(keys()))
            assert len({k[name] for k in held}) == 1 and held[0][name] > was[0][name], (name, was, held)
            assert keys() == was and steps() == before, (end, name, was, keys(), steps())

        # --- Two of them dragged together, the lower one following
        opened("ELASTIC", elastic_amplitude=(1, 2, 3), elastic_period=(.2, .3, .4))
        was, before = keys(), steps()
        x, y = field(2)
        for start, over in ((2, 1), (1, 2)):
            for at, more in (((x, field(start)[1]), ""), ((x, field(start)[1]), ", 0, True"),
                             ((x, (y + field(1)[1]) / 2), ", None, True"), ((x, field(over)[1]), ", None, True"),
                             ((x + 20, field(over)[1]), ", None, True"), ((x + 50, field(over)[1]), ", None, True")):
                mouse(*at, more)
            held = keys()
            assert all(len({k[n] for k in held}) == 1 for n in ("elastic_amplitude", "elastic_period")), held
            key("Escape")
            mouse(x + 50, field(over)[1], ", 0, False")
            time.sleep(0.2)
            assert keys() == was and steps() == before, (start, was, keys(), steps())

        # --- Let go of, they all have it, one step
        opened("BACK", hold=(2, 5, 8))
        before = steps()
        drag(field(0), (40, 0), "")
        assert len({k["hold"] for k in keys()}) == 1 and steps() == before + ["Interpolation Settings"], (keys(), steps())

        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window keys let go: no GL, skipped")
else:
    in_a_window()
print("window keys let go: ok")
