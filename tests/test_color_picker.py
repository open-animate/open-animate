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
# (Two digits round a part: where only the alpha's are typed, or only the colour's, the other stays as it was.)
kept = pick((.2, .4, .9, 1), [("hex", "#3366e680")])
assert all(near(a, b, 1e-6) for a, b in zip(kept["rgb"], (.2, .4, .9))) and near(kept["alpha"], 128 / 255, 1e-6), kept
kept = pick((.2, .4, .9, .5), [("hex", "#FF000080")])
assert list(kept["rgb"]) == [1, 0, 0] and kept["alpha"] == .5, kept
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
    import zipfile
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

        # --- A code typed in the panel's own field, then Esc: the colour to the last digit, and no step
        go("ops.wm.read_homefile(confirmed='1')", 0.5)
        before, steps = color(), go("print(wm.undo_history()[1])")
        x0, y0, x1, y1 = picker()["places"]["swatch:##color"]
        click(x1 + 60, (y0 + y1) / 2)
        go("wm.key_press_simulate('A', ctrl=True)", 0.15)
        key("F13")  # (Ctrl let go of.)
        go("wm.text_simulate('#3366E6')", 0.15)
        assert hexed(color()) == "#3366E6" and any(abs(v * 255 - round(v * 255)) > .01 for v in before), (color(), before)
        key("Escape")
        assert color() == before and go("print(wm.undo_history()[1])") == steps, (color(), before)

        # --- Esc on a colour given to several drawings puts back each one's own, and a theme's colour that follows another goes on
        # following it
        saved = os.path.join(work, "two.oanim")
        go("L = oanim.data.layers\nops.layer.new_bone()\nrig = L.active.id\n"
           "for n in ('One', 'Two'):\n"
           "  ops.layer.new()\n  L.active.name = n\n  L.active.add_curve([(0, 0), (1, 0), (1, 1)], closed=True)\n"
           "  L.active.parent or ops.layer.move_to_group(group=str(rig))\n"
           "  ops.layer.color_set(color_set='CUSTOM', layers=str(L.active.id))\n"
           "ops.wm.save_as_mainfile(filepath=%r)" % saved, 0.6)

        def drawings(document):
            found, todo = {}, list(document["document"]["layers"])
            while todo:
                l = todo.pop()
                todo += l.get("children", [])
                if l["name"] in ("One", "Two"):
                    found[l["name"]] = l
            return found

        with zipfile.ZipFile(saved) as z:
            files = {n: z.read(n) for n in z.namelist()}
        document = json.loads(files["document.json"])
        for l, c in zip(drawings(document).values(), ([.1, .6, .2], [.8, .2, .1])):
            l["custom_colors"][0], l["edit_with_bones"] = c, True
        files["document.json"] = json.dumps(document).encode()
        with zipfile.ZipFile(saved, "w") as z:
            for n, data in files.items():
                z.writestr(n, data)
        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nL = oanim.data.layers\n"
           "for l in L.all(): l.selected = l.name in ('One', 'Two')\n"
           "L.active = next(l for l in L.all() if l.name == 'Two')\n"
           "for l in L.all(): l.selected = l.name in ('One', 'Two')\nwm.properties_tab('LAYER')\nops.wm.tool_select()" % saved, 0.8)

        def colors():
            now = os.path.join(work, "now.oanim")
            go("ops.wm.save_copy(filepath=%r)" % now, 0.2)
            with zipfile.ZipFile(now) as z:
                return [l["custom_colors"][0] for _, l in sorted(drawings(json.loads(z.read("document.json"))).items())]

        own = colors()
        assert len({tuple(c) for c in own}) == 2, own
        name = "swatch:Regular"
        # (Down to the end, where its panel is, folded.)
        side = 1450, 560
        for _ in range(12):
            go("wm.mouse_simulate(%f, %f, wheel=-3)" % side, .08)
        click(1435, 625)
        for _ in range(12):
            go("wm.mouse_simulate(%f, %f, wheel=-3)" % side, .08)
        assert name in picker()["places"], (picker()["places"], go("print(wm.layer_bone_group_panel())"))
        click(*at(name))
        assert picker()["open"]
        click(*at("page:HSVRGB"))
        drag(at("track:Red", .9), at("track:Red", .4))
        assert len({tuple(c) for c in colors()}) == 1, colors()
        key("Escape")
        assert colors() == own, (own, colors())
        click(*at(name))
        click(*at("page:Square"))
        key("Escape")
        go("_oanim.preferences_window_open('themes', '')", 0.8)
        named = lambda: json.loads(go("print(_oanim.preferences_json())"))["theme"]["named"]
        follows = "swatch:##meaning.good"
        assert "meaning.good" not in named() and follows in picker()["places"], (named(), picker()["places"])
        for _ in range(40):
            y = picker()["places"][follows][1]
            if 250 < y < 700:
                break
            go("wm.mouse_simulate(980, 500, wheel=%g)" % (-min(8, (y - 450) / 60) if y > 450 else min(8, (450 - y) / 60)), .12)
        x0, y0, x1, y1 = picker()["places"][follows]
        click(x1 + 60, (y0 + y1) / 2)
        go("wm.key_press_simulate('A', ctrl=True)", 0.15)
        key("F13")
        go("wm.text_simulate('#3366E6')", 0.15)
        assert named().get("meaning.good") == "#3366E6", named()
        key("Escape")
        assert "meaning.good" not in named(), named()
        go("_oanim.preferences_window_close()\nops.wm.read_homefile(confirmed='1')", 0.5)

        # --- Its pages: the buttons stay where they are, and the sliders are the ones named
        opened()
        assert picker()["page"] == "Square" and "square" in picker()["places"]
        where = {n: b for n, b in picker()["places"].items() if n.startswith("page:")}
        for page, there, gone in (("HSVRGB", ("track:Hue", "track:Blue"), "square"),
                                  ("Lab", ("track:Lightness", "track:Blue to Yellow"), "track:Hue")):
            click(*at("page:" + page))
            now = picker()
            assert now["page"] == page and now["open"] and gone not in now["places"], now
            # (The document's Background has no alpha, so no row for one.)
            assert all(n in now["places"] for n in there + ("hex", "original")) and "track:Alpha" not in now["places"], now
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

        # --- Kept, the picker opened again and the edit undone there: what is picked next and given up with Esc goes back to what
        # the undo left, on each drawing, each shape, and a theme's colour that follows another
        def kept_undone_given_up(name, what, first_one):
            for step in ("keep", "undo and give up"):
                click(*at(name))
                if picker()["page"] != "HSVRGB":
                    click(*at("page:HSVRGB"))
                if step == "keep":
                    drag(at("track:Red", .9), at("track:Red", .3))
                    click(700, 860)
                    assert what() != first_one, name
                else:
                    go("wm.key_press_simulate('Z', ctrl=True)", 0.3)
                    key("F13")
                    assert what() == first_one, (name, "undone", what())
                    drag(at("track:Blue", .1), at("track:Blue", .9))
                    assert what() != first_one, name
                    key("Escape")
            assert what() == first_one, (name, first_one, what())

        go("ops.wm.open_mainfile(filepath=%r, confirmed='1')\nL = oanim.data.layers\n"
           "L.active = next(l for l in L.all() if l.name == 'Two')\n"
           "for l in L.all(): l.selected = l.name in ('One', 'Two')\nwm.properties_tab('LAYER')\nops.wm.tool_select()" % saved, 0.8)
        for _ in range(12):
            go("wm.mouse_simulate(%f, %f, wheel=-3)" % side, .08)
        if name not in picker()["places"]:
            click(1435, 625)
            for _ in range(12):
                go("wm.mouse_simulate(%f, %f, wheel=-3)" % side, .08)
        kept_undone_given_up(name, colors, own)

        go("ops.wm.read_homefile(confirmed='1')\nL = oanim.data.layers.active\n"
           "for x in (0, 2):\n  L.add_curve([(x, 0), (x + 1, 0), (x + 1, 1)], closed=True, fill=True)\n"
           "L.set_shape_style(0, fill=(.2, .4, .9, 1))\nL.set_shape_style(1, fill=(.9, .5, .2, 1))\n"
           "ops.wm.tool_select()\nops.mesh.select_all()\nwm.properties_tab('SHAPE')", 0.8)
        fills = lambda: json.loads(go("print(json.dumps([[round(v, 3) for v in oanim.data.layers.active.shape_style(i)['fill']]"
                                      " for i in (0, 1)]))"))
        assert fills()[0] != fills()[1]
        kept_undone_given_up("swatch:##color", fills, fills())

        go("_oanim.preferences_window_open('themes', '')", 0.8)
        for _ in range(40):
            y = picker()["places"][follows][1]
            if 250 < y < 700:
                break
            go("wm.mouse_simulate(980, 500, wheel=%g)" % (-min(8, (y - 450) / 60) if y > 450 else min(8, (450 - y) / 60)), .12)
        good = lambda: named().get("meaning.good")
        kept_undone_given_up(follows, good, None)

        # --- And its code's last digit taken off and typed again: Esc still leaves it following
        code = go("print('#%06X' % _oanim.theme_color('meaning.good'))")
        x0, y0, x1, y1 = picker()["places"][follows]
        click(x1 + 60, (y0 + y1) / 2)
        go("wm.key_press_simulate('A', ctrl=True)", 0.15)
        key("F13")
        key("End")
        key("Backspace")
        go("wm.text_simulate('F')", 0.15)  # (The last of its opacity's, FF.)
        assert good() == code, (good(), code)
        key("Escape")
        assert good() is None, good()

        # --- A colour looked at a while in the picker and given up is no step of the window's own undo
        for text in ("#3366E6",):
            click(x1 + 60, (y0 + y1) / 2)
            go("wm.key_press_simulate('A', ctrl=True)", 0.15)
            key("F13")
            go("wm.text_simulate(%r)" % text, 0.15)
            key("Return")
        time.sleep(0.8)
        click(*at(follows))
        drag(at("track:Red", .3), at("track:Red", .9))
        time.sleep(0.8)
        assert good() != "#3366E6"
        key("Escape")
        time.sleep(0.8)
        assert good() == "#3366E6", good()
        mouse(980, 500)
        go("wm.key_press_simulate('Z', ctrl=True)", 0.3)
        assert good() is None, good()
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
