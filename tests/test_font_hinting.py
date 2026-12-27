"""Themes > Text's Hinting (None, Slight, Full, Auto: how far letters are moved onto the pixel grid) and Subpixel
Anti-Aliasing (each pixel's red, green and blue thirds covered by their own amounts), with what every font gets
(each letter's advance rounded to a whole pixel; edge pixels raised by a gamma of 1.43): saved with the theme by name and
read back, Slight and off for a theme without them. Each letter made as FreeType makes it, in an atlas of its own
(`_oanim.font_glyph_probe`): None keeps a letter's own advance, the others round it to whole pixels; Full fits its
stems to the pixels, so far more of its ink is solid; subpixel letters differ across a pixel's thirds where a grey
one never does, with about the same ink. How it blends on screen (per colour) is drawn only in a window (checked by
hand in a private copy).

Run with:  OpenAnimate --background --python tests/test_font_hinting.py
"""

import json
import os

import _oanim

HERE = os.path.dirname(os.path.abspath(__file__))
INTER = os.path.join(HERE, "..", "data", "fonts", "Inter-Regular.ttf")
NONE, SLIGHT, FULL, AUTO = range(4)

start = json.loads(_oanim.preferences_json())


def theme_set(**kw):
    p = json.loads(_oanim.preferences_json())
    p["theme"].update(kw)
    assert _oanim.preferences_load_json(json.dumps(p))
    return json.loads(_oanim.preferences_json())["theme"]


try:
    t = json.loads(_oanim.preferences_json())["theme"]
    assert t["font_hinting"] == "Slight" and t["subpixel_aa"] is False, t
    for name in ("None", "Full", "Auto", "Slight"):
        assert theme_set(font_hinting=name)["font_hinting"] == name
    t = theme_set(font_hinting="Full", subpixel_aa=True)
    assert t["font_hinting"] == "Full" and t["subpixel_aa"] is True, t
    # A name it doesn't know keeps what was there.
    assert theme_set(font_hinting="Sharpest")["font_hinting"] == "Full"

    # Each level as FreeType makes it: advances unrounded, coverage as made.
    g = {h: _oanim.font_glyph_probe(INTER, 400, 0, "m", hinting=h, snap=False, gamma=1.0) for h in (NONE, SLIGHT, FULL, AUTO)}
    assert all(x["found"] for x in g.values()), g
    # Unhinted, the letter keeps its own advance; hinted, it is rounded to whole pixels.
    assert abs(g[NONE]["advance"] - round(g[NONE]["advance"])) > 0.05, g
    for h in (SLIGHT, FULL, AUTO):
        assert g[h]["advance"] == round(g[h]["advance"]), (h, g[h])
    # Full hinting fits the stems to the pixels: far more of the letter is solid.
    assert g[FULL]["solid_share"] > g[SLIGHT]["solid_share"] + 0.3, g
    assert g[FULL]["solid_share"] > g[NONE]["solid_share"] + 0.3, g
    # The ink stays about the same at every level (a letter moved, not made heavier).
    for h in (NONE, FULL, AUTO):
        assert abs(g[h]["ink"] - g[SLIGHT]["ink"]) < 0.1 * g[SLIGHT]["ink"], (h, g)

    # Subpixel: a pixel's thirds covered by their own amounts; a grey letter's never differ.
    grey = _oanim.font_glyph_probe(INTER, 400, 0, "m")
    lcd = _oanim.font_glyph_probe(INTER, 400, 0, "m", subpixel=True)
    assert grey["fringe"] == 0.0, grey
    assert lcd["fringe"] > 0.3, lcd
    assert abs(lcd["ink"] - grey["ink"]) < 0.1 * grey["ink"], (lcd, grey)
    assert lcd["advance"] == grey["advance"], (lcd, grey)
    # The weight still grows a subpixel letter.
    assert _oanim.font_glyph_probe(INTER, 800, 0, "m", subpixel=True)["ink"] > lcd["ink"] * 1.3

    # Every letter starts on a whole pixel: a weight and spacing that aren't whole still give whole advances (each
    # rounded, as the app's fonts are), where unrounded they fall between pixels.
    for letter in "mena":
        snapped = _oanim.font_glyph_probe(INTER, 487, 9, letter)
        loose = _oanim.font_glyph_probe(INTER, 487, 9, letter, snap=False)
        assert snapped["advance"] == round(snapped["advance"]), (letter, snapped)
        assert abs(loose["advance"] - round(loose["advance"])) > 0.05, (letter, loose)
        assert abs(snapped["advance"] - loose["advance"]) <= 0.5, (letter, snapped, loose)

    # Edge pixels raised by the 1.43 gamma: more ink and far more of it solid than coverage as FreeType made it.
    plain = _oanim.font_glyph_probe(INTER, 400, 0, "m", gamma=1.0)
    lifted = _oanim.font_glyph_probe(INTER, 400, 0, "m")
    assert lifted == _oanim.font_glyph_probe(INTER, 400, 0, "m", gamma=1.43), lifted
    assert lifted["ink"] > plain["ink"] * 1.1, (lifted, plain)
    assert lifted["solid_share"] > plain["solid_share"] + 0.15, (lifted, plain)
    assert lifted["advance"] == plain["advance"], (lifted, plain)
    # Subpixel letters take it per third too.
    assert lcd["ink"] > _oanim.font_glyph_probe(INTER, 400, 0, "m", subpixel=True, gamma=1.0)["ink"] * 1.1
finally:
    assert _oanim.preferences_load_json(json.dumps(start))
print("font_hinting: OK")
