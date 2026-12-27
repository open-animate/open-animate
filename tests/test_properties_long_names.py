"""Names too long for their row in Properties' lists of actions and fixes are cut off where the row's buttons start, instead
of running on under them; one that fits is whole.

Run with:  OpenAnimate --background --python tests/test_properties_long_names.py
"""
import _oanim


def in_a_window():
    import base64
    import json
    import os
    import shutil
    import subprocess
    import sys
    import tempfile
    import time
    here = os.path.dirname(os.path.abspath(__file__))
    sys.path.insert(0, os.path.join(here, "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_propnames_")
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

        def go(code, wait=0.0):
            out = oa_remote.run(session, "import oanim, _oanim, json\nops, doc, layers = oanim.ops, "
                                         "oanim.data.document, oanim.data.layers\n" + code)
            time.sleep(wait)
            return out

        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 0.5)
        go("ops.layer.new_bone()\n"
           "ops.armature.bone_add(name='Bone', head_x='3', head_y='3', tail_x='3.5', tail_y='3')\n"
           "layers.active.select_bone('Bone')\n"
           "assert ops.armature.bone_convert(type='CONTROLLER_2D') == {'FINISHED'}\n"
           "ops.anim.action_new(name='Up')\ndoc.frame_current = 20\nops.anim.action_set(name='')\n"
           "doc.frame_current = 5\nlayers.active.select_bone('Bone')\n"
           "assert ops.armature.bone_fix_new() == {'FINISHED'}\nops.anim.action_set(name='')\n"
           "layers.active.select_bone('Bone')\noanim.wm.properties_tab('BONE_ACTIONS')", 1.0)
        fix = json.loads(go("print(json.dumps(layers.active.bone_fixes[0]['name']))"))

        def drawn(name):
            return [n for n in json.loads(go("print(json.dumps(_oanim.properties_names_drawn()))")) if n[0] == name]

        def rename(old, new):
            go("assert ops.anim.action_rename(name=%r, to=%r) == {'FINISHED'}" % (old, new), 0.4)
            return drawn(new)

        # Short: whole. Long: cut off, at the same place.
        short = rename(fix, "Fix")
        assert short, "the Fix Actions list isn't drawn"
        long = rename("Fix", "W" * 80)
        assert len(long) == len(short)
        for (_, x, width, end), (_, x2, width2, end2) in zip(short, long):
            assert x + width <= end, ("a short name is whole", x, width, end)
            assert x2 == x and end2 == end and x2 + width2 > end2, ("a long one is cut off", x2, width2, end2)

        # In the picture: nothing from there to the row's end changes with the name, and right up to there it does.
        pixel_rows = pixels()
        shots = []
        for old, new in (("W" * 80, "Fix"), ("Fix", "W" * 80)):
            rename(old, new)
            go("oanim.wm.mouse_simulate(500, 300)", 0.3)
            shot = oa_remote.call(session, "screenshot", max_size=8000)["result"]
            shots.append(pixel_rows(base64.b64decode(shot["png"])))
        scale = shot["scale"]
        (a, size), (b, _) = shots
        end = long[-1][3] * scale
        left = long[-1][1] * scale
        across = [i // size for y in range(len(a)) if a[y] != b[y]
                  for i in range(int(left) * size, len(a[y])) if a[y][i] != b[y][i]]
        assert across and end - 14 * scale < max(across) <= end, ("cut off where the buttons start", max(across), end)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


def pixels():
    """test_layers_long_names.py's reader of a PNG's pixels."""
    import ast
    import os
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "test_layers_long_names.py")
    tree = ast.parse(open(path, encoding="utf-8").read())
    tree.body = [n for n in tree.body if isinstance(n, ast.FunctionDef) and n.name == "pixel_rows"]
    names = {}
    exec(compile(tree, path, "exec"), names)
    return names["pixel_rows"]


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("properties_long_names: no GL, skipped")
else:
    in_a_window()
print("properties_long_names: ok")
