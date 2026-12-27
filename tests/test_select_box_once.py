"""B: one box select, then on with the same tool (view.select_box over the viewport, anim.keys_select_box over the
timeline). The drag is a box whatever the tool and whatever it starts on (a point, a bone, a key, the ruler); Shift adds,
Ctrl takes out; Esc, right-click or a click without a drag changes nothing. On a raster layer B stays the brush's key.

The drags need frames drawn between key, moves and clicks: run in a window (where there is GL), this starts a private
copy of the same build and drives it over remote control.

Run with:  OpenAnimate --background --python tests/test_select_box_once.py
"""

import _oanim
import oanim

wm, ops = oanim.wm, oanim.ops

# --- Where it can run ------------------------------------------------------------------------------------------------
ops.layer.new()
for tool in (ops.wm.tool_select, ops.wm.tool_draw, ops.wm.tool_shape, ops.wm.tool_transform_points):
    tool()
    was = wm.tool()
    assert ops.view.select_box.poll(), was
    assert wm.event_simulate('B', area='Viewport') and wm.tool() == was, "B leaves the tool as it is"
ops.layer.new_bone()
assert ops.view.select_box.poll(), "bones"
ops.layer.new_raster()
assert not ops.view.select_box.poll(), "pixels are the raster tools'"
ops.wm.tool_select()
assert wm.event_simulate('B', area='Viewport') and wm.tool() == "DRAW", "B picks the brush on a raster layer"
assert ops.anim.keys_select_box.poll()

