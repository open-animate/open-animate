#pragma once

/* The asset library: one folder, chosen once in Preferences, holding the app's brushes (and
 * later swatches, templates and the like) so every document shares them.
 *
 *   <library>/library.json                    marks it as an asset library (format version 2)
 *   <library>/Brushes/<Category>/<Name>.oabrush   the brushes: one file each, a category a folder
 *                                                 (assets/brush_presets.hh)
 *   <library>/Brush Shapes/                   the images they paint with: PNGs, or folders of
 *                                             them (assets/brushes.hh)
 *
 * A version 1 library (brush pictures in Brushes/) is left as it is: see
 * brushes_reload. *
 * When no library is set (or its folder is gone), the app asks for a folder at startup and
 * initializes it there. */

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "anim/timing_curve.hh"
#include "ui/theme_colors.hh"

namespace oanim {

struct Preferences {
  /* As the app comes: the theme is the first preset's, Default. */
  Preferences();

  /* The asset library folder (UTF-8). Empty until one is chosen. */
  std::string asset_library;
  /* Remote control (wm/remote.hh): programs on this computer, such as Claude through the MCP
   * bridge in tools/mcp, may drive the app. Off until turned on. */
  bool remote_control = false;
  int remote_port = 7853;
  /* Which API pens come through (TabletApi): 0 Automatic, 1 Windows Ink, 2 WinTab. */
  int tablet_api = 0;
  /* While drawing with a pen, the line runs this far (ms) ahead of the pen's last sample, the way it is going, so it
   * keeps up with the hand (0: off). */
  float pen_prediction = 8.0f;
  /* The Brush Settings window's Advanced button: on, every setting; off, the settings most brushes are made with and
   * any the brush has changed. */
  bool brush_settings_advanced = false;
  /* Exported brushes (editors/brush_pack_window.hh): the name they're signed with and the licence picked last. */
  std::string brush_author;
  std::string brush_licence = "free";
  /* A pen's pressure curve for Traced brushes: the pressure the pen gives (x) to the pressure they draw with (y),
   * after their stabilizer's average; none, as it comes. Imported with brushes that bring one. */
  TimingCurve pen_pressure_curve;
  /* What the status bar shows at its right (its right-click menu): the statistics, the frame, the version. */
  bool status_statistics = true;
  bool status_frame = false;
  bool status_version = false;
  /* Layers editor settings: Auto Focus keeps the list folded down to the selected layers. */
  bool layers_auto_focus = false;
  /* Open Groups While Dragging: a closed group held under a dragged layer opens. */
  bool layers_drag_open_groups = false;
  /* The timeline's View menu. Alternate Row Colours: its rows, names and keys, striped every other row on to the
   * bottom, as the Layers editor's are. Frame Gaps While Moving: while keys move, how many frames lie between them and
   * the keys either side, over each gap. */
  bool timeline_alternate_rows = true;
  bool timeline_move_gaps = true;
  /* System > Bug Reports. Ask After a Crash: the next start offers Report a Bug with the crash's report in it. */
  bool ask_after_crash = true;
  /* The pointer to Help > Report a Bug, shown once, after the first start's splash. */
  bool report_hint_shown = false;
  /* How far from a point, handle or line a click still takes it, times the usual reach (0.5 to 3). */
  float click_reach = 1.0f;
  /* Continuous Grab: while G, R or S (or a drag of a point) runs, the cursor going past the editor's edge
   * comes round from the other side and the move goes on. */
  bool continuous_grab = true;
  /* Overlay colours (0xRRGGBB, editors/overlay_contrast.hh): vector wires and points, and motion paths' lines, each
   * with the lighter colour a piece takes over something darker it is hard to see on, and the darker one over
   * something lighter. */
  uint32_t wire_color = 0x919191;
  uint32_t wire_lighter = 0xAEAEAE;
  uint32_t wire_darker = 0x6E6E6E;
  uint32_t path_color = 0x4D9191;
  uint32_t path_lighter = 0x5CA8AE;
  uint32_t path_darker = 0x3A7070;
  /* Vector handles: the line and tip dot, and the line where it is picked. */
  uint32_t handle_color = 0xFF9D9D;
  uint32_t handle_selected = 0xFF3737;
  /* Motion path handles (on selected keys, with the Motion Path tool), and where picked. */
  uint32_t path_handle_color = 0xC3A6FF;
  uint32_t path_handle_selected = 0x9B6BFF;
  /* Picked vector points, and the outline of picked keys, control points and dots on a motion path. */
  uint32_t point_selected = 0xFF8C00;

