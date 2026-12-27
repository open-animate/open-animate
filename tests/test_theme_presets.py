"""Theme presets keep their changes: a colour changed on one preset stays with it while another is picked and comes
back with it, saved in the preferences as only what differs; preferences from before keep their changes the same way.
Follow System picks the Dark or Light Preset for Windows' mode.

Run with:  OpenAnimate --background --python tests/test_theme_presets.py
"""

import json

import _oanim


def prefs():
    return json.loads(_oanim.preferences_json())


def load(p):
    assert _oanim.preferences_load_json(json.dumps(p))


def change(**values):
    p = prefs()
    p["theme"].update(values)
    load(p)


start = prefs()
try:
    _oanim.preferences_factory()
    names = [t["name"] for t in _oanim.theme_presets()]
    assert names[:4] == ["Default", "Light", "Site", "Grey"], names
    assert [t["kind"] for t in _oanim.theme_presets()][:4] == ["dark", "light", "dark", "dark"]

    # A change on Default stays with Default while Grey is picked, and comes back with it.
    change(area="#123456", named={"list.row_alt": "#654321"})
    _oanim.theme_preset_set("Grey")
    p = prefs()
    assert p["theme_preset"] == "Grey" and p["theme"]["area"] == "#303030", p["theme"]["area"]
    assert p["theme"]["named"] == {}
    kept = p["theme_changes"]["Default"]
    assert kept["area"] == "#123456" and kept["named"] == {"list.row_alt": "#654321"}, kept
    assert "text" not in kept and kept["kind"] == "dark", kept  # only what differs, and the kind
    assert "Grey" not in p["theme_changes"]
    change(text="#FFFFFF")
    _oanim.theme_preset_set("Default")
    p = prefs()
    assert p["theme"]["area"] == "#123456" and p["theme"]["named"] == {"list.row_alt": "#654321"}
    assert _oanim.theme_color("list.row_alt") == 0x654321
    assert p["theme_changes"]["Grey"]["text"] == "#FFFFFF"
    print("presets keep their changes: OK")

    # Saved and read back: the picked one's changes in the theme, the others' kept.
    load(p)
    _oanim.theme_preset_set("Grey")
    assert prefs()["theme"]["text"] == "#FFFFFF"
    _oanim.theme_preset_set("Light")
    assert prefs()["theme"]["kind"] == "light" and prefs()["theme"]["text"] == "#4C4F69"
    _oanim.theme_preset_set("No Such Preset")
    assert prefs()["theme_preset"] == "Default"
    print("preset changes saved: OK")

    # Preferences from before: a full theme differing from its preset keeps the difference as that preset's changes.
    _oanim.preferences_factory()
    old = prefs()
    del old["theme_changes"]
    old["theme_preset"] = "Site"
    old["theme"].update(dict(text="#EEF1F7", text_off="#9AA3B5", area="#161B26", panel="#1C2331", bar="#0F131B",
                             gap="#0B0E14", popup="#1A1F2A", button="#2A3344", typed="#0F131B", selected="#8B56DD",
                             layer_vector="#44C79A", layer_raster="#F8657F", layer_bone="#A77BE8",
                             accent="#00FF00"))
    del old["theme"]["kind"]
    del old["theme"]["overlay"]
    load(old)
    site = prefs()["theme_changes"]["Site"]
    assert site["accent"] == "#00FF00" and "area" not in site, site
    print("older preferences' changes: OK")

    # Follow System.
    _oanim.preferences_factory()
    assert not _oanim.theme_follow_system(False)  # off: nothing
    p = prefs()
    p["theme_follow_system"] = True
    p["theme_light_preset"] = "Light"
    p["theme_dark_preset"] = "Grey"
    load(p)
    assert _oanim.theme_follow_system(False) and prefs()["theme_preset"] == "Light"
    assert not _oanim.theme_follow_system(False)  # already Light
    assert _oanim.theme_follow_system(True) and prefs()["theme_preset"] == "Grey"
    p = prefs()
    p["theme_light_preset"] = "Gone"
    load(p)
    assert not _oanim.theme_follow_system(False) and prefs()["theme_preset"] == "Grey"  # no such preset: kept
    print("follow system: OK")
finally:
    load(start)
