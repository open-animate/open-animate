"""Find Colours Under Pointer (ui/colour_sample.cc, the button by Preferences' search): while it samples, every named
colour carries where it came from in its lowest bits, read back from what is drawn; the things stacked under a point
are listed smallest first with the colours drawn inside each, and a pick lists their rows in Preferences (Set on This,
Worked Out From). The search finds All Colours' rows with Show All Colours off, by what they colour too.

What is drawn needs a window: run in one (where there is GL), this starts a private copy of the same build, samples
the Preferences window there over remote control and picks in it. In the background, the marks and the search.

Run with:  OpenAnimate --background --python tests/test_colours_under_pointer.py
"""

import json

import _oanim

# --- Marks: only while sampling, a few levels at most, and read back as their colour.
plain, source = _oanim.colour_sample_mark("list.row_alt")
assert source == "", source  # not sampling: nothing marked
assert not _oanim.colour_sample_on()
_oanim.colour_sample_start()
try:
    assert _oanim.colour_sample_on()
    for name in ("list.row_alt", "text.on_accent", "icon", "check_mark", "contrast_border"):
        marked, source = _oanim.colour_sample_mark(name)
        assert source == name, (name, source)
    marked, _ = _oanim.colour_sample_mark("list.row_alt")
    for shift in (0, 8, 16):
        assert abs(((marked >> shift) & 0xff) - ((plain >> shift) & 0xff)) <= 7, (hex(marked), hex(plain))
    assert marked >> 24 == plain >> 24  # its opacity kept
finally:
    _oanim.colour_sample_cancel()
assert not _oanim.colour_sample_on()
assert _oanim.colour_sample_mark("list.row_alt") == (plain, "")
print("marks: OK")

# --- What a named colour is worked out from: its default's main colours; nothing once it has its own.
assert _oanim.ui_color_from("text.hidden") == ["Button", "Greyed"], _oanim.ui_color_from("text.hidden")
assert _oanim.ui_color_from("toolbar.icon") == []  # a fixed white
assert _oanim.ui_color_from("text.on_accent") == ["Text"]
prefs_before = _oanim.preferences_json()
own = json.loads(prefs_before)
own["theme"]["named"] = {"text.hidden": "#123456"}
assert _oanim.preferences_load_json(json.dumps(own))
assert _oanim.ui_color_from("text.hidden") == [], _oanim.ui_color_from("text.hidden")
assert _oanim.preferences_load_json(prefs_before)
assert _oanim.ui_color_from("text.hidden") == ["Button", "Greyed"]
print("worked out from: OK")

# --- The search reaches All Colours' rows with Show All Colours off, and what they colour.
found = _oanim.preferences_search_rows("hidden layer")
assert "Hidden" in found, found  # text.hidden: "a hidden layer's name"
assert "Row Alt" in _oanim.preferences_search_rows("row alt")
assert "Ink Faint" in _oanim.preferences_search_rows("strokes shelves")  # words only its description has
assert "Toolbar Icon Picked" in _oanim.preferences_search_rows("the picked tool's icon on its tile")  # a theme row's too
assert "Hidden" not in _oanim.preferences_search_rows("")  # with no search they wait for Show All Colours
# Themes has a search of its own: the one down the left leaves its rows out, its own reaches only them
search = _oanim.preferences_search_rows
assert "Hidden" in search("hidden layer", "themes") and "Hidden" not in search("hidden layer", "main")
assert "Font" in search("font", "themes") and "Font" not in search("font", "main")
assert "Prediction" in search("prediction", "main") and "Prediction" not in search("prediction", "themes")
assert set(search("font", "all")) == set(search("font", "main")) | set(search("font", "themes"))
# The keys' colours: Themes' Timeline panel, found by how people say it; names read with spaces for dots
for q in ("key rim", "key outline", "timeline.key.outline", "rim", "key edge", "Key Rim"):
    assert "Key Rim" in search(q, "themes"), (q, search(q, "themes"))
assert "Key Outline" in search("timeline.key.outline", "themes")  # All Colours' row of it
for q in ("key", "timeline", "text caret", "graph key"):
    dotted = [r for r in search(q, "themes") if "." in r]
    assert dotted == [], (q, dotted)
assert "Text Caret Rim" in search("text caret", "themes"), search("text caret", "themes")
assert "Selected Breakdown" in search("breakdown", "themes") and "Key Hole" in search("hollow", "themes")
assert search("key zzzz", "themes") == []  # every word must be there
print("search: OK")

