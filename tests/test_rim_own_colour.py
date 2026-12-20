"""Rims in a thing's own colour: Icon Rim Colour and Key Rim Colour, Set Colour (Icon Rim, Key Rim) or Own Colour,
Darker (each icon's colours, each key's fill, darker by Darker By in OKLab, hue and colourfulness kept). An icon's own
rim is solid, Icon Rim's strength scaling how much darker it is; each rim pixel takes one shape's colour, never two
mixed. Icon Rim's "only where hard to see" stays as it is. Saved with the theme; the rows and Find Colours' Other Settings show
the choice.

Run with:  OpenAnimate --background --python tests/test_rim_own_colour.py
"""

import json

import _oanim

# The plain colours, which the numbers here are of.
_oanim.theme_preset_set("Grey")
start = json.loads(_oanim.preferences_json())


def theme(**values):
    p = json.loads(json.dumps(start))
    p["theme"].update(values)
    assert _oanim.preferences_load_json(json.dumps(p))
    return json.loads(_oanim.preferences_json())["theme"]


def channels(c):
    return (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF


def near(a, b, by=2):
    return all(abs(x - y) <= by for x, y in zip(channels(a), channels(b)))


darker = _oanim.theme_rim_darker
key_rim = _oanim.theme_key_rim

# --- defaults, saving and refused values
t = theme()
assert t["icon_rim_colour"] == "set" and t["key_rim_colour"] == "set", t
assert t["icon_rim_darker"] == 45 and t["key_rim_darker"] == 45, t
t = theme(icon_rim_colour="own_darker", icon_rim_darker=30, key_rim_colour="own_darker", key_rim_darker=70)
assert (t["icon_rim_colour"], t["icon_rim_darker"], t["key_rim_colour"], t["key_rim_darker"]) == \
    ("own_darker", 30, "own_darker", 70), t
theme()
t = theme(icon_rim_colour="purple", key_rim_darker=500, icon_rim_darker=-3)  # an unknown choice keeps what was set
assert t["icon_rim_colour"] == "set" and t["key_rim_darker"] == 100 and t["icon_rim_darker"] == 0, t

# --- darker in OKLab: none at 0, black at 100, the hue and colourfulness kept, darker as it grows
assert darker(0xDE6DDE, 0) == 0xDE6DDE and darker(0xDE6DDE, 100) == 0
d = darker(0xDE6DDE, 45)
r, g, b = channels(d)
assert r < 0xDE and b < 0xDE and abs(r - b) <= 2 and g < r * 0.6, hex(d)  # a dark pink, not grey or brown
assert sum(channels(darker(0xDE6DDE, 60))) < sum(channels(d)) < sum(channels(darker(0xDE6DDE, 30)))
t = darker(0x679E9F, 23)  # a teal stays teal: blue and green well over red, not drained toward grey
assert channels(t)[1] - channels(t)[0] >= 40 and channels(t)[2] - channels(t)[0] >= 40, hex(t)
assert max(channels(darker(0xFFFFFF, 50))) - min(channels(darker(0xFFFFFF, 50))) <= 1  # a grey stays grey

# --- keys: Key Rim, faded with the key; or the fill darker, as see-through as it
theme(named={"timeline.key.outline": "#102030C8"})
assert key_rim(0xDE6DDE) == (0x102030, 200), key_rim(0xDE6DDE)
assert key_rim(0xDE6DDE, 102, 0.4) == (0x102030, 80), key_rim(0xDE6DDE, 102, 0.4)
theme(named={"timeline.key.outline": "#102030C8"}, key_rim_colour="own_darker")
assert key_rim(0xDE6DDE) == (darker(0xDE6DDE, 45), 255), key_rim(0xDE6DDE)
assert key_rim(0xFFBE33, 102, 0.4) == (darker(0xFFBE33, 45), 102)  # a faint key's rim as faint
assert key_rim(0x1F5FD6)[0] != key_rim(0x8CC8FF)[0]  # each breakdown its own
theme(key_rim_colour="own_darker", key_rim_darker=80)
assert key_rim(0xDE6DDE) == (darker(0xDE6DDE, 80), 255)

# --- icons: Icon Rim at 40% of its strength, or the icon's own colour darker, solid, only where hard to see
halo = _oanim.theme_icon_halo
theme(named={})
assert halo(0xE6E6E6, 0xE6E6E6) == 0x8A8A8A, hex(halo(0xE6E6E6, 0xE6E6E6))
theme(named={}, icon_rim_colour="own_darker")
assert halo(0xE6E6E6, 0xE6E6E6) == darker(0xE6E6E6, 45), hex(halo(0xE6E6E6, 0xE6E6E6))
assert halo(0xF0C080, 0xF0F0F0) == darker(0xF0C080, 45), hex(halo(0xF0C080, 0xF0F0F0))
assert halo(0xFFFFFF, 0x282828) == -1  # easy to see: none, whatever its colour
theme(named={}, icon_rim_colour="own_darker", icon_rim=50)  # half the strength: half as much darker, still solid
assert near(halo(0xF0C080, 0xF0F0F0), darker(0xF0C080, 22.5)), hex(halo(0xF0C080, 0xF0F0F0))
# A white tile, Icon Rim 35%, Darker By 65%: a teal part's rim teal, a white part's grey, far apart.
theme(named={"toolbar.tile": "#FFFFFF"}, icon_rim_colour="own_darker", icon_rim=35.5, icon_rim_darker=65)
teal, white = halo(0x9FD8D8, 0xFFFFFF), halo(0xE6E6E6, 0xFFFFFF)  # (one hard to see on white: it gets a rim)
assert channels(teal)[1] - channels(teal)[0] >= 30 and max(channels(white)) - min(channels(white)) <= 2, \
    (hex(teal), hex(white))
theme(named={}, icon_rim_colour="own_darker", icon_rim=0)
assert halo(0xE6E6E6, 0xE6E6E6) == -1

# --- the rows, greying and Find Colours' Other Settings
theme(named={})
search = _oanim.preferences_search_rows
found = search("rim colour", "themes")
assert "Icon Rim Colour" in found and "Key Rim Colour" in found, found
found = search("darker by", "themes")
assert "Icon Rim Darker By" in found and "Key Rim Darker By" in found, found
other = _oanim.preferences_pick_settings
assert {"Key Rim Colour", "Key Rim Darker By"} <= set(other(["timeline.key"])), other(["timeline.key"])
assert {"Key Rim Colour"} <= set(other(["timeline.key.outline"]))
assert {"Icon Rim", "Icon Rim Colour", "Icon Rim Darker By"} <= set(other(["icon"])), other(["icon"])
assert "Key Rim Colour" not in other(["icon"]) and "Icon Rim Colour" not in other(["timeline.key"])

# --- a toolbar picture's rim, each part its own colour darker (in a window)
theme(named={}, icon_rim_colour="own_darker")
pixels = _oanim.icon_rim_pixels("toolbar/button_vector_select", 44, 37)
if pixels is None:
    print("rim_own_colour: no GL, a picture's rim skipped")
else:
    icon, rim = pixels
    assert icon and rim, (len(icon), len(rim))
    own = {darker(c, 45) for c in set(icon)}
    exact = [c for c in rim if any(near(c, o) for o in own)]
    warm = [c for c in exact if channels(c)[0] - channels(c)[2] > 25]
    grey = [c for c in exact if max(channels(c)) - min(channels(c)) <= 6]
    assert warm and grey, (len(exact), [hex(c) for c in sorted(set(rim))[:20]])  # the orange box's and the white's
    lightest = max(sum(channels(c)) for c in icon)
    assert all(sum(channels(c)) < lightest for c in rim)
    # one shape's colour a pixel: every rim pixel is some pixel of the picture made darker, never a blend of two
    assert all(any(near(c, o) for o in own) for c in rim), [hex(c) for c in rim if not any(near(c, o) for o in own)]
    # the motion path's teal dots get a teal rim
    theme(named={}, icon_rim_colour="own_darker")
    pic, prim = _oanim.icon_rim_pixels("toolbar/button_vector_mpath", 44, 37)
    assert any(channels(c)[1] - channels(c)[0] >= 30 for c in prim), sorted(set(hex(c) for c in prim))
    theme(named={}, icon_rim_colour="own_darker", icon_rim_darker=80)
    _, rim80 = _oanim.icon_rim_pixels("toolbar/button_vector_select", 44, 37)
    assert sum(sum(channels(c)) for c in rim80) < sum(sum(channels(c)) for c in rim)  # made again, darker

_oanim.preferences_load_json(json.dumps(start))
print("rim_own_colour: OK")
