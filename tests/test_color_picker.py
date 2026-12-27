"""The colour picker behind every swatch: its colour held as HSV, RGB and Lab at once, its hex and the last colours
picked; in a window, its pages, sliders, numbers and hex, Esc putting the colour back, a click outside keeping it with
the last colours, and going back to the one it opened with.

Run with:  OpenAnimate --background --python tests/test_color_picker.py
"""

import _oanim


def near(a, b, off=1e-6):
    return abs(a - b) <= off


pick = _oanim.color_pick
RED, GREY = (1, 0, 0, 1), (.5, .5, .5, 1)

# --- One colour, three ways
red = pick(RED)
assert red["hex"] == "#FF0000" and list(red["hsv"]) == [0, 1, 1]
assert [round(red["numbers"][c]) for c in ("L", "a", "b")] == [54, 81, 70], red["numbers"]
white = pick((1, 1, 1, 1))["numbers"]
assert near(white["L"], 100, 1e-3) and near(white["a"], 0, 1e-2) and near(white["b"], 0, 1e-2), white
for at in ((.2, .4, .6, 1), (.9, .1, .3, .5), (0, 0, 0, 1), (.01, .7, .02, 1)):
    n = pick(at)["numbers"]
    for way in (("L", "a", "b"), ("Hue", "Saturation", "Value"), ("Red", "Green", "Blue")):
        back = pick(GREY, [("n:" + c, n[c]) for c in way])["rgb"]
        assert all(near(back[i], at[i], 1e-3) for i in range(3)), (at, way, back)

# --- Nothing is lost at a slider's end
c = pick((.2, .4, .6, 1))
assert near(pick((.2, .4, .6, 1), [("Saturation", 0)])["hsv"][0], c["hsv"][0]), "a grey keeps its hue"
assert near(pick((.2, .4, .6, 1), [("Value", 0), ("Value", .6)])["hsv"][1], c["hsv"][1]), "black keeps its saturation"
assert pick(RED, [("Hue", 1)])["hsv"][0] == 1, "the hue bar's far end stays there"
far = pick(GREY, [("n:a", 120), ("n:b", -120)])
assert near(far["numbers"]["a"], 120) and near(far["numbers"]["b"], -120), "past what a screen shows, as set"
assert all(0 <= v <= 1 for v in far["rgb"])
assert pick(RED, [("n:Red", 999), ("n:Green", -4)])["hex"] == "#FF0000"

# --- Hex: the alpha only where there is some
assert pick((1, 0, 0, .5))["hex"] == "#FF000080"
assert pick(GREY, [("hex", "#0f0")])["hex"] == "#00FF00" and pick(GREY, [("hex", "12345678")])["hex"] == "#12345678"
assert pick((1, 0, 0, .5), [("hex", "00FF00")])["alpha"] == 1
bad = pick(RED, [("hex", "#12")])
assert not bad["taken"] and bad["hex"] == "#FF0000"

# --- The last colours: newest first, each once, twelve
last = []
for i in range(15):
    last = _oanim.recent_colors_add(last, "#0000%02X" % i)
