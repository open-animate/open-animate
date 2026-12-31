"""Things let go of or finished half way (in a window, a private copy): Esc or a right click puts back a bone's curve
handle, an IK End and a controller's box being dragged, a click on the box's corner changes nothing, and the corner of one turned stays under the mouse; a number typed before
doesn't come back; a name being typed is finished before a save or a file dropped; Esc closes a menu.
Run: OpenAnimate --background --python tests/test_let_go_of.py
"""
import json
import math
import os
import shutil
import subprocess
import sys
import tempfile
import time

import _oanim

RIG = """
ops.wm.read_homefile(confirmed='1')
doc.frame_current = 0
ops.layer.new_bone()
for name, head, tail in (('thigh', (-.5, .5), (-.4, 0)), ('shin', (-.4, 0), (-.5, -.5)), ('hand', (.1, 0), (.7, .1)), ('dial', (0, -.5), (.2, -.5))):
    if name != 'shin':  # (Added with the thigh picked, it hangs from it.)
        ops.armature.select_none()
    ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]))
R = L.active
"""


def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_let_go_")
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

        # Where the canvas's places are on the screen: a line drawn between two known ones.
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')", 0.6)
        p, q = (450.0, 300.0), (650.0, 400.0)
        drag(p, (q[0] - p[0], q[1] - p[1]), "")
        drawn = get("[list(L.active.points[0]), list(L.active.points[-1])]")
        (ax, ay), (bx, by) = drawn[0][:2], drawn[1][:2]
        scale = (q[0] - p[0]) / (bx - ax)
        assert abs((q[1] - p[1]) / (ay - by) - scale) < scale * .1, drawn

        def screen(x, y):
            return p[0] + (x - ax) * scale, p[1] - (y - ay) * scale

        def put_back(what, places, by, step):
            """The one of `places` that a drag of takes hold of `what`; then the same drag, put back both ways."""
            # (What is picked from Python goes into the next step, so an undo keeps it.)
            go("ops.anim.previewrange_set(frame_start='3', frame_end='50')", 0.2)
            took = []
            for place in places:
                n = len(steps())
                was = bones()
                drag(place, by, "")
                if steps()[n:] == [step]:
                    break
                took.append(steps()[n:])
                while len(steps()) > n:
                    go("ops.ed.undo()", 0.1)
            else:
                raise AssertionError("nothing took hold of %s: %s" % (what, took))
            assert bones() != was, what
            go("ops.ed.undo()", 0.3)
            for end in ("Escape", "right"):
                was = bones()
                drag(place, by, end)
                assert len(steps()) == n and bones() == was, (what, end, steps())
            return place

        # --- A bendy bone's curve handle
        go(RIG + "ops.armature.bendy_set(bone='hand')\nops.armature.select_none()\nR.select_bone('hand')\n"
                 "ops.wm.tool_select()", 0.5)
        put_back("a curve handle", [screen(.1 + .6 * t, .1 * t) for t in (.33, .3, .36, .27, .4, .5, .2, .67)], (10, -40),
                 "Curve Handle")

        # --- An IK End
        go(RIG + "assert ops.armature.ik_end_add(bone='shin') == {'FINISHED'}\ndoc.frame_current = 12\nR.select_bone('shin')\n"
                 "ops.wm.tool_select()", 0.5)
        x, y = screen(-.5, -.5)  # (Its dot is a little past the bone's end.)
        put_back("an IK End", [(x - .2 * d, y + .98 * d) for d in range(8, 40, 6)], (40, -30), "IK End")

        # --- A controller's box by its corner, and only clicked
        go(RIG + "ops.armature.select_none()\nR.select_bone('dial')\n"
                 "assert ops.armature.bone_convert(type='CONTROLLER_2D') == {'FINISHED'}\n"
                 "for side in ('UP', 'RIGHT'):\n"
                 "    ops.anim.action_new(name=side)\n    doc.frame_current = 10\n    R.bone_set('hand', angle=.5)\n"
                 "    doc.frame_current = 0\n    ops.anim.action_set(name='')\n    R.select_bone('dial')\n"
                 "    assert ops.armature.controller_side(side=side, action=side) == {'FINISHED'}\n"
                 "ops.wm.tool_select()", 0.5)
        dial = "[b for b in L.active.bones if b['name'] == 'dial'][0]"
        lo, hi = get(dial + "['controller_box']")
        size = get(dial + "['controller_frame_size']")
        x, y = get(dial + "['head']")
        places = [screen(x + a * size, y + b * size) for a in (hi[0], lo[0]) for b in (hi[1], lo[1])]
        corner = put_back("a controller's corner", places, (40, -30), "Resize Controller")
        n, was = len(steps()), bones()
        # (Off its middle, as a hand's click is: each way, so that the box would grow or shrink.)
        for off in (4, -4):
            drag((corner[0] + off, corner[1] - off), (0, 0), "")
        assert "Resize Controller" not in steps()[n:] and bones() == was, steps()[n:]

        # --- The box turned with its bone: the corner stays under the mouse
        for turn in (45, 110):
            go("ops.armature.select_none()\nR = L.active\nR.select_bone('dial')\n"
               "assert ops.armature.rotate(angle='%d') == {'FINISHED'}\nops.wm.tool_select()" % turn, 0.4)

            def corner_now():
                b = get(dial)
                (u, v), s, a = b["controller_box"][1], b["controller_frame_size"], b["controller_box_angle"]
                return screen(b["head"][0] + (u * math.cos(a) - v * math.sin(a)) * s,
                              b["head"][1] + (u * math.sin(a) + v * math.cos(a)) * s)

            at, (cx, cy) = corner_now(), screen(*get(dial)["head"])
            far = math.hypot(at[0] - cx, at[1] - cy)
            by = [20 * (at[0] - cx) / far, 20 * (at[1] - cy) / far]
            drag(at, by, "")
            assert steps()[-1] == "Resize Controller", steps()
            now = corner_now()
            assert math.hypot(now[0] - at[0] - by[0], now[1] - at[1] - by[1]) < 3, (turn, at, by, now)

        # --- A number typed, the field dragged, then clicked again: what was typed doesn't come back
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new()\ndoc.frame_current = 5\nwm.properties_tab('LAYER')", 0.8)
        x0, y0, x1, right = get("_oanim.key_button_places()")["opacity"]
        field, opacity = (x0 - 50, y0 + (x1 - x0) / 2), "L.active.opacity"
        click(*field)
        type_in("0.3")
        key("Return")
        assert abs(get(opacity) - .3) < 1e-4, get(opacity)
        drag(field, (30, 0), "")
        dragged = get(opacity)
        assert dragged > .35, dragged
        click(*field)
        assert get(opacity) == dragged, "the typed number came back"
        key("Escape")

        # --- A right click that puts a dragged number back opens no menu
        was = get(opacity)
        drag(field, (30, 0), "right")
        assert get(opacity) == was and get("_oanim.menu_open()") is None, get("_oanim.menu_open()")
        click(*field, 1)
        assert get("_oanim.menu_open()"), "a plain right click does"

        # --- Esc closes it, and a menu of the canvas, and what is picked stays
        key("Escape")
        assert get("_oanim.menu_open()") is None
        go(RIG + "R.select_bone('hand')\nops.wm.tool_select()", 0.5)
        picked = get("[b['name'] for b in L.active.bones if b['selected']]")
        click(600, 200, 1)
        assert get("_oanim.menu_open()")
        key("Escape")
        assert get("_oanim.menu_open()") is None
        assert get("[b['name'] for b in L.active.bones if b['selected']]") == picked

        # --- A name being typed is finished first: by Ctrl S (then Esc changes nothing), and by a file dropped
        go("ops.wm.read_homefile(confirmed='1')", 0.5)
        x0, y0, x1, y1 = get("_oanim.color_picker()")["places"]["swatch:##color"]
        for up in range(20, 400, 12):
            click((x0 + x1) / 2, y0 - up)
            type_in("w")
            if get("doc.name").count("w"):
                name_at = ((x0 + x1) / 2, y0 - up)
                break
            key("Escape")
        key("Escape")
        other, mine = os.path.join(work, "other.oanim"), os.path.join(work, "mine.oanim")
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.save_copy(filepath=%r)\nops.wm.save_as_mainfile(filepath=%r)"
           % (other, mine), 0.5)

        def name_typed(text):
            click(*name_at)
            type_in(text)
            assert text in get("doc.name"), get("doc.name")

        name_typed("first")
        key("S", ctrl=True)
        assert not unsaved()
        key("Escape")
        assert "first" in get("doc.name") and not unsaved(), get("doc.name")
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % mine, 0.5)
        assert "first" in get("doc.name")
        name_typed("second")
        go("wm.drop_simulate(%r, 500, 400)" % other, 0.6)
        assert get("list(_oanim.file_state())") == [mine, True] and "second" in get("doc.name"), "opened over the name"
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("let go of: no GL, skipped")
else:
    in_a_window()
print("let go of: ok")
