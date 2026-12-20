"""The greys a little darker than the area (lists and their stripes, the editor-type box, tool buttons) follow the
theme's area colour: as they were in the default theme, and in any other a little darker than its area, the stripe
between the list's ground and the area, in the area's hue. Tied to the typed text's colour, a violet theme drew the box and
the list's ground lighter than the area and its stripe darker than the ground.

Run with:  OpenAnimate --background --python tests/test_theme_area_greys.py
"""

import json

import _oanim


def theme(**colours):
    p = json.loads(_oanim.preferences_json())
    p["theme"] = dict(p["theme"], **colours)
    assert _oanim.preferences_load_json(json.dumps(p))


def rgb(c):
    return (c >> 16) & 255, (c >> 8) & 255, c & 255


# The plain colours, which the numbers here are of.
_oanim.theme_preset_set("Grey")
start = json.loads(_oanim.preferences_json())
try:
    # The Grey theme: every grey as it was.
    for name, grey in (("list.back", 0x282828), ("list.row_alt", 0x2B2B2B), ("thumb.back", 0x303030)):
        assert _oanim.theme_color(name) == grey, (name, hex(_oanim.theme_color(name)))

    # A violet theme's colours: fields (#21222C) as dark as its bars, below its area (#282A36).
    theme(area="#282A36", bar="#21222C", typed="#21222C", panel="#343746", gap="#191A21")
    area = rgb(0x282A36)
    ground, stripe = rgb(_oanim.theme_color("list.back")), rgb(_oanim.theme_color("list.row_alt"))
    # (lightness rules in OKLab now, fitted to the default theme's 8 and 5 darker: within a level of those)
    assert all(abs(g - (c - 8)) <= 1 for g, c in zip(ground, area)), ground
    assert all(abs(s - (c - 5)) <= 1 for s, c in zip(stripe, area)), stripe
    # Each channel: the ground under the stripe under the area, as in the default theme.
    for g, s, a in zip(ground, stripe, area):
        assert g < s < a, (ground, stripe, area)
finally:
    assert _oanim.preferences_load_json(json.dumps(start))
print("theme_area_greys: OK")
