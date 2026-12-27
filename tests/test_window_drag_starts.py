"""What a press starts in the viewport (in a window, a private copy): in Edit Frame 0 on another frame an IK dot, a base's
ring, a bendy bone's handle and the Transform Bones box say that bones move in Pose and nothing moves; a pinned foot with no
keys on its leg yet follows the mouse; a gradient's Squash handle and midpoint tick drag with
Transform Points as with Select; and Hold to Shape's handle leaves Trim at Line Art as Adjust Last Operation has it.

Run with:  OpenAnimate --background --python tests/test_window_drag_starts.py
"""

import json
import math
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
    work = tempfile.mkdtemp(prefix="oanim_put_back_")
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

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.12)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        def bones():
            return get("[{k: v for k, v in b.items() if not k.startswith('select')} for b in L.active.bones]")

        def unsaved():
            return get("list(_oanim.file_state())")[1]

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

        def layout(areas, parts):
            """The file open now, opened again with its window laid out so."""
            path = os.path.join(work, "laid.oanim")
            go("ops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                files = {n: z.read(n) for n in z.namelist()}
            data = json.loads(files["document.json"])
            data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
                {"name": "Layout", "kind": "LAYOUT", "areas": areas, "layout": parts, "floating": []}]}
            files["document.json"] = json.dumps(data).encode()
            with zipfile.ZipFile(path, "w") as z:
                for name, text in files.items():
                    z.writestr(name, text)
            return path

        def drag_held(a, by, steps_=5):
            mouse(*a)
            mouse(*a)
            mouse(*a, ", 0, True")
            for t in range(1, steps_ + 1):
                mouse(a[0] + by[0] * t / steps_, a[1] + by[1] * t / steps_, ", None, True")
            return a[0] + by[0], a[1] + by[1]

        def let_go(at, how=""):
            if how == "Escape":
                key("Escape")
            elif how == "right":
                mouse(*at, ", 1, True")
                mouse(*at, ", 1, False")
            mouse(*at, ", 0, False")
            time.sleep(0.2)

        path = layout([{"id": 1, "type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 200.0}, {"id": 2, "type": "PROPERTIES"}],
                      {"split": "X", "ratio": .7, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]})
        NEW = "ops.wm.open_mainfile(filepath=%r, confirmed='1')\ndoc.frame_current = 0\ndoc.auto_key = True\n" % path

        # Where the canvas's places are on the screen: a line drawn between two known ones.
        go(NEW + "ops.layer.new()\nops.wm.tool_draw(mode='FREEHAND')", 0.6)
        p, q = (450.0, 300.0), (650.0, 400.0)
        let_go(drag_held(p, (q[0] - p[0], q[1] - p[1])))
        drawn = get("[list(L.active.points[0]), list(L.active.points[-1])]")
        (ax, ay), (bx, by) = drawn[0][:2], drawn[1][:2]
        scale = (q[0] - p[0]) / (bx - ax)

        def screen(x, y):
            return p[0] + (x - ax) * scale, p[1] - (y - ay) * scale

        # --- Edit Frame 0 on frame 12: nothing of a bone begins to move
        go(NEW + "ops.layer.new_bone()\nR = L.active\n"
                 "ops.armature.bone_add(name='thigh', head_x='0', head_y='.5', tail_x='.2', tail_y='0')\n"
                 "ops.armature.bone_add(name='calf', head_x='.2', head_y='0', tail_x='0', tail_y='-.5', parent='thigh')\n"
                 "ops.armature.select_none()\nops.armature.ik_base_add(bone='thigh')\nops.armature.ik_end_add(bone='calf')\n"
                 "ops.armature.ik_pin_set(bone='calf', to='SCENE')\nops.armature.bendy_set(bone='thigh')\n"
                 "doc.frame_current = 12\nops.wm.tool_select()\nR.select_bone('thigh')", 0.5)
        bones = lambda: get("[{k: v for k, v in b.items() if not k.startswith('select')} for b in L.active.bones]")
        length = math.hypot(.2, .5)
        past = 14 / scale / length
        places = {"dot": (0 - .2 * past, -.5 - .5 * past), "handle": (.2 / 3, .5 - .5 / 3)}
        ring = screen(0, .5)
        places = {k: screen(*v) for k, v in places.items()}
        places["ring"] = (ring[0] - 12, ring[1])
        for mode in ("POSE", "EDIT_FRAME_0"):
            for what, at in places.items():
                go("R = L.active\nR.select_bone('thigh')\nwm.set_edit_mode(%r)" % mode, 0.2)
                was, n = bones(), steps()
                held = drag_held(at, (40, -30))
                now = bones()
                let_go(held, "Escape")
                assert (now != was) == (mode == "POSE"), (mode, what, was, now)
                assert bones() == was, (mode, what)
                if mode != "POSE":
                    assert "Pose" in str(get("wm.banner_report()")), (what, get("wm.banner_report()"))
        go("ops.wm.tool_transform_bones()\nL.active.select_bone('calf')", 0.5)
        for mode in ("POSE", "EDIT_FRAME_0"):
            go("wm.set_edit_mode(%r)" % mode, 0.3)
            was = bones()
            held = drag_held(screen(.16, -.4), (40, -30))
            now = bones()
            let_go(held, "Escape")
            assert (now != was) == (mode == "POSE"), (mode, "the box", was, now)
            assert bones() == was, (mode, "the box")

        # --- A pinned foot dragged, its leg not keyed yet and the hip it hangs from moving: under the mouse, as it is let go
        go(NEW + "ops.layer.new_bone()\nR = L.active\n"
                 "for name, x, y, to_x, to_y, parent in (('hip', 0, 0, 0, .4, ''), ('thigh', .1, 0, .25, -.6, 'hip'), "
                 "('calf', .25, -.6, .1, -1.2, 'thigh'), ('foot', .1, -1.2, .4, -1.25, 'calf')):\n"
                 "    ops.armature.bone_add(name=name, head_x=str(x), head_y=str(y), tail_x=str(to_x), tail_y=str(to_y), "
                 "parent=parent)\n    ops.armature.select_none()\n"
                 "ops.armature.ik_base_add(bone='hip')\nops.armature.ik_end_add(bone='foot')\n"
                 "ops.armature.ik_pin_set(bone='foot', to='SCENE')\nrest = R.bones[0]['angle']\n"
                 "for frame, turn in ((8, .3), (16, -.2), (28, .2)):\n    doc.frame_current = frame\n"
                 "    R.bone_set('hip', angle=rest + turn)\n"
                 "doc.frame_current = 12\nops.wm.tool_select()\nR.select_bone('hip')", 0.5)
        foot = lambda: get("next([*b['head'], *b['tail']] for b in L.active.bones if b['name'] == 'calf')")
        x0, y0, x1, y1 = foot()
        past = 14 / scale / math.hypot(x1 - x0, y1 - y0)
        held = drag_held(screen(x1 + (x1 - x0) * past, y1 + (y1 - y0) * past), (30, -20))
        now = foot()
        let_go(held)
        kept = foot()
        assert abs(now[2] - x1 - 30 / scale) < .02 and abs(now[3] - y1 - 20 / scale) < .02, ("not under the mouse", x1, y1, now)
        assert all(abs(a - b) < 1e-3 for a, b in zip(now, kept)), (now, kept)

        # --- A radial gradient's Squash handle and midpoint tick, with either tool
        for tool in ("tool_select", "tool_transform_points"):
            go(NEW + "ops.layer.new_gradient()\nL.active.gradient_type = 'RADIAL'\nL.active.gradient_squash = .5\n"
                     "ops.mesh.select_none()\nops.wm.%s()" % tool, 0.5)
            put = "[round(L.active.gradient['squash'], 4), [round(s['midpoint'], 4) for s in L.active.gradient['stops']]]"
            for what in (0, 1):
                g = get("L.active.gradient_places()")
                (x0, y0), (x1, y1) = g["stops"][0][1:3], g["stops"][1][1:3]
                squash = get(put)[0]
                at = screen(x0 - (y1 - y0) * squash, y0 + (x1 - x0) * squash) if what == 0 else screen(*g["ticks"][0][1:3])
                was, n = get(put), steps()
                let_go(drag_held(at, (-30, 20) if what else (0, 30)))
                assert get(put)[what] != was[what], (tool, what, was, get(put))
                assert len(steps()) == len(n) + 1 and "Gradient" in steps()[-1], (tool, steps())

        # --- Hold to Shape: Trim taken off in the panel, then an end dragged by its handle: still off
        go(NEW + "ops.layer.new()\nL.active.name = 'Box'\nwm.set_draw(line_width=.01)\n"
                 "L.active.add_curve([(-.8, -.6), (.1, -.6), (.1, .6), (-.8, .6)], closed=True)\nL.active.line_art = True\n"
                 "ops.layer.new()\nops.wm.tool_draw(mode='FREEHAND')\nops.draw.preset_load(name='Ink')\n"
                 "wm.set_draw(line_width=.03, stabilize_window=0, hold_shape=True, fill=False, weld=False, trim=False, "
                 "stay_inside_line_art=True)", 0.5)
        far = lambda: max(p[0] for p in get("[list(p) for p in L.active.points]"))
        held = drag_held(screen(-.5, -.1), (.9 * scale, 0), 24)
        for _ in range(14):
            mouse(*held, ", None, True")
            time.sleep(0.08)
        let_go(held)
        assert steps()[-1] == "Hold to Shape", steps()
        assert far() < .35, far()
        go("wm.redo_last(trim='0')", 0.3)
        assert far() > .38, far()
        let_go(drag_held(screen(-.5, -.1), (0, .15 * scale)))
        assert far() > .38, ("trimmed again", far(), steps())

        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window drag starts: no GL, skipped")
else:
    in_a_window()
print("window drag starts: ok")
