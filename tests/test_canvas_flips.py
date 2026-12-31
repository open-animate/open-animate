"""Rotate and Flip on a mirrored or turned layer go by the canvas: Transform Pixels' operators, Transform Points' Angle, and,
in a window, the header's flips on points. 40 degrees is 40 counter-clockwise as seen, Flip Horizontal swaps left and right as
seen; on a layer neither turned nor mirrored nothing is different. A flip is across the canvas on a layer sized unevenly and
turned too (or in a group that is), where it leans in the layer's own space.

Run with:  OpenAnimate --background --python tests/test_canvas_flips.py
"""

import json
import math
import os
import shutil
import subprocess
import sys
import tempfile
import time

import oanim
from oanim import _oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}
W, H = doc.width, doc.height
PS = 2.0 / H
# Each layer's (turn in degrees, scale across, its group's turn).
PLACES = ((0, 1, 0), (0, -1, 0), (30, 1, 0), (30, -1, 0), (-100, 1, 0), (0, -1, 25))
# And with its scale up, its shear (degrees) and its group's scale across.
UNEVEN = ((30, 2, 0, 0.5), (20, 1.2, 0, 1), (30, -2, 0, 0.5), (0, 1, 0, 1, 20), (0, 1, 30, 1, 0, 2), (0, 2, 0, 0.5))


def placed(layer, turn, across, group, up=1, shear=0, group_across=1):
    layer.rotation = turn
    layer.scale_x = across
    layer.scale_y = up
    layer.shear_x = shear
    if group:
        ops.layer.group()
        layers.active.rotation = group
        layers.active.scale_x = group_across
        layers.active = layer


def way(place):
    """The angle on the canvas of the line from the middle of the red to that of the blue, in degrees."""
    (ax, ay), (bx, by) = place
    return math.degrees(math.atan2(by - ay, bx - ax))


def off(a, b):
    return abs((a - b + 180) % 360 - 180)


def pixels(*place):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    ops.layer.new_raster()
    layer = layers.active
    fill = lambda x0, y0, x1, y1, *c: _oanim.layer_raster_fill(layer.id, x0, y0, x1, y1, *c)
    fill(-60, -40, 60, 40, 1.0, 0.0, 0.0, 1.0)
    fill(40, 20, 60, 40, 0.0, 0.0, 1.0, 1.0)
    name = layer.name
    placed(layer, *place)
    layers.active = layers[name]
    ops.raster.select_box(x="0", y="0", width=str(W), height=str(H), mode="NEW", circle="0")
    assert ops.raster.transform_start() == FIN
    return layers[name]


def ends(layer, reach=100):
    """The middles of the red and of the blue, on the canvas (`reach`: how far they are looked for in the layer, in pixels)."""
    sums = [[0, 0, 0], [0, 0, 0]]
    for i in range(-reach, reach + 1, 4):
        for j in range(-reach, reach + 1, 4):
            r, _, b, a = layer.raster_pixel(i * PS, j * PS)
            if a > 0.5:
                s = sums[b > r]
                x, y = layer.to_document((i * PS, j * PS))
                s[0], s[1], s[2] = s[0] + x, s[1] + y, s[2] + 1
    return [(x / n, y / n) for x, y, n in sums]


for place in PLACES:
    layer = pixels(*place)
    was = way(ends(layer))
    for angle in (40, -75):
        assert ops.raster.transform_rotate(angle=str(angle)) == FIN
        now = way(ends(layer))
        assert off(now, was + angle) < 3, ("pixels turned", place, angle, was, now)
        ops.ed.undo()
    for axis, flipped in (("HORIZONTAL", 180 - was), ("VERTICAL", -was)):
        assert ops.raster.transform_flip(axis=axis) == FIN
        now = way(ends(layer))
        assert off(now, flipped) < 3, ("pixels flipped", place, axis, was, now)
        assert ops.raster.transform_flip(axis=axis) == FIN
        assert off(way(ends(layer)), was) < 3, ("flipped back", place, axis)
        ops.ed.undo()
        ops.ed.undo()
    # The box turned with its pixels, then flipped: it leans with them, so it still fits them.
    assert ops.raster.transform_rotate(angle="20") == FIN
    was = way(ends(layer))
    assert ops.raster.transform_flip(axis="HORIZONTAL") == FIN
    assert off(way(ends(layer)), 180 - was) < 3, ("turned, then flipped", place)

