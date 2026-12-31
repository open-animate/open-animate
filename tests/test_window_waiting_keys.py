"""What is asked over one part of the window doesn't wait to act somewhere else later (a private copy): the Motion Path tool's G
and Alt S over the toolbar, Alt S over a timeline with no timing chart; a drawing or a spot shown by hovering it goes as its panel does,
in another workspace; and a new project waits for a bone being moved.
Run: OpenAnimate --background --python tests/test_window_waiting_keys.py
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
    work = tempfile.mkdtemp(prefix="oanim_window_waiting_keys_")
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
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.06)

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)
            time.sleep(0.15)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.25)

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.25)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        # --- The Motion Path tool's keys pressed over the toolbar: nothing follows the mouse over the drawing afterwards
        path = ("ops.wm.read_homefile(confirmed='1')\nL.active.add_curve([(0, 0), (.3, 0), (.3, .3)])\nops.mesh.select_none()\n"
                "doc.auto_key = True\nfor f, x, y in ((10, -.5, .1), (20, .1, .6), (30, .5, .1), (40, -.4, -.4)):\n"
                "    doc.frame_current = f; L.active.location_x = x; L.active.location_y = y\n"
                "doc.frame_current = 12; doc.motion_paths = True; ops.wm.tool_motion_path()\n"
                "ops.anim.motion_path_brush_set(brush='EDIT')\nops.anim.motion_path_select(layer=str(L.active.id), frame='20')")
        keys = lambda: get("[[k['frame'], list(k['value']), k['interp']] for k in L.active.keyframes('position')]")
        for name, held in (("G", {}), ("S", {"alt": True})):
            go(path, 0.5)
            was, before = keys(), steps()
            mouse(30, 283)
            mouse(31, 283)
            key(name, **held)
            mouse(500, 200)
            mouse(560, 330)
            click(561, 330)
            assert keys() == was, ("asked over the toolbar", name, held, was, keys())
            assert not [n for n in steps()[len(before):] if "Path" in n], (name, held, steps())
            go(path, 0.5)
            mouse(500, 200)
            mouse(501, 200)
            key(name, **held)
            mouse(560, 330)
            click(561, 330)
            assert [n for n in steps() if "Path" in n], ("over the drawing it does", name, held, steps())

        # --- Alt S over the timeline while no timing chart shows: once one does, the mouse alone retimes nothing
        go(path + "\ndoc.motion_paths = True", 0.5)
        x0, y0, x1, y1 = get("[list(p) for p in _oanim.timeline_places()][0]")[:4]
        assert not get("len(wm.timing_chart_rows())"), "a chart shows"
        was = keys()
        mouse((x0 + x1) / 2, (y0 + y1) / 2)
        mouse((x0 + x1) / 2 + 1, (y0 + y1) / 2)
        key("S", alt=True)
        go("ops.anim.motion_path_brush_set(brush='EDIT_TIMING')\nops.anim.motion_path_select(layer=str(L.active.id), frame='15')", 0.5)
        assert get("len(wm.timing_chart_rows())"), "no chart"
        mouse(450, 300)
        mouse(380, 330)
        assert keys() == was, ("asked before there was a chart", was, keys())

        # --- A drawing shown by hovering its tile: gone with the shelf, in another workspace
        go("ops.wm.read_homefile(confirmed='1')\nfor i, n in enumerate(('one', 'two', 'three')):\n"
           "    ops.layer.new(); L.active.name = n\n"
           "    L.active.add_curve([(i * .3, 0), (i * .3 + .2, 0), (i * .3 + .2, .3)], closed=True, fill=True)\n"
           "for l in L.all(): l.selected = l.name in ('one', 'two', 'three')\nops.layer.wrap_in_switch()", 1.0)
        shown = lambda: get("[n for n in oanim.data.draw_order if n in ('one', 'two', 'three')]")
        was = shown()
        for x in (1092, 1170, 1248):
            mouse(x, 780)
            mouse(x + 1, 780)
            time.sleep(0.3)
            if shown() != was:
                break
        assert shown() != was, ("hovered", was, shown())
        key("PageDown", ctrl=True)
        time.sleep(0.4)
        mouse(400, 300)
        time.sleep(0.3)
        assert shown() == was, ("in the other workspace", was, shown())
        key("PageUp", ctrl=True)

        # --- The same for a 2 Axis Controller's spot
        spot = ("ops.wm.read_homefile(confirmed='1')\ndoc.auto_key = True\nops.layer.new_bone()\nrig = L.active\n"
                "ops.armature.bone_add(name='joy', head_x='-3', head_y='3', tail_x='-2.5', tail_y='3')\n"
                "rig.bone_set('joy', strength=0.0)\nops.layer.new()\nface = L.active\nface.name = 'Face'\n"
                "face.add_curve([(0, 0), (1, 0)])\nops.layer.move_to_group(group=str(rig.id))\nL.active = rig\n"
                "for name, to in (('turn_r', (2, 0)), ('look_up', (0, 2))):\n    ops.anim.action_new(name=name)\n"
                "    doc.frame_current = 20; face.set_point(0, to); doc.frame_current = 21; doc.action = ''; doc.frame_current = 0\n"
                "rig.select_bone('joy')\nops.armature.bone_convert(type='CONTROLLER_2D')\n"
                "ops.armature.controller_side(side='RIGHT', action='turn_r')\nops.armature.controller_side(side='UP', action='look_up')\n"
                "ops.armature.controller_spot_add(name='Far', x='15', y='15')\ndoc.frame_current = 5\nwm.properties_tab('BONE_ACTIONS')\n"
                "for card in ('Actions', 'Fix Actions'): wm.properties_panel_click('Bone Actions', card, False)")
        go(spot, 0.8)
        pose = lambda: get("_oanim.controller_preview_points([l.id for l in L.all() if l.name == 'Face'][0])")
        assert pose() is None
        # (Where the spot is down the panel, the panels above it folded.)
        for y in range(449, 600, 9):
            mouse(1500, y)
            mouse(1506, y)
            time.sleep(0.6)
            if pose() is not None:
                break
        assert pose() is not None, "the spot isn't shown"
        key("PageDown", ctrl=True)
        time.sleep(0.4)
        mouse(400, 300)
        time.sleep(0.4)
        assert pose() is None, ("in the other workspace", pose())
        key("PageUp", ctrl=True)

        # --- A bone being moved with G: a new project or a file asked for by a script waits, and the bone can go on
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new_bone()\nL.active.name = 'Rig'\n"
           "ops.armature.bone_add(name='B', head_x='0', head_y='0', tail_x='1', tail_y='0')\nL.active.select_bone('B')\n"
           "ops.wm.tool_select()\ndoc.frame_current = 0", 0.5)
        name = os.path.join(work, "other.oanim")
        go("ops.wm.save_copy(filepath=%r)" % name)
        mouse(500, 200)
        mouse(501, 200)
        key("G")
        mouse(540, 240)
        for asked in ("ops.wm.read_homefile(confirmed='1')", "ops.wm.open_mainfile(filepath=%r, confirmed='1')" % name):
            assert "CANCELLED" in go("print(%s)" % asked, 0.3), asked
        mouse(580, 300)
        assert get("[l.name for l in L.all() if l.type == 'BONE']") == ["Rig"]
        key("Escape")
        assert "FINISHED" in go("print(ops.wm.read_homefile(confirmed='1'))", 0.3)
        assert not get("[l.name for l in L.all() if l.type == 'BONE']")
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window waiting keys: no GL, skipped")
else:
    in_a_window()
print("window waiting keys: ok")
