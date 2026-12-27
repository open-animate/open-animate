"""Quitting frees the viewports' renderers while their GL context lives (viewport_renderers_free in App::window_exit),
and a renderer held in a static that goes at exit, after the context, frees nothing (gpu::gl_context_destroyed). Before,
the viewports' renderers went at exit too, after gpu_device_gl.cc's tables they free into (memory_held_set's, the spares,
the deletes waiting) were gone: every quit crashed, reading freed memory.

Quitting needs a window and its GL, which a background run hasn't: this starts a private copy of the same build (its
own LOCALAPPDATA, on the left monitor, not taking the focus), draws in it, quits it with wm.quit and checks it closed
cleanly, writing no crash report.

Run with:  OpenAnimate --background --python tests/test_quit_renderers.py
"""

def quit_in_a_window():
    """A private copy drawn in and quit: its exit code and the crash reports it wrote."""
    import json
    import os
    import shutil
    import subprocess
    import sys
    import tempfile
    import time
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_quit_")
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

        def frames(n=4):
            for _ in range(n):
                oa_remote.call(session, "screenshot", max_size=16)

        go("oanim.ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 0.5)
        # Something in the view, so its renderer holds images: two filled boxes, one inked, on layers of their own.
        go("oanim.ops.layer.new()\n"
           "l = oanim.data.layers.active\n"
           "oanim.ops.draw.preset_load(name='Ink')\n"
           "l.add_primitive('BOX', [(-1.0, -1.0), (1.0, 1.0)], fill=True)\n"
           "oanim.ops.layer.new()\n"
           "oanim.data.layers.active.add_primitive('BOX', [(-0.5, -0.5), (1.5, 1.5)], fill=True)", 0.5)
        frames()
        held = json.loads(go("print(json.dumps(sum(1 for v in _oanim.gpu_memory().values() if isinstance(v, tuple))))"))
        assert held > 0, "nothing drawn"
        try:
            go("oanim.ops.wm.quit(confirmed='1')")
        except (ValueError, OSError):
            pass  # it can close the connection before its answer is out: how it closed is checked below
        code = proc.wait(timeout=60)
        crashes = os.path.join(env["LOCALAPPDATA"], "OpenAnimate", "crashes")
        reports = sorted(os.listdir(crashes)) if os.path.isdir(crashes) else []
        return code, reports
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        shutil.rmtree(work, ignore_errors=True)


code, reports = quit_in_a_window()
assert reports == [], "the private copy crashed as it quit: %r" % reports
assert code == 0, "the private copy quit with %#x" % (code & 0xFFFFFFFF)
print("quit_renderers: quit cleanly")
