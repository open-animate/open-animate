"""A zoom that comes to rest looks as it did while it moved (editors/viewport.cc). At rest the viewport keeps a picture
of the view as shown and draws that; its colours are premultiplied, and it once went on screen with the usual blend (put
back before every draw by subpixel text's change to ImGui's OpenGL backend, cmake/Dependencies.cmake), so anything
see-through over empty canvas went dark as each zoom settled and light again as the next began. And the stand-in, a
picture drawn ahead for a zoom out, is drawn again once guides are shown or hidden. Both need the window: in a window
this starts a private copy of the same build, and turns the wheel there over remote control. In the background, that
there are no viewports.

Run with:  OpenAnimate --background --python tests/test_zoom_settles_same.py
"""

import _oanim


def pixel_rows(png):
    """An 8 bit RGB or RGBA PNG's rows and its bytes a pixel."""
    import struct
    import zlib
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
    import base64
    import json
    import os
    import shutil
    import subprocess
    import sys
    import tempfile
    import time
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_zoomrest_")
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

        def canvas():
            return json.loads(go("c = _oanim.viewport_canvases_shown()[0]\n"
                                 "print(json.dumps({k: c[k] for k in ('cached', 'stand_in_renders')}))"))

        def color(x, y):
            """The window's colour at a share of its width and height."""
            shot = oa_remote.call(session, "screenshot", max_size=480)["result"]
            rows, size = pixel_rows(base64.b64decode(shot["png"]))
            row = rows[int(len(rows) * y)]
            i = int(len(row) // size * x) * size
            return tuple(row[i:i + 3])

        go("oanim.ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 0.5)
        # A half see-through square, bigger than the camera's frame, with the overlays off.
        go("oanim.ops.layer.new()\n"
           "l = oanim.data.layers.active\n"
           "l.add_curve([(-4, -4), (4, -4), (4, 4), (-4, 4)], closed=True, fill=True)\n"
           "l.set_shape_style(0, fill=(1.0, 1.0, 1.0, 1.0))\n"
           "l.opacity = 0.5\n"
           "oanim.ops.view.overlays_toggle()", 1.5)
        moving, rest = [], []
        for wheel in (1, -1, -1, 1):
            go("oanim.wm.mouse_simulate(450.0, 250.0, wheel=%d)" % wheel)
            for _ in range(40):
                cached = canvas()["cached"]
                got = color(0.35, 0.3)
                if canvas()["cached"] == cached:
                    (rest if cached else moving).append(got)
                    if cached:
                        break
                time.sleep(0.1)
            else:
                raise AssertionError("the zoom never came to rest")

        # A guide (its camera eye off) shows with the overlays alone: turning them on draws the stand-in again.
        go("oanim.ops.layer.new()\n"
           "l = oanim.data.layers.active\n"
           "l.add_curve([(-0.3, -0.3), (0.3, -0.3), (0.3, 0.3), (-0.3, 0.3)], closed=True, fill=True)\n"
           "l.render_visible = False", 2.5)
        before = canvas()["stand_in_renders"]
        go("oanim.ops.view.overlays_toggle()", 2.5)
        return moving, rest, before, canvas()["stand_in_renders"]
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    assert _oanim.viewport_canvases_shown() == []
    print("zoom_settles_same: no GL, the window part skipped")
else:
    moving, rest, before, after = in_a_window()
    assert moving and len(rest) == 4, (moving, rest)
    seen = moving + rest
    assert all(max(c[k] for c in seen) - min(c[k] for c in seen) <= 2 for k in range(3)), (
        "the see-through square looks the same moving and at rest", moving, rest)
    assert after > before > 0, ("the stand-in is drawn again with the guides", before, after)
print("zoom_settles_same: ok")