for place in UNEVEN:
    layer = pixels(*place)
    was = ends(layer, 260)
    for axis, flipped in (("HORIZONTAL", 180 - way(was)), ("VERTICAL", -way(was))):
        assert ops.raster.transform_flip(axis=axis) == FIN
        now = ends(layer, 260)
        assert off(way(now), flipped) < 3, ("pixels flipped", place, axis, was, now)
        assert abs(math.dist(*now) / math.dist(*was) - 1) < 0.1, ("the same size", place, axis, was, now)
        assert ops.raster.transform_flip(axis=axis) == FIN
        assert max(math.dist(a, b) for a, b in zip(ends(layer, 260), was)) < 3 * PS, ("flipped back", place, axis)
        ops.ed.undo()
        ops.ed.undo()
    # Turned first, the box with it, then one flip after the other: half a turn.
    assert ops.raster.transform_rotate(angle="20") == FIN
    was = way(ends(layer, 260))
    assert ops.raster.transform_flip(axis="HORIZONTAL") == FIN
    assert off(way(ends(layer, 260)), 180 - was) < 3, ("turned, then flipped", place)
    assert ops.raster.transform_flip(axis="VERTICAL") == FIN
    assert off(way(ends(layer, 260)), 180 + was) < 3, ("flipped both ways", place)

SHAPE = [(-0.3, -0.2), (0.3, -0.2), (0.3, 0.2), (-0.3, 0.1)]


def points(turn, across, group):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    ops.layer.new()
    layer = layers.active
    layer.add_curve(SHAPE, closed=True)
    name = layer.name
    placed(layer, turn, across, group)
    layers.active = layers[name]
    ops.mesh.select_all()
    return layers[name]


def side(layer):
    """The shape's lower side, as it lies on the canvas."""
    return way([layer.to_document(p[:2]) for p in layer.points[:2]])


for place in PLACES:
    layer = points(*place)
    was = side(layer)
    for angle in (40, -75):
        assert ops.mesh.transform_selected(angle=str(angle)) == FIN
        assert off(side(layer), was + angle) < 0.1, ("points turned", place, angle, was, side(layer))
        ops.ed.undo()
        assert ops.mesh.rotate(angle=str(angle)) == FIN
        assert off(side(layer), was + angle) < 0.1, ("R", place, angle, was, side(layer))
        ops.ed.undo()


def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_canvas_flips_")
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
            out = oa_remote.run(session, "import json, math, oanim, _oanim\nwm, ops = oanim.wm, oanim.ops\n"
                                         "doc, L = oanim.data.document, oanim.data.layers\n" + code)
            time.sleep(wait)
            return out.strip()

        def get(expression):
            return json.loads(go("print(json.dumps(%s))" % expression, 0.0).splitlines()[-1])

        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        for place in PLACES + UNEVEN:
            turn, across, group, up, shear, group_across = (*place, *(0, 1, 0, 1, 0, 1)[len(place):])
            go("ops.wm.read_homefile(confirmed='1')\nops.layer.new()\nlayer = L.active\nname = layer.name\n"
               "layer.add_curve(%r, closed=True)\nlayer.rotation, layer.scale_x, layer.scale_y, layer.shear_x = %r\n"
               "if %r:\n    ops.layer.group()\n    L.active.rotation, L.active.scale_x = %r\n    L.active = L[name]"
               % (SHAPE, (turn, across, up, shear), group, (group, group_across)), 0.3)
            go("ops.wm.tool_transform_points()\nops.mesh.select_all()", 0.4)
            seen = lambda: get("[L.active.to_document(p[:2]) for p in L.active.points]")
            for name, flip in (("flip:horizontal", (-1, 1)), ("flip:vertical", (1, -1))):
                was = seen()
                x0, y0, x1, y1 = get("_oanim.color_picker()")["places"][name]
                for more in ("", "", ", 0, True", ", 0, False"):
                    go("wm.mouse_simulate(%f, %f%s)" % ((x0 + x1) / 2, (y0 + y1) / 2, more), 0.05)
                time.sleep(0.15)
                now = seen()
                # Every side flipped as the canvas shows it, about a pivot that stays.
                for a, b, c, d in zip(was, was[1:], now, now[1:]):
                    want = ((b[0] - a[0]) * flip[0], (b[1] - a[1]) * flip[1])
                    assert math.dist(want, (d[0] - c[0], d[1] - c[1])) < 1e-3, (place, name, was, now)
                assert math.dist(was[0], now[0]) > 1e-3, (place, name, "nothing flipped")
                # Pressed again, and twice more: back where it was, not beside it.
                for press in (2, 3, 4):
                    for more in ("", "", ", 0, True", ", 0, False"):
                        go("wm.mouse_simulate(%f, %f%s)" % ((x0 + x1) / 2, (y0 + y1) / 2, more), 0.05)
                    time.sleep(0.15)
                    there, back = seen(), was if press % 2 == 0 else now
                    assert max(math.dist(p, q) for p, q in zip(there, back)) < 1e-4, (place, name, press, back, there)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("canvas flips: no GL, the window part skipped")
else:
    in_a_window()
print("canvas flips tests passed")
