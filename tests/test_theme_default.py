"""What the app starts with: the Default preset (its own colours, over Grey, the colours as they are declared), which
Load Factory Preferences brings back. Imported and made themes start from Grey, so nothing of Default's shows in them;
and preferences from when Grey was called Default keep their colours.

Run with:  OpenAnimate --background --python tests/test_theme_default.py
"""

import json
import os
import tempfile

import _oanim


def prefs():
    return json.loads(_oanim.preferences_json())


start = prefs()
try:
    # --- The app starts with Default, and factory preferences bring it back.
    assert start["theme_preset"] == start["theme_dark_preset"] == "Default"
    names = [t["name"] for t in _oanim.theme_presets() if t["builtin"]]
    assert names[0] == "Default" and "Grey" in names, names
    default = start["theme"]
    assert (default["area"], default["selected"], default["font_weight"]) == ("#25262B", "#85BDB3", 425), default
    assert default["named"]["accent.fill"] == "#398E91" and default["overlay"]["handle"] == "#4BC3A0"
    assert _oanim.theme_color("accent.fill") == 0x398E91
    _oanim.theme_preset_set("Grey")
    grey = prefs()["theme"]
    assert (grey["area"], grey["selected"], grey["named"], grey["font_weight"]) == ("#303030", "#4772B3", {}, 400)
    assert grey["overlay"]["handle"] == "#FF9D9D" and "Default" not in prefs()["theme_changes"]
    _oanim.preferences_factory()
    assert prefs()["theme"] == default and prefs()["theme_preset"] == "Default"
    print("the app starts with Default: OK")

    # --- Every colour Default changes is one there is, its rule read.
    known = {c["name"] for c in _oanim.theme_colors()}
    assert set(default["named"]) <= known, set(default["named"]) - known
    for name, rule in default["named"].items():
        assert _oanim.theme_color(name) == int(rule[1:7], 16), (name, rule)
    print("Default's own colours all show: OK")

    # --- Light is Default turned light: its letters and icons set the same way, its colours all known ones, pale cool
    # greys under Default's blue, and words easy to read on every ground.
    _oanim.theme_preset_set("Light")
    light = prefs()["theme"]
    for key in ("font", "font_weight", "letter_spacing", "icon_rim", "icon_saturation", "overlay"):
        assert light[key] == default[key], (key, light[key], default[key])
    assert (light["kind"], light["area"], light["text"], light["selected"]) == ("light", "#E6E9EF", "#4C4F69", "#2A7F8C")
    assert set(light["named"]) <= known, set(light["named"]) - known
    for ground in ("main.area", "main.panel", "main.bar", "accent.lists.fill", "accent.buttons.fill", "accent.fill"):
        back = _oanim.color_rule("{%s}" % ground)[0]
        assert _oanim.color_contrast(_oanim.theme_color("text"), back) >= 4.5, ground
    assert [c["fore"] for c in _oanim.theme_check() if not c["passes"]] == []
    print("Light is Default turned light: OK")

    # --- The other presets, and themes made or imported, have none of Default's own.
    assert names == ["Default", "Light", "Site", "Grey"], names
    _oanim.theme_preset_set("Site")
    t = prefs()["theme"]
    assert t["named"] == {} and t["font_weight"] == 400 and t["icon_rim"] == 100.0, t
    for base, weight in ((0x202020, 400), (0xE8E8E8, 400)):
        _oanim.theme_preset_set(_oanim.theme_from_colours("Plain %06X" % base, base, 0x3080FF, 30))
        t = prefs()["theme"]
        assert t["font_weight"] == weight and t["icon_rim"] == 100.0 and "brush_settings.eye" not in t["named"], t
    made = _oanim.theme_from_colours("Made", 0x202020, 0x3080FF, 30)
    _oanim.theme_preset_set(made)
    t = prefs()["theme"]
    assert "accent.lists.fill" not in t["named"] and t["font_weight"] == 400 and t["overlay"]["handle"] == "#FF9D9D"
    with tempfile.TemporaryDirectory() as folder:
        path = os.path.join(folder, "plain.json")
        with open(path, "w", encoding="utf-8") as f:
            json.dump({"name": "Plain", "type": "dark", "colors": {"editor.background": "#101010"}}, f)
        _oanim.theme_import(path)
    t = prefs()["theme"]
    assert "playhead" not in t["named"] and t["font_weight"] == 400 and t["overlay"]["handle"] == "#FF9D9D", t
    print("made and imported themes start from Grey: OK")

    # --- Version 1, where Grey was Default: picked, changed while another is picked, and followed.
    _oanim.theme_preset_set("Grey")
    old = prefs()
    assert old["version"] == 2
    old.update(version=1, theme=dict(grey, area="#313131"), theme_preset="Default", theme_changes={})
    _oanim.preferences_factory()
    assert _oanim.preferences_load_json(json.dumps(old))
    p = prefs()
    assert p["theme_preset"] == "Grey" and p["theme"]["area"] == "#313131" and p["theme_dark_preset"] == "Default"
    assert list(p["theme_changes"]) == ["Grey"], p["theme_changes"]
    old.update(theme_preset="Light", theme_changes={"Default": {"kind": "dark", "area": "#323232"}},
               theme_follow_system=True)
    _oanim.preferences_factory()
    assert _oanim.preferences_load_json(json.dumps(old))
    assert prefs()["theme_dark_preset"] == "Grey"
    _oanim.theme_preset_set("Grey")
    assert prefs()["theme"]["area"] == "#323232"
    # Another preset's colours kept as a preset's changes go, a change or two stays.
    light_changes = {k: grey[k] for k in ("text", "text_off", "area", "panel", "bar", "gap", "popup", "button", "typed",
                                          "selected", "accent")}
    old.update(theme_preset="Site", theme=dict(old["theme"]), theme_follow_system=False,
               theme_changes={"Light": dict(light_changes, kind="dark"), "Default": {"kind": "dark", "bar": "#111111"}})
    _oanim.preferences_factory()
    assert _oanim.preferences_load_json(json.dumps(old))
    assert "Light" not in prefs()["theme_changes"] and prefs()["theme_changes"]["Grey"]["bar"] == "#111111"
    # What an older file's theme leaves out is Grey's, not Default's.
    old.update(theme_changes={}, theme_preset="Default", theme={"kind": "dark", "area": "#333333"})
    _oanim.preferences_factory()
    assert _oanim.preferences_load_json(json.dumps(old))
    assert prefs()["theme"] == dict(grey, area="#333333"), prefs()["theme"]
    # Saved again, it is version 2: Default is the new one from then on.
    _oanim.preferences_factory()
    new = prefs()
    assert _oanim.preferences_load_json(json.dumps(new)) and prefs()["theme_preset"] == "Default"
    print("older preferences keep their colours: OK")

    # --- Pointing at presets in the list shows them; the one picked leaves nothing of itself in the one before.
    _oanim.preferences_factory()
    _oanim.preferences_preset_point("Light")
    assert prefs()["theme"]["area"] == "#E6E9EF"
    _oanim.preferences_preset_point("Site")
    _oanim.preferences_preset_point("")
    assert prefs()["theme"] == default
    _oanim.preferences_preset_point("Light")
    assert _oanim.preferences_preset_pick("Light")
    assert prefs()["theme_preset"] == "Light" and list(prefs()["theme_changes"]) == [], prefs()["theme_changes"]
    _oanim.preferences_preset_point("Default")
    assert _oanim.preferences_preset_pick("Default") and prefs()["theme"] == default
    print("a preset pointed at isn't a change: OK")
finally:
    assert _oanim.preferences_load_json(json.dumps(start))
print("theme default tests passed")