  /* --- Interface. How big the interface is drawn, as a multiple of the monitor's own scale (0.5 to 2). */
  float ui_scale = 1.0f;
  /* The interface's colours (Themes) and the preset they came from ("Default (changed)" when they differ from it).
   * The overlay colours above go with them. All start as Default's (the constructor). */
  ThemeColors theme;
  std::string theme_preset;
  /* Presets saved by the person, after the app's own. */
  std::vector<ThemePreset> theme_presets_user;
  /* Each preset's changes while another is picked, by preset name: theme JSON with only what differs from the preset
   * (`theme` holds the picked one's, changes and all). Switching back finds them again. */
  std::map<std::string, std::string> theme_changes;
  /* Follow Windows' light or dark mode: the Dark Preset while Windows is dark, the Light Preset while it is light. */
  bool theme_follow_system = false;
  std::string theme_dark_preset;
  std::string theme_light_preset = "Light";
  /* Follow Windows' contrast themes: while one is on, the preset Windows Contrast made from its colours; the preset
   * picked before it comes back when it goes off. */
  bool theme_follow_contrast = false;
  std::string theme_before_contrast;

  /* --- Animation: what new things start with. (New keys' interpolation is new_key_settings(), anim/channel.hh.) */
  bool new_key_whole_drawing = true;
  bool new_auto_key = true;
  float new_fps = 24.0f;
  int new_frame_end = 250;

  /* --- System > Viewport: how the viewport draws on this computer (renders take the document's own). Stroke
   * resolution, straight pieces per curve segment, 1-64; anti-aliasing samples per pixel, 1-16. */
  int viewport_quality = 12;
  int viewport_samples = 4;

  /* --- Input > Navigation. */
  bool zoom_to_mouse = true;
  bool invert_zoom_wheel = false;
  /* How far a notch of the wheel (or a Ctrl middle drag) zooms, times the usual (0.25 to 3). */
  float zoom_speed = 1.0f;

  /* --- Save & Load. */
  bool auto_save = true;
  int auto_save_minutes = 2;
  /* Where autosaves go; empty, the app's own folder (ops/file_ops.hh, autosave_dir). */
  std::string auto_save_dir;
  /* Earlier saves kept beside a file as walk.oanim1, walk.oanim2 and on (0 to 32). */
  int save_versions = 1;
  /* How many files File > Open Recent lists (0 to 30). */
  int recent_files = 10;

  /* --- Keymap: the shortcuts changed, added or taken out, as JSON (wm/keymap.hh reads and writes it). */
  std::string keymap_changes;

  /* --- System. How many edits Ctrl Z can go back (1 to 256). */
  int undo_steps = 64;

  /* --- Developer. */
  bool developer_extras = false;
  bool python_tooltips = false;
  bool log_operators = false;
  bool show_frame_time = false;

