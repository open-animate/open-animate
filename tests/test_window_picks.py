"""What a press names is what is changed (a private copy): the picked layers of the Layers list all stay picked when one of them is
pressed, dragged or right-clicked, and the menu's command takes them all; the timeline's rows and the shelf's Show in Layers Editor
pick too; and the Media tab goes on with the clip a drag began on.
Run: OpenAnimate --background --python tests/test_window_picks.py
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile

import _oanim

media = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "media")


def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_window_picks_")
    session = os.path.join(work, "private.json")
    start = os.path.join(work, "start.py")
    with open(start, "w") as f:
        f.write("import json, os, _oanim\nport = _oanim.remote_start(0)\n"
                "json.dump({'pid': os.getpid(), 'port': port, 'token': _oanim.remote_token()}, open(%r, 'w'))\n"
                % session)
    env = oa_remote.private_env(LOCALAPPDATA=os.path.join(work, "appdata"))
    # (Memory given back is written over, so what reads it afterwards shows.)
    env["MALLOC_PERTURB_"] = "165"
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
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.06)

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)
            time.sleep(0.15)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.25)

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.25)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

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

        def saved():
            path = os.path.join(work, "now.oanim")
            go("ops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                return json.loads(z.read("document.json"))

        def find(tree, name):
            """Every value kept under `name`, anywhere in a saved file."""
            if isinstance(tree, dict):
                return [v for k, v in tree.items() if k == name] + [x for v in tree.values() for x in find(v, name)]
            return [x for v in tree for x in find(v, name)] if isinstance(tree, list) else []

        def menu(x, y, down):
            """The menu a right click opens there, its item `down` pixels from the top picked (from the end: negative)."""
            click(x, y, 1)
            time.sleep(0.2)
            box = get("_oanim.menu_open()")
            assert box, "no menu"
            click(box[0] + 40, box[1] + down if down > 0 else box[3] + down)
            time.sleep(0.4)

        four = ("ops.wm.read_homefile(confirmed='1')\nL.active.name = 'A'\nfor n in 'BCD': ops.layer.new(); L.active.name = n\n"
                "for i, n in enumerate('ABCD'):\n    l = [l for l in L.all() if l.name == n][0]\n"
                "    l.add_curve([(i*.3, 0), (i*.3+.2, 0), (i*.3+.2, .3)], closed=True, fill=True)\nops.wm.tool_select()")
        rows = {"D": 92, "C": 113, "B": 133, "A": 154}

        def ctrl_click(x, y):
            for more in ("", ", 0, True", ", 0, False"):
                mouse(x, y, more + ", ctrl=True")
            mouse(x, y)

        def picked():
            return "".join(sorted(get("[l.name for l in L.all() if l.selected or l.id == L.active.id]")))

        def order():
            return "".join(get("[l.name for l in L.all()]"))

        # --- The menu of one of several picked layers is for them all, whichever was picked last; of another, for that one
        for on, now in (("D", "BD"), ("B", "BD"), ("C", "C")):
            go(four, 0.5)
            click(1420, rows["D"])
            ctrl_click(1420, rows["B"])
            assert picked() == "BD", picked()
            if on == "D":
                menu(1420, rows[on], -13)
                assert proc.poll() is None, "closed"
                assert "".join(sorted(order())) == "AC", (on, order())
            else:
                click(1420, rows[on], 1)
                assert get("_oanim.menu_open()") and picked() == now, (on, picked())
                key("Escape")
                key("Escape")

        # (The only layer there is, a group with the others in it, whose rows come after its own.)
        go(four + "\nfor l in L.all(): l.selected = True\nops.layer.group()", 0.5)
        assert get("len([l for l in L.all() if l.parent is None])") == 1, order()
        menu(1420, rows["D"], -13)
        assert proc.poll() is None, "closed"
        assert order() == "", order()

        # --- Dragged by one of them, they all go
        go(four, 0.5)
        was = order()
        click(1420, rows["C"])
        ctrl_click(1420, rows["A"])
        drag((1420, rows["C"]), (0, -28), "")
        assert was in ("DCBA", "ABCD") and order() == {"DCBA": "CADB", "ABCD": "BDAC"}[was], (was, order())

        # --- A press on one of two rows in the timeline keeps both picked
        go(four, 0.5)
        click(1420, rows["C"])
        ctrl_click(1420, rows["D"])
        click(60, 773)
        assert picked() == "CD" and get("L.active.name") == "C", (picked(), get("L.active.name"))

        # --- Show in Layers Editor picks that layer alone
        go(four + "\nfor l in L.all(): l.selected = l.name != 'A'\nL.active = [l for l in L.all() if l.name == 'D'][0]\n"
           "ops.layer.wrap_in_switch()\nfor l in L.all(): l.selected = l.name in 'AB'", 1.0)
        menu(1092, 780, -53)
        assert picked() in ("B", "C", "D"), picked()

        # --- The Media tab's Start dragged past the current frame goes on moving the clip it began with
        go("ops.wm.read_homefile(confirmed='1')\nops.media.add(filepath=%r, frame_start='1')\ndoc.frame_current = 30\n"
           "ops.media.replace_from_frame(filepath=%r)\ndoc.frame_current = 5\nwm.properties_tab('MEDIA')" %
           (os.path.join(media, "still.png"), os.path.join(media, "counting.mp4")), 0.9)

        def clips():
            return {c["id"]: [c["start"], c["length"], c["filepath"][-9:]] for c in get("L.active.media_clips")}
        was = clips()
        for end in ("Escape", ""):
            drag((1526, 585), (90, 0), end)
            now = clips()
            assert {c: v[2] for c, v in now.items() if c in was} == {c: v[2] for c, v in was.items() if c in now}, (was, now)
            if end:
                assert now == was, (was, now)
            else:
                assert now[1][0] > 6 and now[1][1] == was[1][1], (was, now)
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("window picks: no GL, skipped")
else:
    in_a_window()
print("window picks: ok")
