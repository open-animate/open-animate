"""Drags put back exactly, and what they must not leave behind (in a window, a private copy): a view zoomed with the camera
locked to it in the middle of a move is a step of its own; a bone's Angle dragged in the panel and let go of with Esc is
the very same number; a right click that lets go of a drag, or closes the tool pie, opens no menu; a key's curve handle is
put back; extruded points of a drawing that bones bend show under the mouse; and bones refuse a move in Edit Frame 0 at
once, as points do where their drawing is edge-on.
Run: OpenAnimate --background --python tests/test_drags_put_back.py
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

        def drag_held(a, by, middle=None):
            """Pressed at `a` and dragged, still held; `middle` is called half way."""
            mouse(*a)
            mouse(*a)
            mouse(*a, ", 0, True")
            for t in (.3, .6, 1):
                mouse(a[0] + by[0] * t, a[1] + by[1] * t, ", None, True")
            return a[0] + by[0], a[1] + by[1]

        def right_click(at):
            mouse(*at, ", 1, True")
            mouse(*at, ", 1, False")
            time.sleep(0.15)

        def let_go(at):
            mouse(*at, ", 0, False")
            time.sleep(0.2)

        def moved_to(places):
            for x, y in places:
                mouse(x, y)

        NEW = "ops.wm.read_homefile(confirmed='1')\ndoc.frame_current = 0\n"
        BONE = (NEW + "ops.layer.new_bone()\nops.armature.bone_add(name='arm', head_x='-.3', head_y='0', tail_x='.5', tail_y='.1')\n"
                "R = L.active\nR.name = 'Rig'\n")
        BENT = (BONE + "ops.layer.new()\nL.active.name = 'Art'\nart = L['Art']\n"
                "art.add_curve([(-.2, -.1), (.1, .2), (.4, .1)])\nL.active = art\n"
                "if art.parent is None: ops.layer.move_to_group(group=str(L['Rig'].id))\nL.active = L['Art']\n"
                "ops.mesh.select_all()\nL['Rig'].select_bone('arm')\nops.weight.automatic()\ndoc.frame_current = 12\n"
                "L['Rig'].bone_set('arm', angle=.9)\nL.active = L['Art']\nwm.set_edit_mode('EDIT_FRAME_0')\n"
                "ops.mesh.select_all()\nops.wm.tool_select()")
        CAMERA = "_oanim.context().document.camera_zoom"

        # --- A view's zoom with the camera locked to it, in the middle of a move: the camera stays there, a step of its own
        for end in ("click", "Escape"):
            go(NEW + "ops.layer.new()\nL.active.add_curve([(-.3, 0), (.2, .1), (.3, .4)])\nops.mesh.select_all()\n"
                     "ops.wm.tool_select()\nops.view.camera_lock()", 0.6)
            n, points, zoom = len(steps()), get("[p[:2] for p in L.active.points]"), get(CAMERA)
            moved_to([(560, 300), (561, 300)])
            key("G")
            moved_to([(600, 320)])
            go("wm.mouse_simulate(600, 320, wheel=1.0)", 0.9)
            moved_to([(630, 330), (640, 330)])
            zoomed = get(CAMERA)
            assert abs(zoomed - zoom) > .01, zoomed
            click(640, 330) if end == "click" else key("Escape")
            time.sleep(0.9)
            assert get(CAMERA) == zoomed, (end, get(CAMERA), zoomed)
            assert steps()[n:] == ["Move Camera"] + (["Move"] if end == "click" else []), (end, steps()[n:])
            if end == "click":
                go("ops.ed.undo()", 0.2)
                assert get(CAMERA) == zoomed
            assert get("[p[:2] for p in L.active.points]") == points, end

        # --- A bone's Angle dragged in the panel, then let go of: the very same number, and no key
        for angle in (.0537, 1.2345, -.7771, .4163):
            go(BONE + "doc.frame_current = 7\nR.bone_set('arm', angle=%r)\nops.anim.keyframe_insert()\n"
                      "doc.frame_current = 12\nR.select_bone('arm')\nwm.properties_tab('BONE')" % angle, 0.5)
            n, was = len(steps()), bones()
            b = drag_held((1515, 480), (37, 0))
            assert bones() != was, "the Angle wasn't dragged"
            key("Escape")
            let_go(b)
            assert bones() == was and len(steps()) == n, (angle, steps()[n:], bones(), was)

        # --- The same between two keys, a bone leaning back: its turn, worked out from its angle again, came out a hair off
        for on in (9, 12):
            go(BONE.replace("tail_x='.5', tail_y='.1'", "tail_x='-.8', tail_y='.3'") +
               "for f, v in ((7, 3.0174), (19, 1.824)):\n    doc.frame_current = f\n    R.bone_set('arm', angle=v)\n"
               "    ops.anim.keyframe_insert()\n"
               "doc.frame_current = %d\nR.select_bone('arm')\nwm.properties_tab('BONE')" % on, 0.4)
            n, was = len(steps()), bones()
            b = drag_held((1515, 480), (37, 0))
            assert bones() != was, "the Angle wasn't dragged"
            key("Escape")
            let_go(b)
            assert bones() == was and len(steps()) == n, (on, steps()[n:], bones(), was)

        # --- A right click that lets go of a drag, or of the tool pie, opens no menu
        def no_menu(what, a, by):
            was = bones()
            b = drag_held(a, by)
            assert bones() != was, what + " wasn't dragged"
            right_click(b)
            let_go(b)
            assert bones() == was, what
            assert get("_oanim.menu_open()") is None, what + ": a menu opened"

        go(BONE + "ops.armature.bendy_set(bone='arm')\ndoc.frame_current = 5\nops.armature.select_none()\n"
                  "R.select_bone('arm')\nops.wm.tool_select()", 0.6)
        no_menu("a curve handle", screen(-.3 + .8 / 3, .1 / 3), (15, -40))
        moved_to([(560, 300), (561, 300)])
        go("wm.key_press_simulate('Tab', ctrl=True)", 0.3)
        assert get("wm.tool_pie()")["open"]
        right_click((561, 300))
        assert not get("wm.tool_pie()")["open"] and get("_oanim.menu_open()") is None, "the tool pie"
        # (One that lets go of nothing opens it.)
        right_click(screen(0, .035))
        assert get("_oanim.menu_open()"), "a bone's menu"
        key("Escape")

        # --- The curve in a key's popover: its handle dragged and let go of, the keys as they were
        go(BONE + "for f, v in ((5, .3), (20, .9)):\n    doc.frame_current = f\n    R.bone_set('arm', angle=v)\n"
                  "    ops.anim.keyframe_insert()\nR.select_bone('arm')\nops.anim.keys_select_all()\ndoc.frame_current = 12", 0.6)
        keys = "L.active.keyframes('bones[\"arm\"].angle')"
        header = next(v for k, v in get("_oanim.header_rows()").items() if k.startswith("Timeline"))
        n, was = len(steps()), get(keys)
        for end in ("Escape", "right", ""):
            click(396, (header[1] + header[3]) / 2)
            x, y = get("_oanim.menu_open()")[:2]
            b = drag_held((x + 71, y + 142), (12, -30))
            assert get(keys) != was, "the curve's handle wasn't dragged"
            key("Escape") if end == "Escape" else right_click(b) if end else None
            let_go(b)
            if end:
                assert get(keys) == was and len(steps()) == n, (end, steps()[n:], get(keys), was)
            else:
                assert get(keys) != was and steps()[n:] == ["Bezier Handles"], steps()[n:]
            moved_to([(700, 200)])
            key("Escape")

        # --- Points extruded on a drawing that bones bend: under the mouse while they move, as where they are put
        go(BENT, 0.6)
        shown = lambda: get("[p[:2] for p in wm.points_shown(L.active)]")
        moved_to([(560, 300), (561, 300)])
        key("E")
        moved_to([(580, 290), (600, 270)])
        time.sleep(0.2)
        moving = shown()
        assert len(moving) == 6, moving
        click(600, 270)
        assert all(abs(p - q) < 1e-3 for a, b in zip(moving, shown()) for p, q in zip(a, b)), (moving, shown())

        # --- A 2 Axis Controller's knob dragged in the Bone Actions tab's Spots box: put back as in the viewport
        go(BONE + "R.select_bone('arm')\nops.armature.bone_convert(type='CONTROLLER_2D')\n"
                  "for side in ('RIGHT', 'UP'): ops.armature.controller_action_new(side=side); ops.anim.action_set(name='')\n"
                  "doc.frame_current = 10\nR.select_bone('arm')\nwm.properties_tab('BONE_ACTIONS')\n"
                  "for card in ('Actions', 'Fix Actions'): wm.properties_panel_click('Bone Actions', card, False)\n"
                  "R.bone_set('arm', knob=(5., 5.))\n"
                  "ops.anim.keyframe_insert()", 0.5)
        knob = "[b['knob'] for b in L['Rig'].bones][0]"
        # (Where the box is in the panel: a click in it moves the knob. The panels above it folded.)
        for y in range(456, 670, 14):
            at = (1500.0, float(y))
            n = len(steps())
            click(*at)
            if get(knob) != [5., 5.] and max(abs(v - 5.) for v in get(knob)) > .01:
                assert steps()[-1] == "Move Knob" and len(steps()) == n + 1, steps()
                break
        else:
            raise AssertionError("no Spots box in the panel")
        n, was = len(steps()), bones()
        for end in ("Escape", "right"):
            b = drag_held(at, (24, 24))
            assert bones() != was, "the knob wasn't dragged"
            if end == "right":
                right_click(b)
            else:
                key("Escape")
            mouse(b[0] + 6, b[1] + 6)
            let_go(b)
            assert bones() == was and len(steps()) == n, (end, steps()[n:], bones(), was)

        # --- Bones in Edit Frame 0 on another frame: refused at the press, not after the move
        go(BENT + "\nops.mesh.select_none()\nL.active = L['Rig']\nL['Rig'].select_bone('arm')\nwm.set_edit_mode('EDIT_FRAME_0')", 0.3)
        n, was = len(steps()), bones()
        moved_to([(560, 300), (561, 300)])
        key("G")
        moved_to([(600, 270)])
        assert bones() == was, "a bone moves where it can't"
        assert "Pose" in str(get("wm.banner_report()")), get("wm.banner_report()")
        key("Escape")
        assert bones() == was and len(steps()) == n, steps()[n:]

        # --- G on points where their drawing is edge-on: refused at the press; with others picked those alone move, and Esc
        FLAT = (NEW + "ops.layer.new()\nL.active.name = 'Art'\nL['Art'].add_curve([(-.3, .1), (0, .2), (.3, .1)])\n"
                "wm.set_edit_mode('EDIT')\ndoc.frame_current = 10\nwm.set_edit_mode('POSE')\nL['Art'].scale_x = -1.0\n"
                "doc.frame_current = 0\nops.layer.new()\nL.active.name = 'Beside'\n"
                "L['Beside'].add_curve([(-.3, -.2), (.3, -.3)])\ndoc.frame_current = 5\nwm.set_edit_mode('POSE')\n"
                "ops.wm.tool_select()\nops.layer.select_none()\nL.active = L['Art']\nL['Art'].selected = True\n")
        PLACES = "[[p[:2] for p in L[name].points] for name in ('Art', 'Beside')]"
        for both in (False, True):
            go(FLAT + ("L['Beside'].selected = True\n" if both else "") + "ops.mesh.select_all()", 0.3)
            n, was = len(steps()), get(PLACES)
            for end in ("Escape", "click"):
                moved_to([(560, 300), (561, 300)])
                key("G")
                # (With nothing to move no move begins, which would take the next click and keys.)
                assert oa_remote.call(session, "get_state")["result"]["transforming"] == both, both
                moved_to([(600, 270), (610, 260)])
                now = get(PLACES)
                assert now[0] == was[0], (both, "flat points move while they are dragged", now[0])
                assert (now[1] != was[1]) == both, (both, now[1])
                assert "Art is squashed flat there: change it on another frame" in str(get("wm.banner_report()")), both
                key("Escape") if end == "Escape" else click(610, 260)
                now = get(PLACES)
                assert now[0] == was[0], (both, end, now[0])
                if end == "Escape":
                    assert now == was and len(steps()) == n, (both, steps()[n:])
                elif both:
                    assert now[1] != was[1] and len(steps()) == n + 1, (both, steps()[n:])
            assert not get("[k['frame'] for i in range(3) for k in L['Art'].keyframes('points[%d].pos' % i)]")
        # On frame 0 too, sized to nothing there: it was put in one place with the first move
        go(NEW + "ops.layer.new()\nL.active.name = 'Art'\nL['Art'].add_curve([(-.3, .1), (0, .2), (.3, .1)])\n"
                 "L['Art'].scale_x = 0.0\nops.layer.new()\nL.active.name = 'Beside'\n"
                 "L['Beside'].add_curve([(-.3, -.2), (.3, -.3)])\nops.wm.tool_select()\nops.layer.select_none()\n"
                 "L.active = L['Art']\nL['Art'].selected = L['Beside'].selected = True\nops.mesh.select_all()", 0.3)
        was = get(PLACES)
        moved_to([(560, 300), (561, 300)])
        key("G")
        moved_to([(600, 270), (610, 260)])
        for end in ("held", "let go"):
            now = get(PLACES)
            assert now[0] == was[0] and now[1] != was[1], (end, now, was)
            click(610, 260)

        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("drags put back: no GL, skipped")
else:
    in_a_window()
print("drags put back: ok")
