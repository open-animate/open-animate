"""Preferences' colour tools (theme stage 7): Check Theme's readability pairs by WCAG 2's contrast, Fix's readable rule
(raised, never wrapped twice), All Colours' tree of what each colour follows, Set Matching's wildcard names, rules
that would loop refused, and the per-surface rows found by a search."""

import json

import _oanim

start = json.loads(_oanim.preferences_json())


def theme_set(**colours):
    p = json.loads(_oanim.preferences_json())
    p["theme"] = dict(start["theme"], **colours)
    assert _oanim.preferences_load_json(json.dumps(p))


def check(name):
    for c in _oanim.theme_check():
        if c["fore"] == name:
            return c
    raise AssertionError("no pair for " + name)


try:
    # --- Check Theme: each surface's words, icons and marks, never Off or Faint
    theme_set(named={})
    pairs = {c["fore"]: c for c in _oanim.theme_check()}
    assert pairs["panel.text"]["ratio"] == 4.5 and pairs["panel.text"]["back"] == "{main.panel}"
    assert pairs["toolbar.icon"]["ratio"] == 3 and pairs["toolbar.icon"]["icon"]
    assert pairs["accent.lists.on"]["back"] == "{accent.lists.fill}"
    assert pairs["meaning.error.text"]["ratio"] == 4.5
    assert not any(n.endswith((".off", ".faint")) for n in pairs), [n for n in pairs if n.endswith(".off")]
    assert pairs["panel.text"]["passes"] and pairs["panel.text"]["contrast"] > 4.5
    print("check theme: OK")

    # --- Fix: text the colour of its panel fails, and Fix's rule makes it pass
    theme_set(named={"panel.text": "{main.panel}"})
    bad = check("panel.text")
    assert not bad["passes"] and bad["contrast"] < 1.01, bad
    fix = _oanim.theme_fix_rule("panel.text")
    assert fix == "readable({main.panel}, on {main.panel}, 4.5)", fix
    theme_set(named={"panel.text": fix})
    fixed = check("panel.text")
    assert fixed["passes"] and fixed["contrast"] >= 4.49, fixed
    # Fixed again: the ratio raised, never a readable() inside another
    assert _oanim.theme_fix_rule("panel.text") == fix
    theme_set(named={"panel.text": "readable({main.panel}, on {main.panel}, 2)"})
    assert _oanim.theme_fix_rule("panel.text") == fix, _oanim.theme_fix_rule("panel.text")
    # A colour drawn on several backgrounds that fails on a later one is made readable there too
    of_preview = lambda: [c for c in _oanim.theme_check() if c["fore"] == "brush_settings.preview"]
    named = {"card.well": "#757679", "card": "#25262B", "brush_settings.preview.back": "#18191E", "brush_settings.preview": "#CECECE"}
    theme_set(named=named)
    assert [c["passes"] for c in of_preview()] == [True, True, False], of_preview()
    theme_set(named=dict(named, **{"brush_settings.preview": _oanim.theme_fix_rule("brush_settings.preview")}))
    assert all(c["passes"] for c in of_preview()), of_preview()
    # A see-through colour is judged as it shows on its background
    theme_set(named={"panel.text": "alpha({text}, 20%)"})
    assert not check("panel.text")["passes"]
    # A colour with no background to read on has no Fix
    assert _oanim.theme_fix_rule("panel.off") == ""
    print("fix: OK")

    # --- Fix All never leaves anything harder to read: a colour others follow, fixed for the one light place it is drawn on, would
    # darken them all on their dark panels, and one drawn on light and dark both would be worse on the other
    theme_set(named={}, gap="#399B98", area="#7DC0B5", text="#EEF1F7", panel="#1D2330", bar="#0F131B", field="#0F131B", button="#2A3344",
              popup="#161B26", kind="dark")
    before = _oanim.theme_check()
    for press in range(2):
        _oanim.theme_fix()
        after = _oanim.theme_check()
        for was, now in zip(before, after):
            assert now["passes"] or now["contrast"] >= was["contrast"] - .011, (press, was, now)
        assert sum(not c["passes"] for c in after) < sum(not c["passes"] for c in before), (press, after)
    left = {c["fore"] for c in after if not c["passes"]}
    assert "text" in left and "area.text" not in left, left
    named = json.loads(_oanim.preferences_json())["theme"]["named"]
    assert "text" not in named and "area.text" in named, named
    print("fix all: OK")

    # --- An icon hard to see on its surface is read against its rim, as it is drawn
    theme_set(named={"area.icon": "mix({main.area}, #FFFFFF, 8%)"}, icon_rim=100)
    with_rim = check("area.icon")
    theme_set(named={"area.icon": "mix({main.area}, #FFFFFF, 8%)"}, icon_rim=0)
    without = check("area.icon")
    assert with_rim["rim"] and not without["rim"], (with_rim, without)
    assert with_rim["against_rgb"] != with_rim["back_rgb"] and without["against_rgb"] == without["back_rgb"]
    assert with_rim["contrast"] > without["contrast"], (with_rim, without)
    print("rims: OK")

    # --- Words on a field that is keyed or animated: as readable in a light theme as its words can be on a field
    for preset, least in (("Light", 4.4), ("Default", 2.5)):
        _oanim.theme_preset_set(preset)
        colours = {c["name"]: c["rgb"] for c in _oanim.theme_colors()}

        def light(rgb):
            parts = [(rgb >> shift & 255) / 255 for shift in (16, 8, 0)]
            parts = [v / 12.92 if v <= .04045 else ((v + .055) / 1.055) ** 2.4 for v in parts]
            return .2126 * parts[0] + .7152 * parts[1] + .0722 * parts[2] + .05

        for name in ("field.animated", "field.animated_lit", "field.keyed", "field.keyed_lit"):
            if preset == "Light" or not name.endswith("_lit"):
                a, b = sorted((light(colours["text"]), light(colours[name])))
                assert b / a >= least, (preset, name, b / a)
    print("keyed fields: OK")

    # --- All Colours' tree: each under the colour its rule names first, roots at the main colours
    theme_set(named={})
    tree = _oanim.ui_color_tree()
    assert tree["panel.quiet"]["parent"] == "panel.text", tree["panel.quiet"]
    assert tree["panel.quiet"]["mains"] == ["main.panel"], tree["panel.quiet"]
    assert tree["panel.text"]["parent"] == "text" and tree["panel.text"]["mains"] == [], tree["panel.text"]
    assert tree["text"]["parent"] is None and tree["text"]["mains"] == ["main.text"], tree["text"]
    assert tree["panel.text"]["followers"] >= 3, tree["panel.text"]
    assert tree["panel.faint"]["followers"] == 0
    # A change moves it in the tree
    theme_set(named={"panel.quiet": "{list.text}"})
    tree = _oanim.ui_color_tree()
    assert tree["panel.quiet"]["parent"] == "list.text" and tree["panel.quiet"]["mains"] == []
    assert tree["panel.text"]["followers"] == _oanim.ui_color_tree()["panel.text"]["followers"]
    print("tree: OK")

    # --- Set Matching: the names a wildcard reaches; a colour's own change still wins
    hits = _oanim.theme_matching("*.icon.off")
    assert "panel.icon.off" in hits and "toolbar.icon.off" in hits and len(hits) == 11, hits
    assert _oanim.theme_matching("nothing.*") == []
    theme_set(named={"*.icon.off": "#FF0000", "list.icon.off": "#00FF00"})
    assert _oanim.theme_color("panel.icon.off") == 0xFF0000
    assert _oanim.theme_color("list.icon.off") == 0x00FF00
    print("set matching: OK")

    # --- Loops refused: back to itself directly, or through another colour's own change
    theme_set(named={})
    assert _oanim.theme_rule_loops("panel.text", "{panel.quiet}")
    assert not _oanim.theme_rule_loops("panel.quiet", "{area.text}")
    assert not _oanim.theme_rule_loops("panel.text", "mix({main.panel}, #FFFFFF, 50%)")
    theme_set(named={"area.text": "{panel.text}"})
    assert _oanim.theme_rule_loops("panel.text", "lightness({area.quiet}, +10%)")
    print("loops: OK")

    # --- The rows: each surface's own text and icons, and Check Theme, found by a search
    rows = _oanim.preferences_search_rows("on Toolbar")
    assert "Icon Off" in rows and "Accent Mark" in rows, rows
    assert rows.count("Icon Off") >= 1
    off_rows = _oanim.preferences_search_rows("icon off")
    assert off_rows.count("Icon Off") >= 11, off_rows.count("Icon Off")
    assert "Check Theme" in _oanim.preferences_search_rows("readable")
    assert "Check Theme" in _oanim.preferences_search_rows("wildcard")
    print("rows: OK")
finally:
    assert _oanim.preferences_load_json(json.dumps(start))
