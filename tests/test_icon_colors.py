"""Themes' icon colours: an icon is drawn in the one colour it is asked for, nothing laid over it (icons asked for in
the text colours drawn in Icon and Area's Icon Off); a toolbar picture's white parts in Toolbar Icon and Toolbar Icon
Picked, each part the more the closer it is to white (white all the way, black not at all); the Icon Shadow's rim in
Icon Rim. Themes saved with Icon Brightness, Icon Tint or Icon on Accent's tint move into the icon colours.

Run with:  OpenAnimate --background --python tests/test_icon_colors.py
"""

import json

import _oanim


def theme_set(**values):
    p = json.loads(_oanim.preferences_json())
    p["theme"].update(values)
    assert _oanim.preferences_load_json(json.dumps(p))
    return json.loads(_oanim.preferences_json())["theme"]


white = _oanim.theme_icon_white


def expect(c, over):
    w = min((c >> 16) & 255, (c >> 8) & 255, c & 255) / 255
    return sum(min(255, max(0, round(((c >> s) & 255) * (1 - w + w * ((over >> s) & 255) / 255)))) << s
               for s in (16, 8, 0))


_oanim.preferences_factory()
_oanim.theme_preset_set("Grey")  # the plain colours, which the numbers here are of
DARK = dict(kind="dark", text="#E6E6E6", text_off="#8C8C8C", area="#303030", panel="#3D3D3D", bar="#1D1D1D",
            button="#545454")

# White (the default): nothing changes.
t = theme_set(**DARK)
assert "icon_brightness" not in t, t
for c in (0xFFFFFF, 0xE8A24A, 0x808080):
    for tint in ("toolbar", "toolbar_picked"):
        assert white(c, tint) == c, (hex(c), tint)
# Plain icons: a light grey (an icon colour written as a number) is the icon colour, as text is; on the Accent Color,
# its text colour. Coloured ones, and greys darker than that, as they are.
for c in (0xFFFFFF, 0xD9D9D9, 0xC0C0C0, 0xE6E6E6):
    assert white(c) == _oanim.theme_color("icon") and white(c, "accent") == _oanim.theme_color("text.on_accent"), hex(c)
for c in (0xBFBFBF, 0x808080, 0xE8A24A, 0xFFFFFE):
    assert white(c) == c and white(c, "accent") == c, hex(c)

# A grey dims every colour toward it, the more the closer it is to white (by its least channel).
theme_set(named={"toolbar.icon": "#999999"})
assert white(0xFFFFFF, "toolbar") == 0x999999, hex(white(0xFFFFFF, "toolbar"))
for c in (0x808080, 0xE8A24A, 0xD8312F, 0xC8E6DC):
    assert white(c, "toolbar") == expect(c, 0x999999), (hex(c), hex(white(c, "toolbar")))
assert white(0x000000, "toolbar") == 0 and white(0xFF0000, "toolbar") == 0xFF0000  # nothing white: as they are
c = lambda rgb: white(rgb, "toolbar")
assert (c(0xC8E6DC) >> 8 & 255) / 0xE6 < (c(0xE8A24A) >> 8 & 255) / 0xA2 < (c(0xD8312F) >> 8 & 255) / 0x31
# Each of the four only where it says.
assert white(0xFFFFFF, "toolbar_picked") == 0xFFFFFF

# Nothing is laid over an icon drawn in a colour of its own; Icon is what icons asked for in Text are drawn in.
t = theme_set(named={"icon": "#FF8040", "toolbar.icon_picked": "#202020"})
assert white(0xFFFFFF) == 0xFF8040 and white(0xBFBFBF) == 0xBFBFBF and white(0x85C9B9, "accent") == 0x85C9B9
assert white(0xE6E6E6) == 0xFF8040, hex(white(0xE6E6E6))
assert white(0xE6E6E6, "accent") == _oanim.theme_color("text.on_accent")  # on the Accent Color, as its text
assert white(0x8C8C8C) == _oanim.theme_color("area.icon.off")  # Greyed: Area's Icon Off
assert white(0xFFFFFF, "toolbar_picked") == 0x202020 and white(0xFFFFFF, "toolbar") == 0xFFFFFF
# Each surface's icons follow Icon, and their quieter tiers follow it toward the surface.
for surface in ("list", "panel", "popup", "button"):
    assert _oanim.theme_color(surface + ".icon") == 0xFF8040, surface
