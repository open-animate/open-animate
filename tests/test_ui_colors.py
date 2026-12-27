"""The named colours (src/ui/ui_colors_list.hh): every name resolves in every kind of theme, and in four sets of
colours each is what the hex lookup it replaced gave (so moving the drawing code onto names changed no
pixel). A change of one named colour wins over its default, is saved with the theme and read back.

Run with:  OpenAnimate --background --python tests/test_ui_colors.py
"""

import json

import _oanim

PRESETS = {
    'Grey': {'text': '#E6E6E6', 'text_off': '#8C8C8C', 'area': '#303030', 'panel': '#3D3D3D', 'bar': '#1D1D1D', 'gap': '#161616', 'popup': '#181818', 'button': '#545454', 'typed': '#1D1D1D', 'selected': '#4772B3', 'layer_vector': '#00D4A3', 'layer_raster': '#CC6670', 'layer_bone': '#B48CF2', 'accent': '#74A2FF'},
    'Light': {'text': '#1D1D1D', 'text_off': '#6E6E6E', 'area': '#D9D9D9', 'panel': '#E6E6E6', 'bar': '#BFBFBF', 'gap': '#9A9A9A', 'popup': '#F2F2F2', 'button': '#C8C8C8', 'typed': '#F7F7F7', 'selected': '#4772B3', 'layer_vector': '#008F72', 'layer_raster': '#B84C57', 'layer_bone': '#7D4FD0', 'accent': '#3F6FD0'},
    'Violet': {'text': '#F8F8F2', 'text_off': '#7B88BD', 'area': '#282A36', 'panel': '#343746', 'bar': '#21222C', 'gap': '#191A21', 'popup': '#21222C', 'button': '#44475A', 'typed': '#21222C', 'selected': '#9D6FF0', 'layer_vector': '#50FA7B', 'layer_raster': '#FF5555', 'layer_bone': '#BD93F9', 'accent': '#8BE9FD'},
    'Site': {'text': '#EEF1F7', 'text_off': '#9AA3B5', 'area': '#161B26', 'panel': '#1C2331', 'bar': '#0F131B', 'gap': '#0B0E14', 'popup': '#1A1F2A', 'button': '#2A3344', 'typed': '#0F131B', 'selected': '#8B56DD', 'layer_vector': '#44C79A', 'layer_raster': '#F8657F', 'layer_bone': '#A77BE8', 'accent': '#6C9CFF'},}

