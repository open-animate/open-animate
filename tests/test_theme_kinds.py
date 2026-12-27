"""Theme kinds: a theme says whether it is dark, light or high contrast, and the named colours take that kind's
defaults (text on the Accent Color white in a light theme, a flipped step going darker); high contrast kinds draw the
Contrast Border. Light comes as a light theme; a theme saved before kinds is light or dark by its text.

Run with:  OpenAnimate --background --python tests/test_theme_kinds.py
"""

import json
import os
import re

import _oanim

LIGHT = dict(text="#1D1D1D", text_off="#6E6E6E", area="#D9D9D9", panel="#E6E6E6", bar="#BFBFBF", gap="#9A9A9A",
             popup="#F2F2F2", button="#C8C8C8", typed="#F7F7F7", selected="#4772B3")


def theme(**values):
    p = json.loads(_oanim.preferences_json())
    p["theme"].update(values)
    assert _oanim.preferences_load_json(json.dumps(p))
    return json.loads(_oanim.preferences_json())["theme"]


start = json.loads(_oanim.preferences_json())
try:
    # The app's Light preset is a light theme.
    factory = json.loads(_oanim.preferences_json())
    assert factory["theme"]["kind"] == "dark"

    # The same colours read as dark or light give each kind's defaults.
    theme(kind="dark", **LIGHT)
    dark_picked = _oanim.theme_color("text.picked")
    theme(kind="light")
    assert _oanim.theme_color("text.picked") == 0xFFFFFF  # on the Accent Color: white in a light theme
    assert _oanim.theme_color("text.on_accent") == 0xFFFFFF
    bright = _oanim.theme_color("text.bright")  # darker than its text (1D) in a light theme
    assert bright & 0xFF < 0x1D and bright == _oanim.color_rule("lightness(#1D1D1D, -12%)")[0], hex(bright)
    assert _oanim.theme_color("check_mark") == 0x1D1D1D
    # read as dark: lighter than its text, by the dark theme's rule
    assert dark_picked & 0xFF > 0x1D and dark_picked == _oanim.color_rule("lightness(#1D1D1D, +7.4%)")[0], hex(dark_picked)
    theme(kind="dark", text="#E6E6E6")
    assert _oanim.theme_color("text.on_accent") == 0xE6E6E6
    assert _oanim.theme_color("check_mark") == 0xFFFFFF
    print("theme kinds' defaults: OK")

    # A picked row in the Layers editor: its icons as on a dark theme's (the same as off it), light on a light theme's
    # Accent Color; a hidden layer's eye a mix of the Accent Color and the fields' colour.
    theme(kind="dark", named={}, **LIGHT)
    for on, off in (("icon.on_accent", "list.icon.quiet"), ("icon.faint_on_accent", "list.icon.faint")):
        assert _oanim.theme_color(on) == _oanim.theme_color(off), on
    theme(kind="light")
    assert _oanim.theme_color("icon.on_accent") == 0xFFFFFF
    # 47 72 B3 to F7 F7 F7: 45 and 50 along.
    # (mixes in OKLab now, fitted to the old ones: within 2 a channel)
    for name, was in (("icon.faint_on_accent", 0x96AED2),):
        now = _oanim.theme_color(name)
        assert all(abs(((now >> s) & 255) - ((was >> s) & 255)) <= 2 for s in (16, 8, 0)), (name, hex(now))
    # A picked row's names: Lists' On Picked readable on the picked rows' fill, a hidden layer's dimmer than it on
    # that fill and clearer than Text Hidden there, in every preset that comes with the app.
    for preset in [p["name"] for p in _oanim.theme_presets() if p["builtin"]]:
        _oanim.theme_preset_set(preset)
        kind = preset
        fill = _oanim.theme_color("accent.lists.picked")
        on = _oanim.theme_color("accent.lists.picked_on")
        hidden = _oanim.theme_color("text.hidden_on_accent")
        c = lambda x: _oanim.color_contrast(x, fill)
        assert c(on) >= 4.5, (kind, hex(on), c(on))
        assert c(_oanim.theme_color("text.hidden")) < c(hidden) < c(on), (kind, hex(hidden), c(hidden))
        # The Layers editor names its rows so: the active row in Lists' On Accent, the others picked in On Picked
        row = _oanim.layers_row_text
        assert row(True, True, True) == on and row(True, False, True) == _oanim.theme_color("accent.lists.on")
        assert row(True, True, False) == hidden and row(False, False, False) == _oanim.theme_color("text.hidden")
        # The clip arrow and mask symbol: clear on both picked fills while on, as a hidden layer's name while off
        symbol = _oanim.layers_symbol_color
        for back in ("accent.lists.fill", "accent.lists.picked"):
            ratio = _oanim.color_contrast(symbol(True, True), _oanim.theme_color(back))
            assert ratio >= 2.99, (kind, back, hex(symbol(True, True)), ratio)
        assert symbol(True, False) == hidden and symbol(False, False) == _oanim.theme_color("text.hidden")
        assert symbol(False, True) == _oanim.theme_color("meaning.highlight.line")
    _oanim.theme_preset_set("Default")
    named = json.loads(_oanim.preferences_json())["theme"]["named"]
    theme(named=dict(named, **{"accent.lists.picked_on": "#FFD700", "accent.lists.on": "#00FF00"}))
    assert _oanim.layers_row_text(True, True, True) == 0xFFD700, "On Picked set on its own"
    assert _oanim.layers_row_text(True, False, True) == 0x00FF00
    off_row = _oanim.layers_symbol_color(False, True)
    theme(named=dict(named, **{"icon.highlight_on_accent": "#FF00FF"}))
    assert _oanim.layers_symbol_color(True, True) == 0xFF00FF, "the symbols on picked rows set on their own"
    assert _oanim.layers_symbol_color(False, True) == off_row
    theme(named=dict(named, **{"accent.lists.picked_on": "#FFD700", "accent.lists.on": "#00FF00"}))
    # Greyed text on a picked row (Show All, a mask masking nothing): Greyed on Accent on the active row, Greyed on
    # Picked on the others' darker fill, each its own row's On faded toward its fill, so a dark Greyed on Accent set
    # for the active row can't vanish on the picked ones
    for preset in [p["name"] for p in _oanim.theme_presets() if p["builtin"]]:
        _oanim.theme_preset_set(preset)
        for active, fill, on in ((True, "accent.lists.fill", "accent.lists.on"),
                                 (False, "accent.lists.picked", "accent.lists.picked_on")):
            off = _oanim.picked_row_text(active, True)
            f = _oanim.theme_color(fill)
            assert 2.0 < _oanim.color_contrast(off, f) < _oanim.color_contrast(_oanim.theme_color(on), f), (preset, active, hex(off))
    _oanim.theme_preset_set("Default")
    assert _oanim.picked_row_text(True, True) == _oanim.theme_color("text.off_on_accent")
    assert _oanim.picked_row_text(False, True) == _oanim.theme_color("text.off_on_picked")
    assert _oanim.picked_row_text(True, False) == _oanim.theme_color("accent.lists.on")
    assert _oanim.picked_row_text(False, False) == _oanim.theme_color("accent.lists.picked_on")
    named = json.loads(_oanim.preferences_json())["theme"]["named"]
    picked_off = _oanim.picked_row_text(False, True)
    theme(named=dict(named, **{"text.off_on_accent": "#3C5D5F"}))
    assert _oanim.picked_row_text(True, True) == 0x3C5D5F
    assert _oanim.picked_row_text(False, True) == picked_off, "Greyed on Picked is its own"
    theme(named=dict(named, **{"text.off_on_picked": "#ABCDEF"}))
    assert _oanim.picked_row_text(False, True) == 0xABCDEF
    # A card list's eye and chain: off a picked row their own colours; on one, its names' colour when on and its
    # greyed names' when off, on the active row and the others alike
    theme(named=named)
    icon = _oanim.mask_row_icon
    assert icon(False, False, True, "accent.shown") == _oanim.theme_color("accent.shown")
    for active in (True, False):
        for on in (True, False):
            want = _oanim.picked_row_text(active, not on)
            assert icon(True, active, on, "icon.row_linked") == want, (active, on)
            assert icon(True, active, on, "accent.shown") == want, (active, on)
    # Search Hint: the word in an empty search or name field, its own colour following Greyed until set, checked on the
    # text field's shade; every field with a hint draws it through ui_input_with_hint, which swaps it in
    for preset in [p["name"] for p in _oanim.theme_presets() if p["builtin"]]:
        _oanim.theme_preset_set(preset)
        t = json.loads(_oanim.preferences_json())["theme"]
        off, field = _oanim.theme_color("text.off"), int(t["typed"][1:7], 16)
        if _oanim.color_contrast(off, field) >= 4.5:
            assert _oanim.theme_color("text.hint") == off, preset
        assert not [x for x in _oanim.theme_check() if x["fore"] == "text.hint" and not x["passes"]], preset
    assert [x for x in _oanim.theme_check() if x["fore"] == "text.hint" and x["back"] == "{main.field}"]
    _oanim.theme_preset_set("Default")
    named = json.loads(_oanim.preferences_json())["theme"]["named"]
    assert _oanim.field_hint_color() == _oanim.theme_color("text.hint")
    theme(named=dict(named, **{"text.hint": "#ABCDEF"}))
    assert _oanim.theme_color("text.hint") == 0xABCDEF and _oanim.theme_color("text.off") != 0xABCDEF
    assert _oanim.field_hint_color() == 0xABCDEF
    theme(named=named)
    src = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src")
    direct = []
    for root, _, files in os.walk(src):
        for f in files:
            if f.endswith((".cc", ".hh")):
                for n, line in enumerate(open(os.path.join(root, f), encoding="utf-8"), 1):
                    if "ImGui::InputTextWithHint(" in line:
                        direct.append("%s:%d" % (f, n))
    assert len(direct) == 2 and all(d.startswith("editors.cc:") for d in direct), direct
    field = open(os.path.join(src, "editors", "editors.cc"), encoding="utf-8").read()
    for body in field.split("bool ui_input_with_hint(")[1:]:
        body = body.split("\n}\n")[0]
        assert "PushStyleColor(ImGuiCol_TextDisabled, ui_field_hint_color())" in body, body
    print("search hint: OK")
    # Brush Settings' sections down the left and heading strip: Area a quarter of the way to Bar in every theme (a fixed
    # dark grey once, under Light's dark names), its names and heading readable on it
    for preset in [p["name"] for p in _oanim.theme_presets() if p["builtin"]]:
        _oanim.theme_preset_set(preset)
        t = json.loads(_oanim.preferences_json())["theme"]
        back = _oanim.theme_color("brush_settings.sections.back")
        assert back == _oanim.color_rule("mix(%s, %s, 25%%)" % (t["area"], t["bar"]))[0], (preset, hex(back))
        for fore in ("text", "brush_settings.heading"):
            assert _oanim.color_contrast(_oanim.theme_color(fore), back) >= 4.5, (preset, fore)
    assert _oanim.color_rule("mix(#303030, #1D1D1D, 25%)")[0] == 0x2B2B2B, "Default's Area and Bar keep its #2B2B2B"
    print("brush settings sections: OK")
    # Notice: the orange words under a setting and the Masking tab's Shows summary, one colour kept readable on Area,
    # where both sit (fixed once, 1.15:1 in Light); Default's orange as it was; the old brush_settings.note reads into
    # it; properties.note follows it
    for preset in [p["name"] for p in _oanim.theme_presets() if p["builtin"]]:
        _oanim.theme_preset_set(preset)
        t = json.loads(_oanim.preferences_json())["theme"]
        assert _oanim.color_contrast(_oanim.theme_color("text.notice"), int(t["area"][1:7], 16)) >= 4.5, preset
        assert _oanim.theme_color("properties.note") == _oanim.theme_color("text.notice"), preset
    assert _oanim.color_rule("readable(#FFB86C, on #303030, 4.5)")[0] == 0xFFB86C, "Default's orange as it was"
    _oanim.theme_preset_set("Default")
    named = json.loads(_oanim.preferences_json())["theme"]["named"]
    theme(named=dict(named, **{"brush_settings.note": "#123456"}))
    assert _oanim.theme_color("text.notice") == 0x123456, "the old name reads into Notice"
    theme(named=named)
    print("notice: OK")
    print("picked rows' colours: OK")

    # Brush Preview: previews draw a brush that follows the drawing colour in it (Text by default), readable on the
    # cards and wells they sit on; they have no background of their own but paint onto what is under them, and the
    # two dark wells (a shape's Brush row, the Animation preview) follow the theme's typed-field colour
    for preset in [p["name"] for p in _oanim.theme_presets() if p["builtin"]]:
        _oanim.theme_preset_set(preset)
        t = json.loads(_oanim.preferences_json())["theme"]
        assert _oanim.theme_color("brush_settings.preview") == int(t["text"][1:7], 16), preset
        assert _oanim.brush_preview_line() == _oanim.theme_color("brush_settings.preview"), preset
        assert _oanim.theme_color("brush_settings.preview.back") == int(t["typed"][1:7], 16), preset
        for back in ("card", "card.well", "brush_settings.preview.back"):
            assert _oanim.color_contrast(_oanim.theme_color("brush_settings.preview"),
                                         _oanim.theme_color(back)) >= 3.0, (preset, back)
        bad = [c for c in _oanim.theme_check() if c["fore"] == "brush_settings.preview" and not c["passes"]]
        assert not bad, (preset, bad)
    _oanim.theme_preset_set("Default")
    named = json.loads(_oanim.preferences_json())["theme"]["named"]
    theme(named=dict(named, **{"brush_settings.preview": "#ABCDEF"}))
    assert _oanim.brush_preview_line() == 0xABCDEF
    theme(named=named)
    src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "editors", "brush_editor.cc"),
               encoding="utf-8").read()
    calls = re.findall(r"preview_draw\(dl,[^;]*;", src)
    assert len(calls) >= 4, calls
    for call in calls:
        assert "preview_style(" in call and "rgb_of(" in call and "0x" not in call, call
    assert "Color{0.85f" not in src and "0x26 / 255" not in src and "0x1a / 255" not in src
    print("brush preview: OK")

    # A rule naming a colour that isn't there (once {main.typed} for {main.field}) comes out magenta: none does in any
    # built-in preset
    listed = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "ui", "ui_colors_list.hh"),
                  encoding="utf-8").read()
    names = re.findall(r'UI_COLOR\(\w+, "([^"]+)"', listed)
    assert len(names) > 100, len(names)
    for preset in [p["name"] for p in _oanim.theme_presets() if p["builtin"]]:
        _oanim.theme_preset_set(preset)
        magenta = [n for n in names if _oanim.theme_color(n) == 0xFF00FF]
        assert not magenta, (preset, magenta)
    print("every rule's names known: OK")

    # High contrast: the Contrast Border, only there.
    assert _oanim.theme_contrast_border() == -1
    theme(kind="hc_dark")
    assert _oanim.theme_contrast_border() == 0x6FC3DF
    theme(kind="hc_light")
    assert _oanim.theme_contrast_border() == 0x0F4A85
    theme(kind="hc_dark", named={"contrast_border": "#FF8800"})
    assert _oanim.theme_contrast_border() == 0xFF8800
    theme(kind="light", named={})
    assert _oanim.theme_contrast_border() == -1
    print("contrast border: OK")

    # Saved and read back; a theme without a kind takes it from its text.
    assert theme(kind="hc_light")["kind"] == "hc_light"
    p = json.loads(_oanim.preferences_json())
    del p["theme"]["kind"]
    p["theme"].update(LIGHT)
    assert _oanim.preferences_load_json(json.dumps(p))
    assert json.loads(_oanim.preferences_json())["theme"]["kind"] == "light"
    p["theme"]["text"] = "#E6E6E6"
    assert _oanim.preferences_load_json(json.dumps(p))
    assert json.loads(_oanim.preferences_json())["theme"]["kind"] == "dark"
    print("theme kind saved: OK")
finally:
    assert _oanim.preferences_load_json(json.dumps(start))
