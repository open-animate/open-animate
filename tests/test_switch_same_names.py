"""Two drawings of a switch with the same name are each picked by themselves: their dots in the Layers editor (in a window),
and layer.switch_set and switch_replace_keys by id, where a name is the first with it.

Run with:  OpenAnimate --background --python tests/test_switch_same_names.py
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile

import oanim
import _oanim

SCENE = """
ops.wm.read_homefile(confirmed='1')
doc.auto_key = True
made = []
for i in range(3):
    ops.layer.new()
    l = L.active
    l.name = 'Mouth %d' % i
    l.add_curve([(-.5, -.5), (.5, -.5), (.5, .5), (-.5, .5)], closed=True, fill=True)
    made.append(l.id)
for l in L.all():
    l.selected = l.id in made
ops.layer.wrap_in_switch()
L.active.name = 'Mouth'
for l in L.all():
    if l.id in made:
        l.name = 'O' if l.id != made[2] else 'Shut'
"""

doc, layers, ops = oanim.data.document, oanim.data.layers, oanim.ops
exec(SCENE, {"ops": ops, "doc": doc, "L": layers})
switch = next(l for l in layers.all() if l.name == "Mouth")
twins = [l.id for l in switch.children if l.name == "O"]
shut = next(l.id for l in switch.children if l.name == "Shut")
assert len(twins) == 2, twins


def shown(frame):
    return int(next(k for k in reversed(switch.keyframes("switch")) if k["frame"] <= frame)["value"])


for frame, child in ((5, twins[1]), (10, twins[0]), (15, shut)):
    doc.frame_current = frame
    assert ops.layer.switch_set(layer=str(switch.id), child=str(child)) == {"FINISHED"}
    assert shown(frame) == child, (frame, child, switch.keyframes("switch"))
doc.frame_current = 20
assert ops.layer.switch_set(layer=str(switch.id), child="O") == {"FINISHED"} and shown(20) == twins[0]
assert ops.layer.switch_set(layer=str(switch.id), child="99999") == {"CANCELLED"}
assert ops.layer.switch_replace_keys(layer=str(switch.id), **{"from": str(shut)}, child=str(twins[1])) == {"FINISHED"}
assert shown(15) == twins[1], switch.keyframes("switch")


def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_same_names_")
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

        go(SCENE, 0.3)
        path = layout([{"id": 1, "type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 120.0}, {"id": 2, "type": "LAYERS"}],
                      {"split": "X", "ratio": .6, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]})
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 1.0)
        rows = get("[[l.id, l.name] for l in next(l for l in L.all() if l.name == 'Mouth').children]")
        keys = "[[k['frame'], k['value']] for k in next(l for l in L.all() if l.name == 'Mouth').keyframes('switch')]"
        for frame, (child, name) in zip((5, 10, 15), rows):
            go("doc.frame_current = %d" % frame, 0.2)
            click(*get("_oanim.layer_switch_dot(%d)" % child))
            assert get(keys)[-1] == [frame, child], (name, child, get(keys))
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("switch same names: no GL, the window skipped")
else:
    in_a_window()
print("switch same names: ok")
