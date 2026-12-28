"""The timeline's popovers and Preferences (a private copy): a tall timeline's popovers open under their buttons, in reach; a
viewport's along the bottom stay in the window and scroll; Ctrl Z undoes in Preferences or in the drawing, whichever the
mouse is over, and only the last change; and a shortcut waiting for its key lets go at a click elsewhere. With a contrast theme, the
picked section of Preferences reads.
Run: OpenAnimate --background --python tests/test_window_popovers_prefs.py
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
import zlib

import _oanim


def pixel_rows(png):
    """An 8 bit RGB or RGBA PNG's rows, and its bytes a pixel."""
    at, data, width, height, size = 8, b"", 0, 0, 3
    while at < len(png):
        n, kind = struct.unpack(">I4s", png[at:at + 8])
        part = png[at + 8:at + 8 + n]
        if kind == b"IHDR":
            width, height, depth, color = struct.unpack(">IIBB", part[:10])
            assert depth == 8 and color in (2, 6), (depth, color)
            size = 4 if color == 6 else 3
        elif kind == b"IDAT":
            data += part
        at += n + 12
    raw, stride, rows, before = zlib.decompress(data), width * size, [], bytearray(width * size)
    for y in range(height):
        kind = raw[y * (stride + 1)]
        row = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride if kind else 0):
            a = row[i - size] if i >= size else 0
            b, c = before[i], before[i - size] if i >= size else 0
            if kind == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                add = a if pa <= pb and pa <= pc else b if pb <= pc else c
            else:
                add = a if kind == 1 else b if kind == 2 else (a + b) // 2
            row[i] = (row[i] + add) & 255
        rows.append(row)
        before = row
    return rows, size


