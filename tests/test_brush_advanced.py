"""The Brush Settings window's Advanced button (editors/brush_editor.cc, Preferences' brush_settings_advanced): off by
default, a section shows its simple rows (row_simple) and any other its brush changed; on, every row. The rows a drawn
section shows need it drawn: run in a window (where there is GL), this starts a private copy of the same build, opens
Brush Settings there over remote control and reads the rows drawn (_oanim.brush_settings_rows). In the background, the
button's state and the simple rows.

Run with:  OpenAnimate --background --python tests/test_brush_advanced.py
"""

import _oanim

assert _oanim.brush_settings_advanced() is False
_oanim.brush_settings_advanced_set(True)
assert _oanim.brush_settings_advanced() is True
_oanim.brush_settings_advanced_set(False)

simple = _oanim.brush_settings_row_simple
# What most brushes are made with shows with Advanced off.
for section, label in (("Smoothing", "Stabilization"), ("Brush Tip", "Size"), ("Brush Tip", "Spacing"),
                       ("Brush Tip", "Hardness"), ("Taper", "Start Taper"), ("Color", "Layer Color"),
                       ("Grain", "Pattern"), ("Scattering", "Count"),
                       ("Scattering", "Mode"), ("Color Mixing", "Color Pickup"),
                       ("Watercolor Edge", "Edge on Vector Lines")):
    assert simple(section, label), (section, label)
# The finer settings wait for Advanced; a name is a row's in its own section only.
for section, label in (("Smoothing", "Settle"), ("Brush Tip", "Anti-aliasing"), ("Brush Tip", "Stamp Opacity"),
                       ("Blend Mode", "Global Blend Mode"), ("Grain", "Contrast"), ("Taper", "Measure In"),
                       ("Smoothing", "Size"), ("No Such Section", "Size")):
    assert not simple(section, label), (section, label)

# Each setting is in one place, and a search for a name it had finds it there.
for old, section, label in (("Drawing Opacity", "Brush Tip", "Line Opacity"), ("Flow", "Brush Tip", "Stamp Opacity"),
                            ("Paint Buildup", "Brush Tip", "Stamp Overlap"),
                            ("Rendering", "Brush Tip", "Stamp Overlap"),
                            ("Size Jitter", "Brush Tip", "Drawing Size"),
                            ("Roundness Jitter", "Brush Tip", "Roundness"),
                            ("Opacity Jitter", "Brush Tip", "Stamp Opacity"),
                            ("Count Jitter", "Scattering", "Count"),
                            ("Smudge With Pressure", "Color Mixing", "Color Pickup"),
                            ("Fill With Pressure", "Grain", "Depth")):
    assert (section, label) in _oanim.brush_settings_found(old), (old, _oanim.brush_settings_found(old))
assert _oanim.brush_settings_found("Global Blend Mode") == [("Blend Mode", "Global Blend Mode")]


def rows_in_a_window():
    """Brush Settings opened at Brush Tip in a private copy of this build, Advanced off then on: the rows drawn."""
    import json
    import os
    import shutil
    import subprocess
    import sys
    import tempfile
    import time
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_adv_")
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

        go("oanim.ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 0.5)
        go("oanim.ops.layer.new()", 0.5)
        go("oanim.ops.wm.tool_draw(mode='FREEHAND')\noanim.ops.draw.preset_load(name='Ink')", 0.5)
        shown = {}
        for advanced in (False, True):
            go("_oanim.brush_settings_advanced_set(%r)\n_oanim.brush_settings_open(True, False, 6)" % advanced, 1.5)
            shown[advanced] = json.loads(go("print(json.dumps(_oanim.brush_settings_rows()))"))
        return shown
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


# Nothing drawn in a background run.
assert _oanim.brush_settings_rows() == {"rows": [], "hidden": 0}
if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("brush_advanced: no GL, the rows drawn in a window skipped")
else:
    shown = rows_in_a_window()
    off, on = shown[False], shown[True]
    bare = lambda rows: {r.rstrip("*?") for r in rows}
    # Advanced off: the simple rows and those the Ink brush changed (marked), the rest left out and counted. On: every
    # row, none left out; the rows it adds are those Advanced off hid.
    assert "Drawing Size" in off["rows"] and "Line Opacity" in off["rows"], off
    assert off["hidden"] > 0, ("Advanced off hides rows that aren't simple", off)
    assert on["hidden"] == 0, on
    added = bare(on["rows"]) - bare(off["rows"])
    assert len(added) == off["hidden"] and not bare(off["rows"]) - bare(on["rows"]), (off, on)
    print("brush_advanced: %d rows drawn with Advanced off (%d hidden), %d on" % (len(off["rows"]), off["hidden"],
                                                                             len(on["rows"])))
print("brush_advanced: ok")
