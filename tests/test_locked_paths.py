"""The Motion Path tool leaves a locked layer as it is, as G, I and the timeline's own keys do: each edit of its path (its
place, its points'), of the path's timing in the chart or the graph, or of the keys, dots, handles and control points picked
on it, says that the layer is locked, and makes no undo step. The path is still shown, picked and copied, and what is
picked on it stays so. With an open layer's path picked too, that one is edited and the locked one left. In a window, so it
is for a dot dragged, the Grab brush and G.

Run with:  OpenAnimate --background --python tests/test_locked_paths.py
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
WAY = {0: (0, 0), 10: (.5, .4), 20: (.9, -.2), 30: (1.4, .5), 40: (1.8, -.1)}


def saved(name):
    path = os.path.join(folder.name, "paths.oanim")
    assert ops.wm.save_copy(filepath=path) == DONE
    with zipfile.ZipFile(path) as z:
        tree = json.loads(z.read("document.json"))["document"]["layers"]

    def plain(value):
        if isinstance(value, dict):
            return {k: plain(v) for k, v in value.items() if k not in ("selected", "expanded", "locked", "active_point")}
        return [plain(v) for v in value] if isinstance(value, list) else value

    return next(plain(layer) for layer in tree if layer["name"] == name)


def moving(name, y=0.0, point=False):
    """A square that goes along WAY, or whose point 2 does."""
    ops.layer.select_none()
    assert ops.layer.new() == DONE
    layer = layers.active
    layer.name = name
    layer.add_curve([(0, y), (.4, y), (.4, y + .4), (0, y + .4)], closed=True, fill=True)
    for frame, (dx, dy) in WAY.items():
        doc.frame_current = frame
        if point:
            layer.set_point(2, (.4 + dx, y + .4 + dy))
        else:
            layer.location_x, layer.location_y = dx, dy
    doc.frame_current = 0
    return layer


def scene(point, two=False):
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    doc.path_before = doc.path_after = 60
    names = ["One", "Two"] if two else ["One"]
    for k, name in enumerate(names):
        moving(name, -.8 * k, point)
    ops.layer.select_none()
    for name in names:
        layers.active = layers[name]
        for each in names:
            layers[each].selected = True
        if point:
            layers[name].key_whole_drawing = False
            layers[name].select_points([2])
    layers.active = layers["One"]
    assert ops.wm.tool_motion_path() == DONE
    assert ops.anim.motion_path_brush_set(brush="EDIT") == DONE
    doc.motion_paths = True


def named(name="One", point=False):
    args = {"layer": str(layers[name].id)}
    if point:
        args["point"] = str(layers[name].point_ids[2])
    return args


def pick(frame, point, name="One", **more):
    return ops.anim.motion_path_select(frame=str(frame), **named(name, point), **more)


def key(at, *names):
    for name in names:
        assert pick(at[0], at[1], name, **({"extend": "1"} if name != names[0] else {})) == DONE


path = ops.anim
# What each edit needs first (done with the layer open), then the edit.
EDITS = {
    "move": (None, lambda n: path.motion_path_move(frame="10", x="-1", y="1", **n)),
    "breakdown": (None, lambda n: path.motion_path_breakdown(frame="15", factor=".3", **n)),
    "key_add": (None, lambda n: path.motion_path_key_add(frame="5", **n)),
    "key_delete": (None, lambda n: path.motion_path_key_delete(frame="10", **n)),
    "key_interp": (None, lambda n: path.motion_path_key_interp(frame="10", interp="LINEAR", **n)),
    "slide": (None, lambda n: path.motion_path_slide(frame="5", progress=".8", **n)),
    "dot_speed": (None, lambda n: path.motion_path_dot_speed(frame="5", speed="2", **n)),
    "stretch_shape": (None, lambda n: path.motion_path_stretch_shape(frame="5", shape="EASE_IN", **n)),
    "stretch_reset": (lambda n: path.motion_path_stretch_shape(frame="5", shape="EASE_IN", **n),
                      lambda n: path.motion_path_stretch_reset(frame="5", **n)),
    "timing_blend": (lambda n: path.motion_path_dot_speed(frame="5", speed="3", **n),
                     lambda n: path.motion_path_timing_blend(frame="5", **n)),
    "even_spacing": (lambda n: path.motion_path_stretch_shape(frame="5", shape="EASE_IN", **n),
                     lambda n: path.motion_path_even_spacing(frame="5", **n)),
    "scale_spacing": (None, lambda n: path.motion_path_scale_spacing(frame="5", factor=".3", **n)),
    "handle": (None, lambda n: path.motion_path_handle(frame="10", side="OUT", x="1", y="1", **n)),
    "grab": (None, lambda n: path.motion_path_stroke(brush="GRAB", points=GRAB, radius=".5", strength="1", **n)),
    "blend_speed": (None, lambda n: path.motion_path_stroke(brush="BLEND_SPEED", points=GRAB, radius=".5", strength="1", **n)),
    "smooth_arc": (None, lambda n: path.motion_path_smooth_arc(**n)),
    "timing_point_add": (None, lambda n: path.timing_point_add(frame="5", x=".5", y=".8", **n)),
    "timing_point_move": (lambda n: path.timing_point_add(frame="5", x=".5", y=".8", **n),
                          lambda n: path.timing_point_move(frame="5", index="1", x=".5", y=".3", **n)),
    "timing_handle_move": (lambda n: path.timing_point_add(frame="5", x=".5", y=".8", **n),
                           lambda n: path.timing_handle_move(frame="5", index="1", side="OUT", x=".2", y="0", **n)),
    "timing_point_delete": (lambda n: path.timing_point_add(frame="5", x=".5", y=".8", **n),
                            lambda n: path.timing_point_delete(frame="5", index="1", **n)),
    "timing_decimate": (lambda n: path.timing_point_add(frame="5", x=".5", y=".8", **n),
                        lambda n: path.timing_decimate(frame="5", ratio="0", **n)),
    "timing_transform": (lambda n: path.timing_point_add(frame="5", x=".5", y=".8", **n),
                         lambda n: path.timing_transform(mode="MOVE", x="0", y="-.4")),
    "timing_handles_type": (lambda n: path.timing_point_add(frame="5", x=".5", y=".8", **n),
                            lambda n: path.timing_handles_type(type="FLAT")),
    "timing_picks_delete": (lambda n: path.timing_point_add(frame="5", x=".5", y=".8", **n),
                            lambda n: path.timing_point_delete()),
    "timing_sculpt": (None, lambda n: path.timing_sculpt(frame="5", brush="GRAB", path="5,.5;5,.9", radius="4", strength="1", **n)),
    "interpolation_paste": (lambda n: (path.motion_path_stretch_shape(frame="15", shape="EASE_IN", **n),
                                       path.timing_interpolation_copy(frame="15", **n))[1],
                            lambda n: path.timing_interpolation_paste(frame="5", **n)),
    "control_add": (lambda n: use_handles(n, "1"), lambda n: path.motion_path_control_add(frame="15", **n)),
    "control_move": (lambda n: controlled(n), lambda n: path.motion_path_control_move(frame="20", index="0", x="2", y="2", **n)),
    "control_handle": (lambda n: controlled(n),
                       lambda n: path.motion_path_control_handle_move(frame="20", index="0", out="1", x="2", y="2", **n)),
    "controls_align": (lambda n: controlled(n), lambda n: path.motion_path_controls_align(aligned="0")),
    "control_to_key": (lambda n: controlled(n), lambda n: path.motion_path_control_to_key()),
    "handles_reset": (lambda n: controlled(n), lambda n: path.motion_path_handles_reset()),
    "key_to_control": (lambda n: pick_key(n), lambda n: path.motion_path_key_to_control()),
    "use_handles": (lambda n: pick_key(n), lambda n: path.motion_path_use_handles(on="1")),
    "handles_type": (lambda n: pick_key(n), lambda n: path.motion_path_handles_type(mode="BROKEN")),
    "straighten": (lambda n: straightened(n), lambda n: path.motion_path_straighten()),
    "keys_transform": (lambda n: pick_key(n), lambda n: path.motion_path_keys_transform(kind="G", x=".3", y=".3")),
    "keys_delete": (lambda n: pick_key(n), lambda n: path.motion_path_keys_delete()),
    "dots_slide": (lambda n: path.motion_path_select(frame="5", **n), lambda n: path.motion_path_dots_slide(x=".2", y="0")),
}


def pick_key(n):
    return path.motion_path_select(frame="10", **n)


def use_handles(n, on):
    assert path.motion_path_select(frame="10", **n) == DONE and path.motion_path_select(frame="20", extend="1", **n) == DONE
    return path.motion_path_use_handles(on=on)


def controlled(n):
    assert use_handles(n, "1") == DONE
    return path.motion_path_control_add(frame="15", **n)


def straightened(n):
    assert controlled(n) == DONE and path.motion_path_select(frame="10", **n) == DONE
    return path.motion_path_select(frame="20", extend="1", **n)


def steps():
    names, at = wm.undo_history()
    return list(names[:at + 1])


missed = []
for point in (False, True):
    GRAB = ".9,.8;.9,1.3" if point else ".5,.4;.5,1"
    for what, (before, edit) in EDITS.items():
        for lock in (False, True):
            scene(point)
            n = named("One", point)
            if before:
                assert before(n) == DONE, (what, point, "first")
            layers["One"].locked = lock
            was, done = saved("One"), steps()
            wm.report("nothing said yet", type="WARNING")
            result, said = edit(n), wm.banner_report()[3]
            changed = saved("One") != was
            if not lock:
                assert result == DONE and changed, (what, point, result, changed, said)
                continue
            if result != STOPPED or changed or steps() != done:
                missed.append((what, point, result, changed))
                continue
            assert '"One" is locked' in said, (what, point, said)
assert not missed, missed

# --- Looked at, picked and copied as before; what is picked stays picked ------------------------------------------------
scene(False)
layers["One"].locked = True
n = named()
assert pick(10, False) == DONE and pick(20, False, extend="1") == DONE
shown = [p["layer"] for p in wm.motion_paths()]
assert shown
assert path.motion_path_keys_transform(kind="G", x=".3", y=".3") == STOPPED
assert path.motion_path_copy(**n) == DONE and path.timing_interpolation_copy(frame="5", **n) == DONE
assert path.motion_path_paste(**n) == STOPPED and '"One" is locked' in wm.banner_report()[3]
assert pick(5, False) == DONE
dots = wm.motion_path_dots()
assert dots, "a dot can be picked"
assert path.motion_path_dots_slide(x=".2", y="0") == STOPPED
assert wm.motion_path_dots() == dots
assert [p["layer"] for p in wm.motion_paths()] == shown

# --- Two paths, one locked: the open one's keys go, the other's stay ----------------------------------------------------
for edit in (lambda: path.motion_path_keys_transform(kind="G", x=".3", y=".3"), lambda: path.motion_path_use_handles(on="1"),
             lambda: path.motion_path_smooth_arc(), lambda: path.motion_path_handles_type(mode="BROKEN")):
    scene(False, two=True)
    doc.path_show_all = True
    assert len(wm.motion_paths()) == 2
    key((10, False), "One", "Two")
    layers["One"].locked = True
    was = saved("One"), saved("Two")
    assert edit() == DONE
    assert saved("One") == was[0] and saved("Two") != was[1]
    # Neither open: refused.
    layers["Two"].locked = True
    was = saved("Two")
    assert edit() == STOPPED and "locked" in wm.banner_report()[3] and saved("Two") == was

# The same of dots picked on both: slid on the open one's, and picked still on both.
scene(False, two=True)
doc.path_show_all = True
for name, more in (("One", {}), ("Two", {"extend": "1"})):
    assert pick(5, False, name, **more) == DONE
dots = wm.motion_path_dots()
assert len(dots) == 2, dots
layers["One"].locked = True
was = saved("One"), saved("Two")
assert path.motion_path_dots_slide(x=".2", y="0") == DONE
assert saved("One") == was[0] and saved("Two") != was[1]
assert wm.motion_path_dots() == dots, wm.motion_path_dots()

# --- A channel's timing with no path (its opacity's), named or picked in its row -----------------------------------------
def fading():
    scene(False)
    for frame, value in ((0, 1.0), (10, .5), (20, .9)):
        doc.frame_current = frame
        layers["One"].opacity = value
    doc.frame_current = 0
    return {"layer": str(layers["One"].id), "channel": "opacity", "frame": "5"}


def fading_still():
    """The same on a layer that never moves, so no path of its own says it is locked."""
    ops.wm.read_homefile(confirmed="1")
    doc.auto_key = True
    layers.active.name = "One"
    layers["One"].add_curve([(0, 0), (.4, 0), (.4, .4), (0, .4)], closed=True, fill=True)
    for frame, value in ((0, 1.0), (10, .5), (20, .9)):
        doc.frame_current = frame
        layers["One"].opacity = value
    doc.frame_current = 0
    layers["One"].selected = True
    assert ops.wm.tool_motion_path() == DONE
    return {"layer": str(layers["One"].id), "channel": "opacity", "frame": "5"}


def pick_row(n):
    return ops.anim.timeline_stretch_pick(layers=n["layer"], path="opacity", frame="5")


def pick_row_key(n):
    return ops.anim.timeline_stretch_pick(layers=n["layer"], path="opacity", frame="10")


for first, edit in ((None, lambda n: path.motion_path_stretch_shape(shape="EASE_IN", **n)),
                    (None, lambda n: path.timing_point_add(x=".5", y=".8", **n)),
                    (pick_row, lambda n: path.motion_path_scale_spacing(factor=".3")),
                    (pick_row_key, lambda n: path.motion_path_scale_spacing(factor=".3")),
                    (lambda n: pick_row(n) and path.timing_point_add(x=".5", y=".8", **n), lambda n: path.timing_point_delete())):
    for lock, start in ((False, fading), (True, fading), (False, fading_still), (True, fading_still)):
        n = start()
        assert first is None or first(n) == DONE
        layers["One"].locked = lock
        was = saved("One")
        wm.report("nothing said yet", type="WARNING")
        result, said = edit(n), wm.banner_report()[3]
        assert result == (STOPPED if lock else DONE) and (saved("One") != was) != lock, (lock, result, said)
        assert not lock or '"One" is locked' in said, said

# An edit of the first path shown never goes to the next one instead.
scene(False, two=True)
doc.path_show_all = True
first = layers[wm.motion_paths()[0]["layer"]].name if isinstance(wm.motion_paths()[0]["layer"], str) else \
    next(l.name for l in layers.all() if l.id == wm.motion_paths()[0]["layer"])
layers[first].locked = True
was = saved("One"), saved("Two")
assert path.motion_path_move(frame="10", x="-1", y="1") == STOPPED and (saved("One"), saved("Two")) == was


# --- In a window: its dots and keys with the mouse --------------------------------------------------------------------
def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_locked_paths_")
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

        def drag(a, by):
            mouse(*a)
            mouse(*a)
            mouse(*a, ", 0, True")
            for t in (.3, .6, 1):
                mouse(a[0] + by[0] * t, a[1] + by[1] * t, ", None, True")
            mouse(a[0] + by[0], a[1] + by[1], ", 0, False")
            time.sleep(0.2)

        # Where the canvas's places are on the screen: a line drawn between two known ones.
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')", 0.6)
        p, q = (450.0, 300.0), (650.0, 400.0)
        drag(p, (q[0] - p[0], q[1] - p[1]))
        (ax, ay), (bx, by) = (at[:2] for at in get("[list(L.active.points[0]), list(L.active.points[-1])]"))
        scale = (q[0] - p[0]) / (bx - ax)
        cx, cy = ax + 100 / scale, ay - 50 / scale

        def screen(x, y):
            return p[0] + (x - ax) * scale, p[1] - (y - ay) * scale

        here = os.path.join(work, "paths.oanim")
        go("doc.frame_current = 0\ndoc.auto_key = doc.motion_paths = True\ndoc.path_before = doc.path_after = 60\n"
           "l = L.active\nl.name = 'One'\nops.mesh.select_all()\nops.mesh.delete()\n"
           "l.add_curve([(%r, %r), (%r, %r), (%r, %r)], closed=True, fill=True)\n"
           "for f, x, y in ((0, 0, 0), (20, %r, %r)):\n    doc.frame_current = f\n    l.location_x, l.location_y = x, y\n"
           "doc.frame_current = 0\nops.wm.save_as_mainfile(filepath=%r)"
           % (cx, cy, cx + 20 / scale, cy, cx, cy + 20 / scale, 60 / scale, 40 / scale, here), 0.3)
        # (A press on a locked path picks its key, as anywhere.)
        keyed = "json.dumps([{a: b for a, b in k.items() if a != 'selected'} for k in L['One'].keyframes('position')], default=str)"
        for lock in (False, True):
            for brush, frame, by in (("EDIT", 20, (30, -40)), ("EDIT_TIMING", 10, (18, -12)), ("GRAB", 10, (10, -40)),
                                     ("BLEND_SPEED", 5, (12, -8)), ("G", 20, (30, -30))):
                go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nL.active = L['One']\nL['One'].selected = True\n"
                   "ops.wm.tool_motion_path()\nwm.set_edit_mode('POSE')\nops.anim.motion_path_brush_set(brush=%r)\n"
                   "ops.anim.motion_path_select(none='1')\nops.anim.motion_path_stretch_shape(layer=str(L['One'].id), frame='10', shape='EASE_IN')\n"
                   "L['One'].locked = %r" % (here, "EDIT" if brush == "G" else brush, lock), 0.5)
                at = get("(lambda p: list(p['points'][%d - p['first']])[:2])(wm.motion_paths()[0])" % frame)
                if brush == "G":
                    go("ops.anim.motion_path_select(frame='20', layer=str(L['One'].id))", 0.2)
                was = get(keyed)
                if brush == "G":
                    x, y = screen(*at)
                    mouse(x, y)
                    mouse(x + 1, y)
                    go("wm.key_press_simulate('G')", 0.2)
                    mouse(x + 20, y - 20)
                    mouse(x + by[0], y + by[1])
                    time.sleep(0.2)
                    assert (get(keyed) == was) == lock, ("shown moved on the way", lock)
                    go("wm.key_press_simulate('Return')", 0.2)
                else:
                    drag(screen(*at), by)
                now, said = get(keyed), get("list(wm.banner_report())[3]")
                assert (now == was) == lock, (brush, lock, was, now, said)
                if lock:
                    assert '"One" is locked' in said, (brush, said)
        # G with a key picked on two paths, one of them locked: the open one goes, on the way too, and the locked one stays.
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nl = L['One']\nops.layer.new()\nt = L.active\nt.name = 'Two'\n"
           "t.add_curve([(%r, %r), (%r, %r), (%r, %r)], closed=True, fill=True)\n"
           "for f, x, y in ((0, 0, 0), (20, %r, %r)):\n    doc.frame_current = f\n    t.location_x, t.location_y = x, y\n"
           "doc.frame_current = 0\nl.selected = t.selected = True\ndoc.path_show_all = True\nops.wm.tool_motion_path()\n"
           "wm.set_edit_mode('POSE')\nops.anim.motion_path_brush_set(brush='EDIT')\nops.anim.motion_path_select(none='1')"
           % (here, cx, cy - 60 / scale, cx + 20 / scale, cy - 60 / scale, cx, cy - 40 / scale, 60 / scale, 40 / scale), 0.5)
        go("ops.anim.motion_path_select(frame='20', layer=str(L['One'].id))\n"
           "ops.anim.motion_path_select(frame='20', layer=str(L['Two'].id), extend='1')\nL['One'].locked = True", 0.3)
        both = keyed, keyed.replace("'One'", "'Two'")
        was = [get(k) for k in both]
        x, y = screen(*get("(lambda p: list(p['points'][20 - p['first']])[:2])(wm.motion_paths()[0])"))
        mouse(x, y)
        mouse(x + 1, y)
        go("wm.key_press_simulate('G')", 0.2)
        mouse(x + 20, y - 20)
        mouse(x + 30, y - 30)
        time.sleep(0.2)
        assert [get(k) != w for k, w in zip(both, was)] == [False, True], "on the way"
        go("wm.key_press_simulate('Return')", 0.2)
        assert [get(k) != w for k, w in zip(both, was)] == [False, True], "let go"
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("no GL: the drags skipped")
else:
    in_a_window()
print("the paths of locked layers stay: ok")
