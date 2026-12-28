"""High contrast themes (the system's, in a private copy's window): the words on what is picked are in the colour made for its fill,
in the Shapes list, the timeline's active row, a switched-on button and the filled part of a slider; and a keyed field's number shows on its tint.
A switched-on button's words are in that colour in any theme.
Run: OpenAnimate --background --python tests/test_window_contrast_picked.py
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
    work = tempfile.mkdtemp(prefix="oanim_window_contrast_picked_")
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

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        go("doc.frame_current = 0\nops.wm.read_homefile(confirmed='1')\nops.layer.new()\nl = L.active\n"
           "for x in (-.6, .3):\n    l.add_curve([(x, -.3), (x + .4, -.3), (x + .4, .3), (x, .3)], closed=True, fill=True)\n"
           "wm.properties_tab('SHAPE')\nops.mesh.select_all()", 0.5)
        def contrast(rows, size, x0, y0, x1, y1):
            """The most a pixel in the box stands out from the box's own fill (WCAG 2's ratio)."""
            pixels = [tuple(rows[y][x * size:x * size + 3]) for y in range(y0, y1) for x in range(x0, x1)]
            back = max(set(pixels), key=pixels.count)

            def light(colour):
                r, g, b = ((v / 255 / 12.92) if v <= 10 else ((v / 255 + 0.055) / 1.055) ** 2.4 for v in colour)
                return 0.2126 * r + 0.7152 * g + 0.0722 * b

            return max((max(light(p), light(back)) + 0.05) / (min(light(p), light(back)) + 0.05)
                       for p in set(pixels) if pixels.count(p) > 1)

        def seen(**boxes):
            time.sleep(0.4)
            rows, size = pixel_rows(base64.b64decode(oa_remote.call(session, "screenshot", max_size=4096)["result"]["png"]))
            for name, box in boxes.items():
                # (Letters this small are all edges: less than their colour's own ratio.)
                assert contrast(rows, size, *box) > 3.0, (name, contrast(rows, size, *box))

        mouse(700, 600)
        rows, size = pixel_rows(base64.b64decode(oa_remote.call(session, "screenshot", max_size=4096)["result"]["png"]))
        lit = contrast(rows, size, 1514, 554, 1540, 566)
        assert lit > 2.9, ("a switched-on button's words in the ordinary theme", lit)
        go("p = json.loads(_oanim.preferences_json())\np['theme_follow_contrast'] = True\n"
           "_oanim.preferences_load_json(json.dumps(p))\n_oanim.theme_follow_contrast(True, dict(window=0xFFFAEF, "
           "window_text=0x3D3D3D, highlight=0x903909, highlight_text=0xFFF5E3, gray_text=0x676767, button_face=0xFFFAEF))", 0.8)
        mouse(700, 600)
        seen(active_shape=(1428, 393, 1468, 406), picked_shape=(1428, 414, 1468, 427), its_eye=(1533, 414, 1549, 427),
             active_row=(20, 747, 56, 760), button=(1514, 554, 1540, 566), other_button=(1477, 554, 1505, 566))
        click(1238, 39)
        mouse(700, 600)
        seen(slider=(926, 173, 964, 186))
        # A keyed field's own tint, on its key and between two.
        go("L.active.selected = True\ndoc.auto_key = True\nops.mesh.select_none()\nwm.properties_tab('LAYER')\n"
           "for f, much in ((10, .04), (30, .05)):\n    doc.frame_current = f\n    L.active.opacity = much", 0.6)
        mouse(700, 600)
        seen(keyed=(1500, 596, 1532, 608))
        go("doc.frame_current = 20", 0.3)
        seen(between_keys=(1500, 596, 1532, 608))
        # So a keyed drop-down's words, a keyed field's as it is typed in, and the brush row's name.
        go("L.active.keyframe_insert('draw_order')\nwm.properties_tab('LAYER')", 0.4)
        seen(keyed_choice=(1475, 481, 1513, 494))
        for _ in range(2):
            click(1500, 602)
        time.sleep(0.3)
        seen(typed=(1475, 596, 1518, 609))
        go("wm.properties_tab('SHAPE')\nops.mesh.select_all()", 0.4)
        for _ in range(12):
            mouse(1490, 600, ", wheel=-1")
        mouse(700, 600)
        seen(brush=(1475, 480, 1492, 491), brush_button=(1563, 478, 1579, 492))
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window contrast picked: no GL, skipped")
else:
    in_a_window()
print("window contrast picked: ok")
