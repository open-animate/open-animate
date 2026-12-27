"""Two viewports side by side, each with its own view, as only a window shows them (a private copy): what is dragged in one
goes where the mouse is in that one, the same as in the other, whichever is drawn first, and F sizes the brush in the one it
is pressed over, the click that settles it only settling it.

Run: OpenAnimate --background --python tests/test_two_viewports.py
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
    work = tempfile.mkdtemp(prefix="oanim_two_views_")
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
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.035)

        def key(name):
            go("wm.key_press_simulate(%r)" % name, 0.1)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        # An arm of three bones whose first goes along a path by two keys, a knob, and a box the arm bends.
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.select_none()\ndoc.auto_key = True\ndoc.frame_end = 40\n"
           "ops.layer.new_bone(); R = L.active; R.name = 'Rig'\n"
           "for n, x, to, parent in (('arm', -1, 0, ''), ('hand', 0, .8, 'arm'), ('tip', .8, 1.2, 'hand')):\n"
           "    ops.armature.bone_add(name=n, head_x=str(x), head_y='-.5', tail_x=str(to), tail_y='-.5', parent=parent)\n"
           "ops.armature.bone_add(name='knob', head_x='-1', head_y='.9', tail_x='-.6', tail_y='.9', parent='')\n"
           "R.select_bone('knob')\nassert ops.armature.bone_convert(type='CONTROLLER_2D') == {'FINISHED'}\n"
           "for side in ('UP', 'RIGHT'):\n"
           "    ops.anim.action_new(name=side)\n    doc.frame_current = 10\n    R.bone_set('tip', angle=.5)\n"
           "    doc.frame_current = 0\n    ops.anim.action_set(name='')\n    R.select_bone('knob')\n"
           "    assert ops.armature.controller_side(side=side, action=side) == {'FINISHED'}\n"
           "R.select_bone('hand')\nops.armature.constraint_add(type='LIMIT_ANGLE')\nops.armature.bendy_set(bone='hand')\n"
           "ops.layer.new(); W = L.active; W.name = 'Box'\n"
           "W.add_primitive('BOX', [(-.4, .3), (.6, .8)], fill=True)\n"
           "ops.layer.move_to_group(group=str(R.id)); L.active = W\n"
           "ops.mesh.select_all(); ops.weight.automatic(points='ALL')\nL.active = R\n"
           "for f in (5, 25):\n    doc.frame_current = f; R.bone_set('arm', position=(f * .04 - 1.2, -.5))", 0.3)
        path = os.path.join(work, "laid.oanim")
        go("ops.wm.save_copy(filepath=%r)" % path)
        with zipfile.ZipFile(path) as z:
            files = {n: z.read(n) for n in z.namelist()}
        data = json.loads(files["document.json"])
        view = {"type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 150.0}
        data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
            {"name": "Layout", "kind": "LAYOUT", "floating": [], "areas": [dict(view, id=1), dict(view, id=2)],
             "layout": {"split": "X", "ratio": 0.5, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]}}]}
        files["document.json"] = json.dumps(data).encode()
        with zipfile.ZipFile(path, "w") as z:
            for name, text in files.items():
                z.writestr(name, text)

        def screen(side, x, y):
            """A place on the canvas in the left viewport (0) or the right (1)."""
            return 399.5 + 801 * side + 150 * x, 449 - 150 * y

        def opened(code, layer="Rig", frame=0):
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nfor l in L.all(): l.selected = l.name == %r\n"
               "L.active = L[%r]\ndoc.frame_current = %d\n%s" % (path, layer, layer, frame, code), 0.3)

        def made():
            """The file as it is now, without what is picked."""
            now = os.path.join(work, "now.oanim")
            go("ops.wm.save_copy(filepath=%r)" % now, 0)
            with zipfile.ZipFile(now) as z:
                data = json.loads(z.read("document.json"))

            def plain(tree):
                if isinstance(tree, dict):
                    return {k: plain(v) for k, v in tree.items() if "select" not in k and "active" not in k.lower()}
                return [plain(v) for v in tree] if isinstance(tree, list) else tree
            return plain(data["document"]["layers"])

        def apart(a, b, where=""):
            """Where two of them differ, by more than a pixel's share."""
            if isinstance(a, dict) and isinstance(b, dict) and a.keys() == b.keys():
                return [x for k in a for x in apart(a[k], b[k], where + "." + k)]
            if isinstance(a, list) and isinstance(b, list) and len(a) == len(b):
                return [x for i, (p, q) in enumerate(zip(a, b)) for x in apart(p, q, "%s[%d]" % (where, i))]
            numbers = all(isinstance(v, (int, float)) for v in (a, b))
            return [] if (abs(a - b) < .02 if numbers else a == b) else [(where, a, b)]

        def drag(start, by):
            mouse(*start)
            mouse(*start)
            mouse(*start, ", 0, True")
            for t in (.25, .5, .75, 1):
                mouse(start[0] + by[0] * t, start[1] + by[1] * t, ", None, True")
            mouse(start[0] + by[0], start[1] + by[1], ", 0, False")
            time.sleep(0.1)

        # --- A drag belongs to the viewport it began in, the first drawn or not
        PATHS = "doc.motion_paths = True\nL.active.select_bone('arm')\nops.wm.tool_motion_path()\n" \
                "ops.anim.motion_path_brush_set(brush=%r)"
        knob = [b for b in get("L['Rig'].bones") if b["name"] == "knob"][0]
        corner = [knob["head"][i] + knob["controller_box"][1][i] * knob["controller_frame_size"] for i in (0, 1)]
        wrong = []
        for what, step, code, layer, frame, (x, y), off, by in (
                ("a motion path's key", "Move Motion Path Key", PATHS % "EDIT", "Rig", 12, (-.2, -.5), (0, 0), (40, 30)),
                ("a motion path's dot", "Slide Path Dot", PATHS % "EDIT_TIMING", "Rig", 12, (-.6, -.5), (0, 0), (30, 0)),
                ("the Grab path brush", "Grab", PATHS % "GRAB", "Rig", 12, (-.6, -.5), (0, 0), (40, 30)),
                ("a curve handle", "Curve Handle", "L.active.select_bone('hand')\nops.wm.tool_select()", "Rig", 0,
                 (.267, -.5), (0, 0), (10, -40)),
                ("a Limit Angle's end", "Limit Angle", "L.active.select_bone('hand')\nops.wm.tool_select()", "Rig", 0,
                 (0, -.5), (0, -24), (40, 10)),
                ("an IK End", "IK End", "assert ops.armature.ik_end_add(bone='tip') == {'FINISHED'}\n"
                 "doc.frame_current = 12\nL.active.select_bone('tip')\nops.wm.tool_select()", "Rig", 0, (1.2, -.5), (15, 0),
                 (-60, -40)),
                ("a controller's box", "Resize Controller", "L.active.select_bone('knob')\nops.wm.tool_select()", "Rig", 0,
                 corner, (0, 0), (40, -30)),
                ("Weight Paint", "Weight Paint", "L['Rig'].select_bone('tip')\nops.wm.tool_weight_paint()", "Box", 0,
                 (-.4, .3), (0, 0), (30, 10))):
            by_side = []
            for side in (0, 1):
                opened(code, layer, frame)
                was, n = made(), len(steps())
                at = screen(side, x, y)
                drag((at[0] + off[0], at[1] + off[1]), by)
                by_side.append(made())
                if steps()[n:] != [step] or not apart(was, by_side[-1]):
                    wrong.append((what, side, steps()[n:]))
            if apart(*by_side):
                wrong.append((what, apart(*by_side)[0]))

        # --- F sizes the brush over either viewport; the click that settles it, there or over the other, does nothing else
        for what, code, layer, frame, setting in (
                ("Draw", "ops.wm.tool_draw(mode='FREEHAND')", "Box", 0, "wm.draw_settings()"),
                ("Sculpt", "ops.wm.tool_sculpt()", "Box", 12, "_oanim.sculpt_settings()"),
                ("the Grab path brush", PATHS % "GRAB", "Rig", 12, "_oanim.path_brush_settings()")):
            for side, by in ((0, 60), (1, 60), (0, 500), (1, -500)):
                opened(code, layer, frame)
                was, n = get(setting), len(steps())
                x, y = screen(side, .3, -.6)
                mouse(x, y)
                mouse(x, y)
                key("F")
                for t in (.5, 1):
                    mouse(x + by * t, y)
                sized = get(setting)
                mouse(x + by, y, ", 0, True")
                mouse(x + by + 8, y + 8, ", None, True")
                mouse(x + by + 8, y + 8, ", 0, False")
                mouse(x + by + 40, y)
                if sized == was or get(setting) != sized or len(steps()) != n:
                    wrong.append((what, side, by, "sized" if sized != was else "not sized",
                                  "settled" if get(setting) == sized else "not settled", steps()[n:]))
        assert not wrong, wrong

        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("two viewports: no GL, skipped")
else:
    in_a_window()
print("two viewports: ok")
