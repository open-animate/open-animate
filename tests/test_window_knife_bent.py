"""The Knife in a window (a private copy) on drawings a cage and bendy bones bend, in Edit Frame 0: its point goes in at the
click, and the line stays as it was where it shows, a cage's at rest too.
Run: OpenAnimate --background --python tests/test_window_knife_bent.py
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
    work = tempfile.mkdtemp(prefix="oanim_window_knife_bent_")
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

        view = {"id": 1, "type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 150.0}
        art = ("A = L.active; A.name = 'Two'\nA.add_primitive('BOX', [(-.7, -.4), (-.1, .1)], fill=True)\n"
               "A.add_primitive('BOX', [(.2, -.4), (.8, .1)], fill=True)\n"
               "A.add_curve([(-.8, .4), (-.2, .6), (.3, .4), (.9, .6)])\nops.mesh.select_none()\n")
        cage = ("C = L.active; C.name = 'Cage'; C.add_primitive('BOX', [(-1, -.7), (1, .8)], fill=False)\nops.layer.new()\n" + art +
                "ops.object.modifier_add(type='CAGE_DEFORM')\n"
                "A.modifier_set(len(A.modifiers) - 1, layer='Cage', shape=C.shapes[0][0], cage_method='MEAN_VALUE')\n"
                "doc.frame_current = 8\nfor i, at in ((0, (-1.3, -.9)), (2, (1.4, .5)), (3, (-.6, 1.0))): C.set_point(i, at)\n"
                "doc.frame_current = 0; L.active = A\n")
        bendy = ("ops.layer.new_bone(); R = L.active; R.name = 'Rig'\n"
                 "ops.armature.bone_add(name='Up', head_x='-1', head_y='-.6', tail_x='0', tail_y='-.6', parent='')\n"
                 "ops.armature.select_none()\n"
                 "ops.armature.bone_add(name='Fo', head_x='0', head_y='-.6', tail_x='1', tail_y='-.6', parent='Up')\n"
                 "ops.armature.select_none(); ops.armature.bone_relations_set(bone='Fo', connected='1')\n"
                 "for b in ('Up', 'Fo'): L.active = R; ops.armature.bendy_set(bone=b)\n"
                 "ops.layer.new()\n" + art + "ops.layer.move_to_group(group=str(R.id)); L.active = L['Two']\n"
                 "ops.layer.parent_bone_set(bone='Up', deform='CURVE'); ops.layer.parent_bone_set(extend_to='Fo')\n"
                 "L.active = L['Rig']; doc.frame_current = 8\n"
                 "L['Rig'].bone_set('Up', angle=.4); L['Rig'].bone_set('Fo', angle=.7)\n"
                 "doc.frame_current = 0; ops.armature.select_none(); L.active = L['Two']\n")
        on_screen = lambda x, y: (559 + 150 * x, 278 - 150 * y)
        shown = lambda: get("[p[:2] for p in wm.points_shown(L['Two'])]")
        outline = lambda s: get("[list(p) for p in L['Two'].evaluated_outline(%d, 64)[0]]" % s)

        def off(a, b):
            """How far line `b` is from line `a` where it is farthest."""
            def to_line(p, q, r):
                dx, dy = r[0] - q[0], r[1] - q[1]
                long = dx * dx + dy * dy
                t = max(0, min(1, ((p[0] - q[0]) * dx + (p[1] - q[1]) * dy) / long)) if long else 0
                return math.dist(p, (q[0] + dx * t, q[1] + dy * t))
            return max(min(to_line(p, a[i], a[i + 1]) for i in range(len(a) - 1)) for p in b[::3])

        # A pixel is .0067 here, and the pointer goes to whole ones.
        for name, rig, near in (("cage", cage, 0.012), ("bendy", bendy, 0.014)):
            go("ops.wm.read_homefile(confirmed='1')\ndoc.auto_key = True\n" + rig + "ops.wm.tool_select()", 0.4)
            go("ops.wm.save_copy(filepath=%r)" % os.path.join(work, "art.oanim"))
            path = os.path.join(work, "laid.oanim")
            with zipfile.ZipFile(os.path.join(work, "art.oanim")) as z:
                files = {n: z.read(n) for n in z.namelist()}
            data = json.loads(files["document.json"])
            data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
                {"name": "Layout", "kind": "LAYOUT", "areas": [view, {"id": 2, "type": "LAYERS"}, {"id": 3, "type": "TIMELINE"}],
                 "layout": {"split": "Y", "ratio": .6, "parts": [
                     {"split": "X", "ratio": .7, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]}, {"areas": [3]}]},
                 "floating": []}]}
            files["document.json"] = json.dumps(data).encode()
            with zipfile.ZipFile(path, "w") as z:
                for file, text in files.items():
                    z.writestr(file, text)
            for shape, along, middle in ((0, .1, False), (0, .18, False), (1, .1, False), (1, .6, False), (2, .2, False),
                                         (0, .1, True)):
                if middle and name == "bendy":
                    continue
                go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nL.active = L['Two']\ndoc.frame_current = 0" % path, 0.4)
                rest = outline(shape)
                go("doc.frame_current = 8\nops.mesh.select_none()\nwm.set_edit_mode('EDIT_FRAME_0')", 0.3)
                was, line = shown(), outline(shape)
                at = line[int(along * len(line))]
                # (Keys go to the area under the pointer.)
                for _ in range(2):
                    mouse(*on_screen(at[0] + .02, at[1] + .02))
                key("K")
                assert get("wm.tool()") == "KNIFE", get("wm.tool()")
                if middle:
                    go("wm.mouse_simulate(%f, %f, 0, True, ctrl=True)" % on_screen(*at), 0.06)
                    go("wm.mouse_simulate(%f, %f, 0, False, ctrl=True)" % on_screen(*at), 0.2)
                else:
                    mouse(*on_screen(*at))
                    click(*on_screen(*at))
                now = shown()
                what = (name, shape, along, middle)
                assert len(now) == len(was) + 1, (what, len(was), len(now))
                if middle:
                    # The middle of the segment, a straight one at rest.
                    ends = [get("L['Two'].points[%d][:2]" % i) for i in (0, 1)]
                    new = get("L['Two'].points[%d][:2]" % (len(now) - 1))
                    assert math.dist(new, [(ends[0][k] + ends[1][k]) / 2 for k in (0, 1)]) < 1e-4, (what, ends, new)
                else:
                    assert math.dist(now[-1], at) < near, (what, "in at", now[-1], "clicked at", at)
                assert off(line, outline(shape)) < 0.006, (what, "as shown", off(line, outline(shape)))
                go("doc.frame_current = 0", 0.1)
                if name == "cage":
                    assert off(rest, outline(shape)) < 1e-3, (what, "at rest", off(rest, outline(shape)))
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window knife bent: no GL, skipped")
else:
    in_a_window()
print("window knife bent: ok")
