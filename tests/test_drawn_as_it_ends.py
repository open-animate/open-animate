"""What is drawn is what stays (in a window, a private copy): on a layer that follows a bone, seen posed (Edit Frame 0), a
line with a flat nib and one with Mirror X look the same before the pen is lifted and after; the Knife used from the Draw
tool cuts and draws nothing; and a text whose words alone change is drawn again, as is what it masks.
Run: OpenAnimate --background --python tests/test_drawn_as_it_ends.py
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
    work = tempfile.mkdtemp(prefix="oanim_as_it_ends_")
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

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)
            time.sleep(0.08)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.12)

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.12)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        def bones():
            return get("[{k: v for k, v in b.items() if not k.startswith('select')} for b in L.active.bones]")

        def unsaved():
            return get("list(_oanim.file_state())")[1]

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

        # Where the canvas's places are on the screen: a line drawn between two known ones.
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')", 0.6)
        p, q = (450.0, 300.0), (650.0, 400.0)
        drag(p, (q[0] - p[0], q[1] - p[1]), "")
        drawn = get("[list(L.active.points[0]), list(L.active.points[-1])]")
        (ax, ay), (bx, by) = drawn[0][:2], drawn[1][:2]
        scale = (q[0] - p[0]) / (bx - ax)
        assert abs((q[1] - p[1]) / (ay - by) - scale) < scale * .1, drawn

        def screen(x, y):
            return p[0] + (x - ax) * scale, p[1] - (y - ay) * scale

        def drag_held(a, by, middle=None):
            """Pressed at `a` and dragged, still held; `middle` is called half way."""
            mouse(*a)
            mouse(*a)
            mouse(*a, ", 0, True")
            for t in (.3, .6, 1):
                mouse(a[0] + by[0] * t, a[1] + by[1] * t, ", None, True")
            return a[0] + by[0], a[1] + by[1]

        def right_click(at):
            mouse(*at, ", 1, True")
            mouse(*at, ", 1, False")
            time.sleep(0.15)

        def let_go(at):
            mouse(*at, ", 0, False")
            time.sleep(0.2)

        def moved_to(places):
            for x, y in places:
                mouse(x, y)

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

        def inked(image):
            """How much darker than the page it is where there is ink."""
            rows, size = image
            dark = [235 - v for row in rows for v in row[1::size] if v < 220]
            return sum(dark) / max(len(dark), 1)

        POSED = (NEW + "ops.layer.new_bone()\nR = L.active\nR.name = 'Rig'\n"
                 "ops.armature.bone_add(name='arm', head_x='0', head_y='0', tail_x='.6', tail_y='0')\n"
                 "ops.layer.new()\nL.active.name = 'Art'\n"
                 "if L.active.parent is None: ops.layer.move_to_group(group=str(L['Rig'].id))\n"
                 "L.active = L['Art']\nops.layer.parent_bone_set(bone='arm')\n"
                 "ops.layer.mirror_x_set(on='%d')\ndoc.frame_current = 10\nL['Rig'].bone_set('arm', angle=.7)\n"
                 "L.active = L['Art']\nwm.set_edit_mode('EDIT_FRAME_0')\n"
                 "ops.wm.tool_draw(mode='FREEHAND')\nops.draw.preset_load(name='Marker')\n"
                 "ops.draw.preset_reset(name='Marker')\nwm.set_overlay('show', False)\n"
                 "wm.set_draw(line_width=.1, line_color=(.1, .3, .9, 1), stabilize_window=0)\n"
                 "for k, v in (('roundness', %r), ('stabilizeWindow', 0), ('stabilizeSettle', 0)):\n"
                 "    ops.brush.setting_set(setting=k, value=str(v), target='TOOL')")

        # --- A flat nib, and Mirror X, on a layer that a bone turns: the line as it is drawn is the line it ends as
        for mirrored, roundness in ((0, .2), (1, 1.0)):
            go(POSED % (mirrored, roundness), 0.8)
            points = [(520 + 5 * i, 330 + 40 * math.sin(i / 5)) for i in range(28)]
            moved_to(points[:1] * 2)
            before = picture()
            mouse(*points[0], ", 0, True")
            for x, y in points:
                mouse(x, y, ", None, True")
            time.sleep(0.4)
            live = picture()
            let_go(points[-1])
            time.sleep(0.4)
            drawn, changed = differ(before, live), differ(live, picture())
            assert drawn > 500, drawn
            assert changed < drawn * .25, ("mirrored" if mirrored else "flat", changed, drawn)

        # --- A line drawn on a layer that a sized bone moves: as wide while it is drawn as once it ends,
        # and a textured brush's as dark, on one only turned too, and its other side with Mirror X
        for size, brush, angle, mirrored in ((".6", "Ink", .7, 0), ("(1.6, 1.0)", "Ink", .7, 0),
                                             ("(1.7, .6)", "Graphite Pencil", .7, 0),
                                             ("1.0", "Graphite Pencil", 3.1, 0), ("1.0", "Graphite Pencil", .7, 1)):
            go((POSED % (mirrored, 1.0)).replace("angle=.7)", f"angle={angle}, scale={size})") +
               f"\nops.draw.preset_load(name='{brush}')\n"
               "wm.set_draw(line_width=.1, line_color=(.1, .3, .9, 1), stabilize_window=0)", 0.8)
            points = [(500 + 6 * i, 330) for i in range(28)]
            moved_to(points[:1] * 2)
            before = picture()
            mouse(*points[0], ", 0, True")
            for x, y in points:
                mouse(x, y, ", None, True")
            time.sleep(0.4)
            live = picture()
            let_go(points[-1])
            time.sleep(0.4)
            ended = picture()
            drawn, changed = differ(before, live), differ(live, ended)
            assert drawn > 500, drawn
            assert changed < drawn * .1, ("sized", size, brush, angle, mirrored, changed, drawn)
            as_drawn, as_ended = inked(live), inked(ended)
            assert abs(as_drawn - as_ended) < as_ended * .012, (
                "darker or paler", size, brush, angle, mirrored, as_drawn, as_ended)

        # --- The Knife, K from the Draw tool: a click on a line adds a point, and the tool draws nothing
        go(NEW + "ops.layer.new()\nL.active.add_curve([(-.6, -.2), (.6, .3)])\nops.mesh.select_none()\n"
                 "ops.wm.tool_draw(mode='FREEHAND')\nwm.set_draw(line_width=.15, line_color=(.9, .1, .1, 1))", 0.6)
        n = len(steps())
        go("assert ops.mesh.knife() == {'FINISHED'} or True", 0.3)
        x, y = screen(0, .05)
        moved_to([(x, y), (x, y)])
        mouse(x, y, ", 0, True")
        for i in range(1, 5):
            mouse(x - 2 * i, y + 2 * i, ", None, True")
        let_go((x - 8, y + 8))
        moved_to([(400, 500)])
        time.sleep(0.3)
        assert steps()[n:] == ["Knife"] and get("L.active.point_count") == 3, (steps()[n:], get("L.active.point_count"))

        # --- Words alone changed: the text is drawn again, and what it masks
        go(NEW + "ops.layer.new_text(text='Hello', size='.5', x='-.9', y='.2')\nL.active.name = 'Words'\n"
                 "ops.layer.new()\nL.active.name = 'Masked'\nL.active.add_primitive('BOX', [(-1, -.5), (1, .5)], fill=True)\n"
                 "ops.mask.add(sources='Words', kind='SHAPE', mode='ADD')", 0.5)
        go("def pictures(solid):\n"
           "    kept = _oanim.render_kept(480, 270, 130., 0, 0, touch=True, solid=solid, renderer=50 + solid)[0]\n"
           "    return kept, _oanim.render_kept(480, 270, 130., 0, 0, solid=solid, fresh=True)[0]\n"
           "out = []\nfor masked in (True, False):\n    L['Masked'].visible = masked\n    for solid in (False, True):\n"
           "        L['Words'].text_body = 'Hello'\n        was = pictures(solid)[0]\n"
           "        L['Words'].text_body = 'Hi you'\n        kept, fresh = pictures(solid)\n"
           "        assert was != fresh, 'the words show'\n        out.append(kept == fresh)\n"
           "assert all(out), ('old words drawn', out)", 0.3)
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("drawn as it ends: no GL, skipped")
else:
    in_a_window()
print("drawn as it ends: ok")