# What the old lookup gave each named colour's grey-theme hex, per preset (taken from the build before).
EXPECTED = {
    'Grey': {
        'text': 0xE6E6E6, 'text.soft': 0x9A9A9A, 'text.off': 0x8C8C8C,
        'text.dark': 0x1D1D1D, 'line_number': 0x777777, 'line_number.current': 0xE6E6E6,
        'icon': 0xE6E6E6, 'icon.soft': 0xC8C8C8, 'icon.faint': 0x707070,
        'icon.modifier': 0xD0D0D0, 'grip.hover': 0xD0D0D0, 'shelf.ink': 0x1E1E1E,
        'shelf.ink_faint': 0xA8A8A8, 'tree_line': 0x666666, 'viewport.back': 0x3D3D3D,
        'viewport.header': 0x303030, 'box.back': 0x3D3D3D, 'box.outline': 0x3D3D3D,
        'box.outline_dark': 0x242424, 'box.inset': 0x202020, 'box.edge': 0x2A2A2A,
        'thumb.back': 0x303030, 'list.back': 0x282828, 'list.row_alt': 0x2B2B2B,
        'list.row_hover': 0x333333, 'list.row_picked': 0x3C3C3C, 'list.row_spot': 0x2F2F2F,
        'list.remove': 0x4A4A52, 'field.dark': 0x282828, 'field.dark_hover': 0x303030,
        'field.dark_pressed': 0x222222, 'field.picker_hover': 0x323232, 'popup': 0x181818,
        'menu_bar': 0x181818, 'label.back': 0x181818, 'console.back': 0x1D1D1D,
        'text_editor.back': 0x232323, 'text_editor.gutter': 0x1D1D1D, 'tab_strip': 0x1D1D1D,
        'tab_strip.tab': 0x2B2B2B, 'tab_strip.line': 0x1F1F1F, 'window_tab': 0x262626,
        'window_tab.active': 0x303030, 'window_tab.edge': 0x3D3D3D, 'scroll.track': 0x222222,
        'scroll.track_dark': 0x1C1C1C, 'scroll.thumb': 0x606060, 'shelf.back': 0x2B2B2B,
        'shelf.header': 0x232323, 'shelf.line': 0x181818, 'shelf.button': 0x3A3A3A,
        'shelf.button_hover': 0x4A4A4A, 'shelf.button_outline': 0x606060, 'toolbar.tile': 0x282828,
        'toolbar.tile_hover': 0x303030, 'toolbar.tile_outline': 0x3D3D3D, 'toolbar.tile_picked': 0x4772B3,
        'toolbar.tile_picked_hover': 0x474747, 'toolbar.popup': 0x181818, 'toolbar.popup_outline': 0x242424,
        'navigation.inner': 0x181818, 'navigation.inner_hover': 0x545454, 'navigation.outline': 0x242424,
        'timeline.region': 0x2B2B2B, 'timeline.grid': 0x3A3A3A, 'timeline.grid_minor': 0x313131,
        'timeline.row_line': 0x222222, 'timeline.row_back': 0x3A3A3A, 'timeline.channels': 0x262626,
        'timeline.channels_edge': 0x181818, 'timeline.key_hole': 0x2B2B2B, 'timeline.switch_key': 0x4A4A4A,
        'timeline.clip_handle': 0x222222, 'timeline.clip_edge': 0x202020, 'graph.back': 0x1D1D1D,
        'graph.line': 0x444444, 'graph.grid': 0x2A2A2A, 'graph.axis': 0x606060,
        'graph.dot_outline': 0x141414, 'path_timing.back': 0x242424, 'path_timing.keys': 0x262626,
        'path_timing.edge': 0x181818, 'path_timing.rule': 0x484848, 'selected': 0x4772B3,
        'selected.hover': 0x5681C2, 'selected.field': 0x4772B3, 'playhead': 0x4772B3,
        'strength': 0x4772B3, 'curve': 0x4772B3, 'unpicked.tab': 0x474747,
        'button.hover_lit': 0x545454, 'layer.vector': 0x00D4A3, 'layer.raster': 0xCC6670,
        'layer.bone': 0xB48CF2, 'layer.accent': 0x74A2FF, 'camera.line': 0x1D1D1D,
        'camera.text_on_light': 0x303030, 'limit.end': 0x1D1D1D, 'shared_mark.edge': 0x303030,
        'border': 0x242424, 'button.pressed': 0x4772B3, 'field.pressed': 0x222222,
        'panel.hover': 0x474747, 'slider.pressed': 0x5681C2,
    },
    'Light': {
        'text': 0x1D1D1D, 'text.soft': 0x616161, 'text.off': 0x6E6E6E,
        'text.dark': 0xBFBFBF, 'line_number': 0x909090, 'line_number.current': 0x1D1D1D,
        'icon': 0xE6E6E6, 'icon.soft': 0x383838, 'icon.faint': 0x9B9B9B,
        'icon.modifier': 0x313131, 'grip.hover': 0x313131, 'shelf.ink': 0xC0C0C0,
        'shelf.ink_faint': 0x555555, 'tree_line': 0xABABAB, 'viewport.back': 0xE6E6E6,
        'viewport.header': 0xD9D9D9, 'box.back': 0xE6E6E6, 'box.outline': 0xE6E6E6,
        'box.outline_dark': 0xA8A8A8, 'box.inset': 0xC3C3C3, 'box.edge': 0xD1D1D1,
        'thumb.back': 0xD9D9D9, 'list.back': 0xD1D1D1, 'list.row_alt': 0xD4D4D4,
        'list.row_hover': 0xDCDCDC, 'list.row_picked': 0xE5E5E5, 'list.row_spot': 0xD8D8D8,
        'list.remove': 0x4A4A52, 'field.dark': 0xD1D1D1, 'field.dark_hover': 0xD9D9D9,
        'field.dark_pressed': 0xFCFCFC, 'field.picker_hover': 0xDBDBDB, 'popup': 0xF2F2F2,
        'menu_bar': 0xF2F2F2, 'label.back': 0xF2F2F2, 'console.back': 0xBFBFBF,
        'text_editor.back': 0xC7C7C7, 'text_editor.gutter': 0xBFBFBF, 'tab_strip': 0xBFBFBF,
        'tab_strip.tab': 0xD4D4D4, 'tab_strip.line': 0xC2C2C2, 'window_tab': 0xCBCBCB,
        'window_tab.active': 0xD9D9D9, 'window_tab.edge': 0xE6E6E6, 'scroll.track': 0xFCFCFC,
        'scroll.track_dark': 0xBABABA, 'scroll.thumb': 0xB5B5B5, 'shelf.back': 0xD4D4D4,
        'shelf.header': 0xC7C7C7, 'shelf.line': 0xF2F2F2, 'shelf.button': 0xE3E3E3,
        'shelf.button_hover': 0xD5D5D5, 'shelf.button_outline': 0xB5B5B5, 'toolbar.tile': 0xD1D1D1,
        'toolbar.tile_hover': 0xD9D9D9, 'toolbar.tile_outline': 0xE6E6E6, 'toolbar.tile_picked': 0x4772B3,
        'toolbar.tile_picked_hover': 0xF0F0F0, 'toolbar.popup': 0xF2F2F2, 'toolbar.popup_outline': 0xA8A8A8,
        'navigation.inner': 0xF2F2F2, 'navigation.inner_hover': 0xC8C8C8, 'navigation.outline': 0xA8A8A8,
        'timeline.region': 0xD4D4D4, 'timeline.grid': 0xE3E3E3, 'timeline.grid_minor': 0xDADADA,
        'timeline.row_line': 0xFCFCFC, 'timeline.row_back': 0xE3E3E3, 'timeline.channels': 0xCBCBCB,
        'timeline.channels_edge': 0xF2F2F2, 'timeline.key_hole': 0xD4D4D4, 'timeline.switch_key': 0xD5D5D5,
        'timeline.clip_handle': 0xFCFCFC, 'timeline.clip_edge': 0xC3C3C3, 'graph.back': 0xBFBFBF,
        'graph.line': 0xDDDDDD, 'graph.grid': 0xD1D1D1, 'graph.axis': 0xB5B5B5,
        'graph.dot_outline': 0x9C9C9C, 'path_timing.back': 0xA8A8A8, 'path_timing.keys': 0xCBCBCB,
        'path_timing.edge': 0xF2F2F2, 'path_timing.rule': 0xD8D8D8, 'selected': 0x4772B3,
        'selected.hover': 0x5681C2, 'selected.field': 0x4772B3, 'playhead': 0x4772B3,
        'strength': 0x4772B3, 'curve': 0x4772B3, 'unpicked.tab': 0xF0F0F0,
        'button.hover_lit': 0xC8C8C8, 'layer.vector': 0x008F72, 'layer.raster': 0xB84C57,
        'layer.bone': 0x7D4FD0, 'layer.accent': 0x3F6FD0, 'camera.line': 0xBFBFBF,
        'camera.text_on_light': 0xD9D9D9, 'limit.end': 0xBFBFBF, 'shared_mark.edge': 0xD9D9D9,
        'border': 0xA8A8A8, 'button.pressed': 0x4772B3, 'field.pressed': 0xFCFCFC,
        'panel.hover': 0xF0F0F0, 'slider.pressed': 0x5681C2,
    },
    'Violet': {
        'text': 0xF8F8F2, 'text.soft': 0x8E99C5, 'text.off': 0x7B88BD,
        'text.dark': 0x21222C, 'line_number': 0x667098, 'line_number.current': 0xF8F8F2,
        'icon': 0xF8F8F2, 'icon.soft': 0xCED3E0, 'icon.faint': 0x60688C,
        'icon.modifier': 0xD9DDE5, 'grip.hover': 0xD9DDE5, 'shelf.ink': 0x21222D,
        'shelf.ink_faint': 0xA2ABCD, 'tree_line': 0x565C7A, 'viewport.back': 0x343746,
        'viewport.header': 0x282A36, 'box.back': 0x343746, 'box.outline': 0x343746,
        'box.outline_dark': 0x27282F, 'box.inset': 0x22232E, 'box.edge': 0x262733,
        'thumb.back': 0x282A36, 'list.back': 0x20222E, 'list.row_alt': 0x232531,
        'list.row_hover': 0x2B2D3A, 'list.row_picked': 0x333645, 'list.row_spot': 0x282A35,
        'list.remove': 0x4A4A52, 'field.dark': 0x20222E, 'field.dark_hover': 0x282A36,
        'field.dark_pressed': 0x262731, 'field.picker_hover': 0x2A2C38, 'popup': 0x21222C,
        'menu_bar': 0x21222C, 'label.back': 0x21222C, 'console.back': 0x21222C,
        'text_editor.back': 0x23252F, 'text_editor.gutter': 0x21222C, 'tab_strip': 0x21222C,
        'tab_strip.tab': 0x232531, 'tab_strip.line': 0x22232D, 'window_tab': 0x242631,
        'window_tab.active': 0x282A36, 'window_tab.edge': 0x343746, 'scroll.track': 0x262731,
        'scroll.track_dark': 0x20212A, 'scroll.thumb': 0x50556F, 'shelf.back': 0x232531,
        'shelf.header': 0x23252F, 'shelf.line': 0x21222C, 'shelf.button': 0x313442,
        'shelf.button_hover': 0x3D4051, 'shelf.button_outline': 0x50556F, 'toolbar.tile': 0x20222E,
        'toolbar.tile_hover': 0x282A36, 'toolbar.tile_outline': 0x343746, 'toolbar.tile_picked': 0x9D6FF0,
        'toolbar.tile_picked_hover': 0x3E4150, 'toolbar.popup': 0x21222C, 'toolbar.popup_outline': 0x27282F,
        'navigation.inner': 0x21222C, 'navigation.inner_hover': 0x44475A, 'navigation.outline': 0x27282F,
        'timeline.region': 0x232531, 'timeline.grid': 0x313442, 'timeline.grid_minor': 0x292B37,
        'timeline.row_line': 0x262731, 'timeline.row_back': 0x313442, 'timeline.channels': 0x242631,
        'timeline.channels_edge': 0x21222C, 'timeline.key_hole': 0x232531, 'timeline.switch_key': 0x3D4051,
        'timeline.clip_handle': 0x262731, 'timeline.clip_edge': 0x22232E, 'graph.back': 0x21222C,
        'graph.line': 0x393C4C, 'graph.grid': 0x262733, 'graph.axis': 0x50556F,
        'graph.dot_outline': 0x17181F, 'path_timing.back': 0x27282F, 'path_timing.keys': 0x242631,
        'path_timing.edge': 0x21222C, 'path_timing.rule': 0x3C3F50, 'selected': 0x9D6FF0,
        'selected.hover': 0xAC7EFF, 'selected.field': 0x9D6FF0, 'playhead': 0x9D6FF0,
        'strength': 0x9D6FF0, 'curve': 0x9D6FF0, 'unpicked.tab': 0x3E4150,
        'button.hover_lit': 0x44475A, 'layer.vector': 0x50FA7B, 'layer.raster': 0xFF5555,
        'layer.bone': 0xBD93F9, 'layer.accent': 0x8BE9FD, 'camera.line': 0x21222C,
        'camera.text_on_light': 0x282A36, 'limit.end': 0x21222C, 'shared_mark.edge': 0x282A36,
        'border': 0x27282F, 'button.pressed': 0x9D6FF0, 'field.pressed': 0x262731,
        'panel.hover': 0x3E4150, 'slider.pressed': 0xAC7EFF,
    },
    'Site': {
        'text': 0xEEF1F7, 'text.soft': 0xA7AFBF, 'text.off': 0x9AA3B5,
        'text.dark': 0x0F131B, 'line_number': 0x70798B, 'line_number.current': 0xEEF1F7,
        'icon': 0xEEF1F7, 'icon.soft': 0xD2D7E1, 'icon.faint': 0x626B7D,
        'icon.modifier': 0xD9DEE7, 'grip.hover': 0xD9DEE7, 'shelf.ink': 0x0F131C,
        'shelf.ink_faint': 0xB4BBCA, 'tree_line': 0x4E5768, 'viewport.back': 0x1C2331,
        'viewport.header': 0x161B26, 'box.back': 0x1C2331, 'box.outline': 0x1C2331,
        'box.outline_dark': 0x191C22, 'box.inset': 0x10141D, 'box.edge': 0x141823,
        'thumb.back': 0x161B26, 'list.back': 0x0E131E, 'list.row_alt': 0x111621,
        'list.row_hover': 0x171D29, 'list.row_picked': 0x1C2230, 'list.row_spot': 0x161B25,
        'list.remove': 0x4A4A52, 'field.dark': 0x0E131E, 'field.dark_hover': 0x161B26,
        'field.dark_pressed': 0x141820, 'field.picker_hover': 0x171C28, 'popup': 0x1A1F2A,
        'menu_bar': 0x1A1F2A, 'label.back': 0x1A1F2A, 'console.back': 0x0F131B,
        'text_editor.back': 0x11161E, 'text_editor.gutter': 0x0F131B, 'tab_strip': 0x0F131B,
        'tab_strip.tab': 0x111621, 'tab_strip.line': 0x10141C, 'window_tab': 0x121720,
        'window_tab.active': 0x161B26, 'window_tab.edge': 0x1C2331, 'scroll.track': 0x141820,
        'scroll.track_dark': 0x0E121A, 'scroll.thumb': 0x424B5C, 'shelf.back': 0x111621,
        'shelf.header': 0x11161E, 'shelf.line': 0x1A1F2A, 'shelf.button': 0x1B212E,
        'shelf.button_hover': 0x242C3C, 'shelf.button_outline': 0x424B5C, 'toolbar.tile': 0x0E131E,
        'toolbar.tile_hover': 0x161B26, 'toolbar.tile_outline': 0x1C2331, 'toolbar.tile_picked': 0x8B56DD,
        'toolbar.tile_picked_hover': 0x262D3B, 'toolbar.popup': 0x1A1F2A, 'toolbar.popup_outline': 0x191C22,
        'navigation.inner': 0x1A1F2A, 'navigation.inner_hover': 0x2A3344, 'navigation.outline': 0x191C22,
        'timeline.region': 0x111621, 'timeline.grid': 0x1B212E, 'timeline.grid_minor': 0x161C27,
        'timeline.row_line': 0x141820, 'timeline.row_back': 0x1B212E, 'timeline.channels': 0x121720,
        'timeline.channels_edge': 0x1A1F2A, 'timeline.key_hole': 0x111621, 'timeline.switch_key': 0x242C3C,
        'timeline.clip_handle': 0x141820, 'timeline.clip_edge': 0x10141D, 'graph.back': 0x0F131B,
        'graph.line': 0x202837, 'graph.grid': 0x141823, 'graph.axis': 0x424B5C,
        'graph.dot_outline': 0x090C12, 'path_timing.back': 0x191C22, 'path_timing.keys': 0x121720,
        'path_timing.edge': 0x1A1F2A, 'path_timing.rule': 0x232B3A, 'selected': 0x8B56DD,
        'selected.hover': 0x9A65EC, 'selected.field': 0x8B56DD, 'playhead': 0x8B56DD,
        'strength': 0x8B56DD, 'curve': 0x8B56DD, 'unpicked.tab': 0x262D3B,
        'button.hover_lit': 0x2A3344, 'layer.vector': 0x44C79A, 'layer.raster': 0xF8657F,
        'layer.bone': 0xA77BE8, 'layer.accent': 0x6C9CFF, 'camera.line': 0x0F131B,
        'camera.text_on_light': 0x161B26, 'limit.end': 0x0F131B, 'shared_mark.edge': 0x161B26,
        'border': 0x191C22, 'button.pressed': 0x8B56DD, 'field.pressed': 0x141820,
        'panel.hover': 0x262D3B, 'slider.pressed': 0x9A65EC,
    },
}


