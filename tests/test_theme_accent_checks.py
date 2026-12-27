"""Themes > Layer Types' Universal Layer Color (called Accent until 2026-12-16): the blue of what every layer has
(Properties' Layer, Masking and Modifiers tabs, references), saved with the theme and read back, the default theme's
blues as they were; keys' interpolation curves take the Accent Color (ThemeColors::selected) instead. Check marks drawn as the check icon (scripts/icons/check.svg) where ImGui would draw its own,
placed by `check_icon_rect`. Ticked boxes in the theme's
Accent Color are drawn only in a window (checked by hand in a private copy).

Run with:  OpenAnimate --background --python tests/test_theme_accent_checks.py
"""

import json
import os

import _oanim

HERE = os.path.dirname(os.path.abspath(__file__))
INTER = os.path.join(HERE, "..", "data", "fonts", "Inter-Regular.ttf")


def theme(**colours):
    p = json.loads(_oanim.preferences_json())
    p["theme"] = dict(p["theme"], **colours)
    assert _oanim.preferences_load_json(json.dumps(p))
    return json.loads(_oanim.preferences_json())["theme"]


# The plain colours, which the numbers here are of.
_oanim.theme_preset_set("Grey")
start = json.loads(_oanim.preferences_json())
try:
    # The default theme: the tabs' blue as it was.
    assert json.loads(_oanim.preferences_json())["theme"]["accent"].upper().startswith("#74A2FF")
    assert _oanim.theme_color("layer.accent") == 0x74A2FF
    # Another Universal Layer Color: the tabs take it.
    t = theme(accent="#8BE9FD")
    assert t["accent"].upper().startswith("#8BE9FD"), t["accent"]
    assert _oanim.theme_color("layer.accent") == 0x8BE9FD, hex(_oanim.theme_color("layer.accent"))
    # Other blues stay with their own roles.
    assert _oanim.theme_color("selected") == 0x4772B3
    t = theme(accent="#204080")
    assert _oanim.theme_color("layer.accent") == 0x204080, hex(_oanim.theme_color("layer.accent"))

    # Shades of the Accent Color (active rows, picked frames, marks): as they were on the default theme; on another
    # Accent Color, of its hue, a darker row staying darker than it and a lighter frame lighter.
    theme(selected=start["theme"]["selected"])
    assert _oanim.theme_accent_shade(0x334D80) == 0x334D80, hex(_oanim.theme_accent_shade(0x334D80))
    assert _oanim.theme_accent_shade(0x4F9AFF) == 0x4F9AFF
    teal = 0x5FAF9A
    theme(selected="#5FAF9A")
    row, frame = _oanim.theme_accent_shade(0x334D80), _oanim.theme_accent_shade(0x4F9AFF)
    level = lambda c: max(c >> 16, c >> 8 & 255, c & 255)
    for c in (row, frame):
        r, g, b = c >> 16, c >> 8 & 255, c & 255
        assert g >= r and g >= b - 2, hex(c)  # teal's hue, not blue's
    assert level(row) < level(teal) < level(frame) or level(frame) == 255, (hex(row), hex(frame))
    theme(selected=start["theme"]["selected"])

    # Check marks are the check icon, on whole pixels, centred on the square ImGui would draw its mark in, the icon a
    # third bigger than the square (its mark 12 of its 16 units).
    assert os.path.isfile(os.path.join(HERE, "..", "scripts", "icons", "check.svg"))
    for x, y, size in ((10.0, 20.0, 12.0), (3.4, 7.7, 11.3), (0.0, 0.0, 9.0), (100.5, 50.25, 13.0)):
        cx, cy, cs = _oanim.check_icon_rect(x, y, size)
        assert cs == round(size * 16 / 12), (size, cs)
        assert cx == round(cx) and cy == round(cy), (cx, cy)
        assert abs(cx + cs / 2 - (x + size / 2)) <= 0.5 and abs(cy + cs / 2 - (y + size / 2)) <= 0.5, (x, y, size, cx, cy, cs)
finally:
    assert _oanim.preferences_load_json(json.dumps(start))
print("theme_accent_checks: OK")
