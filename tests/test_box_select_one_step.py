"""One box over the timeline's rows of several layers is one step to undo (it was one a row), and S on one motion path key
with no handles, which moves nothing, is none.

The drag needs frames drawn between moves: run in a window (where there is GL), this starts a private copy of the same
build and drives it over remote control.

Run with:  OpenAnimate --background --python tests/test_box_select_one_step.py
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
    work = tempfile.mkdtemp(prefix="oanim_box_step_")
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

        def drag(a, b):
            mouse(a)
            mouse(a, 0, True)
            for i in range(1, 5):
                mouse((a[0] + (b[0] - a[0]) * i / 4, a[1] + (b[1] - a[1]) * i / 4), None, True)
            mouse(b, 0, False, wait=0.3)

        # One box over the rows of several layers is one step to undo.
        go("ops.wm.read_homefile(confirmed='1')\nfor i in range(3):\n    ops.layer.new()\n"
           "    l = oanim.data.layers.active\n    for f in (24, 48, 72): l.keyframe_insert('position', f)\n"
           "wm.set_ui_open('Timeline/props:1', True)\nfor l in oanim.data.layers.all(): l.selected = True\n"
           "ops.anim.keys_deselect_all()", 0.8)
        every = lambda: get("[[k['frame'] for k in l.keyframes('position') if k['selected']] for l in "
                            "oanim.data.layers.all() if l.keyframes('position')]")
        was = steps()
        drag((400, 850), (240, 768))
        # (Below the Summary row, which picks every layer by itself; two rows of layers at least, or it says nothing.)
        assert sum(k == [24, 48] for k in every()) >= 2, (every(), get('[r["name"] for r in wm.timeline_row_details(True)]'))
        assert steps() == was + 1, ("steps for one box", steps() - was)

        # S on one key of a motion path moves nothing; G moves it.
        go("ops.wm.read_homefile(confirmed='1')\nlayer = oanim.data.layers.active\n"
           "layer.add_curve([(-0.1, 0.0), (0.1, 0.0)])\n"
           "for f, x in ((12, 0.1), (24, 0.5)):\n    doc.frame_current = f\n    layer.location_x = x\n"
           "ops.anim.keyframe_insert()\ndoc.frame_current = 12\n"
           "doc.motion_paths = True\nops.wm.tool_motion_path()\nops.anim.motion_path_brush_set(brush='EDIT', edit_layer='1')", 0.6)
        for key, more in (("S", 0), ("G", 1)):
            go("print(ops.anim.motion_path_select(frame='12', layer=str(layer.id)))", 0.3)
            was = steps()
            mouse((620, 330))
            mouse((620, 330))
            go("wm.key_press_simulate(%r)" % key, 0.3)
            for at in ((640, 340), (690, 380)):
                mouse(at)
            mouse((690, 380), 0, True)
            mouse((690, 380), 0, False, wait=0.4)
            assert steps() == was + more, (key, "steps", steps() - was, get("wm.undo_history()[0][-2:]"))
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("box_select_one_step: no GL, the drag skipped")
else:
    in_a_window()
print("box_select_one_step: ok")