# --- Other settings for a pick: what besides colours changes how it looks, from its colours' names and rules.
TEXT = ["Font", "Font Weight", "Letter Spacing", "Hinting", "Subpixel Anti-Aliasing", "Text Shadow"]
RIM = ["Icon Rim", "Icon Rim Colour", "Icon Rim Darker By"]
PARTS = RIM + ["Icon Saturation", "Keep Parts Readable", "Parts on Accent"]
other = _oanim.preferences_pick_settings
assert other(["panel.icon"]) == RIM, other(["panel.icon"])
assert other(["toolbar.icon", "icon.part.cursor"]) == PARTS
assert other(["panel.text"]) == TEXT and other(["main.text"]) == TEXT and other(["accent.lists.on"]) == TEXT
assert other(["panel.quiet"]) == TEXT + ["Quiet"] and other(["area.faint"]) == TEXT + ["Faint"]
assert other(["panel.icon.quiet"]) == RIM + ["Quiet"]  # an icon's tier: no font
assert other(["panel.off"]) == TEXT + ["Greyed"]
assert other(["list.row_hover"]) == ["Hover"] and other(["scrollbar.pressed"]) == ["Drag"]
assert other(["slider.pressed"]) == ["Press"] and other(["accent.fill_hover"]) == ["Picked Hover"]
assert other(["meaning.warning.text"]) == TEXT + ["Colour-blind Friendly"]
assert other(["weight.hot"]) == PARTS + ["Colour-blind Friendly"]
assert other(["main.area"]) == [] and other(["icon_button.hover"]) == []  # an icon button's back isn't an icon
# The strengths come from the rule as it is: a colour of its own mixes by none
p = json.loads(_oanim.preferences_json())
p["theme"]["named"] = {"list.row_hover": "#445566"}
assert _oanim.preferences_load_json(json.dumps(p))
assert other(["list.row_hover"]) == []
p["theme"]["named"] = {}
assert _oanim.preferences_load_json(json.dumps(p))
# Several things at once: each setting once, in order
assert other(["panel.text", "panel.icon", "panel.quiet", "list.row_hover"]) == RIM + TEXT + ["Quiet", "Hover"]
print("other settings: OK")


def in_a_window():
    """Preferences open at Themes in a private copy of this build, sampled: the stack at a point and a pick."""
    import json
    import os
    import shutil
    import subprocess
    import sys
    import tempfile
    import time
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "remote"))
    import oa_remote
    work = tempfile.mkdtemp(prefix="oanim_colours_")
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
            out = oa_remote.run(session, "import oanim, _oanim, json\n" + code)
            time.sleep(wait)
            return out

        go("oanim.ops.preferences.asset_library_set(directory=%r)" % os.path.join(work, "library"), 0.5)
        # Markers drawn in their own colours (a gradient's stops and midpoints, as the timeline's keys) say what
        # coloured them: every source seen over the Gradient tab's Stops bar.
        go("oanim.ops.layer.new_gradient(color1='#1a2a6c', color2='#fdbb2d')\n"
           "oanim.wm.properties_tab('GRADIENT')", 1.0)
        go("_oanim.preferences_window_open('themes', '')", 1.0)  # it samples only while Preferences is open
        go("_oanim.colour_sample_start()", 1.0)
        markers = json.loads(go(
            "seen = set()\n"
            "for x in range(560, 960, 3):\n"
            "    for y in range(120, 560, 3):\n"
            "        for l in _oanim.colour_sample_levels(x, y):\n"
            "            seen.update(l['sources'])\n"
            "print(json.dumps(sorted(seen)))"))
        go("_oanim.colour_sample_cancel()", 0.5)
        go("_oanim.preferences_window_open('themes', '')", 1.0)
        rect = json.loads(go("print(json.dumps(_oanim.ui_window_rect('Preferences')))"))
        assert rect, "Preferences not drawn"
        go("_oanim.colour_sample_start()", 1.0)
        # Over the window's search field (its top left): the field, the sidebar, the window, each bigger.
        x, y = rect[0] + 40, rect[1] + 38
        levels = json.loads(go("print(json.dumps(_oanim.colour_sample_levels(%f, %f)))" % (x, y)))
        go("_oanim.colour_sample_pick_at(%f, %f, %d)" % (x, y, len(levels) - 1), 1.0)
        on = json.loads(go("print(json.dumps(_oanim.colour_sample_on()))"))
        rows = json.loads(go("print(json.dumps(_oanim.preferences_pick_rows()))"))
        others = json.loads(go("print(json.dumps(_oanim.preferences_pick_other_rows()))"))
        return levels, on, rows + [others], markers
    finally:
        proc.kill()
        proc.wait()
        shutil.rmtree(work, ignore_errors=True)


assert _oanim.colour_sample_levels(10, 10) == []  # nothing drawn in a background run
if _oanim.render_kept(64, 48, 1.0, 0.0, 0.0) is None:
    print("colours_under_pointer: no GL, sampling a drawn window skipped")
else:
    levels, on, (set_rows, from_rows, label, other_rows), markers = in_a_window()
    # Two stops, the first picked: its drop's rim picked, the other's plain, the one midpoint lit (the timeline's keys
    # are such markers too).
    for name in ("gradient.stop_rim", "gradient.stop_rim_picked", "gradient.tick_picked"):
        assert name in markers, (name, [m for m in markers if "gradient" in m or "key" in m])
    assert len(levels) >= 3, levels
    areas = [(l["max"][0] - l["min"][0]) * (l["max"][1] - l["min"][1]) for l in levels]
    assert areas == sorted(areas), areas  # smallest first
    assert all(l["window"] == "Preferences" for l in levels), [l["window"] for l in levels]
    # The window holds everything drawn inside it: its background (Area), its text, its buttons.
    whole = levels[-1]["sources"]
    for name in ("Area", "Text", "Button"):
        assert name in whole, (name, whole)
    for small, big in zip(levels, levels[1:]):
        assert set(small["sources"]) <= set(big["sources"]), (small, big)
    # Picked: sampling over, the rows listed in Preferences, the main colours among them.
    assert on is False
    assert label.startswith("Preferences, "), label
    assert "Area" in set_rows and "Text" in set_rows, set_rows
    assert all(r not in set_rows for r in from_rows), (set_rows, from_rows)
    # The window's text and icons: their other settings listed too, none listed twice
    for name in ("Font", "Text Shadow", "Icon Rim"):
        assert name in other_rows, (name, other_rows)
    assert len(set(other_rows)) == len(other_rows) and not set(other_rows) & set(set_rows + from_rows), other_rows
    print("sampling a drawn window: OK")