  /* --- The Preferences window: changes written as they are made (else on Save Preferences), and the section shown
   * last. */
  bool auto_save_preferences = true;
  std::string preferences_section = "interface";
};

/* The current preferences. Loaded at startup from %LOCALAPPDATA%\OpenAnimate\<version>\preferences.json;
 * in background mode (tests) nothing is read or written, so runs never touch the user's. */
Preferences &preferences();
void preferences_load();
/* Writes the preferences, or with Auto-Save Preferences off, marks them changed for the window's Save Preferences. */
void preferences_save();
/* Writes them whatever Auto-Save Preferences says (Save Preferences, and turning it on or off). */
void preferences_save_now();
/* Changes not written yet (Auto-Save Preferences off). */
bool preferences_unsaved();
/* Reads the file again over what is set (Revert to Saved Preferences); false if it can't be read. */
bool preferences_revert();
/* Everything back as the app comes, the asset library kept (Load Factory Preferences), and written. */
void preferences_factory();
/* Every preference as JSON, and read back from it (Save Preferences As..., Load Preferences..., the window's undo);
 * `from_json` leaves what the JSON doesn't name as it is. */
std::string preferences_to_json();
bool preferences_from_json(const std::string &text);
/* The overlay colours a theme sets, from the preferences and into them (a wire's and path's lighter and darker steps
 * worked out again when it changes). */
OverlayColors overlay_colors_of(const Preferences &prefs);
void overlay_colors_set(Preferences &prefs, const OverlayColors &overlay);
/* A preset by name, the app's own or the person's; null when there is none of that name. */
const ThemePreset *theme_preset_find(const std::string &name);
/* What `colors` and `overlay` change from `base`, as theme JSON with only those keys (and the kind): "" for nothing. */
std::string theme_changes_from(const ThemeColors &colors, const OverlayColors &overlay, const ThemePreset &base);
/* Picks a preset: the one picked keeps its changes (Preferences::theme_changes) and the new one comes with its own,
 * found again from when it was last picked. A name that is no preset picks Default. */
void theme_preset_switch(const std::string &name);
/* With Follow System on, picks the Dark or Light Preset for Windows' mode (`system_dark`); true if that changed the
 * preset. Off, or already the right one, nothing changes. */
bool theme_follow_system_apply(bool system_dark);
/* A Windows contrast theme's colours (0xRRGGBB): Window and Window Text, Highlight and Highlight Text, Gray Text, Button
 * Face and Button Text, Hot Light; `on` while one is in use. */
struct SystemContrast {
  bool on = false;
  uint32_t window = 0, window_text = 0, highlight = 0, highlight_text = 0, gray_text = 0, button_face = 0,
           button_text = 0, hot_light = 0;
};
inline constexpr const char *THEME_CONTRAST_PRESET = "Windows Contrast";
/* The preset made from a contrast theme: Window and Window Text the Area and Text (every surface the window's), Highlight
 * and Highlight Text the Accent Fill and On Accent, Gray Text Off, Button Face and Button Text the Button, Hot Light
 * every Accent Mark. */
ThemePreset theme_from_contrast(const SystemContrast &sys);
/* With Follow Contrast Themes on: while `sys` is on, Windows Contrast made from it and picked; when it goes off, the
 * preset before it. True if the theme changed. */
bool theme_follow_contrast_apply(const SystemContrast &sys);
/* A theme file's text (.oatheme: JSON), and read back; false if it isn't one. */
std::string theme_file_text(const ThemeColors &colors, const OverlayColors &overlay);
bool theme_file_read(const std::string &text, ThemeColors *colors, OverlayColors *overlay);
/* Calls made after preferences are read or changed wholesale (the theme, keymaps and interface scale follow them). */
void preferences_on_change(void (*callback)());
/* Whether preferences_save() writes the file (off in background mode). */
void preferences_set_persistent(bool persistent);
bool preferences_persistent();

/* True when the preferences name a folder that holds an initialized asset library. */
bool asset_library_ready();
/* Creates library.json and the asset folders in `folder` (keeping anything already there), makes
 * it the asset library, saves the preferences and reloads the brushes. False (and a report) if
 * the folder can't be written. */
bool asset_library_set(const std::string &folder);
/* <library>/Brush Shapes, or "" when no library is set. */
std::string asset_library_shapes_dir();
/* The brushes that come with the app (data/brushes in the source, copied next to the executable in a build), laid
 * out as a library's: their Brush Shapes and Brushes folders. Read with the library's, as built-ins: a library
 * shape or brush of the same name wins, and they can't be deleted. */
std::string builtin_shapes_dir();
std::string builtin_presets_dir();
/* Grain pictures (assets/brushes.hh, grains): the app's own, and the library's Grains folder ("" without a
 * library). */
std::string builtin_grains_dir();
std::string asset_library_grains_dir();
/* The library's format version (library.json), 0 without one. */
int asset_library_version();
/* Marks the library as being in the current format (after an upgrade). */
void asset_library_mark_current();

}  // namespace oanim