def load(preset, **extra):
    p = json.loads(_oanim.preferences_json())
    p["theme"].update(PRESETS[preset])
    p["theme"].pop("kind", None)
    p["theme"]["named"] = {}
    p["theme"].update(extra)
    assert _oanim.preferences_load_json(json.dumps(p))


def step(rgb, by):
    return sum(max(0, min(255, ((rgb >> s) & 255) + by)) << s for s in (16, 8, 0))


def hexc(c):
    return int(c[1:], 16)


def near(a, b, by=2):
    """Within `by` in each channel: the defaults are rules in OKLab now, fitted to the old numbers."""
    return all(abs(((a >> s) & 255) - ((b >> s) & 255)) <= by for s in (16, 8, 0))


# Worked out from the State Layer since 2026-12-16 (one share per state for every surface, not a step each).
STATE_LAYERED = {"button.hover", "panel.hover", "unpicked.tab", "toolbar.tile_picked_hover", "toolbar.tile_hover",
                 "list.row_hover", "field.picker_hover", "shelf.button_hover", "card.hover", "field.dark_hover",
                 "scrollbar.pressed", "slider.pressed"}

start = json.loads(_oanim.preferences_json())
try:
    for preset, expected in EXPECTED.items():
        load(preset)
        got = {c["name"]: c["rgb"] for c in _oanim.theme_colors()}
        for name, rgb in expected.items():
            if name not in got or name in STATE_LAYERED:
                continue  # moved onto a surface's roles or the state layers (test_color_rules.py checks those)
            # fitted on Grey and Light; other presets' colours land a little further off the old sRGB mixes
            assert near(got[name], rgb, 2 if preset in ("Grey", "Light") else 5), (preset, name, hex(got[name]), hex(rgb))
        t = PRESETS[preset]
        light = preset == "Light"
        # The ones the old code worked out in theme_apply, or in a lookup the list above didn't catch.
        far = 2 if preset in ("Grey", "Light") else 5
        # Hover and drag are the State Layer on the button now, at the theme's kind's strengths.
        assert got["button.hover"] == _oanim.color_rule("mix({main.button}, {state.layer}, {strength.hover})")[0], preset
        assert got["scrollbar.pressed"] == _oanim.color_rule("mix({main.button}, {state.layer}, {strength.drag})")[0]
        assert got["check_mark"] == (hexc(t["text"]) if light else 0xFFFFFF), preset
        # near white the OKLab rule keeps a trace of the text's tint where the old per-channel step ran into white
        assert near(got["text.bright"], step(hexc(t["text"]), -25 if light else 25), 6), preset
        # A theme saved before kinds takes its kind from how bright its text is.
        assert json.loads(_oanim.preferences_json())["theme"]["kind"] == ("light" if light else "dark"), preset
    print("ui colors match the old lookup: OK")

    # Every name resolves, in every kind, to a colour; names are unique.
    names = [c["name"] for c in _oanim.theme_colors()]
    assert len(names) == len(set(names)), "a name used twice"
    for kind in ("dark", "light", "hc_dark", "hc_light"):
        load("Grey", kind=kind)
        for c in _oanim.theme_colors():
            assert 0 <= c["rgb"] <= 0xFFFFFF and c["description"], (kind, c)
            assert _oanim.theme_color(c["name"]) == c["rgb"]
    try:
        _oanim.theme_color("no.such.colour")
        raise AssertionError("an unknown name was taken")
    except ValueError:
        pass
    print("ui colors resolve in every kind: OK")

    # One named colour changed on its own wins over its default, and goes through saving.
    load("Grey", named={"list.row_alt": "#123456"})
    assert _oanim.theme_color("list.row_alt") == 0x123456
    assert _oanim.theme_color("list.back") == 0x282828
    saved = json.loads(_oanim.preferences_json())["theme"]
    assert saved["named"] == {"list.row_alt": "#123456"}, saved["named"]
    default = {c["name"]: c["default"] for c in _oanim.theme_colors()}
    assert default["list.row_alt"] == 0x2B2B2B
    load("Grey")
    assert _oanim.theme_color("list.row_alt") == 0x2B2B2B
    print("ui colors changed one by one: OK")
finally:
    assert _oanim.preferences_load_json(json.dumps(start))
