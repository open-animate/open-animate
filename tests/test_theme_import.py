"""Import Theme...: a code editor's colour theme (.json, comments and trailing commas allowed, "include" followed at most
8 deep, loops refused) or a .vsix package of them made into presets of our own: each of our colours from the first part
the theme sets, a see-through one laid over what it sits on, the rest worked out; the kind from the package's uiTheme or
the theme's type. Syntax colours are left out. Every file here is written by the test.

Run with:  OpenAnimate --background --python tests/test_theme_import.py
"""

import json
import os
import shutil
import tempfile
import zipfile

import _oanim

TMP = tempfile.mkdtemp(prefix="oa_theme_import_")


def write(name, text):
    path = os.path.join(TMP, name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)
    return path


def theme():
    return json.loads(_oanim.preferences_json())


def refused(path, words):
    try:
        _oanim.theme_import(path)
    except ValueError as e:
        assert words in str(e), str(e)
        return
    raise AssertionError("imported " + path)


start = theme()
try:
    _oanim.preferences_factory()
    _oanim.theme_preset_set("Grey")  # what imported dark themes start from
    factory = theme()["theme"]

    # Comments and trailing commas, as such files are written; strings keep what looks like either.
    assert json.loads(_oanim.json_relaxed('{"a": "x // y, }", /* c */ "b": [1, 2,], // d\n}')) == \
        {"a": "x // y, }", "b": [1, 2]}
    assert json.loads(_oanim.json_relaxed('\ufeff{"a": "q\\"/*", "b": 1,\n/* last */ }')) == {"a": 'q"/*', "b": 1}

    # A dark theme on a base it includes: its own colours win, a see-through one laid over its background.
    write("themes/base.json", """{
      // the base
      "colors": {"editor.background": "#101820", "editor.foreground": "#aabbcc", "sideBar.background": "#202020",},
      "tokenColors": [{"scope": "comment", "settings": {"foreground": "#00ff00"}}],
    }""")
    night = write("themes/night.json", """{
      "name": "Night Sky",
      "type": "dark",
      "include": "./base.json",
      "colors": {
        "editor.foreground": "#ddeeff",
        "list.activeSelectionBackground": "#ff000080", /* half see-through, over the sidebar */
        "input.background": "#123",
        "button.foreground": "#FFFFFFFF",
        "terminal.ansiGreen": "#33cc66",
        "contrastBorder": "#ff00ff",
      },
    }""")
    got = _oanim.theme_import(night)
    assert got == [{"name": "Night Sky", "kind": "dark", "matched": 12, "total": 27}], got
    p = theme()
    assert p["theme_preset"] == "Night Sky", p["theme_preset"]
    t = p["theme"]
    assert t["kind"] == "dark"
    assert t["area"] == "#101820" and t["panel"] == "#202020" and t["text"] == "#DDEEFF", t
    assert t["selected"] == "#901010", t["selected"]  # #ff0000 at 50% over #202020
    assert t["typed"] == t["button"] == "#112233" and t["layer_vector"] == "#33CC66", t
    assert t["gap"] == "#FF00FF", t["gap"]  # contrastBorder stands for the gaps when nothing else does
    # The lists' accent fill from the list selection, laid over the panel; the buttons' On Accent from the button's
    assert t["named"] == {"text.on_accent": "#FFFFFF", "contrast_border": "#FF00FF", "accent.lists.fill": "#901010",
                          "accent.buttons.on": "#FFFFFF"}, t["named"]
    # Worked out: the greyed text halfway to the background, the popup the panel's.
    assert t["text_off"] == "#818E9B" and t["popup"] == "#202020", (t["text_off"], t["popup"])
    assert t["layer_raster"] == factory["layer_raster"]  # unset: the base preset's
    assert _oanim.theme_color("text.on_accent") == 0xFFFFFF
    assert "#00FF00" not in json.dumps(t)  # syntax colours left out
    print("theme with an include: OK")

    # Imported again: the same preset replaced, not a second.
    write("themes/night.json", open(night, encoding="utf-8").read().replace("#33cc66", "#44dd77"))
    _oanim.theme_import(night)
    users = [x["name"] for x in _oanim.theme_presets() if not x["builtin"]]
    assert users.count("Night Sky") == 1, users
    assert theme()["theme"]["layer_vector"] == "#44DD77"
    assert "Night Sky" not in theme()["theme_changes"]

    # Kind from the colours when nothing says; a name of the app's own presets kept apart.
    pale = write("Light.json", '{"colors": {"editor.background": "#fafafa", "editor.foreground": "#222222"}}')
    got = _oanim.theme_import(pale)
    assert got[0]["name"] == "Light (imported)" and got[0]["kind"] == "light", got
    assert theme()["theme"]["typed"] == "#FDFDFD", theme()["theme"]["typed"]
    print("kind and name: OK")

    # Includes: a loop refused, more than 8 deep refused, 8 followed.
    write("loop/a.json", '{"include": "b.json", "colors": {"editor.background": "#000000"}}')
    write("loop/b.json", '{"include": "./sub/../a.json"}')
    refused(os.path.join(TMP, "loop", "a.json"), "loop")
    for i in range(10):
        write(f"deep/t{i}.json", json.dumps({"include": f"t{i + 1}.json"} if i < 9 else
                                            {"colors": {"editor.background": "#334455"}}))
    refused(os.path.join(TMP, "deep", "t0.json"), "8 deep")
    assert _oanim.theme_import(os.path.join(TMP, "deep", "t1.json"))[0]["matched"] == 1
    refused(write("none.json", '{"tokenColors": []}'), "none of the interface")
    refused(write("bad.json", '{"colors": '), "isn't JSON")
    refused(os.path.join(TMP, "missing.json"), "can't read")
    print("includes: OK")

    # A .vsix: each theme it lists, its kind from uiTheme, a label to be translated named by the theme.
    vsix = os.path.join(TMP, "pack.vsix")
    with zipfile.ZipFile(vsix, "w") as z:
        z.writestr("extension/package.json", json.dumps({"contributes": {"themes": [
            {"label": "Pack Dark", "uiTheme": "vs-dark", "path": "./themes/dark.json"},
            {"label": "%pack.contrast%", "uiTheme": "hc-light", "path": "./themes/contrast.json"},
            {"label": "Gone", "uiTheme": "vs", "path": "./themes/gone.json"},
        ]}}))
        z.writestr("extension/themes/dark.json", '{"include": "common.json", "colors": {"editor.background": "#1e1e1e",}}')
        z.writestr("extension/themes/common.json", '// shared\n{"colors": {"editor.foreground": "#cccccc"}}')
        z.writestr("extension/themes/contrast.json", json.dumps({"name": "Pack Contrast", "colors": {
            "editor.background": "#ffffff", "contrastBorder": "#0000aa", "icon.foreground": "#101010"}}))
    got = _oanim.theme_import(vsix)
    assert [(g["name"], g["kind"]) for g in got] == [("Pack Dark", "dark"), ("Pack Contrast", "hc_light")], got
    assert theme()["theme_preset"] == "Pack Dark"
    _oanim.theme_preset_set("Pack Contrast")
    t = theme()["theme"]
    assert t["kind"] == "hc_light" and t["named"]["contrast_border"] == "#0000AA", t
    assert _oanim.theme_contrast_border() == 0x0000AA
    assert t["named"]["icon"] == "#101010"
    with zipfile.ZipFile(os.path.join(TMP, "empty.vsix"), "w") as z:
        z.writestr("extension/package.json", "{}")
    refused(os.path.join(TMP, "empty.vsix"), "no colour themes")
    refused(write("fake.vsix", "not a zip"), "isn't a zip")
    # A label or a kind that isn't text: as if left out.
    for odd in (None, 5, [], {"a": 1}, True):
        with zipfile.ZipFile(os.path.join(TMP, "odd.vsix"), "w") as z:
            z.writestr("extension/package.json", json.dumps({"contributes": {"themes": [
                {"label": odd, "uiTheme": odd, "path": "./night.json"}]}}))
            z.writestr("extension/night.json", '{"name": "Night", "type": "dark", "colors": {"editor.background": "#101820"}}')
        got = _oanim.theme_import(os.path.join(TMP, "odd.vsix"))
        assert len(got) == 1 and got[0]["name"].startswith("Night") and got[0]["kind"] == "dark", (odd, got)
    print("vsix: OK")
finally:
    assert _oanim.preferences_load_json(json.dumps(start))
    shutil.rmtree(TMP, ignore_errors=True)