assert _oanim.theme_color("list.icon.quiet") == _oanim.color_rule("mix({list.back}, #FF8040, {strength.quiet})")[0]
try:
    white(0xFFFFFF, "nowhere")
    raise AssertionError("a tint that isn't one")
except ValueError:
    pass
print("icon colours: OK")

# Older themes' Icon Brightness: that share of white as the matching icon colours, the same icons dimmed the same.
p = json.loads(_oanim.preferences_json())
p["theme"].update(DARK, named={}, icon_brightness=60, icon_brightness_accent=30)
assert _oanim.preferences_load_json(json.dumps(p))
t = json.loads(_oanim.preferences_json())["theme"]
assert t["named"] == {"icon": "#999999", "toolbar.icon": "#999999", "icon.on_accent": "#4D4D4D",
                      "toolbar.icon_picked": "#4D4D4D"}, t["named"]
assert "icon_brightness" not in t
assert white(0xFFFFFF, "toolbar") == 0x999999 and white(0xFFFFFF, "toolbar_picked") == 0x4D4D4D
p["theme"].update(icon_brightness=100, icon_brightness_accent=250, named={})
assert _oanim.preferences_load_json(json.dumps(p))
assert json.loads(_oanim.preferences_json())["theme"]["named"] == {}  # 100% and past it: white, nothing kept
p["theme"].update(icon_brightness=0, named={"toolbar.icon": "#123456"})
assert _oanim.preferences_load_json(json.dumps(p))
named = json.loads(_oanim.preferences_json())["theme"]["named"]
assert named == {"icon": "#000000", "toolbar.icon": "#123456"}, named  # a colour of its own wins
# Icon Tint and Icon on Accent's tint (laid over icons until 2026-12-16) move into what icons are drawn in, unless the
# theme sets that itself; Icon Text is Icon's old name.
for saved, want in (({"icon.tint": "#87674D"}, {"icon": "#87674D"}),
                    ({"icon.tint": "#87674D", "icon": "#7C695A"}, {"icon": "#7C695A"}),
                    ({"icon.tint_accent": "#FFF0CB"}, {"icon.on_accent": "#FFF0CB"}),
                    ({"icon.text": "#00FF00", "icon.soft": "#FFFFFF"}, {"icon": "#00FF00", "list.icon.quiet": "#FFFFFF"})):
    p["theme"].update(icon_brightness=100, named=saved)
    assert _oanim.preferences_load_json(json.dumps(p))
    named = json.loads(_oanim.preferences_json())["theme"]["named"]
    assert named == want, (saved, named)
print("old icon colours moved over: OK")

# Icon Shadow: only under an icon lighter than what it sits on that doesn't stand out from it (under 3:1).
t = theme_set(named={})
assert t["icon_rim"] == 100 and "icon_shadow" not in t, t  # at full strength by default
shadowed = _oanim.theme_icon_shadowed
assert shadowed(0xFFFFFF, 0x72BAC7)  # white on a light accent: hard to see
assert shadowed(0xF0C89A, 0x72BAC7)
assert not shadowed(0xFFFFFF, 0x4772B3)  # white on the default blue stands out (4.6:1)
assert not shadowed(0xFFFFFF, 0x282828)  # on the dark tiles
assert not shadowed(0x1E2A4A, 0x72BAC7)  # darker than it: a dark shadow wouldn't part them
assert shadowed(0x80C4D0, 0x72BAC7)
assert shadowed(0xE6E6E6, 0xE6E6E6)  # white on a white panel (a light theme's icons): the same colour
assert shadowed(0xDCDCDC, 0xE6E6E6)  # a light icon a shade darker than its panel
assert not shadowed(0x8C8C8C, 0xE6E6E6)  # a mid grey darker than it: a dark rim wouldn't part them
# Its rim: Icon Rim laid on what the icon sits on at 40%, judged against that, not the panel.
assert _oanim.theme_icon_halo(0xFFFFFF, 0x282828) == -1
assert _oanim.theme_icon_halo(0xE6E6E6, 0xE6E6E6) == 0x8A8A8A, hex(_oanim.theme_icon_halo(0xE6E6E6, 0xE6E6E6))
theme_set(named={"icon.rim": "#FF0000"})
assert _oanim.theme_icon_halo(0xE6E6E6, 0xE6E6E6) == 0xF08A8A, hex(_oanim.theme_icon_halo(0xE6E6E6, 0xE6E6E6))
# Icon Rim's strength: the rim at that share of its 40%; at 0 none at all.
theme_set(icon_rim=50, named={})
assert _oanim.theme_icon_halo(0xE6E6E6, 0xE6E6E6) == 0xB8B8B8, hex(_oanim.theme_icon_halo(0xE6E6E6, 0xE6E6E6))
assert shadowed(0xFFFFFF, 0x72BAC7)
t = theme_set(icon_rim=0, named={})
assert t["icon_rim"] == 0 and not shadowed(0xFFFFFF, 0x72BAC7)
# A theme saved with the old Icon Shadow switch: off is no rim, on the rim at full strength.
for old, rim in ((False, 0), (True, 100)):
    p = json.loads(_oanim.preferences_json())
    del p["theme"]["icon_rim"]
    p["theme"]["icon_shadow"] = old
    assert _oanim.preferences_load_json(json.dumps(p))
    assert json.loads(_oanim.preferences_json())["theme"]["icon_rim"] == rim, old
