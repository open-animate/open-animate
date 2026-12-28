"""Text typed and styled on the canvas and in the Text tab, as only a window shows it (a private copy): what is typed is one
step, a side handle is let go of, a style goes to the letters picked, and an emoji is itself.

Run: OpenAnimate --background --python tests/test_text_typed.py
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
    work = tempfile.mkdtemp(prefix="oanim_text_typed_")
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
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more), 0.05)

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)
            time.sleep(0.12)

        def key(name, **held):
            go("wm.key_press_simulate(%r%s)" % (name, "".join(", %s=True" % k for k in held)), 0.12)
            if held:
                # (Its Ctrl or Shift is held until another event says it is not.)
                go("wm.key_press_simulate('Left Shift')", 0.05)

        def type_in(text):
            go("wm.text_simulate(%r)" % text, 0.12)

        def steps():
            names, at = get("list(wm.undo_history())")
            return names[:at + 1]

        body = lambda: get("L.active.text_body")
        runs = lambda setting: get("[[r['text'], r[%r]] for r in L.active.text_runs]" % setting)

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)

        # The viewport on the left, Properties on the right.
        path = os.path.join(work, "laid.oanim")
        go("ops.wm.read_homefile(confirmed='1')\nops.wm.save_copy(filepath=%r)" % path)
        with zipfile.ZipFile(path) as z:
            files = {n: z.read(n) for n in z.namelist()}
        data = json.loads(files["document.json"])
        data["document"]["workspaces"] = {"active": 0, "viewport": 1, "list": [
            {"name": "Layout", "kind": "LAYOUT", "floating": [],
             "areas": [{"id": 1, "type": "VIEWPORT", "center": [0.0, 0.0], "zoom": 200.0}, {"id": 2, "type": "PROPERTIES"}],
             "layout": {"split": "X", "ratio": 0.7, "parts": [{"areas": [1], "central": True}, {"areas": [2]}]}}]}
        files["document.json"] = json.dumps(data).encode()
        with zipfile.ZipFile(path, "w") as z:
            for name, text in files.items():
                z.writestr(name, text)

        def new(words="Hello world"):
            """The text `words` alone, the Edit Text tool on, the Text tab shown."""
            go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nops.layer.select_none()\n"
               "ops.layer.new_text(text=%r, size='0.5', x='-1', y='0.3')" % (path, words), 0.25)
            go("ops.wm.tool_edit_text()\nwm.properties_tab('TEXT')", 0.25)

        new()
        # --- What is typed on the canvas is one step, made as typing ends
        type_at, handle = (700, 457), (896, 457)
        n = len(steps())
        click(*type_at)
        for letter in "abcd":
            type_in(letter)
        typed = body()
        assert len(typed) == len("Hello world") + 4 and len(steps()) == n, (typed, steps()[n:])
        assert get("_oanim.file_state()[1]"), "nothing unsaved while it is typed"
        key("Escape")
        assert steps()[n:] == ["Edit Text"] and body() == typed, (steps()[n:], body())
        key("Z", ctrl=True)
        assert body() == "Hello world", body()
        # Typed and taken back while typing: nothing to undo.
        new()
        n = len(steps())
        click(*type_at)
        type_in("a")
        type_in("b")
        for _ in range(3):
            key("Z", ctrl=True)
        key("Escape")
        assert body() == "Hello world" and len(steps()) == n, (body(), steps()[n:])
        go("ops.wm.tool_edit_text()")
        # What is taken back leaves the caret where it was, and comes again with Ctrl Shift Z.
        new()
        click(*type_at)
        for letter in "abc":
            type_in(letter)
        at = body().index("abc")
        for _ in range(3):
            key("Z", ctrl=True)
        type_in("Z")
        assert body() == "Hello world"[:at] + "Z" + "Hello world"[at:], body()
        key("Z", ctrl=True)
        type_in("d")
        type_in("e")
        key("Z", ctrl=True)
        key("Z", ctrl=True, shift=True)
        type_in("f")
        assert body() == "Hello world"[:at] + "def" + "Hello world"[at:], body()
        key("Z", ctrl=True, shift=True)
        assert body() == "Hello world"[:at] + "def" + "Hello world"[at:], body()
        key("Escape")
        new()
        n = len(steps())
        # Saved while typed: nothing is unsaved after.
        mine, other = os.path.join(work, "mine.oanim"), os.path.join(work, "other.oanim")
        go("ops.wm.save_as_mainfile(filepath=%r)" % mine, 0.3)
        shutil.copy(mine, other)
        click(*type_at)
        type_in("c")
        key("S", ctrl=True)
        time.sleep(0.2)
        key("Escape")
        assert steps()[n:] == ["Edit Text"] and get("_oanim.file_state()[1]") is False, (steps()[n:], get("_oanim.file_state()"))
        go("ops.wm.tool_edit_text()")
        # Another file dropped on the window while it is typed: asked about first.
        click(*type_at)
        type_in("d")
        typed = body()
        go("wm.drop_simulate(%r, 500, 400)" % other, 0.5)
        assert get("list(_oanim.file_state())") == [mine, True] and body() == typed, get("list(_oanim.file_state())")
        key("Escape")

        # --- A side handle's drag is put back by Esc and a right click, and a click on one changes nothing
        place = lambda: get("[L.active.text_box_width, L.active.location_x, L.active.location_y, L.active.point_count]")
        for end in ("Escape", "right", "click", ""):
            new()
            n, was = len(steps()), place()
            mouse(*handle)
            mouse(*handle)
            mouse(*handle, ", 0, True")
            for x in () if end == "click" else (850, 780, 700):
                mouse(x, 457, ", None, True")
            if end == "Escape":
                key("Escape")
            elif end == "right":
                mouse(700, 457, ", 1, True")
                mouse(700, 457, ", 1, False")
            mouse(handle[0] if end == "click" else 700, 457, ", 0, False")
            time.sleep(0.15)
            if end:
                assert place() == was and len(steps()) == n, (end, was, place(), steps()[n:])
            else:
                assert 1.6 < place()[0] < 1.8 and steps()[n:] == ["Text Box Width"], (place(), steps()[n:])
        # A live copy's side handles drag nothing: its box is its original's.
        new()
        go("ops.layer.group()\nops.layer.make_reference()\nL.active = list(L.active.children)[0]\nops.wm.tool_edit_text()", 0.25)
        assert get("[l.type for l in L.all()].count('TEXT')") == 2, "a live copy"
        for end, x in (("left", 359), ("right", handle[0])):
            n, was = len(steps()), place()
            mouse(x, 457)
            mouse(x, 457)
            mouse(x, 457, ", 0, True")
            for to in (x + 60, x + 110):
                mouse(to, 457, ", None, True")
            mouse(x + 110, 457, ", 0, False")
            time.sleep(0.15)
            assert place() == was and len(steps()) == n, (end, was, place(), steps()[n:])
        # Letters typed with the mouse resting on one are not lost.
        new()
        click(*type_at)
        mouse(*handle)
        type_in("z")
        key("Escape")
        assert "z" in body(), body()

        # --- A style set in the Text tab with letters picked on the canvas is theirs alone, and they stay picked
        new()
        n = len(steps())
        click(*type_at)
        key("Home")
        for _ in range(5):
            key("Right", shift=True)
        click(1345, 238)
        assert runs("italic") == [["Hello", True], [" world", False]], runs("italic")
        click(1345, 328)
        assert runs("has_fill") == [["Hello", False], [" world", True]], runs("has_fill")
        click(1393, 328)
        assert runs("has_outline") == [["Hello", True], [" world", False]], runs("has_outline")
        click(1460, 214)
        menu = get("_oanim.menu_open()")
        click(menu[0] + 40, menu[3] - 40)
        assert [t for t, w in runs("weight")] == ["Hello", " world"], runs("weight")
        assert steps()[n:] == ["Text Italic", "Text Fill", "Text Outline", "Text Weight"], steps()[n:]
        # What is typed takes the picked letters' place, and Ctrl Z there steps back through it and the last style.
        type_in("Jolly")
        assert body() == "Jolly world" and runs("italic")[0] == ["Jolly", True], runs("italic")
        key("Z", ctrl=True)
        assert body() == "Hello world" and len(set(w for t, w in runs("weight"))) == 2, runs("weight")
        key("Z", ctrl=True)
        assert len(set(w for t, w in runs("weight"))) == 1 and len(runs("italic")) == 2, runs("weight")
        # A click elsewhere ends it as it is pressed: what was typed is a step of its own, before what the click does.
        n = len(steps())
        type_in("!")
        click(1376, 724)
        time.sleep(0.2)
        assert get("L.active.type") == "VECTOR" and steps()[-2:] == ["Edit Text", "Convert to Vectors"], steps()[n:]

        # --- An emoji typed or pasted is itself, on the canvas and in the Text tab's box
        grin = "\U0001F600"
        new("Hello")
        click(450, 457)
        key("End")
        type_in(grin)
        assert body() == "Hello" + grin, ascii(body())
        key("A", ctrl=True)
        key("C", ctrl=True)
        key("End")
        key("V", ctrl=True)
        assert body() == ("Hello" + grin) * 2, ascii(body())
        key("Escape")
        click(1460, 115)
        key("End", ctrl=True)
        type_in(grin + "c")
        assert body() == ("Hello" + grin) * 2 + grin + "c", ascii(body())
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("text typed: no GL, skipped")
else:
    in_a_window()
print("text typed: ok")
