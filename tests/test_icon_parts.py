"""Icon parts: every coloured part of the toolbar's pictures is a named colour (icon.part.*, the weights' weight.*).
The default theme draws each as before, except a part under 3:1 on the toolbar's tile, made just readable. The
vector, raster and bone parts (and the bars down the side of each kind's tools) turn with their layer kind's colour,
keeping their lightness and colourfulness, and grey with a grey one; the motion path parts turn with the motion path
colour. Icon Saturation makes the parts more or less colourful, Keep Parts Readable keeps each 3:1 from the tile,
Parts on Accent keeps them or draws them in Toolbar Icon Picked on the picked tool's tile. A part's own change wins.

Run with:  OpenAnimate --background --python tests/test_icon_parts.py
"""

import json
import os
import math

import _oanim

PARTS = {0xCCA563: "icon.part.selection", 0xACD2C9: "icon.part.vector", 0x85C9B9: "icon.part.sculpt",
         0x5CA8AE: "icon.part.motion_path", 0x97B1BA: "icon.part.motion_path_soft", 0xD2ACB0: "icon.part.raster",
         0xD6969C: "icon.part.raster_sculpt", 0xB3D2E1: "icon.part.annotate", 0xB9AEE0: "icon.part.bones",
         0xC14244: "icon.part.cursor", 0xD62D30: "icon.part.cursor_bright", 0xCA4646: "weight.hot",
         0x52BE52: "weight.mid", 0x465ECA: "weight.cold"}
# What the default theme drew before the parts were named (the motion path's and sculpt's already turned).
BEFORE = {0x85C9B9: 0x85C9BB, 0x5CA8AE: 0x5CAEAE, 0x97B1BA: 0x97BABA, 0xD6969C: 0xD6969D}
VECTOR = [0xACD2C9, 0x85C9B9]
RASTER = [0xD2ACB0, 0xD6969C]
BONE = [0xB9AEE0]
PATH = [0x5CA8AE, 0x97B1BA]
# The plain colours, which the numbers here are of.
_oanim.theme_preset_set("Grey")
start = json.loads(_oanim.preferences_json())


def shown(rgb, on_accent=False):
    return _oanim.icon_part_shown(rgb, on_accent)[0]


def theme(**values):
    p = json.loads(json.dumps(start))
    p["theme"].update(values)
    assert _oanim.preferences_load_json(json.dumps(p))


def lab(rgb):
    def lin(c):
        c /= 255
        return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4
    r, g, b = (lin((rgb >> s) & 255) for s in (16, 8, 0))
    l = 0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b
    m = 0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b
    s = 0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b
    l, m, s = (math.copysign(abs(v) ** (1 / 3), v) for v in (l, m, s))
    return (0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
            1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
            0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s)


def hue(rgb):
    _, a, b = lab(rgb)
    return math.degrees(math.atan2(b, a))


def chroma(rgb):
    _, a, b = lab(rgb)
    return math.hypot(a, b)


def gap(x, y):
    d = (x - y) % 360
    return min(d, 360 - d)


def contrast(x, y):
    def lum(c):
        def lin(v):
            v /= 255
            return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4
        return 0.2126 * lin((c >> 16) & 255) + 0.7152 * lin((c >> 8) & 255) + 0.0722 * lin(c & 255)
    a, b = lum(x), lum(y)
    return (max(a, b) + 0.05) / (min(a, b) + 0.05)


def near(a, b, by=1):
    return all(abs(((a >> s) & 255) - ((b >> s) & 255)) <= by for s in (16, 8, 0))


def turned(parts, was, now):
    """Each part turned round OKLab's hue circle as far as the layer colour turned, its lightness and chroma kept."""
    turn = hue(now) - hue(was)
    for p in parts:
        base = BEFORE.get(p, p)
        got = shown(p)
        assert gap(hue(got), hue(base) + turn) < 2.0, (hex(p), hex(got), hue(got), hue(base) + turn)
        assert abs(lab(got)[0] - lab(base)[0]) < 0.02 and abs(chroma(got) - chroma(base)) < 0.02, (hex(p), hex(got))


