"""What is drawn with Mirror X is what stays (in a window, a private copy): on a pair of layers sized differently, the other
side's half is as wide before the pen is lifted as after; and a line held still for Hold to Shape keeps its other half.
Run: OpenAnimate --background --python tests/test_mirror_drawn_as_it_ends.py
"""
import base64
import json
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib

import _oanim


def pixel_rows(png, last):
    """An 8 bit RGB or RGBA PNG's rows down to `last`, and its bytes a pixel."""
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
    for y in range(min(height, last)):
        kind = raw[y * (stride + 1)]
        row = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride if kind else 0):
            a = row[i - size] if i >= size else 0
            b = before[i]
            c = before[i - size] if i >= size else 0
            if kind == 1:
                add = a
            elif kind == 2:
                add = b
            elif kind == 3:
                add = (a + b) // 2
            else:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                add = a if pa <= pb and pa <= pc else b if pb <= pc else c
            row[i] = (row[i] + add) & 255
        rows.append(row)
        before = row
    return rows, size


def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_mirror_ends_")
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
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.03)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        NEW = "ops.wm.read_homefile(confirmed='1')\ndoc.frame_current = 0\n"

        def picture():
            """The canvas, a quarter of its pixels."""
            shot = oa_remote.call(session, "screenshot", max_size=800)["result"]
            rows, size = pixel_rows(base64.b64decode(shot["png"]), 330)
            return [bytes(row[70 * size:660 * size]) for row in rows[60:330]], size

        def differ(one, other):
            """How many pixels are plainly different."""
            (a, size), (b, _) = one, other
            count = 0
            for p, q in zip(a, b):
                if p != q:
                    count += sum(max(abs(p[i + k] - q[i + k]) for k in range(3)) > 60 for i in range(0, len(p), size))
            return count

        def drawn(places, held=0.0):
            """The canvas before a line through `places`, while the pen is still down (`held` still so long), and after."""
            mouse(*places[0])
            mouse(*places[0])
            before = picture()
            mouse(*places[0], ", 0, True")
            for place in places:
                mouse(*place, ", None, True")
            for _ in range(int(held / .1)):
                mouse(*places[-1], ", None, True")
                time.sleep(0.07)
            time.sleep(0.3)
            live = picture()
            mouse(*places[-1], ", 0, False")
            time.sleep(0.5)
            return before, live, picture()

        PAIR = (NEW + "ops.layer.new()\nL.active.name = 'Art_L'\nops.layer.new()\nL.active.name = 'Art_R'\n"
                "L['Art_R'].scale_x = %s\nL.active = L['Art_L']\nops.layer.mirror_x_set(on='1')\n"
                "ops.wm.tool_draw(mode='FREEHAND')\nops.draw.preset_load(name=%r)\n"
                "wm.set_overlay('show', False)\n"
                "wm.set_draw(line_width=.12, line_color=(.1, .3, .9, 1), stabilize_window=0, hold_shape=%s)\n"
                "ops.brush.setting_set(setting='blend', value=%r, target='TOOL')")
        LINE = [(700 + 4 * i, 330 + 25 * math.sin(i / 5)) for i in range(30)]

        # --- Mirror X onto the other side's layer, sized: its half as wide while drawn as once the pen lifts, laid over what
        # is there or drawn with it on the canvas (a brush that goes under it)
        for blend in ("0", "29"):  # Normal, Behind
            go(PAIR % (.4, "Ink", False, blend), 0.8)
            before, live, ended = drawn(LINE)
            assert get("[L[n].shape_count for n in ('Art_L', 'Art_R')]") == [1, 1], blend
            ink, changed = differ(before, ended), differ(live, ended)
            assert ink > 500 and changed < ink * .06, ("the other side while drawn", blend, changed, ink)

        # --- Hold to Shape: held still, the line snaps straight, and so does its other half
        go(PAIR % (1.0, "Ink", True, "0"), 0.8)
        before, live, ended = drawn([(700 + 4 * i, 330 + i + (i % 2)) for i in range(30)], held=1.4)
        assert steps()[-1] == "Hold to Shape", steps()
        ink, there = differ(before, ended), differ(before, live)
        assert there > ink * .8, ("both halves while held", there, ink)
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("mirror drawn as it ends: no GL, skipped")
else:
    in_a_window()
print("mirror drawn as it ends: ok")
