"""A trackpad's gestures: two fingers move the viewport and the timeline with them, as far as they go (they
don't zoom, as a wheel does); Ctrl and two fingers, or a pinch, zoom at the mouse; a double tap is Local View; a panel
scrolls as far as the fingers go. A mouse's wheel does what it did.

The gestures need frames drawn between them: run in a window (where there is GL), this starts a private copy of the same
build and drives it over remote control.

Run with:  OpenAnimate --background --python tests/test_trackpad.py
"""

import _oanim


def near(a, b, by=1e-3):
    return abs(a - b) <= by


# --- The viewport's zoom: a pinch, and a Ctrl scroll whichever way the system scrolls
view = _oanim.trackpad_view_zoom
assert view() == 1.0
assert near(view(pinch=0.12), 1.05) and near(view(pinch=-0.12), 0.95), (view(pinch=0.12), view(pinch=-0.12))
assert near(view(y=15), 1.1) and near(view(y=-15), 0.9) and near(view(x=15), 0.9), (view(y=15), view(x=15))
assert near(view(y=15, invert=True), 0.9) and near(view(pinch=0.12, invert=True), 1.05)  # Invert Wheel Zoom: not a pinch
assert near(view(pinch=0.12, speed=2), 1.1)
assert view(pinch=-50) == view(y=-5000) > 0  # never turned inside out

# --- A timeline's and a graph's: each way apart, by the way the fingers go
span = _oanim.trackpad_span_zoom
assert near(span(pinch=0.08)[0], 0.9) and near(span(pinch=0.08)[1], 0.9), span(pinch=0.08)
assert near(span(x=5)[0], 0.9) and span(x=5)[1] == 1.0, span(x=5)
assert near(span(y=-5)[1], 0.9) and span(y=-5)[0] == 1.0, span(y=-5)
assert near(span(x=-5, natural=False)[0], 0.9) and near(span(y=5, natural=False)[1], 0.9)
assert near(span(x=5, invert=True)[0], 1.1) and near(span(pinch=0.08, invert=True)[0], 0.9)
assert span(pinch=90)[0] > 0

# --- The timeline: frames 0 to 100 across 500 units
frames = _oanim.timeline_trackpad
moved = frames(0, 100, 0.25, 500, x=50)
assert near(moved[0], -10) and near(moved[1], 90), moved  # what was under the fingers stays under them
assert frames(0, 100, 0.25, 500, y=50) == (0, 100)  # up and down is the rows'
zoomed = frames(0, 100, 0.25, 500, pinch=0.08)
assert near(zoomed[0], 2.5) and near(zoomed[1], 92.5), zoomed  # frame 25, under the mouse, stays there
assert frames(0, 100, 0.25, 500, x=5, ctrl=True) == zoomed
closest = frames(0, 12, 0.5, 500, pinch=5)
assert near(closest[1] - closest[0], 10), closest  # no closer than 10 frames

