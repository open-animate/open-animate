"""E over a Shape panel field that takes its value from a shape (editors/properties.cc): the
Line and Fill colours, Line Width and the Brush preview have no eyedropper buttons; E with the pointer over one starts
its eyedropper (ui_eyedropper_key), and E elsewhere in the panel starts none. Keys and the panel need the window: in a
window this starts a private copy of the same build, makes a shape there over remote control, moves the mouse over
each field and presses E (_oanim.shape_panel_fields says where each is and whether its eyedropper runs). In the
background, that nothing is drawn.

Run with:  OpenAnimate --background --python tests/test_shape_panel_eyedropper_key.py
"""

import _oanim

assert _oanim.shape_panel_fields() == {}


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
    work = tempfile.mkdtemp(prefix="oanim_ekey_")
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
            out = oa_remote.run(session, "import oanim, _oanim, json\n" + code)
            time.sleep(wait)
            return out

        def fields():
            return json.loads(go("print(json.dumps(_oanim.shape_panel_fields()))"))

        go("oanim.ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 0.5)
        go("oanim.ops.layer.new()\n"
           "l = oanim.data.layers.active\n"
           "l.add_curve([(-0.3, -0.3), (0.3, -0.3), (0.3, 0.3), (-0.3, 0.3)], closed=True, fill=True)\n"
           "oanim.ops.mesh.select_all()\n"
           "oanim.wm.properties_tab('SHAPE')", 1.5)
        # The panel scrolled down so its Brush row is on screen (the private copy's window is small).
        f = fields()
        assert set(f) >= {"line", "fill", "width", "brush"}, f
        x, y, w, h = f["width"]["rect"]
        go("oanim.wm.mouse_simulate(%f, %f)" % (x + w * 0.5, y - 60.0), 0.3)
        go("oanim.wm.mouse_simulate(%f, %f, wheel=-10)" % (x + w * 0.5, y - 60.0), 0.8)
        f = fields()
        assert not any(v["picking"] for v in f.values()), f
        results = {}
        for name in ("line", "fill", "width", "brush"):
            x, y, w, h = f[name]["rect"]
            go("oanim.wm.mouse_simulate(%f, %f)" % (x + w * 0.5, y + h * 0.5), 0.4)
            go("oanim.wm.key_press_simulate('E')", 0.6)
            now = fields()
            results[name] = sorted(k for k, v in now.items() if v["picking"])
            go("oanim.wm.key_press_simulate('Escape')", 0.6)
            assert not any(v["picking"] for v in fields().values()), (name, fields())
        # Between the fields (the material row's label): E starts nothing.
        x, y, w, h = f["width"]["rect"]
        go("oanim.wm.mouse_simulate(%f, %f)" % (x - 40.0, y - 30.0), 0.4)
        go("oanim.wm.key_press_simulate('E')", 0.6)
        results["between"] = sorted(k for k, v in fields().items() if v["picking"])
        return results
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("shape_panel_eyedropper_key: no GL, the window part skipped")
else:
    got = in_a_window()
    for name in ("line", "fill", "width", "brush"):
        assert got[name] == [name], ("E over %s starts its own eyedropper only" % name, got)
    assert got["between"] == [], got
print("shape_panel_eyedropper_key: ok")
