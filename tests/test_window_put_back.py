"""What a right click puts back opens no menu, a field let go of makes no step, and other things only a window shows (a
private copy): text under full opacity, a Boolean's cutter made a raster says so, settings saved with no room on the disk.
Run: OpenAnimate --background --python tests/test_window_put_back.py
"""
import base64
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zipfile

import _oanim

def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_window_put_back_")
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

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        def drag(a, by, end):
            """Dragged from `a`, and let go of, or first put back with Esc or a right click."""
            mouse(*a)
            mouse(*a)
            mouse(*a, ", 0, True")
            for t in (.3, .6, 1):
                mouse(a[0] + by[0] * t, a[1] + by[1] * t, ", None, True")
            b = (a[0] + by[0], a[1] + by[1])
            if end == "Escape":
                key("Escape")
            elif end == "right":
                mouse(*b, ", 1, True")
                mouse(*b, ", 1, False")
            mouse(*b, ", 0, False")
            time.sleep(0.2)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        def saved():
            path = os.path.join(work, "now.oanim")
            go("ops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                return json.loads(z.read("document.json"))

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

        def find(tree, name):
            """Every value kept under `name`, anywhere in a saved file."""
            if isinstance(tree, dict):
                return [v for k, v in tree.items() if k == name] + [x for v in tree.values() for x in find(v, name)]
            return [x for v in tree for x in find(v, name)] if isinstance(tree, list) else []

        view = {"id": 1, "type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 120.0}
        menu = lambda: get("_oanim.menu_open()")

        # --- The Draw header's pressure curve (the arrow beside Use Pressure): a drag given up leaves it as it was
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')\n"
           "wm.set_draw(tool_pressure_curve=(1/3, 1/3, 2/3, 2/3))", 0.6)
        bend = lambda: get("list(wm.draw_settings()['tool_pressure_curve'])")
        click(1215, 68)
        time.sleep(0.4)
        at, kept = menu(), bend()
        assert at, "the popover is open"
        for end in ("Escape", "right", ""):
            drag((at[0] + 104, at[1] + 73), (-40, 16), end)
            assert (bend() == kept) == bool(end) and menu(), (end, kept, bend(), menu())
        key("Escape")

        # --- Windows larger than the app's open within it, their title bars showing
        go("for i in range(9): ops.wm.ui_scale_increase()", 0.6)
        go("_oanim.preferences_window_open('', '')", 0.8)
        at = get("_oanim.ui_window_rect('Preferences')")
        assert at[0] >= 0 and at[1] >= 0 and at[2] > at[0] + 900, at
        go("_oanim.preferences_window_close()\nops.wm.ui_scale_reset()", 0.6)
        go("_oanim.ui_window_forget('Preferences')", 0.2)
        key("Escape")

        # --- Brush Settings grows for the Animation section's preview, by the bottom of the app's window too: its buttons stay in it
        window = lambda: get("_oanim.brush_window_places()")["window"]
        go("ops.wm.tool_draw(mode='FREEHAND')\n_oanim.brush_settings_open(True, False, 6)", 0.8)
        shot = base64.b64decode(oa_remote.call(session, "screenshot", max_size=8192)["result"]["png"])
        at, app = window(), struct.unpack(">II", shot[16:24])
        drag((at[0] + 150, at[1] + 8), (0, app[1] - at[3] - 4), "")
        low = window()
        assert abs(low[3] - (app[1] - 4)) < 3, (at, low, app)
        go("_oanim.brush_settings_open(True, False, 11)", 0.8)
        grown = window()
        assert grown[3] - grown[1] > low[3] - low[1] + 20 and grown[3] <= app[1] + 1, (low, grown, app)
        go("_oanim.brush_settings_open(True, False, 6)", 0.8)
        assert max(abs(a - b) for a, b in zip(window(), low)) < 1.5, (low, window())
        key("Escape")

        # --- Two shapes of different colours picked: Alpha alone, dragged or put back, leaves each its colour
        for end in ("", "Escape"):
            go("ops.wm.read_homefile(confirmed='1')\nops.layer.new()\nl = L.active\nfor x in (-.6, .3):\n"
               "    l.add_curve([(x, -.3), (x + .4, -.3), (x + .4, .3), (x, .3)], closed=True, fill=True)\n"
               "l.set_shape_style(0, fill=(.2, .4, .9, 1))\nl.set_shape_style(1, fill=(.9, .9, .1, 1))\n"
               "wm.properties_tab('SHAPE')\nops.mesh.select_all()", 0.6)
            fills = lambda: get("[[round(v, 3) for v in L.active.shape_style(i)['fill']] for i in (0, 1)]")
            place = lambda name: next(p for k, p in get("_oanim.color_picker()")["places"].items() if k.startswith(name))
            box = place("swatch")
            click((box[0] + box[2]) / 2, (box[1] + box[3]) / 2)
            time.sleep(0.3)
            box = place("track:Alpha")
            drag((box[2] - 4, (box[1] + box[3]) / 2), ((box[0] - box[2]) / 2, 0), end)
            now = fills()
            assert [f[:3] for f in now] == [[.2, .4, .9], [.9, .9, .1]], (end, now)
            assert end or now[0][3] == now[1][3] < .8, now
            key("Escape")

        # --- Text shows at any opacity
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.select_none()\n"
           "ops.layer.new_text(text='Hello', size='0.8', x='-0.9', y='0.4')", 0.3)
        ink = lambda: get("(lambda p: sum(1 for i in range(0, len(p), 4) if p[i] < 200))"
                          "(_oanim.render_kept(320, 240, 100.0, 0.0, 0.0, fresh=True, touch=True, final=True)[0])")
        full = ink()
        assert full > 500, full
        go("L.active.opacity = .8", 0.2)
        assert ink() > full * 0.8, (full, ink())

        # --- A Boolean's cutter made a raster: said that the Boolean goes on without it
        go("ops.wm.read_homefile(confirmed='1')\n"
           "for n, x in (('Cutter', 0), ('Plate', -.5)):\n"
           "    ops.layer.new(); L.active.name = n\n"
           "    L.active.add_curve([(x, x), (x + 1, x), (x + 1, x + 1), (x, x + 1)], closed=True, fill=True)\n"
           "ops.object.modifier_add(type='BOOLEAN', targets=str(L['Cutter'].id), operation='SUBTRACT')\n"
           "for l in L.all(): l.selected = l.name == 'Cutter'\nL.active = L['Cutter']\nops.layer.convert_to_raster()", 0.6)
        assert get("L.active.type") == "RASTER" and "Plate's Boolean" in get("_oanim.banner_report()[3]"), \
            get("_oanim.banner_report()[3]")

        # --- Preferences' Pressure Curve: a drag given up leaves it not set at all, as it was
        go("_oanim.preferences_window_open('input', '')", 0.8)
        curve = lambda: json.loads(go("print(_oanim.preferences_json())"))["pen_pressure_curve"]
        kept = curve()
        for end in ("Escape", ""):
            drag((955, 514), (30, -25), end)
            assert (curve() == kept) == bool(end), (end, kept, curve())
        go("_oanim.preferences_factory()")
        key("Escape")

        # --- Settings saved with no room on the disk: the file stays as it was
        if sys.platform != "win32":
            kept = [os.path.join(at, n) for at, _, names in os.walk(env["LOCALAPPDATA"]) for n in names
                    if n == "preferences.json"]
            assert len(kept) == 1, kept
            was = open(kept[0]).read()
            go("import resource, signal\nsignal.signal(signal.SIGXFSZ, signal.SIG_IGN)\n"
               "resource.setrlimit(resource.RLIMIT_FSIZE, (%d, resource.RLIM_INFINITY))\n"
               "ops.preferences.asset_library_set(directory=%r)\n"
               "resource.setrlimit(resource.RLIMIT_FSIZE, (resource.RLIM_INFINITY,) * 2)"
               % (min(4096, len(was) // 2), os.path.join(work, "library2")), 0.5)
            assert open(kept[0]).read() == was, (len(was), len(open(kept[0]).read()))

        # --- The Path Timing graph: a right click puts a drag back and opens no menu; its Point fields let go of
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new()\ndoc.auto_key = doc.motion_paths = True\n"
           "doc.path_before = doc.path_after = doc.frame_end = 60\nl = L.active; l.name = 'Ball'\n"
           "l.add_curve([(-.1, -.1), (.1, -.1), (.1, .1), (-.1, .1)], closed=True, fill=True)\n"
           "for f, x, y in ((5, -1, 0), (25, 1, .5), (40, -1, 1)):\n"
           "    doc.frame_current = f; l.location_x = x; l.location_y = y", 0.2)
        path = layout([view, {"id": 2, "type": "LAYERS"}, {"id": 3, "type": "TIMELINE"}, {"id": 4, "type": "PATH_TIMING"}],
                      {"split": "Y", "ratio": .6, "parts": [
                          {"split": "X", "ratio": .6, "parts": [{"areas": [1], "central": True}, {"areas": [4]}]},
                          {"split": "X", "ratio": .7, "parts": [{"areas": [3]}, {"areas": [2]}]}]})
        opened = ("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nops.wm.tool_motion_path()\n"
                  "doc.frame_current = 12\nops.anim.timing_graph_set(mode=%r, brush='GRAB')")
        timing = lambda: get("[(k['frame'], k.get('interp')) for k in L['Ball'].keyframes('position')]")
        go(opened % (path, "EDIT"), 1.0)
        point, at = (1406, 173), lambda frame, y: (1028.6 + (frame - 5) * 25.16, 430.5 - y * 310.8)
        was = timing()
        for start, by in ((point, (-60, 40)), ((1460, 135), (30, -45))):
            drag(start, by, "right")
            assert timing() == was and not menu(), (start, timing(), menu())
        # (It is these that the drags take hold of: let go of, one is a step.)
        before = len(steps())
        drag(point, (-60, 40), "")
        assert len(steps()) == before + 1, steps()
        for x in (1150, 1440):
            for end in ("Escape", "right"):
                go(opened % (path, "EDIT"), 0.4)
                click(*point)
                before = len(steps())
                drag((x, 513), (40, 0), end)
                assert len(steps()) == before and timing() == was, (x, end, steps(), timing())
        go(opened % (path, "SCULPT"), 0.5)
        a, b = at(15, .49), at(16, .75)
        drag(a, (b[0] - a[0], b[1] - a[1]), "right")
        assert timing() == was and not menu(), (timing(), menu())
        mouse(*at(15, .4))
        mouse(*at(15, .4))
        key("F")
        for frame in (17, 19):
            mouse(*at(frame, .4))
        mouse(*at(19, .4), ", 1, True")
        mouse(*at(19, .4), ", 1, False")
        time.sleep(0.2)
        assert not menu(), menu()

        # --- The timeline: a hold's end, a drawing or a clip put back by a right click opens no menu
        media = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "media", "tone_then_silence.wav")
        go("ops.wm.read_homefile(confirmed='1')\ndoc.fps = 24.\ndoc.frame_end = 60\nops.layer.select_none()\n"
           "ops.media.add(filepath=%r); L.active.name = 'Sound'\nops.media.clip_add(filepath=%r, frame='40')\n"
           "ops.layer.select_none()\nops.layer.new_fbf_vector(); L.active.name = 'Frames'\n"
           "for f in (0, 5, 9):\n    doc.frame_current = f\n    f and ops.fbf.drawing_new(mode='BLANK')\n"
           "    L.active.add_curve([(f * .1, 0), (f * .1 + .3, 0), (f * .1, .3)], closed=True, fill=True)\n"
           "for l in L.all(): l.selected = l.name in ('Frames', 'Sound')" % (media, media), 0.5)
        path = layout([view, {"id": 2, "type": "LAYERS"}, {"id": 3, "type": "TIMELINE"}],
                      {"split": "Y", "ratio": .4, "parts": [
                          {"split": "X", "ratio": .7, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]},
                          {"areas": [3]}]})
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\ndoc.frame_current = 12" % path, 1.0)
        go("ops.wm.save_copy(filepath='x.oanim')\n"
           "for l in L.all(): l.selected = l.name in ('Frames', 'Sound')", 0.5)

        def plain(tree):
            """Without which keys and clips are picked."""
            if isinstance(tree, dict):
                return {k: plain(v) for k, v in tree.items() if k != "selected"}
            return [plain(v) for v in tree] if isinstance(tree, list) else tree

        kept = lambda: [plain(find(saved(), n)) for n in ("frame_keys", "clips")]
        was = kept()
        assert was[0] and was[1], was
        for start in ((407, 458), (329, 458), (1230, 505)):
            before = steps()
            drag(start, (66, 0), "right")
            assert kept() == was and steps() in (before, before + ["Select Keys"]) and not menu(), (start, steps(), menu())
            drag(start, (66, 0), "")
            assert kept() != was, start
            go("ops.ed.undo()", 0.3)
            assert kept() == was, start
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window lets go: no GL, skipped")
else:
    in_a_window()
print("window lets go: ok")
