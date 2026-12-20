"""Theme starting points (theme stage 8): the presets pass Check Theme, New Theme from a base colour, an accent and a
contrast, Follow Contrast Themes from Windows' contrast colours, design tokens out and back in, and a code editor
theme's accent places, meanings and focus taken on import."""

import json
import os
import shutil
import tempfile

import _oanim

TMP = tempfile.mkdtemp(prefix="oanim_theme_start_")
start = json.loads(_oanim.preferences_json())


def prefs_set(**kw):
    p = json.loads(_oanim.preferences_json())
    p.update(kw)
    assert _oanim.preferences_load_json(json.dumps(p))


def failing():
    return [(c["fore"], round(c["contrast"], 2)) for c in _oanim.theme_check() if not c["passes"]]


def write(name, text):
    path = os.path.join(TMP, name)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)
    return path


try:
    _oanim.preferences_factory()

    # --- Every preset that comes with the app passes Check Theme, but for three colours Default chooses quieter: the
    # words on a switched-on button, the word in an empty field and the icons on a picked row. Grey and Light pass in
    # each kind too.
    QUIETER = {"Default": ["accent.buttons.on", "text.hint", "icon.on_accent"]}
    for p in _oanim.theme_presets():
        if p["builtin"]:
            _oanim.theme_preset_set(p["name"])
            assert [f for f, _ in failing()] == QUIETER.get(p["name"], []), (p["name"], failing())
    for kind in ["dark", "light", "hc_dark", "hc_light"]:
        _oanim.theme_preset_set("Grey" if kind in ("dark", "hc_dark") else "Light")
        t = json.loads(_oanim.preferences_json())["theme"]
        t["kind"] = kind
        prefs_set(theme=t)
        assert failing() == [], (kind, failing())
    # An accent mark already readable is left exactly as the accent
    _oanim.theme_preset_set("Light")
    t = json.loads(_oanim.preferences_json())["theme"]
    t["selected"] = "#203A80"
    prefs_set(theme=t)
    assert _oanim.theme_color("area.accent") == 0x203A80
    print("presets pass: OK")

    # --- New Theme from colours: dark or light by its base, readable at every contrast
    _oanim.preferences_factory()
    last = {}
    for base, light in [(0x1E1E2E, False), (0x0B1B3A, False), (0xF4ECD8, True), (0xFFFFFF, True), (0x000000, False),
                        (0x7A1F1F, False), (0xC0D0C0, True)]:
        for contrast in (0, 50, 100):
            name = _oanim.theme_from_colours("Made %06X %d" % (base, contrast), base, 0xE0A020, contrast)
            t = json.loads(_oanim.preferences_json())["theme"]
            assert t["kind"] == ("light" if light else "dark"), (base, t["kind"])
            assert t["area"] == "#%06X" % base and t["selected"] == "#E0A020", t
            assert failing() == [], (hex(base), contrast, failing())
            text_on_area = _oanim.color_contrast(int(t["text"][1:], 16), base)
            assert text_on_area >= 6.99 or base in (0x7A1F1F,), (hex(base), contrast, text_on_area)
            last[contrast] = text_on_area
        # More contrast: text stands out at least as much
        assert last[100] >= last[0] - 0.01, (hex(base), last)
    assert json.loads(_oanim.preferences_json())["theme_preset"] == "Made C0D0C0 100"
    # Made again under the same name: one preset, replaced
    _oanim.theme_from_colours("Made C0D0C0 100", 0x202020, 0x3080FF, 30)
    users = [x["name"] for x in _oanim.theme_presets() if not x["builtin"]]
    assert users.count("Made C0D0C0 100") == 1, users
    assert json.loads(_oanim.preferences_json())["theme"]["area"] == "#202020"
    # A built-in's name isn't taken
    assert _oanim.theme_from_colours("Default", 0x202020, 0x3080FF, 30) == "Default (new)"
    print("new theme from colours: OK")

    # --- Follow Contrast Themes: Windows' colours while one is on, the preset before when it goes off
    _oanim.preferences_factory()
    _oanim.theme_preset_set("Site")
    night = {"window": 0x000000, "window_text": 0xFFFFFF, "highlight": 0x8080FF, "highlight_text": 0x000000,
             "gray_text": 0xA0A0A0, "button_face": 0x101010, "button_text": 0xFFFF00, "hot_light": 0x40C0FF}
    assert not _oanim.theme_follow_contrast(True, night)  # off: nothing
    prefs_set(theme_follow_contrast=True)
    assert _oanim.theme_follow_contrast(True, night)
    p = json.loads(_oanim.preferences_json())
    assert p["theme_preset"] == "Windows Contrast" and p["theme_before_contrast"] == "Site", p["theme_preset"]
    t = p["theme"]
    assert t["kind"] == "hc_dark" and t["area"] == "#000000" and t["panel"] == "#000000", t
    assert t["text"] == "#FFFFFF" and t["text_off"] == "#A0A0A0" and t["selected"] == "#8080FF"
    assert t["button"] == "#101010"
    assert _oanim.theme_color("text.on_accent") == 0x000000
    assert _oanim.theme_color("button.text") == 0xFFFF00
    assert _oanim.theme_color("panel.accent") == 0x40C0FF and _oanim.theme_color("list.accent") == 0x40C0FF
    assert _oanim.theme_color("panel.off") == 0xA0A0A0
    assert not _oanim.theme_follow_contrast(True, night)  # the same again: no change
    # Follow System doesn't switch away from it
    prefs_set(theme_follow_system=True)
    assert not _oanim.theme_follow_system(False)
    # Windows' colours changed: made again
    night["hot_light"] = 0xFFC040
    assert _oanim.theme_follow_contrast(True, night)
    assert _oanim.theme_color("area.accent") == 0xFFC040
    users = [x["name"] for x in _oanim.theme_presets() if not x["builtin"]]
    assert users.count("Windows Contrast") == 1, users
    # A light one
    day = dict(night, window=0xFFFFFF, window_text=0x000000, button_face=0xF0F0F0, button_text=0x000000)
    _oanim.theme_follow_contrast(True, day)
    assert json.loads(_oanim.preferences_json())["theme"]["kind"] == "hc_light"
    # Off: the preset before
    assert _oanim.theme_follow_contrast(False, day)
    assert json.loads(_oanim.preferences_json())["theme_preset"] == "Site"
    assert not _oanim.theme_follow_contrast(False, day)
    print("follow contrast themes: OK")

    # --- Design tokens: out and back in
    _oanim.preferences_factory()
    _oanim.theme_preset_set("Grey")
    tokens = json.loads(_oanim.theme_tokens_export())
    assert tokens["main"]["area"] == {"$type": "color", "$value": "#303030", "$description": "Area"}, tokens["main"]
    assert tokens["$extensions"]["org.openanimate.theme"]["kind"] == "dark"
    off = tokens["panel"]["icon-off"]
    assert off["$type"] == "color" and off["$value"].startswith("#") and len(off["$value"]) == 7, off
    assert off["$extensions"]["org.openanimate.rule"] == _oanim.theme_color_rule("panel.icon.off"), off
    assert "text" in tokens["ui"] and "fill" in tokens["accent"] and "lists-fill" in tokens["accent"], tokens["accent"]
    assert sum(len(g) for k, g in tokens.items() if not k.startswith("$") and k != "main") == \
        len(_oanim.theme_colors())
    # Back in, unchanged: a preset of its own with no colour of its own changed
    path = write("Default Again.tokens.json", json.dumps(tokens))
    got = _oanim.theme_import(path)
    assert got[0]["name"] == "Default Again" and got[0]["matched"] == got[0]["total"], got
    t = json.loads(_oanim.preferences_json())["theme"]
    assert t["named"] == {} and t["area"] == "#303030", t["named"]
    # A changed theme comes back changed, and only where it is
    t["named"] = {"panel.text": "#FF0000", "*.icon.off": "mix({main.area}, #FFFFFF, 30%)"}
    t["area"] = "#252530"
    prefs_set(theme=t)
    path = write("Changed.tokens.json", _oanim.theme_tokens_export())
    _oanim.theme_preset_set("Light")
    _oanim.theme_import(path)
    t = json.loads(_oanim.preferences_json())["theme"]
    assert t["area"] == "#252530" and t["kind"] == "dark", t["area"]
    assert t["named"]["panel.text"] == "#FF0000", t["named"]
    assert _oanim.theme_color("list.icon.off") == _oanim.color_rule("mix(#252530, #FFFFFF, 30%)")[0]
    assert set(t["named"]) == {"panel.text"} | set(n for n in t["named"] if n.endswith("icon.off")), t["named"]
    # From another tool: plain values and aliases, no rules
    path = write("other.tokens.json", json.dumps({
        "main": {"area": {"$type": "color", "$value": "#F0F0F0"}, "text": {"$type": "color", "$value": "#101010"}},
        "panel": {"quiet": {"$type": "color", "$value": "{list.text}"},
                  "accent": {"$type": "color", "$value": "#AA2200"}},
        "brand": {"thing": {"$type": "color", "$value": "#123456"}}}))
    got = _oanim.theme_import(path)
    t = json.loads(_oanim.preferences_json())["theme"]
    assert t["kind"] == "light" and t["area"] == "#F0F0F0", t
    assert t["named"] == {"panel.quiet": "{list.text}", "panel.accent": "#AA2200"}, t["named"]
    try:
        _oanim.theme_import(write("none.tokens.json", json.dumps({"brand": {"x": {"$value": "#000000"}}})))
        raise AssertionError("imported tokens of nothing ours")
    except ValueError as e:
        assert "none of the interface" in str(e), str(e)
    print("design tokens: OK")

    # --- A code editor theme: each place's accent, its meanings and its focus
    path = write("places.json", json.dumps({"name": "Places", "type": "dark", "colors": {
        "editor.background": "#1E1E1E", "list.activeSelectionBackground": "#094771",
        "list.activeSelectionForeground": "#FFFFFF", "button.background": "#0E639C", "tab.activeBackground": "#2D2D2D",
        "editorWarning.foreground": "#CCA700", "editorError.foreground": "#F14C4C", "focusBorder": "#007FD4"}}))
    _oanim.theme_import(path)
    n = json.loads(_oanim.preferences_json())["theme"]["named"]
    assert n["accent.lists.fill"] == "#094771" and n["accent.lists.on"] == "#FFFFFF", n
    assert n["accent.buttons.fill"] == "#0E639C" and n["accent.tabs.fill"] == "#2D2D2D", n
    assert n["meaning.warning"] == "#CCA700" and n["meaning.error"] == "#F14C4C" and n["focus"] == "#007FD4", n
    assert _oanim.theme_color("focus") == 0x007FD4
    print("import places: OK")
finally:
    assert _oanim.preferences_load_json(json.dumps(start))
    shutil.rmtree(TMP, ignore_errors=True)
