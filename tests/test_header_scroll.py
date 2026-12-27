"""Headers that slide sideways when they don't fit (editors/header_row.*): the wheel over one, a middle-button drag, also
one begun on a button, and a trackpad's two fingers move it, held at its ends, while what is behind it stays; one that
fits leaves the wheel alone; each area keeps its own place, held to the ends when it fits again; what is in it is pressed
and its menus open where it shows; Ctrl and the wheel stay a number field's. The toolbar of a view too short for it slides
up and down.

That needs frames drawn between moves and clicks: run in a window (where there is GL), this starts a private copy of the
same build and drives it over remote control, the interface made bigger until its headers don't fit.

Run with:  OpenAnimate --background --python tests/test_header_scroll.py
"""

import _oanim



def in_a_window():
    import json
    import os
    import shutil
    import subprocess
    import sys
    import tempfile
    import time
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_headers_")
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
            out = oa_remote.run(session, "import oanim, _oanim, json\nwm, ops = oanim.wm, oanim.ops\n" + code)
            time.sleep(wait)
            return out.strip()

        def get(expression):
            return json.loads(go("print(json.dumps(%s))" % expression, 0.0))

        def mouse(x, y, **what):
            go("wm.mouse_simulate(%f, %f, **%r)" % (x, y, what), 0.05)

        def turn(at, times=1, **what):
            """The wheel or two fingers over `at` (what is under the mouse is known from the frame before)."""
            steps = [{}, {}, *[what] * times, {}]
            go("\n".join("wm.mouse_simulate(%f, %f, **%r)" % (*at, step) for step in steps), 0.02 * len(steps) + 0.1)

        def row(name):
            """A header: its middle, how far it is slid, and how far it can be."""
            x0, y0, x1, y1, slid, long = next(v for k, v in get("_oanim.header_rows()").items() if name in k)
            return ((x0 + x1) / 2, (y0 + y1) / 2), slid, max(0.0, long - (x1 - x0)), (x0, y0, x1, y1)

        def near(a, b, by=1.5):
            return abs(a - b) <= by

        def view():
            """What the viewport's canvas and the timeline show."""
            return get("[wm.workspaces()['viewport'], _oanim.timeline_places()[0][4:]]")

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')", 0.5)

        # --- One that fits: the wheel does nothing to it
        for name in ("Viewport###area1/header", "Asset Shelf", "top_bar"):
            at, slid, most, _ = row(name)
            assert most <= 1 and slid == 0, (name, slid, most)
            turn(at, wheel=-1)
            assert row(name)[1] == 0, name

        # (The tool settings' last button, Options, at the view's right.)
        def options():
            at, _, _, box = row("area1/tool_settings")
            button = (box[2] - 0.7 * (box[3] - box[1]), at[1])
            for press in ({}, dict(button=0, down=True), dict(button=0, down=False)):
                mouse(*button)
                mouse(*button, **press)
            time.sleep(0.2)
            menu = get("_oanim.menu_open()")
            go("wm.event_simulate('ESC')", 0.2)
            away = (box[0] + 300, box[3] + 250)
            for press in ({}, dict(button=0, down=True), dict(button=0, down=False)):
                mouse(*away)
                mouse(*away, **press)
            time.sleep(0.2)
            return menu and (menu[3] - menu[1]) / (menu[2] - menu[0])
        look = options()
        assert look, "a menu opens there"
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.tool_draw(mode='FREEHAND')", 0.5)

        # --- Too narrow for its buttons: the wheel slides it on and back, held at both ends
        go("for i in range(6): ops.wm.ui_scale_increase()", 0.6)
        was = view()
        for name in ("Timeline", "Asset Shelf", "Properties"):
            at, slid, most, _ = row(name)
            assert most > 20 and slid == 0, ("doesn't fit now", name, slid, most)
            turn(at, wheel=-1)
            one = row(name)[1]
            assert 20 < one <= most + 1.5, ("down the wheel, on along it", name, one, most)
            turn(at, 30 if name == "Timeline" else 5, wheel=-1)
            assert near(row(name)[1], most), ("held at its end", name, row(name), most)
            turn(at, 30 if name == "Timeline" else 5, wheel=1)
            assert row(name)[1] == 0, ("and its start", name, row(name))
        assert view() == was, ("the timeline under its header stayed", was, view())

        # --- Two fingers: as far as they go; Ctrl and the wheel aren't the header's
        at, _, most, box = row("Timeline")
        turn(at, scroll=(-50, 0))
        assert near(row("Timeline")[1], 50), row("Timeline")
        turn(at, scroll=(20, 0))
        assert near(row("Timeline")[1], 30), row("Timeline")
        turn(at, wheel=-1, ctrl=True)
        assert near(row("Timeline")[1], 30), row("Timeline")
        assert view() == was, (was, view())

        # --- A middle drag, begun on a button: it slides and presses nothing
        go("wm.mouse_simulate(700, 500)")
        turn(at, 3, wheel=1)
        menu = (box[0] + 300 * (box[3] - box[1]) / 42.0, at[1])  # on its menus
        for step in (0, 1):
            mouse(*menu)
        mouse(*menu, button=2, down=True)
        for x in (10, 40, 90):
            mouse(menu[0] - x, menu[1])
        # (It goes on where the mouse leaves the header.)
        mouse(menu[0] - 120, menu[1] - 200)
        mouse(menu[0] - 120, menu[1] - 200, button=2, down=False)
        assert near(row("Timeline")[1], 120), row("Timeline")
        assert view() == was, ("neither the view nor the timeline moved", was, view())
        mouse(menu[0], menu[1] - 200)
        assert near(row("Timeline")[1], 120), "let go of, it stays"
        assert not get("_oanim.menu_open()"), "nothing was pressed"

        # --- What was out of reach is pressed where it shows, and its menu opens there
        at, _, most, box = row("Asset Shelf")
        turn(at, 4, wheel=-1)
        button = (box[2] - 20 * (box[3] - box[1]) / 42.0 * 1.5, at[1])
        mouse(*button)
        mouse(*button)
        mouse(*button, button=0, down=True)
        mouse(*button, button=0, down=False)
        time.sleep(0.2)
        menu = get("_oanim.menu_open()")
        assert menu, "the settings button at its end"
        assert menu[0] - 30 < button[0] < menu[2] + 30 and min(abs(menu[1] - box[3]), abs(menu[3] - box[1])) < 30, \
            ("its menu by its button", menu, button)
        before = row("Asset Shelf")[1]
        turn(at, wheel=1)
        assert row("Asset Shelf")[1] == before, "with a menu open the wheel isn't the header's"
        go("wm.event_simulate('ESC')", 0.3)

        # --- The tool settings of a narrow view are one row with the shared ones at its end; the view stays
        grip = row("Viewport###area1/header")[3]
        grip = (grip[0] + 20, (grip[1] + grip[3]) / 2)
        for button in (dict(button=1, down=True), dict(button=1, down=False)):
            mouse(*grip)
            mouse(*grip, **button)
        time.sleep(0.2)
        menu = get("_oanim.menu_open()")
        split = (menu[0] + 60, menu[1] + 75)  # Vertical Split, under the menu's name
        for button in ({}, dict(button=0, down=True), dict(button=0, down=False)):
            mouse(*split)
            mouse(*split, **button)
        time.sleep(0.5)
        views = [k for k in get("_oanim.header_rows()") if k.startswith("Viewport") and k.endswith("tool_settings")]
        assert len(views) == 2, views
        was = view()
        other = next(k for k in views if "area1/" not in k)
        at, _, most, box = row("area1/tool_settings")
        assert most > 20, ("doesn't fit now", most)
        turn(at, 12, wheel=-1)
        assert near(row("area1/tool_settings")[1], most), (row("area1/tool_settings"), most)
        assert view() == was, ("the view under it stayed", was, view())
        # (Nor over the bare edge above its buttons.)
        turn((at[0], row("area1/tool_settings")[3][1] + 2), 2, wheel=1)
        assert row("area1/tool_settings")[1] < most - 20 and view() == was, ("the view under its edge", was, view())
        turn(at, 12, wheel=-1)
        assert row(other)[1] == 0 and row(other)[2] > 20, ("the other view's keeps its own place", row(other))
        found = options()
        assert found and abs(found - look) < 0.03, ("the shared ones follow the tool's own, the last at the end", found, look)
        # Another tool with less in its row: held to its end.
        go("ops.wm.tool_cursor()", 0.3)
        assert row("area1/tool_settings")[1:3] == (0, 0), row("area1/tool_settings")

        # --- The toolbar where the strip along the narrow view's bottom would lie over it: up and down
        go("ops.wm.tool_draw(mode='FREEHAND')", 0.3)
        at, slid, _, box = row("area1/toolbar")
        tall = get("_oanim.header_rows()")["Viewport###area1/toolbar"][5]
        assert slid == 0 and tall > box[3] - box[1] + 20, (slid, tall, box)
        turn(at, 10, wheel=-1)
        assert near(row("area1/toolbar")[1], tall - (box[3] - box[1])), (row("area1/toolbar"), tall)
        assert view() == was, "the view beside it stayed"
        # A press between its groups of buttons isn't the canvas's: dragged off to the side, it draws no line (nor does
        # one on a button, let go of off it).
        steps, middle = get("len(wm.undo_frames())"), (box[0] + box[2]) / 2
        go("""for y in range(%d, %d, 5):
    wm.mouse_simulate(%f, y)
    wm.mouse_simulate(%f, y, button=0, down=True)
    wm.mouse_simulate(%f, y)
    wm.mouse_simulate(%f, y)
    wm.mouse_simulate(%f, y, button=0, down=False)""" % (box[1] + 3, box[3] - 3, middle, middle, box[2] + 30,
                                                          box[2] + 60, box[2] + 60), 3.0)
        assert get("len(wm.undo_frames())") == steps, "a line drawn from between the tools"
        turn(at, 10, wheel=1)
        assert row("area1/toolbar")[1] == 0

        # --- Room again: back to its start
        go("ops.wm.ui_scale_reset()", 0.8)
        for name in ("Asset Shelf", "Viewport###area1/header"):
            assert row(name)[1] == 0, (name, row(name))
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("header scroll: no GL, the headers in a window skipped")
else:
    in_a_window()
print("header scroll: ok")
