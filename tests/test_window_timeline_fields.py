"""In a private copy, small things of the timeline and Properties: an End typed and left with Shift Tab stays; a minus typed while
keys move is the move's, not the number field's under the mouse; a clip dragged with Ctrl stays where its end meets the
playhead; a colour without an alpha gets no Alpha row; and a round frame-by-frame drawing is whole on its tile.
Run: OpenAnimate --background --python tests/test_window_timeline_fields.py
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
    work = tempfile.mkdtemp(prefix="oanim_window_start_cursor_")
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

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.25)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        def saved():
            path = os.path.join(work, "now.oanim")
            go("ops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                return json.loads(z.read("document.json"))

        media = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "media", "counting.mp4")

        def span(preview):
            now = saved()["document"]
            return [now[k] for k in (("frame_preview_start", "frame_preview_end") if preview else ("frame_start", "frame_end"))]

        # --- The End typed, then Shift Tab to the Start
        for preview in (False, True):
            go("ops.wm.read_homefile(confirmed='1')\ndoc.frame_end = 250" +
               ("\nops.anim.previewrange_set(frame_start='4', frame_end='50')" if preview else ""), 0.6)
            for _ in range(12):
                mouse(700, 694, ", wheel=-1.0")
            time.sleep(0.3)
            row = next(r for n, r in get("{k: list(v) for k, v in _oanim.header_rows().items()}").items() if r[1] < 694 < r[3] and r[0] < 900)
            end = (1069 - row[4], 694)
            before = len(steps())
            click(*end)
            time.sleep(0.4)
            key("A", ctrl=True)
            key("F13")  # (Ctrl is let go of with the next key.)
            type_in("30")
            key("Tab", shift=True)
            key("F13")
            assert span(preview)[1] == 30, (preview, "typed", span(preview))
            key("Return")
            assert span(preview)[1] == 30 and len(steps()) == before + 1, (preview, span(preview), steps())

        # --- A minus typed as keys are moved, the mouse over the Frame Rate
        go("ops.wm.read_homefile(confirmed='1')\nL.active.add_curve([(0, 0), (.3, 0)])\nfor f, v in ((10, .8), (20, .6)):\n"
           "    doc.frame_current = f; L.active.opacity = v\ndoc.frame_current = 0\nwm.properties_tab('DOCUMENT')", 0.8)
        keys = lambda: get("[k['frame'] for k in L.active.keyframes('opacity')]")
        for last in ("Escape", "Return"):
            before = steps()
            mouse(500, 760)
            key("A")
            before = steps()
            key("G")
            mouse(540, 760)
            mouse(1526, 492)
            mouse(1526, 492)
            key("-")
            key("5")
            key(last)
            now = steps()[len(before):]
            assert get("doc.fps") == 24.0 and now == ([] if last == "Escape" else ["Move Keys"]), (last, get("doc.fps"), now, keys())
        assert keys()[-1] == 15, keys()

        # --- A clip dragged with Ctrl to where its end is on the playhead, its start two frames off the range's
        go("ops.wm.read_homefile(confirmed='1')\nops.media.add(filepath=%r, frame_start='10')\ndoc.frame_end = 200\n"
           "doc.frame_current = 50" % media, 1.0)
        x0, _, _, _, first, unit = get("[list(p) for p in _oanim.timeline_places()]")[0]
        at = lambda frame: x0 + (frame - first) / unit
        clip = lambda: get("[L.active.media_clips[0][k] for k in ('start', 'length')]")
        assert clip() == [10, 48], clip()
        for to in (3, 2):
            start = clip()[0]
            mouse(at(start + 20), 784)
            mouse(at(start + 20), 784, ", 0, True, ctrl=True")
            for frame in (start + 24, to + 24, to + 20, to + 20):
                mouse(at(frame), 784, ", ctrl=True")
            mouse(at(to + 20), 784, ", 0, False, ctrl=True")
            time.sleep(0.3)
            assert clip() == [2, 48], (to, clip())

        # --- The Background's colour has no alpha to set
        go("ops.wm.read_homefile(confirmed='1')\nwm.properties_tab('DOCUMENT')", 0.8)
        click(1486, 523)
        time.sleep(0.3)
        places = get("_oanim.color_picker()['places']")
        page = places["page:HSVRGB"]
        click((page[0] + page[2]) / 2, (page[1] + page[3]) / 2)
        time.sleep(0.3)
        tracks = [name for name in get("_oanim.color_picker()['places']") if name.startswith("track:")]
        assert len(tracks) >= 6 and "track:Alpha" not in tracks, tracks
        key("Escape")

        # --- A round drawing of a frame-by-frame layer, four points at its corners: whole on the shelf
        go("ops.wm.read_homefile(confirmed='1')\nops.layer.new_fbf_vector()\n"
           "L.active.add_curve([(.3, .1), (.7, .1), (.7, .5), (.3, .5)], closed=True)\nops.mesh.select_none()", 1.5)
        mouse(700, 300)
        time.sleep(1.0)
        rows, size = pixel_rows(base64.b64decode(oa_remote.call(session, "screenshot", max_size=4096)["result"]["png"]))

        def crossed(line):
            dark = [rows[y][x * size] < 170 for x, y in line]
            return sum(b and not a for a, b in zip([False] + dark, dark))

        assert rows[749][1084 * size] > 200, "the tile's middle"
        assert crossed([(x, 749) for x in range(1052, 1116)]) == 2, "its outline left and right"
        assert crossed([(1084, y) for y in range(717, 781)]) == 2, "its outline above and below"

        # --- One of seven alike made three times as big: the others' tiles are framed again too, all alike and all at once
        go("for k in range(6):\n    ops.fbf.drawing_new(mode='DUPLICATE')", 0.6)
        go("ops.mesh.select_all(); ops.mesh.resize(scale_x='3', scale_y='3')", 0.3)
        mouse(700, 320)
        time.sleep(1.2)
        rows, size = pixel_rows(base64.b64decode(oa_remote.call(session, "screenshot", max_size=4096)["result"]["png"]))
        widths = []
        for k in range(7):
            dark = [x for x in range(1052 + 78 * k, 1116 + 78 * k)
                    if min(rows[y][x * size] for y in range(735, 763)) < 200]
            widths.append(dark[-1] - dark[0] if dark else 0)
        assert max(widths) > 55 and sorted(widths)[5] < 30, ("the tiles' drawings", widths)
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window timeline fields: no GL, skipped")
else:
    in_a_window()
print("window timeline fields: ok")
