"""The Draw tool hides the edited layer's wires (overlay_wires_shown in editors/viewport.cc): its brushes, erasers and
fills draw no wires whatever the Wireframe overlay; its Pen, which places points, and the other tools follow the
overlay; Wireframe shading always shows them.

And F sizes the Draw tool's line with the mouse on any layer it draws on (draw_adjust_input in editors/viewport.cc),
a raster layer too, before its painting takes the mouse. That needs frames drawn between key, moves and clicks: run in a
window (where there is GL), this starts a private copy of the same build and drives it over remote control.

Run with:  OpenAnimate --background --python tests/test_draw_tool_wires.py
"""

import _oanim
import oanim

wm, ops = oanim.wm, oanim.ops
ops.layer.new()
assert _oanim.overlays()["wireframe"], _oanim.overlays()

ops.wm.tool_select()
assert _oanim.overlay_wires_shown()

ops.wm.tool_draw(mode="FREEHAND")
assert not _oanim.overlay_wires_shown(), "the Draw tool's brush shows no wires"
for mode in ("FILL_PEN", "STROKE_ERASER", "FILL_BUCKET"):
    ops.wm.tool_draw(mode=mode)
    assert not _oanim.overlay_wires_shown(), mode
assert _oanim.overlay_wires_shown(wireframe_shading=True), "Wireframe shading keeps them"
ops.wm.tool_draw(mode="PEN")
assert _oanim.overlay_wires_shown(), "the Pen places points on its wires"

# Off in the overlays: none anywhere.
_oanim.set_overlay("wireframe", False)
ops.wm.tool_select()
assert not _oanim.overlay_wires_shown()


def f_sizes_in_a_window():
    """F, then the mouse moved off to the right: the width follows it, on a raster layer and on a vector layer; a
    click keeps it. In a private copy of this build (frames go by between the remote calls)."""
    import json
    import os
    import shutil
    import subprocess
    import sys
    import tempfile
    import time
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_f_")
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

        def go(code, wait=0.25):
            out = oa_remote.run(session, "import oanim\nwm = oanim.wm\n" + code)
            time.sleep(wait)
            return out

        def width():
            return float(go("print(wm.draw_settings()['line_width'])", 0.0))

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("oanim.ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        X, Y = 700, 450  # the viewport, in the default layout

        def sized(new_layer):
            # (The tool picked once the tool bar has seen the new layer: it gives each kind of layer its own tool.)
            go("oanim.ops.wm.read_homefile(confirmed='1')\n" + new_layer, 0.5)
            go("oanim.ops.wm.tool_draw(mode='FREEHAND')\noanim.ops.draw.preset_load(name='Ink')\n"
               "wm.mouse_simulate(%d, %d)" % (X, Y), 1.0)
            assert go("print(wm.tool())", 0.0).strip() == "DRAW"
            before = width()
            assert go("print(wm.event_simulate('F', area='Viewport'))").strip() == "True", "F is the Draw tool's"
            for x in range(X + 10, X + 160, 15):
                go("wm.mouse_simulate(%d, %d)" % (x, Y), 0.1)
            time.sleep(0.3)
            during = width()
            go("wm.mouse_simulate(%d, %d, button=0, down=True)" % (x, Y), 0.2)
            go("wm.mouse_simulate(%d, %d, button=0, down=False)" % (x, Y), 0.4)
            return before, during, width()

        # On a raster layer no points are editable: F's sizing comes before the raster painting takes the mouse.
        before, during, after = sized("oanim.ops.layer.new_raster()")
        assert during > before * 1.5 and after == during, ("F sizes the brush on a raster layer", before, during, after)
        # (And on a vector layer, as ever: the mouse was over the viewport.)
        before, during, after = sized("oanim.ops.layer.new()")
        assert during > before * 1.5 and after == during, ("F sizes the line on a vector layer", before, during, after)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("draw_tool_wires: no GL, F in a window skipped")
else:
    f_sizes_in_a_window()
    print("draw_tool_wires: F sizes the brush in a window")
print("draw_tool_wires: ok")
