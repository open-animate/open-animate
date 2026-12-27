"""Properties' key buttons: one narrow column at the row's right end with nothing after it, and Pin to Timeline in the
button's right-click menu once its property is animated. In a window.

Run with:  OpenAnimate --background --python tests/test_key_button_column.py
"""

import _oanim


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
    work = tempfile.mkdtemp(prefix="oanim_key_buttons_")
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

        def go(code, wait=0.06):
            out = oa_remote.run(session, "import json, oanim, _oanim\nwm, ops = oanim.wm, oanim.ops\n" + code)
            time.sleep(wait)
            return out.strip()

        def places():
            return json.loads(go("print(json.dumps(_oanim.key_button_places()))"))

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                go("wm.mouse_simulate(%f, %f%s)" % (x, y, more))
            time.sleep(0.25)

        def pinned():
            return go("print(oanim.data.layers.active.channel_pinned('opacity'))") == "True"

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new()\noanim.data.document.frame_current = 5\n"
           "wm.properties_tab('LAYER')", 0.8)
        now = places()
        assert "opacity" in now, now
        for path, (x0, y0, x1, right) in now.items():
            assert 15 < x1 - x0 < 30, (path, x0, x1)
            assert abs(right - x1) < 1.5, (path, x1, right)
        x0, y0, x1, right = now["opacity"]
        at = (x0 + x1) / 2, y0 + (x1 - x0) / 2

        # Not animated: nothing to pin, so no menu; the click after goes to the button.
        click(*at, 1)
        click(at[0] + 14, at[1] + 14)
        assert not pinned()
        go("ops.anim.keyframe_toggle(layer=str(oanim.data.layers.active.id), paths='opacity')", 0.3)
        assert places()["opacity"][:3] == [x0, y0, x1], "the row stays as it was"
        click(*at, 1)
        click(at[0] + 14, at[1] + 14)
        assert pinned(), "Pin to Timeline"
        click(*at, 1)
        click(at[0] + 14, at[1] + 14)
        assert not pinned(), "Unpin from Timeline"
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("key button column: no GL, skipped")
else:
    in_a_window()
print("key button column: ok")
