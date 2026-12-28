"""A text's letters picked on the canvas and what is done to them in the Text tab, as only a window shows it (a private
copy): what each change goes to, and one undo step for each.

Run: OpenAnimate --background --python tests/test_text_tab_picked.py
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


def in_a_window():
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_text_tab_picked_")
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
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.035)

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)
            time.sleep(0.1)

        def drag(a, b):
            mouse(*a)
            mouse(*a)
            mouse(*a, ", 0, True")
            for t in (.3, .6, 1):
                mouse(a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, ", None, True")
            mouse(*b, ", 0, False")
            time.sleep(0.12)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.07)
            if held:
                # (Its Ctrl or Shift is held until another event says it is not.)
                go("wm.key_press_simulate('Left Shift')", 0.05)

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.08)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        body = lambda: get("L.active.text_body")
        runs = lambda setting: get("[[r['text'], r[%r]] for r in L.active.text_runs]" % setting)
        fills = lambda: [[t, [round(v, 2) for v in c[:3]]] for t, c in runs("fill")]
        width = lambda: get("L.active.text_box_width")

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        def laid(tabs):
            """A file with a viewport on the left and `tabs` Properties editors side by side on the right."""
            path = os.path.join(work, "laid%d.oanim" % tabs)
            go("ops.wm.read_homefile(confirmed='1')\nops.wm.save_copy(filepath=%r)" % path)
            with zipfile.ZipFile(path) as z:
                files = {n: z.read(n) for n in z.namelist()}
            data = json.loads(files["document.json"])
            right = {"areas": [2]} if tabs == 1 else {"split": "X", "ratio": 0.5, "parts": [{"areas": [2]}, {"areas": [3]}]}
            data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
                {"name": "Layout", "kind": "LAYOUT", "floating": [],
                 "areas": [{"id": 1, "type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 200.0 if tabs == 1 else 100.0}] +
                          [{"id": 2 + i, "type": "PROPERTIES"} for i in range(tabs)],
                 "layout": {"split": "X", "ratio": 0.7 if tabs == 1 else 0.4,
                            "parts": [{"areas": [1], "central": True}, right]}}]}
            files["document.json"] = json.dumps(data).encode()
            with zipfile.ZipFile(path, "w") as z:
                for name, text in files.items():
                    z.writestr(name, text)
            return path

        def pick(x, y):
            """Typing in the text at (x, y), the "ll" of "Hello world" picked."""
            click(x, y)
            for name, held in (("Home", {}), ("Right", {}), ("Right", {}), ("Right", {"shift": True}),
                               ("Right", {"shift": True})):
                key(name, **held)

        def new(path):
            """One text alone, the Edit Text tool on, the Text tab shown."""
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nops.layer.select_none()\n"
               "ops.layer.new_text(text='Hello world', size='0.5', x='-1', y='0.3')" % path, 0.25)
            go("ops.wm.tool_edit_text()\nwm.properties_tab('TEXT')", 0.25)

        one = laid(1)
        text_at, off = (700, 457), (500, 760)
        middle = lambda b: ((b[0] + b[2]) / 2, (b[1] + b[3]) / 2)
        # --- A colour dragged in the picker is one step once the picker closes, and none where Esc puts it back
        for end in ("outside", "Escape"):
            new(one)
            pick(*text_at)
            n = len(steps())
            type_in("LL")
            for _ in range(2):
                key("Left", shift=True)
            click(1354, 389)
            places = get("_oanim.color_picker()")["places"]
            if "track:Red" not in places:
                click(*middle(places["page:HSVRGB"]))
                places = get("_oanim.color_picker()")["places"]
            for name, a, b in (("track:Red", .1, .8), ("track:Green", .1, .5)):
                x0, y0, x1, y1 = places[name]
                drag((x0 + (x1 - x0) * a, (y0 + y1) / 2), (x0 + (x1 - x0) * b, (y0 + y1) / 2))
            shown = fills()
            assert [t for t, c in shown] == ["He", "LL", "o world"] and shown[1][1][0] > .7 and shown[1][1][1] > .4, shown
            click(*off) if end == "outside" else key("Escape")
            time.sleep(0.1)
            if end == "outside":
                assert steps()[n:] == ["Edit Text", "Text Fill Color"] and fills() == shown, (steps()[n:], fills())
                # The letters are still picked: what is typed takes their place.
                type_in("L")
                assert body() == "HeLo world", body()
                key("Escape")
                for _ in range(2):
                    go("ops.ed.undo()")
            else:
                assert steps()[n:] == ["Edit Text"], steps()[n:]
            assert fills() == [["HeLLo world", [0, 0, 0]]], (end, fills())

        # --- What is typed and a side handle's drag after it are a step each; either is taken back alone
        new(one)
        n = len(steps())
        click(*text_at)
        key("Home")
        type_in("i")
        type_in("i")
        drag((947, 457), (747, 457))
        assert body() == "iiHello world" and 1.5 < width() < 2.5, (body(), width())
        assert steps()[n:] == ["Edit Text", "Text Box Width"], steps()[n:]
        go("ops.wm.tool_transform_layer()")
        key("Z", ctrl=True)
        assert body() == "iiHello world" and width() == 0, (body(), width())
        key("Z", ctrl=True)
        assert body() == "Hello world" and len(steps()) == n, (body(), steps()[n:])

        # --- A value typed in the Text tab and left by a click on the canvas goes to the letters picked, not all of them
        for field, at, ends in (("size", (1460, 263), (off, text_at)), ("fill", (1460, 389), (off,))):
            for end in ends:
                new(one)
                pick(*text_at)
                n = len(steps())
                click(*at)
                if field == "size":
                    click(*at)
                key("A", ctrl=True)
                type_in("0.8" if field == "size" else "#336699")
                click(*end)
                got = [[t, round(v, 2)] for t, v in runs("size")] if field == "size" else fills()
                a, b = (0.5, 0.8) if field == "size" else ([0, 0, 0], [.2, .4, .6])
                assert got == [["He", a], ["ll", b], ["o world", a]], (field, end, got)
                assert steps()[n:] == ["Text Size" if field == "size" else "Text Fill Color"], (field, end, steps()[n:])
                if end == text_at:
                    # Typing goes on where it was clicked, and Ctrl Z there steps back through the style.
                    type_in("x")
                    assert body().count("x") == 1, body()
                    key("Z", ctrl=True)
                    assert body() == "Hello world" and len(runs(field)) == 3, runs(field)
                    key("Z", ctrl=True)
                    assert len(runs(field)) == 1, runs(field)

        # --- Letters of two looks, one of their values dragged for them all: each its own back with Esc or a right click, no step made,
        # and with only Alpha changed each keeps its colour
        looks = lambda: get("[[r['text'], round(r['size'], 4), [round(v, 4) for v in r['fill']], round(r['line_width'], 5)] "
                            "for r in L.active.text_runs]")

        def held(a, by, end):
            for more in ("", "", ", 0, True"):
                mouse(*a, more)
            for t in range(1, 6):
                mouse(a[0] + by * t / 5, a[1], ", None, True")
            during = looks()
            if end == "Escape":
                key("Escape")
            elif end == "right":
                mouse(a[0] + by, a[1], ", 1, True")
                mouse(a[0] + by, a[1], ", 1, False")
            mouse(a[0] + by, a[1], ", 0, False")
            time.sleep(0.15)
            return during

        def two_looks():
            new(one)
            pick(*text_at)
            for at, text in (((1460, 263), "0.8"), ((1460, 389), "#336699")):
                click(*at)
                if text == "0.8":
                    click(*at)
                key("A", ctrl=True)
                type_in(text)
                key("Return")
            key("Escape")
            go("ops.wm.tool_edit_text()\nwm.properties_tab('TEXT')", 0.25)
            was = looks()
            assert [r[0] for r in was] == ["He", "ll", "o world"] and was[1][1] == 0.8 and was[1][2] == [.2, .4, .6, 1], was
            return was, steps()

        for end in ("Escape", "right", ""):
            was, n = two_looks()
            during = held((1460, 263), 40, end)
            assert len(during) == 1 or len({r[1] for r in during}) == 1, during
            assert during[0][1] > was[0][1] + .01, (was, during)
            assert (looks(), steps()) == ((was, n) if end else (during, n + ["Text Size"])), (end, was, looks(), steps())
        for end in ("Escape", "outside"):
            was, n = two_looks()
            click(1354, 389)
            box = get("_oanim.color_picker()")["places"]["track:Alpha"]
            during = held((box[0] + (box[2] - box[0]) * .9, (box[1] + box[3]) / 2), -(box[2] - box[0]) * .5, "")
            assert [r[2][:3] for r in during] == [r[2][:3] for r in was] and len({r[2][3] for r in during}) == 1, (was, during)
            assert during[0][2][3] < .7, during
            key("Escape") if end == "Escape" else click(*off)
            time.sleep(0.1)
            assert (looks(), steps()) == ((was, n) if end == "Escape" else (during, n + ["Text Fill Color"])), (end, was, looks(), steps())

        # --- The colour the first letters have already, given to them all: every letter takes it, in a step; its Alpha dragged
        # away and back is no colour given, and the letters keep theirs
        was, n = two_looks()
        click(1460, 389)
        click(1460, 389)
        key("A", ctrl=True)
        for letter in "#%02X%02X%02X%02X" % tuple(round(v * 255) for v in was[0][2]):
            type_in(letter)
        key("Return")
        time.sleep(0.1)
        now = looks()
        assert all(r[2] == was[0][2] for r in now) and [r[1] for r in now] == [.5, .8, .5], (was, now)
        assert steps() == n + ["Text Fill Color"], steps()
        was, n = two_looks()
        click(1354, 389)
        box = get("_oanim.color_picker()")["places"]["track:Alpha"]
        x, y = box[2] - 1, (box[1] + box[3]) / 2
        mouse(x, y)
        mouse(x, y, ", 0, True")
        for at in (x - 40, x - 60, x - 30, x + 20):
            mouse(at, y, ", None, True")
        mouse(x + 20, y, ", 0, False")
        time.sleep(0.1)
        assert looks() == was, (was, looks())
        key("Escape")

        # --- A value typed, Tab, and the next one typed: both stay
        new(one)
        n = len(steps())
        click(1460, 263)
        click(1460, 263)
        for text, last in (("0.8", "Tab"), ("#22AA33", "Tab"), ("#FF0000", "Return")):
            key("A", ctrl=True)
            type_in(text)
            key(last)
            time.sleep(0.1)
        got = get("[[r['text'], round(r['size'], 3), [round(v * 255) for v in r['fill']], [round(v * 255) for v in r['line']]] "
                  "for r in L.active.text_runs]")
        assert got == [["Hello world", 0.8, [34, 170, 51, 255], [255, 0, 0, 255]]], got
        assert steps()[n:] == ["Text Size", "Text Fill Color", "Text Line Color"], steps()[n:]

        # --- The alpha alone typed after a colour that isn't whole 255ths: each look keeps its colour
        new(one)
        go("r = L.active.text_runs[0]\nL.active.text_runs = [dict(r, text='Hello', fill=(.21, .4, .9, 1)), dict(r, text=' world')]", .3)
        click(1460, 389)
        key("A", ctrl=True)
        type_in("#3666E680")
        key("Return")
        got = looks()
        assert [[t, c[:3], round(c[3] * 255)] for t, _, c, _ in got] == [["Hello", [.21, .4, .9], 128], [" world", [0, 0, 0], 128]], got

        # --- A shared material's colour dragged there: Esc and the colour it opened with give the material its own back
        for end in ("Escape", "original"):
            new(one)
            go("t = L.active.id\nops.layer.new()\nL.active.add_curve([(2, 2), (3, 2), (3, 3)], closed=True, fill=True)\n"
               "ops.mesh.select_all()\nL.active.set_shape_style(0, fill=(.9, .9, .1, 1))\nops.material.new(name='Skin')\n"
               "L.active = next(l for l in L.all() if l.id == t)\nfor l in L.all(): l.selected = l.id == t\n"
               "L.active.text_runs = [dict(r, material='Skin') for r in L.active.text_runs]\n"
               "ops.wm.tool_edit_text()\nwm.properties_tab('TEXT')", .3)
            shared = lambda: get("[[round(v, 4) for r in L.active.text_runs for v in r['fill']], "
                                 "[round(v, 4) for l in L.all() if l.type == 'VECTOR' and l.shape_count "
                                 "for v in l.shape_style(0)['fill']]]")
            was = shared()
            assert was == [[.9, .9, .1, 1]] * 2, was
            click(1354, 389)
            places = get("_oanim.color_picker()")["places"]
            if "track:Red" not in places:
                click(*middle(places["page:HSVRGB"]))
                places = get("_oanim.color_picker()")["places"]
            x0, y0, x1, y1 = places["track:Red"]
            drag((x0 + (x1 - x0) * .9, (y0 + y1) / 2), (x0 + (x1 - x0) * .2, (y0 + y1) / 2))
            assert shared()[1][0] < .3, shared()
            if end == "Escape":
                key("Escape")
            else:
                click(*middle(places["original"]))
                click(*off)
            time.sleep(0.1)
            assert shared() == was, (end, was, shared())

        # --- With two Text tabs open, either one's style goes to the letters picked and either one's words are one step
        two = laid(2)
        new(two)
        click(1136, 203)
        n = len(steps())
        for x in (865, 1345):
            pick(300, 455)
            click(x, 238)
            assert runs("italic") == [["He", False], ["ll", True], ["o world", False]], (x, runs("italic"))
            key("Escape")
            go("ops.ed.undo()\nops.wm.tool_edit_text()")
        for x in (980, 1460):
            click(x, 115)
            key("End", ctrl=True)
            for letter in "abc":
                type_in(letter)
                time.sleep(0.05)
            click(300, 760)
            assert body() == "Hello worldabc" and steps()[n:] == ["Edit Text"], (x, body(), steps()[n:])
            go("ops.ed.undo()", 0.2)

        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("text tab picked: no GL, skipped")
else:
    in_a_window()
print("text tab picked: ok")
