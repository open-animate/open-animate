"""Colours written as rules (ui/color_rules.hh): the maths against worked values, rules that follow the colours they
name, loops refused, wildcards losing to a colour's own change, "default" putting a colour back, opacity, and rules
kept through saving and opening."""

import json

import _oanim

# The plain colours, which the numbers here are of.
_oanim.theme_preset_set("Grey")
start = json.loads(_oanim.preferences_json())


def theme_set(**colours):
    p = json.loads(_oanim.preferences_json())
    p["theme"] = dict(start["theme"], **colours)
    assert _oanim.preferences_load_json(json.dumps(p))


def rgb(text):
    return _oanim.color_rule(text)[0]


def near(a, b, by=1):
    return all(abs(((a >> s) & 255) - ((b >> s) & 255)) <= by for s in (16, 8, 0))


try:
    theme_set(named={})

    # --- The maths, against values worked out by hand from the OKLab and WCAG 2 formulas.
    assert _oanim.color_rule("#336699") == (0x336699, 255)
    assert _oanim.color_rule("#33669980") == (0x336699, 0x80)
    # Halfway from black to white in OKLab is lightness 0.5: sRGB 99 (#636363), not sRGB's 128.
    assert near(rgb("mix(#000000, #FFFFFF, 50%)"), 0x636363), hex(rgb("mix(#000000, #FFFFFF, 50%)"))
    assert rgb("mix(#123456, #ABCDEF, 0%)") == 0x123456 and rgb("mix(#123456, #ABCDEF, 100%)") == 0xABCDEF
    # Red and green meet without sRGB's muddy dip: OKLab's middle is lighter than sRGB's #808000.
    middle = rgb("mix(#FF0000, #00FF00, 50%)")
    assert sum((middle >> s) & 255 for s in (16, 8)) > 0x80 * 2, hex(middle)
    # Lightness: grey 50% in OKLab lightness +10% is lightness 0.6 (0.6 cubed, 0.216 linear: sRGB 128).
    assert near(rgb("lightness(#636363, +10%)"), 0x808080), hex(rgb("lightness(#636363, +10%)"))
    assert rgb("lightness(#FFFFFF, +50%)") == 0xFFFFFF and rgb("lightness(#000000, -50%)") == 0x000000
    assert rgb("saturation(#FF0000, 0%)") & 0xFF == (rgb("saturation(#FF0000, 0%)") >> 16) & 0xFF  # grey
    assert _oanim.color_rule("alpha(#FFFFFF80, 50%)") == (0xFFFFFF, 0x40)
    # WCAG 2: black on white 21, white on itself 1; #767676 on white is the well-known 4.54.
    assert abs(_oanim.color_contrast(0x000000, 0xFFFFFF) - 21.0) < 1e-3
    assert abs(_oanim.color_contrast(0xFFFFFF, 0xFFFFFF) - 1.0) < 1e-6
    assert abs(_oanim.color_contrast(0x767676, 0xFFFFFF) - 4.54) < 0.01
    print("rule maths: OK")

    # --- Readable: a colour already readable is left; one that isn't moves only as far as the ratio needs.
    assert rgb("readable(#000000, on #FFFFFF, 4.5)") == 0x000000
    grey = rgb("readable(#999999, on #FFFFFF, 4.5)")
    ratio = _oanim.color_contrast(grey, 0xFFFFFF)
    assert 4.5 <= ratio < 4.7, (hex(grey), ratio)  # just past it, not all the way to black
    # On a middle grey it goes whichever way is nearer: light text on a dark-ish grey goes lighter.
    up = rgb("readable(#909090, on #404040, 4.5)")
    assert (up & 0xFF) > 0x90 and _oanim.color_contrast(up, 0x404040) >= 4.5, hex(up)
    # Where both ways reach the ratio, the nearer: a grey lighter than its back goes lighter, a darker one darker.
    up = rgb("readable(#909090, on #777777, 3)")
    assert (up & 0xFF) > 0x90 and _oanim.color_contrast(up, 0x777777) >= 3, hex(up)
    down = rgb("readable(#606060, on #777777, 3)")
    assert (down & 0xFF) < 0x60 and _oanim.color_contrast(down, 0x777777) >= 3, hex(down)
    # Hue kept: a red made readable on white stays red.
    red = rgb("readable(#FF8080, on #FFFFFF, 3)")
    assert ((red >> 16) & 255) > ((red >> 8) & 255) + 40 and _oanim.color_contrast(red, 0xFFFFFF) >= 3, hex(red)
    # A strong hue that isn't white or black even at its lightest and darkest gives up some of itself, no more than needed.
    for hue, back in ((0xE05050, 0x3366CC), (0xE8C030, 0x3366CC), (0x3050F0, 0x808080), (0x20C040, 0x7A7A7A)):
        faded = rgb("readable(#%06X, on #%06X, 4.5)" % (hue, back))
        assert 4.495 <= _oanim.color_contrast(faded, back), (hex(hue), hex(back), hex(faded))
    assert rgb("readable(#E8C030, on #3366CC, 4.5)") != 0xFFFFFF
    # Out of reach (21 on a middle grey): the end that reads best.
    assert rgb("readable(#808080, on #767676, 21)") in (0x000000, 0xFFFFFF)
    print("readable: OK")

    # --- hue(a, from b, to c): a turned round OKLab's hue circle as far as c is from b, lightness and chroma kept.
    assert rgb("hue(#ACD2C9, from #00D4A3, to #00D4A3)") == 0xACD2C9  # no turn: exactly as it was
    assert rgb("hue(#FF0000, from #FF0000, to #00FF00)") == rgb("hue(#FF0000, from #FF0000, to #00C000)")
    turned = rgb("hue(#ACD2C9, from #00D4A3, to #3D7BFF)")
    assert turned != 0xACD2C9 and (turned & 0xFF) > (turned >> 16 & 0xFF), hex(turned)  # bluer
    back = rgb("hue(hue(#ACD2C9, from #00D4A3, to #3D7BFF), from #3D7BFF, to #00D4A3)")
    assert near(back, 0xACD2C9), hex(back)
    g = rgb("hue(#ACD2C9, from #00D4A3, to #808080)")  # a grey takes the colour out
    assert near(g >> 16 & 255, g >> 8 & 255) and near(g >> 8 & 255, g & 255), hex(g)
    assert rgb("hue(#808080, from #00D4A3, to #3D7BFF)") == 0x808080  # a grey has no hue to turn
    print("hue: OK")

    # --- Rules read and written back; bad ones refused with why.
    assert _oanim.color_rule_text("mix( {main.area},{main.text} ,40% )") == "mix({main.area}, {main.text}, 40%)"
    assert _oanim.color_rule_text("readable({text}, {main.area}, 4.5)") == "readable({text}, on {main.area}, 4.5)"
    assert _oanim.color_rule_text("lightness(#000000, -3%)") == "lightness(#000000, -3%)"
    assert _oanim.color_rule_text("hue({icon.part.vector},#00D4A3, {main.vector})") == \
        "hue({icon.part.vector}, from #00D4A3, to {main.vector})"
    for bad, why in (("mix(#000000, #FFFFFF)", "mix"), ("#12345", "#RRGGBB"), ("blend(#000000)", "no rule"),
                     ("{nothing.here}", "no colour"), ("lightness(#000000, 3)", "percentage"),
                     ("#000000 #FFFFFF", "more after"), ("hue(#000000, from #FFFFFF)", "hue is")):
        try:
            _oanim.color_rule(bad)
            raise AssertionError(bad + " was taken")
        except ValueError as e:
            assert why in str(e), (bad, str(e))
    print("rule text: OK")

    # --- Rules name colours, and follow them.
    area = int(start["theme"]["area"][1:], 16)
    theme_set(named={"text.soft": "{main.area}"})
    assert _oanim.theme_color("text.soft") == area
    theme_set(area="#204060", named={"text.soft": "{main.area}", "list.back": "{text.soft}"})
    assert _oanim.theme_color("list.back") == 0x204060  # through text.soft to the main colour
    assert _oanim.theme_color_rule("list.back") == "{text.soft}"
    theme_set(named={"list.back": "lightness({main.area}, -5%)"})
    assert _oanim.theme_color("list.back") == rgb("lightness({main.area}, -5%)")
    print("rules follow: OK")

    # --- A loop is refused: the colours on it fall back to their defaults, the rest are kept.
    theme_set(named={})
    soft_default, back_default = _oanim.theme_color("text.soft"), _oanim.theme_color("list.back")
    theme_set(named={"text.soft": "{list.back}", "list.back": "{text.soft}", "text.dim": "#123456"})
    soft, back = _oanim.theme_color("text.soft"), _oanim.theme_color("list.back")
    # one change on the loop is left out, so the other follows that one's default
    assert (soft, back) in ((back_default, back_default), (soft_default, soft_default)), (hex(soft), hex(back))
    assert _oanim.theme_color("text.dim") == 0x123456
    theme_set(named={"text.soft": "lightness({text.soft}, +5%)"})  # a rule naming itself
    assert _oanim.theme_color("text.soft") == soft_default
    print("loops refused: OK")

    # --- Wildcards: every colour whose name fits, the most specific one winning, a colour's own change over all.
    theme_set(named={"icon.*": "#111111", "icon.row_*": "#222222", "icon.row_hover": "#333333",
                     "icon.row_hover*": "#444444"})
    assert _oanim.theme_color("icon.on_accent") == 0x111111
    assert _oanim.theme_color("icon.row_linked") == 0x222222
    assert _oanim.theme_color("icon.row_hover") == 0x333333
    assert _oanim.theme_color("text.soft") == soft_default
    print("wildcards: OK")

    # --- "default" in a theme file puts a colour back; opacity is kept and multiplies what's drawn.
    theme_set(named={"text.soft": "default", "list.back": "#10203080"})
    t = json.loads(_oanim.preferences_json())["theme"]
    assert "text.soft" not in t["named"] and _oanim.theme_color("text.soft") == soft_default
    assert _oanim.theme_color("list.back") == 0x102030 and _oanim.theme_color_alpha("list.back") == 0x80
    # drawn at half its own opacity's half: 0x80 of 0x80
    assert _oanim.theme_color_drawn("list.back", 0x80) >> 24 == 0x40, hex(_oanim.theme_color_drawn("list.back", 0x80))
    print("default and opacity: OK")

    # --- Rules survive saving and opening as written.
    rules = {"text.soft": "mix({main.area}, {main.text}, 40%)", "list.back": "readable({main.accent}, on {main.area}, 3)",
             "icon.*": "alpha({text}, 50%)"}
    theme_set(named=rules)
    before = {n: _oanim.theme_color(n) for n in ("text.soft", "list.back", "icon.on_accent")}
    saved = _oanim.preferences_json()
    theme_set(named={})
    assert _oanim.preferences_load_json(saved)
    assert json.loads(_oanim.preferences_json())["theme"]["named"] == rules
    assert {n: _oanim.theme_color(n) for n in before} == before
    print("saved and opened: OK")

    # --- Every default is a rule the engine reads, in both kinds, and the main colours are named as rules name them.
    for light in (False, True):
        for c in _oanim.theme_colors():
            _oanim.color_rule_text(_oanim.theme_color_rule_default(c["name"], light))
    theme_set(named={})
    assert rgb("{main.area}") == area and rgb("{main.text}") == int(start["theme"]["text"][1:], 16)
    print("defaults are rules: OK")

    # --- Surfaces: every one's quiet, off and faint text and icons are its Text or Icon the strengths' share of the
    # way from its background, so they are as quiet on one surface as on another.
    theme_set(named={})
    assert abs(json.loads(_oanim.preferences_json())["theme"]["quiet_strength"] - 89.4) < 1e-4
    # Default: a Layers row's icons as Properties' list icons were (#D0D0D0), its closed eyes as they were (#707070),
    # Off where Greyed sits (#8C8C8C on Area).
    assert _oanim.theme_color("list.icon.quiet") == 0xD0D0D0, hex(_oanim.theme_color("list.icon.quiet"))
    assert _oanim.theme_color("list.icon.faint") == 0x707070, hex(_oanim.theme_color("list.icon.faint"))
    assert near(_oanim.theme_color("area.off"), 0x8C8C8C), hex(_oanim.theme_color("area.off"))
    for surface in ("area", "panel", "list", "header", "popup", "tooltip", "button", "field", "timeline",
                    "viewport_header"):
        back = {"area": "{main.area}", "panel": "{main.panel}", "list": "{list.back}", "header": "{main.bar}",
                "popup": "{main.popup}", "tooltip": "{main.popup}", "button": "{main.button}",
                "field": "{main.field}", "timeline": "{timeline.region}",
                "viewport_header": "{viewport.header}"}[surface]
        for tier in ("quiet", "off", "faint"):
            for kind in ("", "icon."):
                got = _oanim.theme_color(f"{surface}.{kind}{tier}")
                want = rgb(f"mix({back}, {{{surface}.{kind.rstrip('.') or 'text'}}}, {{strength.{tier}}})")
                assert got == want, (surface, kind, tier, hex(got), hex(want))
    # One slider moves every surface; a changed one is saved and read back.
    theme_set(named={}, quiet_strength=50.0, faint_strength=20.0)
    assert _oanim.theme_color("list.icon.quiet") == rgb("mix({list.back}, {icon}, 50%)")
    assert _oanim.theme_color("popup.quiet") == rgb("mix({main.popup}, {text}, 50%)")
    assert _oanim.theme_color("button.icon.faint") == rgb("mix({main.button}, {icon}, 20%)")
    t = json.loads(_oanim.preferences_json())["theme"]
    assert (t["quiet_strength"], t["faint_strength"]) == (50.0, 20.0)
    # Off follows Greyed: moved to Text, off things look as Text.
    theme_set(named={}, text_off=start["theme"]["text"])
    assert _oanim.theme_color("area.off") == _oanim.theme_color("area.text")
    # Splitting icons from text: a surface's Icon changed, its tiers follow it, its text doesn't.
    theme_set(named={"list.icon": "#FF0000"})
    assert _oanim.theme_color("list.icon.quiet") == rgb("mix({list.back}, #FF0000, {strength.quiet})")
    assert _oanim.theme_color("list.quiet") == rgb("mix({list.back}, {text}, {strength.quiet})")
    try:
        _oanim.color_rule("mix(#000000, #FFFFFF, {strength.loud})")
        raise AssertionError("a strength that isn't one")
    except ValueError as e:
        assert "strength" in str(e), str(e)
    print("surfaces and strengths: OK")

    # --- State layers: every hover, press and drag is the State Layer laid on what it is over, at one share each.
    theme_set(named={})
    for name, back in (("button.hover", "{main.button}"), ("panel.hover", "{main.panel}"),
                       ("list.row_hover", "{list.back}"), ("toolbar.tile_hover", "{toolbar.tile}"),
                       ("card.hover", "{card}"), ("shelf.button_hover", "{shelf.button}"),
                       ("field.dark_hover", "{field.dark}"), ("field.picker_hover", "{main.area}")):
        assert _oanim.theme_color(name) == rgb(f"mix({back}, {{state.layer}}, {{strength.hover}})"), name
    assert _oanim.theme_color("scrollbar.pressed") == rgb("mix({main.button}, {state.layer}, {strength.drag})")
    assert _oanim.theme_color("slider.pressed") == rgb("mix({accent.sliders.fill}, {accent.sliders.on}, "
                                                       "{strength.press})")
    assert _oanim.theme_color("accent.fill_hover") == rgb("mix({accent.fill}, {text.on_accent}, "
                                                          "{strength.picked_hover})")
    # One slider moves them all, saved and read back; at 0 a hover is what it is over.
    theme_set(named={}, hover_strength=0.0, drag_strength=40.0)
    assert _oanim.theme_color("button.hover") == rgb("{main.button}")
    assert _oanim.theme_color("list.row_hover") == rgb("{list.back}")
    assert _oanim.theme_color("scrollbar.pressed") == rgb("mix({main.button}, {state.layer}, 40%)")
    t = json.loads(_oanim.preferences_json())["theme"]
    assert (t["hover_strength"], t["drag_strength"], t["press_strength"], t["picked_hover_strength"]) == \
        (0.0, 40.0, 12.0, 10.0), t
    # The State Layer changed by name moves every hover.
    theme_set(named={"state.layer": "#FF0000"})
    assert _oanim.theme_color("panel.hover") == rgb("mix({main.panel}, #FF0000, {strength.hover})")
    # Dark themes lay their Text, light ones white, more strongly: a light theme read with no strengths takes the
    # light ones; one read over the Light preset keeps that preset's.
    _oanim.theme_preset_set("Light")
    assert _oanim.theme_color("state.layer") == 0xFFFFFF
    assert json.loads(_oanim.preferences_json())["theme"]["hover_strength"] == 28.0
    p = json.loads(_oanim.preferences_json())
    for key in ("hover_strength", "drag_strength", "picked_hover_strength", "press_strength"):
        p["theme"].pop(key)
    p["theme"]["kind"] = "light"
    assert _oanim.preferences_load_json(json.dumps(p))
    t = json.loads(_oanim.preferences_json())["theme"]
    assert (t["hover_strength"], t["drag_strength"]) == (28.0, 60.0), t
    theme_set(named={})
    assert json.loads(_oanim.preferences_json())["theme"]["hover_strength"] == 9.0
    assert _oanim.preferences_load_json(json.dumps(p))  # and the same one read over a dark theme
    t = json.loads(_oanim.preferences_json())["theme"]
    assert (t["hover_strength"], t["drag_strength"]) == (28.0, 60.0), t
    theme_set(named={})
    assert json.loads(_oanim.preferences_json())["theme"]["hover_strength"] == 9.0
    for good in ("{strength.hover}", "{strength.press}", "{strength.drag}", "{strength.picked_hover}"):
        _oanim.color_rule(f"mix(#000000, #FFFFFF, {good})")
    print("state layers: OK")

    # --- The accent in three: Accent Fill and On Accent by place, and an Accent Mark on every surface.
    theme_set(named={})
    accent = rgb("{main.accent}")
    assert _oanim.theme_color("accent.fill") == accent
    for place in ("buttons", "sliders", "tabs", "toolbar"):
        assert _oanim.theme_color(f"accent.{place}.fill") == accent, place
    assert _oanim.theme_color("accent.lists.fill") == rgb("mix({accent.fill}, #000000, 21.6%)")
    assert _oanim.theme_color("accent.lists.picked") == rgb("mix({accent.fill}, #000000, 44%)")
    # On Accent made readable on each place's fill (4.5:1), Accent Marks on each surface (3:1): left as they are
    # where they read already
    on = "#%06X" % _oanim.theme_color("text.on_accent")
    assert _oanim.theme_color("accent.sliders.on") == _oanim.theme_color("text.on_accent")
    for place in ("lists", "buttons", "tabs"):
        fill = "#%06X" % _oanim.theme_color(f"accent.{place}.fill")
        assert _oanim.theme_color(f"accent.{place}.on") == rgb(f"readable({on}, on {fill}, 4.5)"), place
        assert _oanim.color_contrast(_oanim.theme_color(f"accent.{place}.on"), int(fill[1:], 16)) >= 4.49, place
    assert _oanim.theme_color("accent.lists.on") == _oanim.theme_color("text.on_accent")
    for surface, back in (("area", "{main.area}"), ("panel", "{main.panel}"), ("list", "{list.back}"),
                          ("header", "{main.bar}"), ("popup", "{main.popup}"), ("tooltip", "{main.popup}"),
                          ("button", "{main.button}"), ("field", "{main.field}"), ("toolbar", "{toolbar.tile}"),
                          ("timeline", "{timeline.region}"), ("viewport_header", "{viewport.header}")):
        assert _oanim.theme_color(f"{surface}.accent") == rgb(f"readable({{main.accent}}, on {back}, 3)"), surface
    assert _oanim.theme_color("header.accent") == accent  # reads already on the dark header
    # The Accent Fill changed moves every place's; one place's alone leaves the others.
    theme_set(named={"accent.fill": "#CC4400"})
    assert _oanim.theme_color("accent.buttons.fill") == 0xCC4400 and _oanim.theme_color("accent.tabs.fill") == 0xCC4400
    assert _oanim.theme_color("accent.lists.fill") == rgb("mix(#CC4400, #000000, 21.6%)")
    theme_set(named={"accent.lists.fill": "#225522", "accent.tabs.on": "#000000"})
    assert _oanim.theme_color("accent.lists.fill") == 0x225522 and _oanim.theme_color("accent.buttons.fill") == accent
    assert _oanim.theme_color("accent.tabs.on") == 0 and _oanim.theme_color("accent.buttons.on") != 0
    # Themes written with the old names keep their colours.
    theme_set(named={"selected": "#AA2200", "curve": "#00AA22", "toolbar.tile_picked": "#2200AA",
                     "selected.field": "#123456", "selected.hover": "#654321"})
    assert _oanim.theme_color("accent.fill") == 0xAA2200 and _oanim.theme_color("accent.buttons.fill") == 0xAA2200
    assert _oanim.theme_color("timeline.accent") == 0x00AA22
    assert _oanim.theme_color("accent.toolbar.fill") == 0x2200AA
    assert _oanim.theme_color("accent.sliders.fill") == 0x123456
    assert _oanim.theme_color("accent.fill_hover") == 0x654321
    print("accent in three: OK")

    # --- Meaning colours: a base each and a scale from it; Colour-blind friendly swaps the bases.
    BASES = {"highlight": 0xFF9A3C, "warning": 0xF0B040, "error": 0xE05050, "info": 0x6FB8FF, "good": 0x52BE52,
             "guide": 0x86C4D6}
    for preset in ("Grey", "Light"):
        _oanim.theme_preset_set(preset)
        for m, base in BASES.items():
            assert _oanim.theme_color(f"meaning.{m}") == base, (preset, m)
            assert _oanim.theme_color(f"meaning.{m}.fill") == base and _oanim.theme_color(f"meaning.{m}.line") == base
            assert _oanim.theme_color(f"meaning.{m}.subtle") == base
            assert _oanim.theme_color_alpha(f"meaning.{m}.subtle") == round(255 * 0.15), m
            assert _oanim.theme_color(f"meaning.{m}.fill_hover") == rgb(f"mix(#{base:06X}, #FFFFFF, 40%)")
            # Words in a meaning colour are readable on Area, whatever the theme's kind.
            text = _oanim.theme_color(f"meaning.{m}.text")
            assert _oanim.color_contrast(text, rgb("{main.area}")) >= 4.5 - 0.05, (preset, m, hex(text))
    theme_set(named={"meaning.error": "#00FF00"})
    assert _oanim.theme_color("meaning.error.line") == 0x00FF00 and _oanim.theme_color("meaning.error.fill") == 0x00FF00

    def oklab_l(c):
        lin = [(v / 255) / 12.92 if v / 255 <= 0.04045 else (((v / 255) + 0.055) / 1.055) ** 2.4
               for v in ((c >> 16) & 255, (c >> 8) & 255, c & 255)]
        l = 0.4122214708 * lin[0] + 0.5363325363 * lin[1] + 0.0514459929 * lin[2]
        m_ = 0.2119034982 * lin[0] + 0.6806995451 * lin[1] + 0.1073969566 * lin[2]
        s_ = 0.0883024619 * lin[0] + 0.2817188376 * lin[1] + 0.6299787005 * lin[2]
        return 0.2104542553 * l ** (1 / 3) + 0.7936177850 * m_ ** (1 / 3) - 0.0040720468 * s_ ** (1 / 3)

    # Normal: Error and Good near in lightness (told apart by hue alone); Colour-blind friendly: apart by lightness.
    theme_set(named={})
    assert abs(oklab_l(_oanim.theme_color("meaning.error")) - oklab_l(_oanim.theme_color("meaning.good"))) < 0.1
    theme_set(named={"meaning.warning": "#123456"}, colour_blind=True)
    pairs = (("meaning.error", "meaning.good"), ("meaning.info", "meaning.good"), ("weight.hot", "weight.mid"),
             ("weight.mid", "weight.cold"), ("weight.hot", "weight.cold"))
    for a, b in pairs:
        assert abs(oklab_l(_oanim.theme_color(a)) - oklab_l(_oanim.theme_color(b))) >= 0.1, (a, b)
    assert _oanim.theme_color("meaning.error") == 0xD55E00 and _oanim.theme_color("weight.hot") == 0xFDE725
    assert _oanim.theme_color("meaning.error.line") == 0xD55E00
    assert _oanim.theme_color("meaning.warning") == 0x123456  # one changed by hand stays
    assert json.loads(_oanim.preferences_json())["theme"]["colour_blind"] is True
    print("meaning colours: OK")
finally:
    assert _oanim.preferences_load_json(json.dumps(start))
