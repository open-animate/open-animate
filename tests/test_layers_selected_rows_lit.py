"""Every selected layer's row in the Layers editor is lit: Shift click a range over a layer that Show Active (or Auto
Focus, which goes to the active layer the same way) had gone to earlier, and its row is lit as the others are.

Run with:  OpenAnimate --background --python tests/test_layers_selected_rows_lit.py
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
    work = tempfile.mkdtemp(prefix="oanim_rowslit_")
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
        go("for i in range(6): oanim.ops.layer.new()", 0.5)
        rows = json.loads(go("print(json.dumps(_oanim.layers_rows_drawn()))"))
        assert len(rows) >= 6, rows
        tall = rows[1][2] - rows[0][2]

        def click(row, shift=False):
            x, y = rows[row][1] + 4, rows[row][2] + tall / 2
            go("oanim.wm.mouse_simulate(%f, %f)" % (x, y), 0.1)
            go("oanim.wm.mouse_simulate(%f, %f, 0, True, shift=%r)" % (x, y, shift), 0.1)
            go("oanim.wm.mouse_simulate(%f, %f, 0, False, shift=%r)" % (x, y, shift), 0.2)

        def lit():
            """Each row's colour near its left edge, the mouse away from the list."""
            go("oanim.wm.mouse_simulate(500, 300)", 0.3)
            shot = oa_remote.call(session, "screenshot", max_size=8000)["result"]
            pixels, size = pixel_rows(base64.b64decode(shot["png"]))
            scale = shot["scale"]  # the picture's pixels to a unit, two on a Retina screen
            out = []
            for _, x, y in rows:
                i = int((x + 3) * scale) * size
                out.append(tuple(pixels[int((y + tall / 2) * scale)][i:i + 3]))
            return out

        def picked():
            return json.loads(go("ls = oanim.data.layers\n"
                                 "print(json.dumps([l.id for l in ls if l.selected or l == ls.active]))"))

        click(0)
        click(4, shift=True)
        plain = lit()
        assert sorted(picked()) == sorted(r[0] for r in rows[:5]), (picked(), rows)
        # (The active one is a shade of its own.)
        assert len(set(plain[1:5])) == 1 and plain[1] != plain[5], plain
        click(2)
        go("oanim.ops.layer.show_active()", 1.5)  # its outline has faded
        click(0)
        click(4, shift=True)
        assert sorted(picked()) == sorted(r[0] for r in rows[:5]), (picked(), rows)
        assert lit() == plain, (lit(), plain)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("layers_selected_rows_lit: no GL, skipped")
else:
    in_a_window()
print("layers_selected_rows_lit: ok")
