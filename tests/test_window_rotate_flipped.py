"""R pressed and the mouse taken round (a private copy): the picked bones turn the way the mouse goes, in a bone layer turned
over too, and in one inside another, each its own way.
Run: OpenAnimate --background --python tests/test_window_rotate_flipped.py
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
    work = tempfile.mkdtemp(prefix="oanim_rotate_")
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

        SCENE = """
ops.wm.read_homefile(confirmed='1')
doc.auto_key = True
ops.layer.new_bone()
L.active.name = 'Rig'
ops.armature.bone_add(name='Arm', head_x='0', head_y='0', tail_x='.8', tail_y='.2')
if %(inner)r:
    ops.layer.select_none()
    ops.layer.new_bone()
    L.active.name = 'Inner'
    ops.armature.bone_add(name='Tail', head_x='.2', head_y='-1', tail_x='.6', tail_y='-1.4')
    ops.layer.move_to_group(group=str(L['Rig'].id))
"""
        PICK = """
L.active = L['Rig']
ops.armature.select_none()
if %(inner)r:
    L['Inner'].select_bone('Tail', extend=True)
L['Rig'].select_bone('Arm', extend=True)
L.active = L['Rig']
"""
        way = lambda layer: get("(lambda l: (lambda h, t: __import__('math').atan2(t[1] - h[1], t[0] - h[0]))"
                                "(*[l.to_document(l.bones[0][e]) for e in ('head', 'tail')]))(L[%r])" % layer)
        for over, inner in (("", False), ("Rig", False), ("Inner", True)):
            for frame in (0, 12):
                go(SCENE % {"inner": inner}, 0.2)
                path = layout([{"id": 1, "type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 150.0}], {"areas": [1], "central": True})
                go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 0.6)
                go(("L[%r].scale_x = -1\n" % over if over else "") + "doc.frame_current = %d" % frame, 0.2)
                go("ops.wm.tool_select()\n" + PICK % {"inner": inner}, 0.3)
                layers = ["Rig"] + (["Inner"] if inner else [])
                was = [way(l) for l in layers]
                # A quarter turn about the bones' middle, wherever that is: far off, the way round is what counts
                mouse(1400, 450)
                key("R")
                for x, y in ((1390, 400), (1370, 340), (1340, 280), (1300, 220)):
                    mouse(x, y)
                # As it is dragged (the click hands the turn to the operator, which works the way round out itself), then done
                for done in (False, True):
                    if done:
                        mouse(1300, 220, ", 0, True")
                        mouse(1300, 220, ", 0, False")
                    time.sleep(0.2)
                    turned = [math.degrees(math.remainder(way(l) - w, 2 * math.pi)) for l, w in zip(layers, was)]
                    assert all(5 < t < 90 for t in turned) and max(turned) - min(turned) < 0.1, (over, frame, done, turned)
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window rotate flipped: no GL, skipped")
else:
    in_a_window()
print("window rotate flipped: ok")
