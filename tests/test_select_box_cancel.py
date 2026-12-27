"""Esc or a right-click while a selecting box is dragged lets go of it, in every tool that drags one from empty space:
what was picked stays picked, letting go of the button then does nothing, no undo step is added and no menu opens; the
next box picks as ever. A press not yet dragged is let go of the same way.

The drags need frames drawn between moves: run in a window (where there is GL), this starts a private copy of the same
build and drives it over remote control.

Run with:  OpenAnimate --background --python tests/test_select_box_cancel.py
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
    work = tempfile.mkdtemp(prefix="oanim_box_esc_")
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

        def esc():
            go("wm.key_press_simulate('Escape')", 0.25)

        def right():
            mouse(at_end[0], 1, True)
            mouse(at_end[0], 1, False, wait=0.2)

        at_end = [None]

        def drag(a, b, keys="", release=True):
            mouse(a, 0, True, keys)
            for i in range(1, 5):
                mouse((a[0] + (b[0] - a[0]) * i / 4, a[1] + (b[1] - a[1]) * i / 4), None, True, keys)
            if release:
                mouse(b, 0, False, keys, 0.2)

        steps = lambda: get("len(wm.undo_history()[0])")

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        def check(what, a, b, picked, kept, wanted):
            """The box from a to b would pick `wanted`; let go of part-way, `kept` stays."""
            assert picked() == kept, (what, "before", picked())
            for how in (esc, right):
                was = steps()
                drag(a, b, release=False)
                at_end[0] = b
                how()
                # Still held, moved on, and let go of.
                mouse((b[0] - 8, b[1] - 8))
                mouse((b[0] - 8, b[1] - 8), 0, False, wait=0.25)
                assert picked() == kept, (what, how.__name__, picked())
                assert steps() == was, (what, how.__name__, "an undo step for nothing")
            # Before it has moved.
            was = steps()
            mouse(a)
            mouse(a, 0, True)
            esc()
            mouse(a, 0, False, wait=0.25)
            assert picked() == kept and steps() == was, (what, "a press", picked())
            # The next one is a box again (no menu is in its way).
            drag(a, b)
            assert picked() == wanted, (what, "the next box", picked())
            print(what, flush=True)

        # --- Where places in the drawing are on screen, from two clicks of the Cursor tool -----------------------------------
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_cursor()", 0.5)
        clicked = []
        for at in ((500, 250), (800, 450)):
            mouse(at)
            mouse(at, 0, True)
            mouse(at, 0, False)
            clicked.append((at, get("wm.cursor()")))
        (s0, d0), (s1, d1) = clicked
        scale = [(s1[i] - s0[i]) / (d1[i] - d0[i]) for i in (0, 1)]
        screen = lambda x, y: (s0[0] + (x - d0[0]) * scale[0], s0[1] + (y - d0[1]) * scale[1])

        # --- Points: the Select and Transform Points tools --------------------------------------------------------------------
        go("layer.add_curve([(-0.6, 0.0), (-0.2, 0.0), (0.2, 0.0), (0.6, 0.0)])", 0.3)
        points = lambda: get("[i for i, p in enumerate(layer.points) if p[2]]")
        start = lambda pick: go("ops.mesh.select_none()\nlayer.select_points(%r)\nops.anim.keys_deselect_all()" % (pick,), 0.3)
        a, b = screen(-0.75, 0.3), screen(0.0, -0.3)
        for tool in ("select", "transform_points"):
            go("ops.wm.tool_%s()" % tool, 0.2)
            start([3])
            check(tool, a, b, points, [3], [0, 1])

        # --- Bones: the Select and Transform Bones tools, and Weight Select's points --------------------------------------------
        go("ops.layer.new_bone()\nops.armature.bone_add(name='a', head_x='-0.6', head_y='0.0', tail_x='-0.2', tail_y='0.1')\n"
           "ops.armature.bone_add(name='b', head_x='0.2', head_y='0.0', tail_x='0.6', tail_y='0.0')", 0.3)
        bones = lambda: get("[b['name'] for b in layer.bones if b['selected']]")
        for tool in ("select", "transform_bones"):
            go("ops.wm.tool_%s()\nops.armature.select_none()\nlayer.select_bone('b')\n"
               "ops.anim.keys_deselect_all()" % tool, 0.3)
            check(tool + " on bones", a, screen(0.0, -0.3), bones, ['b'], ['a'])
        go("rig = layer\nops.layer.new()\nart = oanim.data.layers.active\n"
           "art.add_curve([(-0.6, 0.0), (-0.2, 0.0), (0.2, 0.0), (0.6, 0.0)])\nops.layer.move_to_group(group=str(rig.id))\n"
           "ops.wm.tool_weight_select()", 0.4)
        assert go("print(wm.tool())") == "WEIGHT_SELECT"
        start([3])
        check("weight_select", a, b, points, [3], [0, 1])

        # --- The timeline ------------------------------------------------------------------------------------------------------
        go("ops.wm.read_homefile(confirmed='1')\nlayer = oanim.data.layers.active\n"
           "for f in (24, 48, 72): layer.keyframe_insert('position', f)\nops.anim.keys_deselect_all()\n"
           "ops.anim.keys_select(frame_start='72', frame_end='72')", 0.6)
        keys = lambda: get("[k['frame'] for k in layer.keyframes('position') if k['selected']]")
        # (The default layout: frames 24 and 48 at 277 and 354, the rows from 743 down.)
        check("timeline", (400, 835), (240, 746), keys, [72], [24, 48])
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("select_box_cancel: no GL, the drags skipped")
else:
    in_a_window()
print("select_box_cancel: ok")
