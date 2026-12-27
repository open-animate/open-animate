"""The timeline header's icons (Onion Skins, Motion Paths, Auto Keying, the playback buttons, Pause and Stepped) are
SVGs on the 16 grid in scripts/icons, drawn in the toolbar's way: the white parts in the theme's Icon, the onion skins'
ghosts in Icon Parts > Onion Skins and the motion path's dots in Motion Path Soft, as the toolbar's parts are (with
Parts on Accent following the accent, in the white parts' colour on a lit button), and the record dot red as it is on
its light ring. No hand-drawn shapes are left for them.

Run with:  OpenAnimate --background --python tests/test_timeline_header_icons.py
"""

import json
import os
import xml.etree.ElementTree as ET

import _oanim

HERE = os.path.dirname(os.path.abspath(__file__))
ICONS = os.path.join(HERE, "..", "scripts", "icons")
# The plain colours, which the numbers here are of.
_oanim.theme_preset_set("Grey")
start = json.loads(_oanim.preferences_json())


def theme(**values):
    p = json.loads(json.dumps(start))
    p["theme"].update(values)
    assert _oanim.preferences_load_json(json.dumps(p))


parts = _oanim.timeline_header_icon_parts
text = _oanim.theme_color("text")
named = json.loads(_oanim.preferences_json())["theme"]["named"]

# --- every button has its pictures, each a 16 grid SVG drawing in white only
BUTTONS = ["onion", "path", "record", "jump_start", "key_prev", "play_reverse", "play", "pause", "key_next",
           "jump_end", "stepped"]
seen = set()
for b in BUTTONS:
    ps = parts(b)
    assert ps, b
    for name, rgb, as_is in ps:
        path = os.path.join(ICONS, name + ".svg")
        assert os.path.exists(path), path
        root = ET.parse(path).getroot()
        assert root.get("viewBox") == "0 0 16 16", name
        colours = {e.get(k) for e in root.iter() for k in ("fill", "stroke") if e.get(k) not in (None, "none")}
        assert colours == {"#fff"}, (name, colours)
        seen.add(name)
assert parts("menu") == [] and parts("nothing") == []
# the backwards ones are the forwards ones turned round
for a, b in (("play_reverse", "play"), ("jump_start", "jump_end"), ("key_prev", "key_next")):
    assert parts(a)[0][0] != parts(b)[0][0]

# --- one picture a button except the three with coloured parts; the white parts asked for in Text
for b in BUTTONS:
    if b not in ("onion", "path", "record"):
        assert parts(b) == [("timeline_" + b, text, False)], (b, parts(b))
onion = parts("onion")
assert [n for n, _, _ in onion] == ["timeline_onion_ghosts", "timeline_onion"], "ghosts behind the frame shown"
assert onion[1][1] == text and not onion[1][2]
path = parts("path")
assert [n for n, _, _ in path] == ["timeline_path_dots", "timeline_path"]
assert path[0][1] == _oanim.icon_part_shown(0x97B1BA, False)[0], "the dots as the Motion Path tool's soft part"
record = parts("record")
assert record == [("timeline_record_ring", _oanim.theme_color("timeline.record.ring"), False),
                  ("timeline_record_dot", _oanim.theme_color("timeline.record"), True)], record

# --- the ghosts in their own named colour, mint by default, as colourful as Icon Saturation says
ghost = onion[0][1]
assert _oanim.theme_color("icon.part.onion") == 0xACD2C9
assert ghost == 0xACD2C9, hex(ghost)
theme(named=dict(named, **{"icon.part.onion": "#E07070"}))
assert parts("onion")[0][1] == 0xE07070
theme(named=named, icon_saturation=0.0)
g = parts("onion")[0][1]
assert (g >> 16) & 255 == (g >> 8) & 255 == g & 255, hex(g)

# --- lit: kept as they are, or with Parts on Accent following, in the white parts' colour
theme(named=named, parts_on_accent="keep")
assert parts("onion", True)[0][1] == 0xACD2C9
theme(named=named, parts_on_accent="follow")
assert parts("onion", True)[0][1] == text
assert parts("path", True)[0][1] == text
theme(named=named)

# --- in Preferences: the ghosts' colour has its row under Icon Parts
src = open(os.path.join(HERE, "..", "src", "editors", "preferences_window.cc"), encoding="utf-8").read()
assert 'std::tuple{"Onion Skins", UiColor::IconPartOnion' in src

# --- no hand-drawn shapes left for them
tl = open(os.path.join(HERE, "..", "src", "editors", "timeline.cc"), encoding="utf-8").read()
for gone in ("case Icon::Play:", "case Icon::Onion:", "case Icon::Record:", "case Icon::Stepped:", "tri_right("):
    assert tl.count(gone) == 1 if gone.startswith("case") else gone not in tl, gone
print("timeline header icons OK:", len(seen), "pictures")
