"""Mirror X on, Ear_L edited while its other side, Ear_R, is locked: Ear_R stays exactly as it was, and Ear_L gets just the
edit it gets with Ear_R open, never that and its image inside itself. So it is for points moved, evened out, added and
copied, new shapes, a line, paint and a hole drawn, an eraser, a look, the sculpt brushes and, in a window, a drag with G.
Symmetrize onto the locked side is refused; of several sides picked the open one is done.

Run with:  OpenAnimate --background --python tests/test_mirror_locked_side.py
"""

import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile

import oanim
import _oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
DONE, STOPPED = {'FINISHED'}, {'CANCELLED'}
folder = tempfile.TemporaryDirectory()
SIZE = 2.0 / 1080.0


def saved(name):
    """The layer as it is saved, but for what is picked or locked."""
    path = os.path.join(folder.name, "sides.oanim")
    assert ops.wm.save_copy(filepath=path) == DONE
    with zipfile.ZipFile(path) as z:
        tree = json.loads(z.read("document.json"))["document"]["layers"]

    def plain(value):
        if isinstance(value, dict):
            # (A new shape's random numbers and a drawing's own are drawn afresh each time.)
            return {k: plain(v) for k, v in value.items()
                    if k not in ("selected", "expanded", "locked", "active_point", "seed", "id")}
        return [plain(v) for v in value] if isinstance(value, list) else value

    return next(plain(layer) for layer in tree if layer["name"] == name)


def pick(name):
    ops.layer.select_none()
    layers.active = layers[name]
    layers[name].selected = True


def ears(names=("Ear",), lock=()):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    doc.auto_key = True
    for k, name in enumerate(names):
        for side, s in (("_L", -1), ("_R", 1)):
            ops.layer.select_none()
            assert ops.layer.new() == DONE
            layer = layers.active
            layer.name = name + side
            y = -.3 + .6 * k
            layer.add_curve([(s * 1.0, y), (s * .7, y + .05), (s * .4, y), (s * .4, y + .5), (s * 1.0, y + .5)], closed=True, fill=True)
    for name in names:
        pick(name + "_L")
        layers[name + "_L"].mirror_x = True
    for name in lock:
        layers[name].locked = True
    # (Recorded.)
    doc.frame_current = 3
    doc.frame_current = 0


def draw(preset, points):
    ops.draw.preset_reset(name=preset)
    assert ops.draw.preset_load(name=preset) == DONE
    return ops.draw.stroke(samples=";".join("%r,%r,1,%r" % (x, y, .01 * i) for i, (x, y) in enumerate(points)), pixel=SIZE)


def line(a, b, n=12):
    return [(a[0] + (b[0] - a[0]) * i / n, a[1] + (b[1] - a[1]) * i / n) for i in range(n + 1)]


def look():
    layers["Ear_L"].set_shape_style(0, fill=(.1, .8, .2, 1))
    return ops.mesh.translate(move_x="0", move_y=".01")


EDITS = {
    "translate": lambda: ops.mesh.translate(move_x=".1", move_y=".05"),
    "smooth": lambda: ops.mesh.smooth_points(),
    "subdivide": lambda: ops.mesh.subdivide(),
    "duplicate": lambda: ops.mesh.duplicate_move(),
    "circle": lambda: ops.mesh.primitive_circle_add(),
    "look": look,
    "line": lambda: draw("Ink", line((-.9, .3), (-.5, .35))),
    "paint": lambda: draw("Fill Pen", line((-1.0, .5), (-.4, .55))),
    "fill eraser": lambda: draw("Fill Eraser", line((-1.1, 0), (-.3, 0))),
    "line eraser": lambda: draw("Stroke Eraser", line((-.7, -.5), (-.7, .4))),
    "grab": lambda: ops.sculpt.stroke(brush="GRAB", path="-1,-.3;-1.1,-.4", radius="0.3", strength="1"),
    "thickness": lambda: ops.sculpt.stroke(brush="THICKNESS", path="-1,-.3;-.9,-.3;-1,-.3", radius="0.4", strength="1"),
}