def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_popovers_")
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

        # --- A tall timeline: its popovers open under their buttons, in reach
        go("ops.wm.read_homefile(confirmed='1')", 0.3)
        path = layout([view, {"id": 2, "type": "LAYERS"}, {"id": 3, "type": "TIMELINE"}, {"id": 4, "type": "PROPERTIES"}],
                      {"split": "X", "ratio": .7, "parts": [{"split": "Y", "ratio": .25, "parts": [
                          {"split": "X", "ratio": .7, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]},
                          {"areas": [3]}]}, {"areas": [4]}]})
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 1.0)
        for x in (399, 446, 489):
            click(x, 252)
            time.sleep(0.3)
            at = menu()
            assert at and at[1] >= 252 and at[3] <= 900, (x, at)
            if x == 399:
                # (And it shows: Animate On 2s is there to click.)
                now = "json.loads(_oanim.preferences_json())['new_keys']"
                old = get(now)
                click(349, at[1] + 244)
                assert get(now) != old, (old, at)
            key("Escape")

        # --- A viewport along the bottom: its header's popovers stay in the window, and the wheel reaches their last rows
        shown = lambda: find(saved(), "overlays")
        for ratio in (.5, .85):
            path = layout([view, dict(view, id=2), {"id": 4, "type": "PROPERTIES"}],
                          {"split": "X", "ratio": .75, "parts": [
                              {"split": "Y", "ratio": ratio, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]},
                              {"areas": [4]}]})
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')" % path, 0.8)
            header = 25 + 850 * ratio + 10
            click(1097, header)
            time.sleep(0.3)
            at = menu()
            assert at and 25 <= at[1] and at[3] <= 900 and at[3] - at[1] >= 290, (ratio, at)
            # (Under its button while there is room for a third of the window.)
            assert ratio > .8 or header < at[1] < header + 20, (ratio, at)
            mouse(at[0] + 90, at[3] - 60)
            mouse(at[0] + 90, at[3] - 60, ", wheel=-30.")
            time.sleep(0.4)
            was = shown()
            click(at[0] + 18, at[3] - 90)
            assert shown() != was, (ratio, "Display Selection is out of reach", at)
            key("Escape")
            # (The editor menu at the header's left.)
            click(47, header)
            time.sleep(0.3)
            at = menu()
            assert at and 25 <= at[1] and at[3] <= 900 and at[3] - at[1] >= 180, (ratio, "the editor menu", at)
            key("Escape")

        # --- Preferences beside the drawing: each has the keys while the mouse is over it, and a change made just now is undone alone
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_select()\nL.active.add_curve([(-1, 0), (1, 0)])\n"
           "ops.mesh.select_all()\nops.mesh.translate(move_x='.5', move_y='0')\n_oanim.preferences_window_open('animation', '')", 0.8)
        ticks = lambda: get("[json.loads(_oanim.preferences_json())[n] for n in ('new_key_whole_drawing', 'new_auto_key')]")
        was, before = ticks(), steps()
        click(849, 258)
        time.sleep(0.6)
        set_now = ticks()
        assert set_now == [not was[0], was[1]], (was, set_now)
        mouse(250, 500)
        key("Z", ctrl=True)
        assert ticks() == set_now and steps() == before[:-1], (ticks(), steps(), before)
        click(849, 311)
        key("Z", ctrl=True)
        assert ticks() == set_now, (ticks(), "the change made just now")
        key("Z", ctrl=True)
        assert ticks() == was, ticks()
        key("Z", ctrl=True, shift=True)
        key("Z", ctrl=True, shift=True)
        assert ticks() == [not was[0], not was[1]], ticks()

        # --- A shortcut waiting for its key: a click elsewhere lets go of it
        go("_oanim.preferences_window_open('keymap', '')", 0.8)
        undo_keys = lambda: get("[list(x)[2] for x in _oanim.keymap_items() if x[1] == 'ed.undo']")
        was = undo_keys()
        click(620, 260)
        for elsewhere in ((250, 500), (900, 300)):
            click(1016, 284)
            click(*elsewhere)
            key("G")
            assert undo_keys() == was, (elsewhere, undo_keys())
            key("Escape")
        click(1016, 284)
        key("G")
        assert undo_keys() != was, "it wasn't the key button"

        # --- Given Ctrl Z, it keeps it: the same press isn't the window's own undo too
        click(1016, 284)
        key("Z", ctrl=True)
        assert undo_keys() == was, undo_keys()
        time.sleep(0.3)
        key("Z", ctrl=True)
        assert undo_keys() != was, "pressed again, it is the undo"

        # --- The Auto Save folder typed: kept with Enter, and left with Tab or a click elsewhere, as every field; not with Esc
        go("_oanim.preferences_window_open('saveload', '')", 0.8)
        kept = lambda: get("json.loads(_oanim.preferences_json())['auto_save_dir']")
        for leave in ("Return", "Tab", "click", "Escape"):
            typed, was = os.path.join(work, "by_" + leave), kept()
            click(990, 283)
            key("A", ctrl=True)
            key("F13")  # (Ctrl let go of.)
            go("wm.text_simulate(%r)" % typed, 0.25)
            click(900, 500) if leave == "click" else key(leave)
            time.sleep(0.3)
            assert kept() == (was if leave == "Escape" else typed), (leave, kept())

        # --- A contrast theme's highlight: the picked section's name in the highlight's own text colour
        go("p = json.loads(_oanim.preferences_json())\np['theme_follow_contrast'] = True\n"
           "_oanim.preferences_load_json(json.dumps(p))\n_oanim.theme_follow_contrast(True, dict(window=0xFFFAEF, "
           "window_text=0x3D3D3D, highlight=0x903909, highlight_text=0xFFF5E3, gray_text=0x676767, button_face=0xFFFAEF))", 0.5)
        go("_oanim.preferences_window_open('themes', '')", 0.8)
        mouse(900, 500)
        rows, size = pixel_rows(base64.b64decode(oa_remote.call(session, "screenshot", max_size=4096)["result"]["png"]))
        row = [rows[y][x * size:x * size + 3] for y in range(289, 304) for x in range(448, 500)]
        near = lambda colour: sum(all(abs(p - q) < 40 for p, q in zip(pixel, colour)) for pixel in row)
        assert near((0x90, 0x39, 0x09)) > 200, "the picked section"
        assert near((0xFF, 0xF5, 0xE3)) > 20 and near((0x3D, 0x3D, 0x3D)) == 0, (near((0xFF, 0xF5, 0xE3)), near((0x3D, 0x3D, 0x3D)))
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window popovers and preferences: no GL, skipped")
else:
    in_a_window()
print("window popovers and preferences: ok")
