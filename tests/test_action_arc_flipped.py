"""The arc of a bone's turn action (how far the action takes it, shown at the picked bone) runs the way the bone
turns, under a bone flipped by a pose or on frame 0 too.

Needs a window (a private copy; skipped where there is no GL).

Run with:  OpenAnimate --background --python tests/test_action_arc_flipped.py
"""

import math
import struct
import zlib

import _oanim

RIG = """
ops.wm.read_homefile(confirmed='1')
doc.auto_key, doc.frame_current = True, 0
ops.layer.select_none()
ops.layer.new_bone()
R = L.active
for name, head, tail, parent in (('Body', (0, -.7), (0, -.3), ''), ('Arm', (0, 0), (.4, .1), 'Body')):
    ops.armature.bone_add(name=name, head_x=str(head[0]), head_y=str(head[1]), tail_x=str(tail[0]), tail_y=str(tail[1]),
                          parent=parent)
    ops.armature.select_none()
R.select_bone('Arm')
assert ops.armature.bone_turn_action_new(direction='CCW') == {'FINISHED'}
ops.anim.action_set(name='')
doc.frame_current = %d
R.bone_set('Body', scale=(%d, 1))
doc.frame_current = 10
R.select_bone('Arm')
ops.wm.tool_select()
"""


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
    work = tempfile.mkdtemp(prefix="oanim_action_arc_")
    session = os.path.join(work, "private.json")
    begin = os.path.join(work, "start.py")
    with open(begin, "w") as f:
        f.write("import json, os, _oanim\nport = _oanim.remote_start(0)\n"
                "json.dump({'pid': os.getpid(), 'port': port, 'token': _oanim.remote_token()}, open(%r, 'w'))\n"
                % session)
    env = oa_remote.private_env(LOCALAPPDATA=os.path.join(work, "appdata"))
    os.makedirs(env["LOCALAPPDATA"])
    proc = subprocess.Popen([sys.executable, "--python", begin], env=env, cwd=work, stdout=subprocess.DEVNULL,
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

        def drag(a, b):
            half = ((a[0] + b[0]) / 2, (a[1] + b[1]) / 2)
            for (x, y), more in ((a, ""), (a, ""), (a, ", 0, True"), (half, ", None, True"), (b, ", None, True"),
                                 (b, ", None, True"), (b, ", 0, False")):
                go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.05)
            time.sleep(0.2)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        # Where the canvas's places are on the screen: a line drawn between two known ones.
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')", 0.6)
        p, q = (450.0, 300.0), (650.0, 400.0)
        drag(p, q)
        (ax, ay), (bx, by) = get("[list(L.active.points[0])[:2], list(L.active.points[-1])[:2]]")
        scale = (q[0] - p[0]) / (bx - ax)

        def picture():
            shot = oa_remote.call(session, "screenshot", max_size=8192)["result"]
            return pixel_rows(base64.b64decode(shot["png"]), int(p[1] + ay * scale) + 60)

        def pixels(rows, x, y):
            """The colours just around a place on the screen."""
            rows, size = rows
            around = [(i, j) for i in (-1, 0, 1) for j in (-1, 0, 1)]
            return [tuple(rows[int(y) + j][(int(x) + i) * size + k] for k in range(3)) for i, j in around]

        def arc(rows, at, side, way):
            """The colours along the arc's place, 38 pixels from the base, turned `way` (1: as the bone turns)."""
            x, y = p[0] - ax * scale, p[1] + ay * scale
            return [pixels(rows, x + side * 38 * math.cos(at + way * t), y - 38 * math.sin(at + way * t))
                    for t in (0.7, 0.95, 1.2)]

        rest = math.atan2(0.1, 0.4)
        go(RIG % (10, 1), 0.6)
        reach = get("[a for a in L.active.bones if a['name'] == 'Arm'][0]['turn_actions']")
        plain = picture()
        ink = [c for around in arc(plain, rest, 1, 1) for c in around]
        color = max(ink, key=lambda c: max(c) - min(c))
        lit = lambda places: [any(max(abs(a - b) for a, b in zip(c, color)) < 40 for c in around) for around in places]
        assert all(lit(arc(plain, rest, 1, 1))) and not any(lit(arc(plain, rest, 1, -1))), ("unflipped", color, reach)
        for frame in (10, 0):
            go(RIG % (frame, -1), 0.6)
            now = picture()
            assert all(lit(arc(now, rest, -1, 1))), ("the arc runs the way the flipped bone turns", frame)
            assert not any(lit(arc(now, rest, -1, -1))), ("and not the other way", frame)
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("no GL, the drags skipped")
else:
    in_a_window()
print("ok")
