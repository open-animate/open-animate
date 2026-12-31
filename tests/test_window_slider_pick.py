"""As only a window shows them (a private copy): Alt click on a slider's bar (a 2 Axis Controller with sides on one axis)
picks its bone layer from another layer on any frame, in the Select and Motion Path tools, as its knob does; the box of
one with both axes stays out of the way away from frame 0. The status bar ends with the version whatever else it shows.

Run: OpenAnimate --background --python tests/test_window_slider_pick.py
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
    work = tempfile.mkdtemp(prefix="oanim_slider_pick_")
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

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        # --- The version, last in the status bar
        parts = get("_oanim.status_parts_shown()")
        assert len(parts) > 1 and parts[-1] == get("_oanim.app_version()"), ("the version in the corner", parts)

        # --- A rig with a slider and a controller of two axes, and a drawing apart from them
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.select_none()\ndoc.auto_key = True\n"
           "ops.layer.new_bone(); R = L.active; R.name = 'Rig'\n"
           "for n, x, y in (('arm', -1, -.5), ('slide', -1, .6), ('both', 0, .6)):\n"
           "    ops.armature.bone_add(name=n, head_x=str(x), head_y=str(y), tail_x=str(x + .4), tail_y=str(y), parent='')\n"
           "for name in ('a', 'b', 'c'):\n"
           "    ops.anim.action_new(name=name)\n    doc.frame_current = 12\n    R.bone_set('arm', angle=.5)\n"
           "    doc.frame_current = 0\n    ops.anim.action_set(name='')\n"
           "for bone, sides in (('slide', {'DOWN': 'a'}), ('both', {'DOWN': 'b', 'RIGHT': 'c'})):\n"
           "    ops.armature.select_none(); R.select_bone(bone)\n"
           "    assert ops.armature.bone_convert(type='CONTROLLER_2D') == {'FINISHED'}\n"
           "    for side, action in sides.items():\n"
           "        assert ops.armature.controller_side(side=side, action=action) == {'FINISHED'}\n"
           "ops.layer.select_none(); ops.layer.new(); L.active.name = 'Box'\n"
           "L.active.add_curve([(1.0, -.8), (1.3, -.8)])", 0.3)
        path = os.path.join(work, "laid.oanim")
        go("ops.wm.save_copy(filepath=%r)" % path)
        with zipfile.ZipFile(path) as z:
            files = {n: z.read(n) for n in z.namelist()}
        data = json.loads(files["document.json"])
        data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
            {"name": "Layout", "kind": "LAYOUT", "floating": [],
             "areas": [{"type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 150.0, "id": 1}],
             "layout": {"areas": [1], "central": True}}]}
        files["document.json"] = json.dumps(data).encode()
        with zipfile.ZipFile(path, "w") as z:
            for name, text in files.items():
                z.writestr(name, text)
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 0.4)
        shot = oa_remote.call(session, "screenshot")["result"]
        middle = [shot[k] / shot["scale"] / 2 for k in ("width", "height")]

        # Halfway along each box's left edge, well off its knob.
        place = {}
        for b in get("L['Rig'].bones"):
            if "controller_box" in b:
                down = b["controller_box"][0][1] * b["controller_frame_size"] / 2
                assert -down * 150 > 12, ("off the knob", b["name"], down)
                place[b["name"]] = (b["head"][0], b["head"][1] + down)
                place[b["name"] + " knob"] = tuple(b["head"])

        def alt_click(tool, frame, at):
            go("for l in L.all(): l.selected = False\nL.active = L['Box']\ndoc.frame_current = %d\nops.wm.tool_%s()"
               % (frame, tool), 0.1)
            x, y = middle[0] + 150 * at[0], middle[1] - 150 * at[1]
            # (Away first: clicking again in one place picks what is below.)
            for more in ((x + 300, y, ""), (x, y, ""), (x, y, ", 0, True"), (x, y, ", 0, False")):
                go("wm.mouse_simulate(%f, %f%s, alt=True)" % more, 0.05)
            time.sleep(0.1)
            return get("L.active.name")

        wrong = []
        for tool in ("select", "motion_path"):
            for frame in (0, 6):
                for what, want in (("slide knob", "Rig"), ("slide", "Rig"), ("both", "Rig" if frame == 0 else "Box")):
                    got = alt_click(tool, frame, place[what])
                    if got != want:
                        wrong.append((tool, frame, what, got))
        assert not wrong, wrong
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


in_a_window()
print("test_window_slider_pick: OK")