# --- Proportional editing's reach: fingers up for more
assert near(_oanim.trackpad_reach(0, -10), 1.1) and near(_oanim.trackpad_reach(0, 10), 0.9)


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
    work = tempfile.mkdtemp(prefix="oanim_trackpad_")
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
            out = oa_remote.run(session, "import oanim, _oanim\nwm, ops = oanim.wm, oanim.ops\n" + code)
            time.sleep(wait)
            return out.strip()

        def get(expression):
            return json.loads(go("import json\nprint(json.dumps(%s))" % expression, 0.0))

        def gesture(at, **what):
            go("wm.mouse_simulate(%f, %f)" % at)  # (what is under the pointer is known from the frame before)
            go("wm.mouse_simulate(%f, %f, None, True, **%r)" % (at[0], at[1], what), 0.2)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_cursor()", 0.5)

        def shown():
            """Where two places of the window are in the drawing, by clicks of the Cursor tool: (x, y, units a pixel)."""
            got = []
            for at in ((500, 250), (800, 450)):
                go("wm.mouse_simulate(%f, %f)" % at, 0.05)
                go("wm.mouse_simulate(%f, %f, 0, True)" % at, 0.05)
                go("wm.mouse_simulate(%f, %f, 0, False)" % at, 0.05)
                got.append(get("wm.cursor()"))
            (x0, y0), (x1, y1) = got
            return x0, y0, (x1 - x0) / 300.0

        # --- On a Mac the scroll rolls on after the fingers lift: the system sends that only to an app that takes it
        if sys.platform == "darwin":
            assert go('''
import ctypes as C
o = C.CDLL("/usr/lib/libobjc.dylib")
o.objc_getClass.restype = o.sel_registerName.restype = C.c_void_p
def send(to, name, *args, types=(), result=C.c_void_p):
    call = C.CFUNCTYPE(result, C.c_void_p, C.c_void_p, *types)(C.cast(o.objc_msgSend, C.c_void_p).value)
    return call(to, o.sel_registerName(name), *args)
key = send(o.objc_getClass(b"NSString"), b"stringWithUTF8String:", b"AppleMomentumScrollSupported", types=(C.c_char_p,))
defaults = send(o.objc_getClass(b"NSUserDefaults"), b"standardUserDefaults")
print(send(defaults, b"boolForKey:", key, types=(C.c_void_p,), result=C.c_bool))
''') == "True", "no momentum"

        # --- The viewport
        x, y, unit = shown()
        gesture((500, 250), scroll=(60, 30))
        x1, y1, unit1 = shown()
        assert near(unit1, unit, unit * 0.01), ("two fingers don't zoom", unit, unit1)
        assert near(x - x1, 60 * unit, unit * 2) and near(y1 - y, 30 * unit, unit * 2), ("the view moves with them",
                                                                                         (x - x1) / unit, (y1 - y) / unit)
        gesture((500, 250), pinch=0.24)
        x2, y2, unit2 = shown()
        assert near(unit1 / unit2, 1.1, 0.01), ("a pinch zooms", unit1 / unit2)
        assert near(x2, x1, unit * 2) and near(y2, y1, unit * 2), ("at the mouse", (x2 - x1) / unit, (y2 - y1) / unit)
        gesture((500, 250), scroll=(0, 15), ctrl=True)
        go("wm.mouse_simulate(500, 250)")  # Ctrl let go of
        unit3 = shown()[2]
        assert near(unit2 / unit3, 1.1, 0.01), ("so does a Ctrl scroll", unit2 / unit3)
        gesture((500, 250), wheel=1)
        assert near(unit3 / shown()[2], 1.15, 0.01), "a wheel's notch as ever"

        # --- A double tap: Local View and back
        assert get("_oanim.local_view()") == []
        gesture((500, 250), double_tap=True)
        assert len(get("_oanim.local_view()")) == 1, get("_oanim.local_view()")
        gesture((500, 250), double_tap=True)
        assert get("_oanim.local_view()") == []

        # --- The timeline
        place = lambda: get("_oanim.timeline_places()")[0]
        x0, y0, x1, y1, first, a_unit = place()
        at = ((x0 + x1) / 2, (y0 + y1) / 2)
        gesture(at, scroll=(40, 0))
        now = place()
        assert near(now[4], first - 40 * a_unit, a_unit) and near(now[5], a_unit, a_unit * 1e-3), ("moved", first, now)
        gesture(at, scroll=(0, 40))
        assert place()[4:] == now[4:], "up and down leaves its frames"
        gesture(at, pinch=0.16)
        zoomed = place()
        assert near(zoomed[5], a_unit * 0.8, a_unit * 0.01), ("zoomed", a_unit, zoomed)
        gesture(at, wheel=1)
        assert near(place()[5], zoomed[5] * 0.85, a_unit * 0.01), "a wheel's notch as ever"

        # --- A panel: as far as the fingers go, and no further than it goes
        panels = {p[0]: p for p in get("_oanim.scrolling_panels()")}
        assert panels, "no panel here scrolls"
        name, px0, py0, px1, py1, scrolled, most = max(panels.values(), key=lambda p: p[6])
        by = min(25, int(most))
        gesture(((px0 + px1) / 2, (py0 + py1) / 2), scroll=(0, -by))
        after = {p[0]: p for p in get("_oanim.scrolling_panels()")}[name][5]
        assert near(after, min(scrolled + by, most), 1.01), (name, scrolled, after, by, most)

        # --- The timeline's rows scrolled to their end: the last one stops above the scroll bar, not under it
        go("""for i in range(16):
    ops.layer.new()
for l in oanim.data.layers.all():
    l.selected = True""", 0.4)
        x0, y0, x1, y1 = place()[:4]
        bottom, bar = get("_oanim.timeline_last_row()")
        assert bottom > y1 + 60, ("more rows than fit", bottom, y1)
        for _ in range(12):
            gesture((x0 - 60, (y0 + y1) / 2), wheel=-4)
        bottom, bar = get("_oanim.timeline_last_row()")
        assert bar < y1 and bar - 4 <= bottom <= bar - 1, ("the last row under the scroll bar", bottom, bar, y1)
        if os.environ.get("OANIM_PICTURES"):
            with open(os.path.join(os.environ["OANIM_PICTURES"], "timeline_end.png"), "wb") as f:
                f.write(base64.b64decode(oa_remote.call(session, "screenshot", max_size=2560)["result"]["png"]))
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("trackpad: no GL, the gestures in a window skipped")
else:
    in_a_window()
print("trackpad: ok")
