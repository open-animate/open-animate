"""Themes > Text's Font Weight (100 Thin to 900 Black, 400 the font as it is) and Letter Spacing (percent of the
font's size, -10 to 30): saved with the theme and read back, clamped to their ends, an older theme without them
taking 400 and 0; a weight's strokes grow about 0.3 of a pixel a side per 300 (a typeface's Bold over its Regular at
the interface's size). FreeType makes the letters: a plain font's outline grown before it becomes pixels, so a heavy
weight's edges stay sharp (they went grey when its pixels were smeared outward), a variable font set to the weight on
its own axis, grown only past the axis' ends. Each letter made in an atlas of its own (`_oanim.font_glyph_probe`),
its advance unrounded and coverage as made.

Run with:  OpenAnimate --background --python tests/test_font_weight_spacing.py
"""

import json
import os

import _oanim

HERE = os.path.dirname(os.path.abspath(__file__))
INTER = os.path.join(HERE, "..", "data", "fonts", "Inter-Regular.ttf")
VARIABLE = "C:/Windows/Fonts/bahnschrift.ttf"  # a weight axis from 300 to 700

# The plain colours, which the numbers here are of.
_oanim.theme_preset_set("Grey")
start = json.loads(_oanim.preferences_json())


def theme_set(**kw):
    p = json.loads(_oanim.preferences_json())
    p["theme"].update(kw)
    assert _oanim.preferences_load_json(json.dumps(p))
    return json.loads(_oanim.preferences_json())["theme"]


try:
    t = json.loads(_oanim.preferences_json())["theme"]
    assert t["font_weight"] == 400 and t["letter_spacing"] == 0, t

    t = theme_set(font_weight=700, letter_spacing=12)
    assert t["font_weight"] == 700 and t["letter_spacing"] == 12, t
    # Clamped to the sliders' ends.
    t = theme_set(font_weight=5000, letter_spacing=-80)
    assert t["font_weight"] == 900 and t["letter_spacing"] == -10, t
    t = theme_set(font_weight=0, letter_spacing=99)
    assert t["font_weight"] == 100 and t["letter_spacing"] == 30, t

    # A theme saved before them keeps the font as it is.
    p = json.loads(_oanim.preferences_json())
    p["theme"] = {k: v for k, v in p["theme"].items() if k not in ("font_weight", "letter_spacing")}
    p["theme"]["font_weight"] = 400
    p["theme"]["letter_spacing"] = 0
    assert _oanim.preferences_load_json(json.dumps(p))
    t = theme_set(font_weight=650)
    del p["theme"]["font_weight"], p["theme"]["letter_spacing"]
    assert _oanim.preferences_load_json(json.dumps(p))
    t = json.loads(_oanim.preferences_json())["theme"]
    assert t["font_weight"] == 650, t  # left out: kept as it was, not reset

    # The weight's growth of each stroke side.
    assert _oanim.font_weight_pixels(400) == 0.0
    assert abs(_oanim.font_weight_pixels(700) - 0.3) < 1e-6
    assert abs(_oanim.font_weight_pixels(100) + 0.3) < 1e-6
    assert abs(_oanim.font_weight_pixels(900) - 0.5) < 1e-6
    assert _oanim.font_weight_pixels(2000) == _oanim.font_weight_pixels(900)
    # No fonts in a background run.
    assert _oanim.text_width("Abc") == 0.0

    # A plain font: heavier is more ink and wider by both sides' growth; the edges no softer.
    g = {w: _oanim.font_glyph_probe(INTER, w, 0, "m", snap=False, gamma=1.0) for w in (100, 400, 700, 900)}
    assert all(x["found"] and not x["weight_axis"] for x in g.values()), g
    assert g[100]["ink"] < g[400]["ink"] < g[700]["ink"] < g[900]["ink"], g
    assert abs(g[700]["advance"] - g[400]["advance"] - 0.6) < 0.05, g
    assert abs(g[100]["advance"] - g[400]["advance"] + 0.6) < 0.05, g
    assert g[700]["grown"] == _oanim.font_weight_pixels(700)
    # Grown as an outline, a heavier letter is more solid, not a wider grey edge.
    assert g[700]["solid_share"] > g[400]["solid_share"] + 0.2, g
    assert g[900]["solid_share"] > 0.45, g
    # Letter Spacing moves the advance by its share of the em, the letter itself the same.
    s = _oanim.font_glyph_probe(INTER, 400, 20, "m", snap=False, gamma=1.0)
    # (20% of the 11 pixel em, scaled with the letters, made at 13 pixels: the interface's 13.3 rounded)
    assert abs(s["advance"] - g[400]["advance"] - 0.2 * 13 * 2048 / (1984 + 494)) < 0.01, s
    assert s["ink"] == g[400]["ink"]

    # A variable font: its own weights inside its axis, grown only past the ends.
    if os.path.exists(VARIABLE):
        v = {w: _oanim.font_glyph_probe(VARIABLE, w, 0, "m", snap=False, gamma=1.0) for w in (100, 300, 400, 700, 900)}
        assert all(x["weight_axis"] for x in v.values()), v
        assert v[400]["grown"] == 0.0 and v[700]["grown"] == 0.0, v
        assert abs(v[900]["grown"] - 0.2) < 1e-5 and abs(v[100]["grown"] + 0.2) < 1e-5, v
        assert v[300]["ink"] < v[400]["ink"] < v[700]["ink"] < v[900]["ink"], v
        assert v[100]["ink"] < v[300]["ink"], v
    # Not a font.
    assert not _oanim.font_glyph_probe(os.path.join(HERE, "nothing.ttf"), 400, 0, "m")["found"]
finally:
    assert _oanim.preferences_load_json(json.dumps(start))
print("font_weight_spacing: OK")