for frame in (0, 10):
    for what, edit in EDITS.items():
        if frame and what in ("line", "paint", "fill eraser", "line eraser", "circle", "thickness"):
            continue
        became = {}
        for lock in ((), ("Ear_R",)):
            ears(lock=lock)
            doc.frame_current = frame
            ops.mesh.select_none()
            layers["Ear_L"].select_points([0, 1])
            left, right = saved("Ear_L"), saved("Ear_R")
            assert edit() == DONE, (what, frame, lock)
            doc.frame_current = 3
            doc.frame_current = frame
            became[lock] = saved("Ear_L")
            assert became[lock] != left, (what, frame, lock, "the edit itself")
            assert (saved("Ear_R") == right) == bool(lock), (what, frame, lock, "the other side")
        assert became[()] == became[("Ear_R",)], (what, frame, "just the edit")

# --- Symmetrize: refused onto a locked side, from it the open one changes ---------------------------------------------
ears(lock=("Ear_R",))
layers["Ear_L"].set_point(0, (-1.2, -.4))
ops.mesh.select_all()
right, steps = saved("Ear_R"), len(wm.undo_history()[0])
assert ops.mesh.symmetrize() == STOPPED
assert "Ear_R" in wm.banner_report()[3] and "locked" in wm.banner_report()[3], wm.banner_report()
assert saved("Ear_R") == right and len(wm.undo_history()[0]) == steps
layers["Ear_R"].locked = False
assert ops.mesh.symmetrize() == DONE and saved("Ear_R") != right

ears(names=("Ear", "Eye"), lock=("Ear_R",))
for name in ("Ear_L", "Eye_L"):
    layers[name].set_point(0, (-1.2, -.4))
ops.layer.select_none()
layers.active = layers["Ear_L"]
layers["Ear_L"].selected = layers["Eye_L"].selected = True
ops.mesh.select_all()
was = saved("Ear_R"), saved("Eye_R")
assert ops.mesh.symmetrize() == DONE
assert saved("Ear_R") == was[0] and saved("Eye_R") != was[1]


# --- In a window: G with the mouse ------------------------------------------------------------------------------------
def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_locked_side_")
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

        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        for lock in (False, True):
            go("ops.wm.read_homefile(confirmed='1')\ndoc.frame_current = 0\nl = L.active\nl.name = 'Ear_L'\n"
               "l.add_curve([(-1, -.3), (-.4, -.3), (-.4, .3), (-1, .3)], closed=True, fill=True)\n"
               "ops.layer.select_none()\nops.layer.new()\nr = L.active\nr.name = 'Ear_R'\n"
               "r.add_curve([(1, -.3), (.4, -.3), (.4, .3), (1, .3)], closed=True, fill=True)\n"
               "ops.layer.select_none()\nL.active = L['Ear_L']\nL['Ear_L'].selected = L['Ear_L'].mirror_x = True\n"
               "L['Ear_R'].locked = %r\nops.mesh.select_none()\nL['Ear_L'].select_points([1])\nops.wm.tool_select()" % lock, 0.5)
            places = "[[p[:2] for p in L[n].points] for n in ('Ear_L', 'Ear_R')]"
            was = get(places)
            for x, y in ((560, 300), (561, 300)):
                go("wm.mouse_simulate(%d, %d)" % (x, y), 0.03)
            go("wm.key_press_simulate('G')", 0.15)
            for x, y in ((580, 310), (600, 320)):
                go("wm.mouse_simulate(%d, %d)" % (x, y), 0.03)
                if lock:
                    assert get(places)[1] == was[1], "while it goes"
            go("wm.key_press_simulate('Return')", 0.2)
            now = get(places)
            assert now[0][1] != was[0][1], (was, now)
            assert (now[1] == was[1]) == lock, (lock, was, now)
            assert [p for i, p in enumerate(now[0]) if i != 1] == [p for i, p in enumerate(was[0]) if i != 1], now
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("no GL: the drag skipped")
else:
    in_a_window()
print("a locked other side stays as it is: ok")
