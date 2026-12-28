"""Presses on motion paths and their timing (a private copy). The window losing the focus while keys, dots or a stretch's timing
follow the mouse: the app goes on. Alt click on a path's dot adds there and picks no layer under it. In the Path Timing graph a
number typed after G and Y goes along, not in time. A Frame by Frame drawing turned with the mouse under Mirror X turns its other
side's handles.
Run: OpenAnimate --background --python tests/test_window_path_presses.py
"""
import json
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
    work = tempfile.mkdtemp(prefix="oanim_window_path_presses_")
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

        # --- One path, its timing chart and graph
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new(); L.active.name = 'Under'\n"
           "L.active.add_curve([(-2, -1), (2, -1), (2, 1.5), (-2, 1.5)], closed=True, fill=True)\n"
           "ops.layer.new()\ndoc.auto_key = doc.motion_paths = True\n"
           "doc.path_before = doc.path_after = doc.frame_end = 60\nl = L.active; l.name = 'Ball'\n"
           "l.add_curve([(-.1, -.1), (.1, -.1), (.1, .1), (-.1, .1)], closed=True, fill=True)\n"
           "for f, x, y in ((5, -1, 0), (25, 1, .5), (40, -1, 1)):\n"
           "    doc.frame_current = f; l.location_x = x; l.location_y = y", 0.2)
        path = layout([view, {"id": 2, "type": "LAYERS"}, {"id": 3, "type": "TIMELINE"}, {"id": 4, "type": "PATH_TIMING"}],
                      {"split": "Y", "ratio": .6, "parts": [
                          {"split": "X", "ratio": .6, "parts": [{"areas": [1], "central": True}, {"areas": [4]}]},
                          {"split": "X", "ratio": .7, "parts": [{"areas": [3]}, {"areas": [2]}]}]})
        opened = ("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nfor l in L.all(): l.selected = l.name == 'Ball'\n"
                  "L.active = L['Ball']\nops.wm.tool_motion_path()\ndoc.frame_current = 12\n"
                  "ops.anim.motion_path_brush_set(brush=%r)\nops.anim.timing_graph_set(mode='EDIT')\n"
                  "ops.anim.motion_path_select(layer=str(L.active.id), frame='25')")
        go(opened % (path, "EDIT"), 1.0)
        dot = lambda f: get("(lambda p: [480 + 120 * p['points'][%d - p['first']][0], "
                            "278 - 120 * p['points'][%d - p['first']][1]])(wm.motion_paths()[0])" % (f, f))
        x0, y0, x1, y1 = get("[list(p) for p in _oanim.timeline_places()][0]")[:4]
        SDL = (r"""
import ctypes, struct
S = ctypes.CDLL("libSDL3.so.0")
S.SDL_GetWindows.restype = ctypes.c_void_p; S.SDL_GetWindowID.restype = ctypes.c_uint32
S.SDL_GetWindowID.argtypes = [ctypes.c_void_p]
n = ctypes.c_int()
win = S.SDL_GetWindowID(ctypes.cast(S.SDL_GetWindows(ctypes.byref(n)), ctypes.POINTER(ctypes.c_void_p))[0])
push = lambda b: S.SDL_PushEvent(ctypes.create_string_buffer(b.ljust(128, b"\0"), 128))
move = lambda x, y: push(struct.pack("<IIQIIIffff", 0x400, 0, 0, win, 0, 0, x, y, 0, 0))
lost = lambda: push(struct.pack("<IIQIii", 0x20F, 0, 0, win, 0, 0))
""")

        # --- The window lost the focus as they follow the mouse
        if sys.platform.startswith("linux"):
            chart = ((x0 + x1) / 2, y1 - 30)
            for what, brush, at, name, held in (("keys", "EDIT", (300, 150), "G", {}),
                                                ("dots", "EDIT_TIMING", (300, 150), "G", {}),
                                                ("chart", "EDIT_TIMING", chart, "S", {"alt": True})):
                go(opened % (path, brush), 0.5)
                if what == "dots":
                    click(*dot(15))
                go(SDL + "move(%f, %f)" % at)
                go(SDL + "move(%f, %f)" % (at[0] + 2, at[1]))
                key(name, **held)
                go(SDL + "move(%f, %f)" % (at[0] + 40, at[1] + 10), 0.2)
                go(SDL + "lost()", 0.4)
                assert get("len(L.all())") >= 2, what
                key("Escape")

        # --- Alt click on a dot of the path: a control point there, the layer under it not picked
        for shift in (False, True):
            go(opened % (path, "EDIT"), 0.5)
            before = len(steps())
            x, y = dot(15)
            more = ", alt=True" + (", shift=True" if shift else "")
            for press in ("", ", 0, True", ", 0, False", ""):
                mouse(x, y, press + more)
            time.sleep(0.2)
            assert len(steps()) == before + 1 and "Path" in steps()[-1], (shift, steps())
            assert get("[L.active.name, [l.name for l in L.all() if l.selected]]") == ["Ball", ["Ball"]], shift

        # --- Alt click off the path with a brush picks the layer there: no stroke on the path being left
        for brush, more in (("SMOOTH", ""), ("BLEND_SPEED", ""), ("PINCH", ""), ("GRAB", ", shift=True")):
            go(opened % (path, brush), 0.5)
            was, before = find(saved(), "position_keys"), len(steps())
            x, y = dot(15)
            for press in ("", ", 0, True", ", 0, False", ""):
                mouse(x + 14, y + 14, press + ", alt=True" + more)
            time.sleep(0.2)
            assert get("L.active.name") == "Under" and len(steps()) == before + 1, (brush, get("L.active.name"), steps())
            assert find(saved(), "position_keys") == was, (brush, was, find(saved(), "position_keys"))

        # --- The graph: G, Y and 10 is 10% along
        def point():
            return [p[:2] for p in find([k for l in saved()["document"]["layers"] if l["name"] == "Ball"
                                         for k in l["position_keys"] if k["frame"] == 25], "timing")[0]]
        go(opened % (path, "EDIT_TIMING"), 0.5)
        args = "layer=str(L.active.id), frame='15'"
        assert "FINISHED" in go("print(ops.anim.timing_point_add(%s, x='.5', y='.4'))" % args, 0.3)
        assert "FINISHED" in go("print(ops.anim.timing_select(%s, index='1'))" % args, 0.3), steps()
        was = point()
        assert was[1] == [.5, .4], was
        for way, by in (("Y", (0, .1)), ("X", (.1, 0))):
            mouse(1200, 300)
            mouse(1201, 300)
            key("G")
            mouse(1230, 280)
            key(way)
            for typed in "10" if way == "Y" else "2":
                key(typed)
            key("Return")
            now = point()
            assert len(now) == len(was) and all(abs(now[1][k] - was[1][k] - by[k]) < 1e-3 for k in (0, 1)), (way, was, now)
            go("ops.ed.undo()", 0.3)

        # --- A Frame by Frame drawing turned with the mouse under Mirror X: the other side's handles turn too
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new_fbf_vector()\nops.layer.mirror_x_set(on='1')\n"
           "ops.wm.tool_select()\nl = L.active\nl.add_curve([(.2, -.2), (.6, .1), (.3, .4)], closed=True)\n"
           "ops.mesh.select_none()\nl.select_points([i for i, p in enumerate(l.points) if p[0] > 0])", 0.5)
        mouse(700, 200)
        mouse(701, 200)
        key("R")
        mouse(740, 330)
        mouse(700, 380)
        key("Return")
        assert steps()[-1] == "Rotate", steps()
        lines = get("[[L.active.curve_points(c), [h[1:] for h in L.active.curve_handles(c)]] for c in range(L.active.curve_count)]")
        points = get("[p[:2] for p in L.active.points]")
        ends = [(points[p], a) for ids, handles in lines for p, h in zip(ids, handles) for a in h]
        assert len(ends) == 12, ends
        for at, handle in ends:
            off = min(max(abs(-at[0] - q[0]), abs(at[1] - q[1]), abs(-handle[0] - h[0]), abs(handle[1] - h[1]))
                      for q, h in ends)
            assert off < 1e-3, (off, at, handle)
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window path presses: no GL, skipped")
else:
    in_a_window()
print("window path presses: ok")
