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
