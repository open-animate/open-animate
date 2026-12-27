#pragma once

/* The workspaces as a file keeps them: each one's areas (which editors, and how each is set) and how they are laid out.
 * Plain data, without the UI's own types: wm/app.cc takes it from the docking layout and puts it back. */

#include <cstdint>
#include <string>
#include <vector>

#include "core/math.hh"
#include "data/view_settings.hh"

namespace oanim {

/* An area's editor and a workspace's kind as the file names them, in EditorType's and WorkspaceKind's order. */
inline constexpr const char *SCREEN_EDITORS[] = {"VIEWPORT", "PROPERTIES", "LAYERS",      "TIMELINE",   "TEXT_EDITOR",
                                                 "CONSOLE",  "INFO",       "ASSET_SHELF", "PATH_TIMING"};
inline constexpr const char *SCREEN_KINDS[] = {"LAYOUT", "SCRIPTING", "ANIMATION"};

/* A Layers editor's columns (ScreenArea::restrict): every one, and those a new one starts with (Line Art, the eye and the
 * render toggle). */
inline constexpr int LAYERS_COLUMNS_ALL = 31;
inline constexpr int LAYERS_COLUMNS_DEFAULT = 1 | 2 | 8;

struct ScreenArea {
  /* What the layout calls it: above 0, one of its own in the whole screen. */
  int id = 0;
  std::string type;
  /* Viewport: where it looks (zoom 0: it frames the camera), its shading mode, overlays and Local View (the layers it
   * shows alone by id, or none). */
  float2 view_center;
  float view_zoom = 0.0f;
  ShadingMode shading = ShadingMode::Solid;
  ShadingMode shading_last = ShadingMode::Rendered;
  ViewportOverlays overlays;
  std::vector<uint64_t> local_view;
  /* Camera View and its Lock (editors/camera_view.hh); the view above stays the free view it goes back to. */
  bool camera_view = false;
  bool camera_lock = false;
  /* Timeline: the frames shown (none: all of them) and the names column's width (0: the default). */
  float view_start = 0.0f;
  float view_end = 0.0f;
  float names_width = 0.0f;
  /* Properties: its tab. */
  int tab = 0;
  /* Layers: the draw order view. */
  bool draw_order_view = false;
  bool only_shown_switch = false;
  std::vector<uint64_t> switch_all;
  /* Layers: Restriction Toggles, the columns shown (1 eye, 2 render, 4 lock, 8 line art, 16 selectable). */
  int restrict = LAYERS_COLUMNS_DEFAULT;
  /* Asset Shelf: its section, tab, tiles' size, Preview and Show Switch Name; the Switches cards folded and those
   * pinned (switch ids, pinned in order), and the Poses rows pinned (collection ids). */
  int shelf_section = 0;
  int shelf_tab = 0;
  float shelf_tile = 72.0f;
  bool shelf_preview = true;
  bool shelf_names = true;
  std::vector<uint64_t> shelf_folded;
  std::vector<uint64_t> shelf_pins;
  std::vector<uint64_t> shelf_pose_pins;
  std::vector<uint64_t> shelf_pose_folded;
  /* Text editor. */
  bool line_numbers = true;

  bool operator==(const ScreenArea &) const = default;
};

/* A part of a layout: two parts side by side ('X') or one above the other ('Y'), the first taking `ratio` of it, or the
 * areas in it, the last one shown on top (none only for the central one, which takes up what room is left). */
struct ScreenNode {
  char axis = 0;
  float ratio = 0.5f;
  std::vector<ScreenNode> children;
  std::vector<int> areas;
  bool central = false;

  bool operator==(const ScreenNode &) const = default;
};

/* Areas floating over the rest, in the window's pixels. */
struct ScreenFloat {
  float2 position;
  float2 size;
  ScreenNode node;

  bool operator==(const ScreenFloat &) const = default;
};

/* Where the workspace at `at` is once the one at `from` has gone to `to`. */
inline int workspace_place_moved(int at, int from, int to)
{
  return at == from ? to : from < at && at <= to ? at - 1 : to <= at && at < from ? at + 1 : at;
}

struct ScreenWorkspace {
  std::string name;
  std::string kind;
  std::vector<ScreenArea> areas;
  /* Never shown yet: none of its own, the default one for its kind. */
  bool has_layout = false;
  ScreenNode layout;
  std::vector<ScreenFloat> floating;

  bool operator==(const ScreenWorkspace &) const = default;
};

struct Screen {
  std::vector<ScreenWorkspace> workspaces;
  int active = 0;
  /* The viewport last used (ScreenArea::id): its shading and overlays are the document's. */
  int viewport = 0;

  bool operator==(const Screen &) const = default;
};

}  // namespace oanim