print("icon rim: OK")

# A light theme: icons asked for in its Text or Greyed colour are drawn in Icon (light) and Area's Icon Off.
theme_set(icon_rim=100, kind="light", text="#1D1D1D", text_off="#6E6E6E", area="#D9D9D9", panel="#E6E6E6",
          bar="#BFBFBF", button="#C8C8C8")
assert white(0x1D1D1D) == 0xE6E6E6, hex(white(0x1D1D1D))
assert white(0x1D1D1D, "accent") == 0xFFFFFF  # on the Accent Color: its text colour, white in a light theme
assert white(0x6E6E6E) == _oanim.theme_color("area.icon.off"), hex(white(0x6E6E6E))
assert white(0xFFFFFF) == 0xE6E6E6 and white(0xD8312F) == 0xD8312F and white(0x202020) == 0x202020
theme_set(named={"area.icon.off": "#AA0000", "icon": "#00FF00"})
assert white(0x1D1D1D) == 0x00FF00, hex(white(0x1D1D1D))
assert white(0x6E6E6E) == 0xAA0000
theme_set(named={}, **DARK)
assert white(0xE6E6E6) == 0xE6E6E6 and white(0x1D1D1D) == 0x1D1D1D  # a dark theme: as drawn
print("icon light theme: OK")

# A toolbar button under the pointer: the theme's Toolbar Tile Hover (the tile with the hover's state layer), never
# the toolbar menu's own dark row colour; in use, the Accent Color.
fill = _oanim.toolbar_tile_fill
theme_set(icon_rim=100, kind="light", text="#1D1D1D", text_off="#6E6E6E", area="#D9D9D9", panel="#E6E6E6",
          bar="#BFBFBF", button="#C8C8C8", named={})
tile, hover = fill(), fill(hovered=True)
assert tile == _oanim.theme_color("toolbar.tile") and hover == _oanim.theme_color("toolbar.tile_hover"), (hex(tile),
                                                                                                         hex(hover))
assert hover != _oanim.theme_color("toolbar.menu.hover") and hover != tile, hex(hover)
assert min((hover >> s) & 0xFF for s in (16, 8, 0)) > 0xA0, hex(hover)  # a light theme's tile stays light
assert fill(active=True, hovered=True) == _oanim.theme_color("accent.toolbar.fill")
theme_set(named={"toolbar.tile_hover": "#123456"})
assert fill(hovered=True) == 0x123456
theme_set(named={}, **DARK)
assert fill(hovered=True) == _oanim.theme_color("toolbar.tile_hover")
print("toolbar tile hover: OK")

# --- A bone layer's own tabs (Armature, Bone, Bone Constraints) all in the bone groups' colour, a drawing's in another
import oanim

oanim.ops.wm.read_homefile()
_oanim.preferences_factory()
_oanim.theme_preset_set("Grey")  # the plain colours, which the numbers here are of
bone = _oanim.theme_color("layer.bone")
oanim.ops.layer.new_bone()
oanim.ops.armature.bone_add(name="arm", head_x="0.0", head_y="0.0", tail_x="1.0", tail_y="0.0")
tabs = dict(_oanim.properties_tab_colors())
assert {"Armature", "Bone", "Bone Actions", "Bone Constraints"} <= set(tabs), tabs
for label in ("Armature", "Bone", "Bone Actions", "Bone Constraints"):
    assert tabs[label] == bone, (label, hex(tabs[label]), hex(bone))
oanim.ops.layer.new()
tabs = dict(_oanim.properties_tab_colors())
assert tabs["Points"] != bone, tabs
print("bone tabs: OK")