assert len(last) == 12 and last[0] == "#00000E" and last[-1] == "#000003", last
assert _oanim.recent_colors_add(last, "#000005")[:2] == ["#000005", "#00000E"]
assert len(_oanim.recent_colors_add(last, "#000005")) == 12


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
    work = tempfile.mkdtemp(prefix="oanim_color_picker_")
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

        def go(code, wait=0.06):
            out = oa_remote.run(session, "import json, oanim, _oanim\nwm, ops = oanim.wm, oanim.ops\n" + code)
            time.sleep(wait)
            return out.strip()

        def picker():
            return json.loads(go("print(json.dumps(_oanim.color_picker()))"))

        def color():
            return tuple(json.loads(go("print(json.dumps(list(_oanim.document_background())))")))

        def hexed(c):
            return "#" + "".join("%02X" % round(v * 255) for v in c[:3])

        def mouse(x, y, more=""):
            go("wm.mouse_simulate(%f, %f%s)" % (x, y, more))

        def at(name, across=.5, down=.5):
            x0, y0, x1, y1 = picker()["places"][name]
            return x0 + (x1 - x0) * across, y0 + (y1 - y0) * down

        def click(x, y, button=0):
            for more in ("", ", %d, True" % button, ", %d, False" % button):
                mouse(x, y, more)

        def drag(a, b, shift=False):
            held = ", shift=True" if shift else ""
            mouse(*a)
            mouse(*a, ", 0, True")
            mouse(*b, ", None, True" + held)
            mouse(*b, ", 0, False")

        def key(name):
            go("wm.key_press_simulate(%r)" % name, 0.15)

        def typed(name, text):
            click(*at(name))
            if name.startswith("number"):
                time.sleep(0.15)
            go("wm.text_simulate(%r)" % text, 0.15)

        def opened():
            click(*at("swatch:##color"))
            assert picker()["open"], "a click on the swatch opens it"

        # (A fresh copy asks for its asset library first, and the prompt takes the clicks.)
        go("ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 1.0)
        go("ops.wm.read_homefile(confirmed='1')", 0.5)
        first = color()

        # --- Its pages: the buttons stay where they are, and the sliders are the ones named
        opened()
        assert picker()["page"] == "Square" and "square" in picker()["places"]
        where = {n: b for n, b in picker()["places"].items() if n.startswith("page:")}
        for page, there, gone in (("HSVRGB", ("track:Hue", "track:Blue"), "square"),
                                  ("Lab", ("track:Lightness", "track:Blue to Yellow"), "track:Hue")):
            click(*at("page:" + page))
            now = picker()
            assert now["page"] == page and now["open"] and gone not in now["places"], now
            assert all(n in now["places"] for n in there + ("track:Alpha", "hex", "original")), now
            assert {n: now["places"][n] for n in where} == where, "the buttons moved"

        # --- A click outside closes it; nothing changed, so nothing is kept with the last colours
        click(500, 300)
        assert not picker()["open"] and picker()["recent"] == [] and color() == first

        # --- Dragged, then Esc: as it was
        opened()
        assert picker()["page"] == "Lab", "the page last used"
        click(*at("page:HSVRGB"))
        drag(at("track:Red", .9), at("track:Red", .1))
        assert color()[0] < .3, color()
        key("Escape")
        assert not picker()["open"] and color() == first and picker()["recent"] == [], (color(), first)

        # --- Dragged, then a click outside: kept, one step to undo, and with the last colours
        opened()
        drag(at("track:Red", .9), at("track:Red", .25))
        drag(at("track:Blue", .9), at("track:Blue", .6))
        kept = color()
        click(500, 300)
        assert color() == kept != first and picker()["recent"] == [hexed(kept)], (kept, picker()["recent"])
        go("ops.ed.undo()", 0.2)
        assert color() == first, "one step"
        go("ops.ed.redo()", 0.2)
        assert color() == kept

        # --- Undone with the picker still open: the colour alone, and redone
        go("L = oanim.data.layers.active\nL.add_curve([(-1, -1), (1, -1), (1, 1)], closed=True, fill=True)\n"
           "oanim.ops.mesh.select_all()\noanim.ops.mesh.translate(move_x='0.5')", 0.3)
        there = go("print([round(p[0], 3) for p in oanim.data.layers.active.points])")
        opened()
        before = color()
        drag(at("track:Green", .2), at("track:Green", .7))
        picked = color()
        assert picked != before
        go("ops.ed.undo()", 0.3)
        assert color() == before, (color(), before)
        assert go("print([round(p[0], 3) for p in oanim.data.layers.active.points])") == there, "what came before it stays"
        go("ops.ed.redo()", 0.3)
        assert color() == picked, (color(), picked)
        click(500, 300)
        go("ops.ed.undo()", 0.2)
        go("ops.ed.undo()", 0.2)
        go("ops.ed.undo()", 0.2)

        # --- Shift drags a tenth as fast
        opened()
        drag(at("track:Green", .5), at("track:Green", .9))
        fast = color()[1]
        drag(at("track:Green", .5), at("track:Green", .9), shift=True)
        assert fast > .85 and .5 < color()[1] < .6, (fast, color())

        # --- A number and the hex typed; Esc while typing leaves only the typing
        typed("number:Green", "51")
        key("Return")
        assert near(color()[1], .2, 1e-3), color()
        typed("hex", "00FF00")
        key("Escape")
        assert picker()["open"] and near(color()[1], .2, 1e-3), "still open, the colour as it was"
        typed("hex", "#3366CC")
        key("Return")
        assert picker()["open"] and hexed(color()) == "#3366CC", color()

        # --- Back to the one it opened with, and typing taken by a click outside
        click(*at("original"))
        assert hexed(color()) == hexed(kept) and picker()["open"]
        typed("hex", "FF8000")
        click(500, 300)
        assert not picker()["open"] and hexed(color()) == "#FF8000", color()
        assert picker()["recent"] == ["#FF8000", hexed(kept)], picker()["recent"]

        # --- A last colour picked goes to the front, once; what is kept is on disk
        opened()
        click(*at("recent:1"))
        assert hexed(color()) == hexed(kept)
        click(500, 300)
        assert picker()["recent"] == [hexed(kept), "#FF8000"]

        # --- The right button outside takes what is typed too
        opened()
        typed("hex", "0080FF")
        click(500, 300, button=1)
        assert hexed(color()) == "#0080FF", color()
        found = [os.path.join(d, n) for d, _, names in os.walk(work) for n in names if n == "color-picker.json"]
        assert len(found) == 1 and json.load(open(found[0])) == {"page": "HSVRGB", "recent": picker()["recent"]}
        print("in a window", flush=True)
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("color picker: no GL, the picker in a window skipped")
else:
    in_a_window()
print("color picker: ok")