# --- Its cursor: a thin cross, open in the middle ----------------------------------------------------------------------
cross = wm.cursor_image("cross")
alpha = lambda x, y: cross[(y * 32 + x) * 4 + 3]
assert alpha(16, 16) == 0, "the middle is open"
assert all(alpha(x, y) > 200 for x, y in ((23, 16), (8, 16), (16, 23), (16, 8))), "its four arms"
assert alpha(23, 23) == 0 and alpha(1, 16) == 0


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
    work = tempfile.mkdtemp(prefix="oanim_box_")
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

        def key(name, area):
            return go("print(wm.event_simulate(%r, area=%r))" % (name, area)) == "True"

        def drag(a, b, keys="", release=True):
            mouse(a, 0, True, keys)
            for i in range(1, 5):
                mouse((a[0] + (b[0] - a[0]) * i / 4, a[1] + (b[1] - a[1]) * i / 4), None, True, keys)
            if release:
                mouse(b, 0, False, keys, 0.2)

        running = lambda: oa_remote.call(session, "get_state")["result"]["transforming"]

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        # --- The viewport: where places in the drawing are on screen, from two clicks of the Cursor tool -------------------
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

        go("layer.add_curve([(-0.6, 0.0), (-0.2, 0.0), (0.2, 0.0), (0.6, 0.0)])\nops.mesh.select_none()", 0.3)
        picked = lambda: get("[i for i, p in enumerate(layer.points) if p[2]]")
        places = lambda: get("[p[:2] for p in layer.points]")
        at_rest = places()
        left = (screen(-0.6, 0.0), screen(0.0, 0.3))  # from on a point, over the two on the left
        for tool in ("select", "draw", "shape", "transform_points", "sculpt"):
            go("ops.mesh.select_none()\nops.wm.tool_%s()" % tool, 0.2)
            was = go("print(wm.tool())")
            mouse(left[0], wait=0.2)
            assert key('B', 'Viewport') and running(), was
            assert go("print(wm.cursor_shown())", 0.0) == "cross", was
            drag((left[0][0], left[0][1] + 3), left[1])
            assert picked() == [0, 1], (was, picked())
            assert go("print(wm.tool())") == was and not running(), was
            assert places() == at_rest and get("layer.curve_count") == 1, (was, "nothing moved or drawn")
        go("ops.wm.tool_select()", 0.2)
        # Shift adds, Ctrl takes out.
        key('B', 'Viewport')
        drag(screen(0.1, 0.2), screen(0.3, -0.2), ", shift=True")
        assert picked() == [0, 1, 2], picked()
        key('B', 'Viewport')
        drag(screen(-0.3, 0.2), screen(-0.1, -0.2), ", ctrl=True")
        assert picked() == [0, 2], picked()
        # A click with no drag, Esc, right-click and Esc mid-drag leave all as it was, and the next drag is the tool's.
        steps = get("len(wm.undo_history()[0])")
        empty = screen(0.0, 0.5)
        key('B', 'Viewport')
        mouse(empty, 0, True)
        mouse(empty, 0, False)
        assert not running() and picked() == [0, 2]
        key('B', 'Viewport')
        assert key('ESC', 'Viewport') and not running()
        key('B', 'Viewport')
        mouse(empty, 1, True)
        mouse(empty, 1, False)
        assert not running() and picked() == [0, 2]
        key('B', 'Viewport')
        drag(screen(-0.7, 0.2), screen(0.7, -0.2), release=False)
        key('ESC', 'Viewport')
        mouse(screen(0.7, -0.2), 0, False)
        assert not running() and picked() == [0, 2], picked()
        assert get("len(wm.undo_history()[0])") == steps, "no undo step for nothing"
        key('B', 'Viewport')
        drag(screen(-0.7, 0.2), screen(0.7, -0.2))
        assert picked() == [0, 1, 2, 3] and get("len(wm.undo_history()[0])") == steps + 1
        # A press on a panel is the panel's, and ends it.
        mouse(empty)
        key('B', 'Viewport')
        assert running()
        mouse((1480, 600), 0, True)
        mouse((1480, 600), 0, False)
        assert not running() and picked() == [0, 1, 2, 3]

        # --- The Motion Path tool, with a path shown: it takes presses on points of its own accord ------------------------
        go("for f, y in ((10, 0.6), (20, 0.9)):\n    doc.frame_current = f\n    layer.location_y = y\n"
           "doc.frame_current = 0\nops.mesh.select_none()\nops.wm.tool_motion_path()", 0.5)
        at_rest = places()
        mouse(left[0], wait=0.2)
        assert key('B', 'Viewport') and running()
        drag((left[0][0], left[0][1] + 3), left[1])
        assert places() == at_rest and picked() == [0, 1], ("a box, no point dragged", picked(), places(), at_rest)
        assert go("print(wm.tool())") == "MOTION_PATH" and not running()
        go("ops.wm.tool_select()", 0.2)

        # --- Bones, the box starting on one ------------------------------------------------------------------------------
        go("ops.layer.new_bone()\nops.armature.bone_add(name='a', head_x='-0.6', head_y='0.3', tail_x='-0.2', tail_y='0.4')\n"
           "ops.armature.bone_add(name='b', head_x='0.2', head_y='0.2', tail_x='0.6', tail_y='0.2')\n"
           "ops.armature.select_none()", 0.3)
        bones = lambda: get("[b['name'] for b in layer.bones if b['selected']]")
        heads = "[b['head'] for b in layer.bones]"
        rest = get(heads)
        mouse(screen(-0.4, 0.35), wait=0.2)
        assert key('B', 'Viewport') and running()
        drag(screen(-0.4, 0.35), screen(0.7, 0.1))
        assert bones() == ['b'] and get(heads) == rest, (bones(), "the bone pressed on stays, neither picked nor moved")
        key('B', 'Viewport')
        drag(screen(-0.7, 0.2), screen(-0.1, 0.5), ", shift=True")
        assert bones() == ['a', 'b'], bones()

        # --- The timeline: from the ruler, and from on a key -------------------------------------------------------------
        go("ops.wm.read_homefile(confirmed='1')\nlayer = oanim.data.layers.active\n"
           "for f in (24, 48, 72): layer.keyframe_insert('position', f)\nops.anim.keys_deselect_all()", 0.6)
        keys = lambda: get("[k['frame'] for k in layer.keyframes('position') if k['selected']]")
        # (The default layout: frames 24 and 48 at 277 and 354, the rows from 743 down.)
        ruler, below = 725, 835
        mouse((240, ruler), wait=0.2)
        frame = get("doc.frame_current")
        assert key('B', 'Timeline') and running()
        drag((240, ruler), (370, below))
        assert keys() == [24, 48] and get("doc.frame_current") == frame, (keys(), "the ruler isn't scrubbed")
        assert not running()
        row = 753  # the layer's row: its keys
        key('B', 'Timeline')
        drag((354, row), (460, row + 20))
        assert keys() == [48, 72], keys()
        assert get("[k['frame'] for k in layer.keyframes('position')]")[-3:] == [24, 48, 72], "no key moved"
        key('B', 'Timeline')
        drag((340, row - 5), (370, row + 20), ", ctrl=True")
        assert keys() == [72], keys()
        key('B', 'Timeline')
        mouse((300, 800), 0, True)
        mouse((300, 800), 0, False)
        assert keys() == [72] and not running(), "a click changes nothing"
        key('B', 'Timeline')
        assert key('ESC', 'Timeline') and not running() and keys() == [72]
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("select_box_once: no GL, the drags skipped")
else:
    in_a_window()
    print("select_box_once: the drags in a window")
print("select_box_once: ok")
