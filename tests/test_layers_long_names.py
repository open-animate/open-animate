"""A layer's name too long for its row in the Layers editor is cut off where the row's icons start, in the list and in the Draw
Order View, instead of running on under them.

Run with:  OpenAnimate --background --python tests/test_layers_long_names.py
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
    import zipfile
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_longnames_")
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
        go("for i in range(3): oanim.ops.layer.new()", 0.5)
        SHORT, LONG = "a", "W" * 80

        def picture():
            """The window, the mouse away from the list."""
            go("oanim.wm.mouse_simulate(500, 300)", 0.3)
            return pixel_rows(base64.b64decode(oa_remote.call(session, "screenshot", max_size=8000)["result"]["png"]))

        def changed(before, after, top, tall):
            """The first and last pixel across that differ in a row of the list."""
            (a, size), (b, _) = before, after
            across = [i // size for y in range(int(top) + 2, int(top + tall) - 2)
                      for i in range(int(left) * size, len(a[y])) if a[y][i] != b[y][i]]
            return (min(across), max(across)) if across else None

        def rows_now():
            return json.loads(go("print(json.dumps(_oanim.layers_rows_drawn()))"))

        def rename(layer, name):
            go("oanim.data.layers[%d].name = %r" % (layer, name), 0.3)

        def of(layer, code):
            go("l = oanim.data.layers[%d]\n%s" % (layer, code), 0.3)

        rows = rows_now()
        assert len(rows) >= 3, rows
        # In the picture's pixels, two to a unit on a Retina screen.
        scale = oa_remote.call(session, "screenshot", max_size=8000)["result"]["scale"]
        left, tall = rows[0][1] * scale, (rows[1][2] - rows[0][2]) * scale
        order = json.loads(go("print(json.dumps([l.id for l in oanim.data.layers]))"))
        # The middle row's layer, so what is above and below it stays as it is.
        layer, top = order.index(rows[1][0]), rows[1][2] * scale
        rename(layer, SHORT)
        short = picture()

        # The first icon: Line Art's star, found by switching it on.
        of(layer, "l.line_art = True")
        star = changed(short, picture(), top, tall)
        of(layer, "l.line_art = False")
        assert star is not None and changed(short, picture(), top, tall) is None, star

        rename(layer, LONG)
        name = changed(short, picture(), top, tall)
        assert name[1] < star[0], ("the name runs under the icons", name, star)
        assert name[1] > star[0] - tall, ("the name stops well before the icons", name, star)

        # A draw order's mark comes before the icons, and the name stops at it.
        rename(layer, SHORT)
        other = rows[2][0]  # the one under it, so it stays where it is
        go("oanim.ops.layer.draw_order_set(layer=%d, mode='FRONT', target=%d)" % (order[layer], other), 0.3)
        marked = picture()
        mark = changed(short, marked, top, tall)
        assert mark is not None and mark[1] < star[0], (mark, star)
        rename(layer, LONG)
        name = changed(marked, picture(), top, tall)
        assert mark[0] - tall < name[1] < mark[0], ("the name runs under the draw order's mark", name, mark)

        # The Draw Order View, by way of a file saved with it on.
        rename(layer, SHORT)
        first, second = os.path.join(work, "list.oanim"), os.path.join(work, "order.oanim")
        go("oanim.ops.wm.save_as_mainfile(filepath=%r)" % first, 0.5)
        with zipfile.ZipFile(first) as z, zipfile.ZipFile(second, "w") as out:
            for n in z.namelist():
                data = z.read(n)
                if n == "document.json":
                    whole = json.loads(data)
                    assert order_views_on(whole) > 0, "no Layers editor in the file"
                    data = json.dumps(whole).encode()
                out.writestr(n, data)
        go("oanim.ops.wm.open_mainfile(filepath=%r)" % second, 1.5)
        # (Taking the draw order off leaves the layer where it is, so only its mark goes.)
        marked, height = picture(), len(short[0])
        go("oanim.ops.layer.draw_order_set(layer=%d, mode='NORMAL')" % order[layer], 0.5)
        plain = picture()
        at = [y for y in range(height) if plain[0][y][int(left) * plain[1]:] != marked[0][y][int(left) * plain[1]:]]
        assert at and at[-1] - at[0] < tall, at
        top = (at[0] + at[-1]) / 2 - tall / 2
        mark = changed(plain, marked, top, tall)
        rename(layer, LONG)
        free = changed(plain, picture(), top, tall)
        go("oanim.ops.layer.draw_order_set(layer=%d, mode='FRONT', target=%d)" % (order[layer], other), 0.5)
        name = changed(marked, picture(), top, tall)
        assert mark[0] - tall < name[1] < mark[0], ("the name runs under the mark in the Draw Order View", name, mark)
        assert free[1] >= mark[0], ("with no mark the name takes its place", free, mark)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


def order_views_on(part):
    """Every area's Draw Order View switched on in a saved file's data; how many."""
    if isinstance(part, dict):
        n = 1 if "draw_order_view" in part else 0
        if n:
            part["draw_order_view"] = True
        return n + sum(order_views_on(v) for v in part.values())
    return sum(order_views_on(v) for v in part) if isinstance(part, list) else 0


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("layers_long_names: no GL, skipped")
else:
    in_a_window()
print("layers_long_names: ok")
