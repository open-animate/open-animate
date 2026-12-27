"""The Brush Settings window's Brushes tab, the Draw tool's brush panel over again: a recent brush given to the selected
shapes; in a window, its size and Brush Settings' each kept, a group and a brush picked, what the pointer is over shown
until it leaves, the search, Add Brush staying at the bottom, and the same on the selected shapes' brush.

Run with:  OpenAnimate --background --python tests/test_brush_page.py
"""

import oanim
import _oanim

ops, wm = oanim.ops, oanim.wm


def line():
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    layer = oanim.data.layers.active
    layer.add_primitive("BOX", [(-1.5, -1.0), (1.5, 1.0)], fill=True)
    ops.mesh.select_all()
    return layer


# --- A recent brush: the Draw tool's, or the selected shapes'
layer = line()
for name in ("Marker", "Ink"):
    ops.brush.preset_load(preset=name, library="1", target="TOOL")
    ops.draw.stroke(samples="0,0,.5,0;.5,.2,.6,.1;1,0,.5,.2", pixel=0.01)
recent = [b.get("preset") for b in wm.draw_settings()["brush_recent"]]
assert recent[:2] == ["Ink", "Marker"], recent
ops.mesh.select_all()
before = layer.shape_brush(0)
assert before.get("preset") != "Marker"
assert ops.brush.recent_pick(index=1, target="SHAPES") == {"FINISHED"}
assert layer.shape_brush(0).get("preset") == "Marker", layer.shape_brush(0)
assert ops.ed.undo() == {"FINISHED"} and layer.shape_brush(0) == before, "one step to undo"
assert ops.brush.recent_pick(index=9, target="SHAPES") == {"CANCELLED"}


def in_a_window():
    import json
    import os
    import shutil
    import subprocess
    import sys
    import tempfile
    import time
    import zipfile
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_brush_page_")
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
            return json.loads(go("print(json.dumps(_oanim.brush_window_places()))"))

        def tool():
            return go("print(wm.draw_settings()['preset'])")

        def mouse(x, y, more=""):
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more))

        def at(name):
            x0, y0, x1, y1 = places()[name]
            return (x0 + x1) / 2, (y0 + y1) / 2

        def click(name):
            x, y = at(name)
            for more in ("", ", 0, True", ", 0, False"):
                mouse(x, y, more)
            time.sleep(0.2)

        def size():
            x0, y0, x1, y1 = places()["window"]
            return x1 - x0, y1 - y0

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')\n"
           "ops.brush.preset_load(preset='Ink', library='1', target='TOOL')\n_oanim.brush_settings_open(True, True)", 1.0)

        # --- Opened on the picked brush's group, one column of brushes beside the groups
        now = places()
        assert {"group:Pens", "group:Basic", "group:Painting", "brush:Ink", "brush:Tapered", "add"} <= set(now), now
        assert "brush:6B Pencil" not in now, "the picked brush's group alone"
        ink, marker, group = now["brush:Ink"], now["brush:Marker"], now["group:Pens"]
        assert ink[0] == marker[0] and marker[1] >= ink[3] and group[2] < ink[0], now
        small = size()

        # --- Each tab its own size, the corner and the tabs staying where they are
        click("tab:Brush Settings")
        big = size()
        assert big[0] > small[0] + 100 and "add" not in places(), (small, big)
        assert places()["window"][:2] == now["window"][:2] and places()["tab:Brushes"] == now["tab:Brushes"]
        click("tab:Brushes")
        assert size() == small, (size(), small)

        # --- A group picked, a brush shown while the pointer is over it, then taken
        click("group:Painting")
        assert "brush:Chisel Marker" in places() and "brush:Ink" not in places() and tool() == "Ink"
        shown = "print(json.loads(_oanim.ipad_brush_key())['preset'])"
        mouse(*at("brush:Chisel Marker"))
        time.sleep(0.2)
        assert go(shown) == "Chisel Marker", "shown under the pointer"
        mouse(*at("group:Pens"))
        time.sleep(0.2)
        assert go(shown) == "Ink", "and gone with it"
        click("brush:Chisel Marker")
        mouse(*at("group:Pens"))
        time.sleep(0.2)
        assert go(shown) == "Chisel Marker"

        # --- Add Brush: at the bottom however many there are, into the group shown
        bottom = places()["add"]
        click("group:Brushes")
        assert not any(k.startswith("brush:") for k in places())
        for _ in range(12):
            click("add")
        now = places()
        assert abs(now["add"][1] - bottom[1]) < 1 and "brush:Chisel Marker" in now, (now["add"], bottom)
        assert json.loads(go("print(json.dumps([p['group'] for p in oanim.assets.brush_presets(False)]))")) == ["Brushes"] * 12

        # --- On the selected shapes: theirs, one step to undo
        go("""ops.wm.read_homefile(confirmed='1')
ops.layer.new()
layer = oanim.data.layers.active
layer.add_primitive("BOX", [(-1.5, -1.0), (1.5, 1.0)], fill=True)
ops.mesh.select_all()
_oanim.brush_settings_open(False, True)""", 0.8)
        given = "print(oanim.data.layers.active.shape_brush(0).get('preset'))"
        old = go(given)
        click("group:Pens")
        mouse(*at("brush:Tapered"))
        time.sleep(0.2)
        assert go(given) == "Tapered", "shown on the shape"
        # (Saved, and a step made, while it shows there: the shape's own brush is what they keep.)
        copy = os.path.join(work, "hovered.oanim")
        go("ops.wm.save_copy(filepath=%r)" % copy, 0.2)
        with zipfile.ZipFile(copy) as z:
            kept = json.loads(z.read("document.json"))["document"]["layers"]
        assert "Tapered" not in json.dumps(kept), "the brush under the pointer was saved"
        go("ops.mesh.translate(move_x='.1', move_y='0')", 0.2)
        assert go(given) == "Tapered", "still shown"
        mouse(*at("group:Pens"))
        time.sleep(0.2)
        go("ops.ed.undo()\nops.ed.redo()", 0.2)
        assert go(given) == old, "the step kept the brush under the pointer"
        go("ops.ed.undo()", 0.2)
        click("brush:Marker")
        mouse(*at("group:Pens"))
        time.sleep(0.2)
        assert go(given) == "Marker" and go(shown) != "Marker", "the shape's, not the Draw tool's"
        go("ops.ed.undo()", 0.2)
        assert go(given) == old, (go(given), old)
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("brush page: no GL, the page in a window skipped")
else:
    in_a_window()
print("brush page: ok")