try:
    tile = _oanim.color_rule("{toolbar.tile}")[0]
    # --- The default theme: every part as drawn before, but a part under 3:1 on the tile made just readable --------
    theme(named={})
    for p, name in PARTS.items():
        got, names = _oanim.icon_part_shown(p, False)
        assert names == [name], (hex(p), names)
        want = BEFORE.get(p, p)
        if contrast(want, tile) >= 3.0:
            assert got == want, (hex(p), hex(got), hex(want))
        else:
            assert 3.0 <= contrast(got, tile) < 3.1 and near(got, want, 14), (hex(p), hex(got))
        # on the picked tool's tile: kept as they are (Parts on Accent's Keep Colours)
        assert shown(p, True) == want, (hex(p), hex(shown(p, True)))
    for grey in (0xE6E6E6, 0xFFFFFF, 0x000000):
        assert _oanim.icon_part_shown(grey, False) == (grey, ["main"] if grey else []), hex(grey)
    assert shown(0x123456) == 0x123456  # not a part: as drawn
    for bar, rgb in (("vector", 0x5DB9A4), ("raster", 0xB95D66), ("bone", 0x7B5DB9)):
        assert _oanim.color_rule("{toolbar.bar.%s}" % bar)[0] == rgb, bar
    print("default parts: OK")

    # --- A layer kind's colour turns its parts, and only its parts ---------------------------------------------------
    theme(named={}, layer_vector="#3D7BFF")
    turned(VECTOR, 0x00D4A3, 0x3D7BFF)
    for p in RASTER + BONE + PATH + [0xCCA563, 0xB3D2E1]:
        assert shown(p) == BEFORE.get(p, p), ("only the vector parts", hex(p), hex(shown(p)))
    assert gap(hue(_oanim.color_rule("{toolbar.bar.vector}")[0]), hue(0x5DB9A4) + hue(0x3D7BFF) - hue(0x00D4A3)) < 2
    theme(named={}, layer_raster="#E0A030", layer_bone="#40B0FF")
    turned(RASTER, 0xCC6670, 0xE0A030)
    turned(BONE, 0xB48CF2, 0x40B0FF)
    theme(named={}, layer_vector="#808080")
    for p in VECTOR:
        g = shown(p)
        assert near(g >> 16 & 255, g >> 8 & 255, 1) and near(g >> 8 & 255, g & 255, 1), ("a grey greys them", hex(g))
    print("layer colours turn their parts: OK")

    # --- The motion path colour turns the motion path parts -------------------------------------------------------
    p = json.loads(json.dumps(start))
    p["path_color"] = "#C04DD1"
    p["theme"]["overlay"]["path"] = "#C04DD1"
    p["theme"]["named"] = {}
    assert _oanim.preferences_load_json(json.dumps(p))
    turned(PATH, 0x4D9191, 0xC04DD1)
    assert shown(0xACD2C9) == 0xACD2C9
    print("motion path parts: OK")

    # --- A part's own colour wins, and is what the picture uses ------------------------------------------------------
    theme(named={"icon.part.selection": "#FF3030", "weight.cold": "#00FFFF"})
    assert shown(0xCCA563) == 0xFF3030 and shown(0x465ECA) == 0x00FFFF
    assert shown(0xACD2C9) == 0xACD2C9
    theme(named={}, colour_blind=True)
    assert shown(0x465ECA, True) == _oanim.color_rule("{weight.cold}")[0] != 0x465ECA, "the weights follow theirs"
    print("named parts: OK")

    # --- Icon Saturation ---------------------------------------------------------------------------------------------
    theme(named={}, icon_saturation=0, parts_readable=False)
    for p in PARTS:
        g = shown(p)
        assert chroma(g) < 0.005, ("0% greys", hex(p), hex(g))
        assert abs(lab(g)[0] - lab(BEFORE.get(p, p))[0]) < 0.01, ("its lightness kept", hex(p), hex(g))
    theme(named={}, icon_saturation=150, parts_readable=False)
    for p in (0xCCA563, 0xACD2C9, 0xB9AEE0):
        assert chroma(shown(p)) > chroma(p) * 1.3, ("150% stronger", hex(p), hex(shown(p)))
    print("icon saturation: OK")

    # --- Keep Parts Readable: in a light theme every part stands 3:1 from the tile; off, as set ---------------------
    _oanim.theme_preset_set("Light")
    light_tile = _oanim.color_rule("{toolbar.tile}")[0]
    for p in PARTS:
        assert contrast(shown(p), light_tile) >= 3.0, (hex(p), hex(shown(p)), contrast(shown(p), light_tile))
    j = json.loads(_oanim.preferences_json())
    assert j["theme"]["parts_readable"] is True
    j["theme"].update(parts_readable=False, named={}, icon_saturation=100)
    assert _oanim.preferences_load_json(json.dumps(j))
    assert shown(0xCCA563) == 0xCCA563 and contrast(0xCCA563, light_tile) < 3.0
    print("keep parts readable: OK")

    # --- A picture with white parts gets its rim on a tile as light as they are, whatever its other colours (needs a
    # window: in a background run there are no pictures)
    icons = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "scripts", "icons", "toolbar")
    white = sorted(f[:-4] for f in os.listdir(icons)
                   if f.endswith(".svg") and "#ffffff" in open(os.path.join(icons, f), encoding="utf-8").read().lower())
    assert white
    if _oanim.icon_rim_shown("toolbar/" + white[0], 44, 37, 0xF4F4F4) is None:
        print("white parts' rim: skipped (no GL)")
    else:
        bare = [n for n in white if not _oanim.icon_rim_shown("toolbar/" + n, 44, 37, 0xF4F4F4)]
        assert not bare, ("no rim on a light tile", bare)
        print("white parts' rim: OK")

    # --- Parts on Accent -------------------------------------------------------------------------------------------
    theme(named={}, parts_on_accent="follow")
    picked = _oanim.color_rule("{toolbar.icon_picked}")[0]
    for p in PARTS:
        assert shown(p, True) == picked, (hex(p), hex(shown(p, True)))
        assert shown(p, False) != picked or p == 0xFFFFFF
    print("parts on accent: OK")

    # --- Saved and opened ------------------------------------------------------------------------------------------
    theme(named={}, icon_saturation=140, parts_readable=False, parts_on_accent="follow", icon_rim=30)
    t = json.loads(_oanim.preferences_json())["theme"]
    assert (t["icon_saturation"], t["parts_readable"], t["parts_on_accent"], t["icon_rim"]) == (140, False, "follow", 30), t
    theme(icon_saturation=1e9, icon_rim=-5, parts_on_accent="nonsense")
    t = json.loads(_oanim.preferences_json())["theme"]
    # out of range clamped; a choice it doesn't know left as it was
    assert t["icon_saturation"] == 200 and t["icon_rim"] == 0 and t["parts_on_accent"] == "follow", t
    print("saved: OK")
finally:
    assert _oanim.preferences_load_json(json.dumps(start))
print("icon_parts OK")
