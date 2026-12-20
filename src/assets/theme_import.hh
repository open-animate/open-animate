#pragma once

/* Import Theme... (Preferences > Themes): colour themes written for code editors made into presets of our own.
 *
 * A theme is a JSON file whose "colors" object names the editor's interface parts ("editor.background",
 * "sideBar.background", ...) with "#RGB", "#RGBA", "#RRGGBB" or "#RRGGBBAA" colours. Such files allow comments and
 * trailing commas, and may build on another through "include" (followed at most 8 deep, loops refused). Themes come
 * alone or packed in a .vsix (a zip whose extension/package.json lists them under contributes.themes, each with its
 * "uiTheme": vs, vs-dark, hc-black or hc-light). Syntax colours ("tokenColors") are not ours and are left out.
 *
 * Each of our colours is taken from the first of its parts the theme sets (THEME_IMPORT_MAP in theme_import.cc), a
 * see-through one laid over what it sits on; the rest are worked out from those, on the Default or Light preset. */

#include <string>
#include <vector>

#include "ui/theme_colors.hh"

namespace oanim {

/* One theme read: the preset made from it and how many of our colours it set. */
struct ThemeImported {
  ThemePreset preset;
  int matched = 0;
  int total = 0;
};

/* What a theme file gave: its themes, or why there are none (`error`). */
struct ThemeImport {
  std::vector<ThemeImported> themes;
  std::string error;
};

/* Reads the theme or themes in `path` (.json or .vsix, as UTF-8). */
ThemeImport theme_import_file(const std::string &path);
/* `text` as plain JSON: comments taken out, and the commas before a closing } or ] (strings kept as they are). */
std::string json_relaxed(const std::string &text);
/* Puts the themes read into the person's presets (one of the same name replaced; an app preset's name gets
 * " (imported)") and picks the first; an Info line says what was taken. False, with an Error, when there were none. */
bool theme_import_add(const ThemeImport &read, const std::string &path);

/* New Theme from colours: a preset worked out from a Base Colour (the areas), an Accent and Contrast (0-100: how far
 * apart the surfaces sit and how strongly text stands out), in OKLab; dark or light by which text reads best on the
 * base. Its text is readable on every surface, its accent marks made so by their rules. */
ThemePreset theme_from_colours(const std::string &name, uint32_t base, uint32_t accent, float contrast);
/* Puts it in the person's presets (one of the same name replaced) and picks it. */
bool theme_from_colours_add(const ThemePreset &preset);

/* Design tokens (the W3C Design Tokens format): the theme's main colours in group "main" and every named colour in the
 * group of its name's first part ("panel.icon.off" is panel's "icon-off"), each `$type` color with its `$value` and its
 * rule in `$extensions` ("org.openanimate.rule"); the theme's kind in the root's. */
std::string theme_tokens_text(const ThemeColors &theme, const std::string &name);
/* Whether a file's text is design tokens (Import Theme reads them too). */
bool theme_tokens_is(const std::string &text);
/* A preset from design tokens: the main colours, then each named colour's rule, an alias ("{panel.text}") as a rule
 * following it, or its value, kept only where it differs from what the main colours give. */
ThemeImport theme_tokens_read(const std::string &text, const std::string &name);

}  // namespace oanim
