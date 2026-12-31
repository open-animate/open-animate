/* Timeline editor: a header with menus, playback buttons and the
 * frame fields, then a ruler with frame numbers, the playhead and the frame range. */

#define IMGUI_DEFINE_MATH_OPERATORS
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>

#include "anim/layer_pick.hh"
#include "anim/animation.hh"
#include "anim/edit_pose.hh"
#include "anim/frame_by_frame.hh"
#include "anim/controller.hh"
#include "anim/draw_order.hh"
#include "anim/switch.hh"
#include "anim/motion_path.hh"
#include "anim/onion.hh"
#include "assets/asset_library.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "editors/header_row.hh"
#include "editors/editors.hh"
#include "editors/select_box.hh"
#include "editors/timeline_frames.hh"
#include "editors/timeline_media.hh"
#include "editors/num_input.hh"
#include "editors/timeline_path.hh"
#include "editors/ui.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "ui/icons.hh"
#include "ops/undo.hh"
#include "wm/context.hh"
#include "wm/cursor.hh"
#include "wm/file_drop.hh"
#include "wm/keymap.hh"
#include "wm/trackpad.hh"
#include "core/profile.hh"
#include "ui/theme.hh"
#include "ui/ui_colors.hh"

namespace oanim {

/* The timeline's (dope sheet's) colours. */
#define COL_ICON ui_col(UiColor::Text)
#define COL_REGION ui_col(UiColor::TimelineRegion)
#define COL_OUTSIDE_RANGE ui_col(UiColor::TimelineOutsideRange)
/* Outside the Preview Range: a dark orange over the frames that don't play; its fields take a share of it. */
#define COL_OUTSIDE_PREVIEW ui_col(UiColor::TimelinePreviewOutside)
#define COL_PREVIEW_FIELD ui_col(UiColor::TimelinePreviewField)
/* The frames a Ctrl Alt P drag covers. */
#define COL_PREVIEW_DRAG ui_col(UiColor::TimelinePreviewDrag)
#define COL_GRID ui_col(UiColor::TimelineGrid)
#define COL_GRID_MINOR ui_col(UiColor::TimelineGridMinor)
#define COL_RULER_TEXT ui_col(UiColor::TextSoft)
#define COL_PLAYHEAD ui_col(UiColor::Playhead)
/* Keyframe diamonds: light grey, orange when selected. */
#define COL_KEY ui_col(UiColor::TimelineKey)
#define COL_KEY_SELECTED ui_col(UiColor::TimelineKeySelected)
/* Breakdowns: deep blue, light blue when selected. */
#define COL_BREAKDOWN ui_col(UiColor::TimelineKeyBreakdown)
#define COL_BREAKDOWN_SELECTED ui_col(UiColor::TimelineKeyBreakdownSelected)
#define COL_RECORD ui_col(UiColor::TimelineRecord)
#define COL_POSE_FRAME ui_col(UiColor::CanvasPoseFrame)
/* Editing an action instead of the mainline: orange for "not the main data". */
#define COL_ACTION_ACTIVE ui_col(UiColor::TimelineActionActive)
#define COL_FIX_ACTIVE ui_col(UiColor::TimelineFixActive)
#define COL_FIX_TEXT ui_col(UiColor::TimelineFixText)
#define COL_ACTION_TINT ui_col(UiColor::TimelineActionTint)

enum class Icon { Record, JumpStart, KeyPrev, PlayReverse, Play, Pause, KeyNext, JumpEnd, Stepped, Menu, Onion, Path, Chain, Pointer, Lock, Actions, Bone, Knob, Mainline };

/* Where a button sits in a row of joined buttons (aligned buttons): only the row's outer
 * corners are round. */
enum class Joined { Alone, First, Middle, Last };

static void diamond(ImDrawList *dl, ImVec2 c, float r, ImU32 col)
{
  dl->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y), col);
}

/* The link icon (Time Together's mark, Key Whole Drawing's rows, 2-Way Linked rows), `s` from the middle to the ends. */
static void chain_draw(ImDrawList *dl, ImVec2 c, float s, ImU32 col)
{
  /* (The icon's chain reaches 6.5 of its 16 across from the middle.) */
  ui_icon_centered(dl, "chain", c, std::round(s * 2.0f * 16.0f / 13.0f), col);
}

/* The icon's shapes, every colour `rim` when given (its halo's copies), else its own. */
static void icon_shapes(ImDrawList *dl, Icon icon, ImVec2 c, float s, bool on, ImU32 col, const ImU32 *rim)
{
  const auto own = [rim](ImU32 v) { return rim ? *rim : v; };
  col = own(col);
  switch (icon) {
    case Icon::Menu: {
      /* The small down arrow of a menu button. */
      const float w = s * 0.55f;
      const ImVec2 pts[3] = {c + ImVec2(-w, -w * 0.45f), c + ImVec2(0.0f, w * 0.55f), c + ImVec2(w, -w * 0.45f)};
      dl->AddPolyline(pts, 3, col, 0, std::max(1.2f, s * 0.22f));
      break;
    }
    case Icon::Pointer: {
      /* Only Show Selected: the mouse pointer. */
      (void)on;
      const ImVec2 pts[7] = {c + ImVec2(-s * 0.55f, -s), c + ImVec2(s * 0.75f, s * 0.25f), c + ImVec2(s * 0.1f, s * 0.3f),
                             c + ImVec2(s * 0.45f, s), c + ImVec2(s * 0.15f, s * 1.1f), c + ImVec2(-s * 0.2f, s * 0.42f),
                             c + ImVec2(-s * 0.55f, s * 0.8f)};
      dl->AddConcavePolyFilled(pts, 7, col);
      break;
    }
    case Icon::Lock: {
      /* A padlock, its shackle lifted when open. */
      dl->AddRectFilled(c + ImVec2(-s * 0.7f, -s * 0.1f), c + ImVec2(s * 0.7f, s * 0.85f), col, 1.0f);
      const float shift = on ? 0.0f : s * 0.5f;
      dl->PathArcTo(c + ImVec2(shift, -s * 0.15f), s * 0.45f, 3.14159265f, 2.0f * 3.14159265f, 10);
      dl->PathStroke(col, 0, std::max(1.3f, s * 0.22f));
      break;
    }
    case Icon::Chain:
      /* Two links of a chain, slanted: Time Together. */
      (void)on;
      chain_draw(dl, c, s, col);
      break;
    case Icon::Actions: {
      /* A strip of film: the actions, each a timeline of its own. */
      (void)on;
      dl->AddRect(c + ImVec2(-s * 0.85f, -s * 0.65f), c + ImVec2(s * 0.85f, s * 0.65f), col, 1.5f, 0, 1.3f);
      for (int i = 0; i < 3; i++) {
        const float x = -s * 0.5f + float(i) * s * 0.5f;
        dl->AddRectFilled(c + ImVec2(x - s * 0.12f, -s * 0.5f), c + ImVec2(x + s * 0.12f, -s * 0.3f), col);
        dl->AddRectFilled(c + ImVec2(x - s * 0.12f, s * 0.3f), c + ImVec2(x + s * 0.12f, s * 0.5f), col);
      }
      break;
    }
    case Icon::Bone:
      /* The Layers editor's bone layer icon (scripts/icons/tab_bone.svg). */
      (void)on;
      ui_icon_centered(dl, "tab_bone", c, s * 2.2f, col);
      break;
    case Icon::Knob: {
      /* A 2 Axis Controller: its box with the knob inside. */
      (void)on;
      dl->AddRect(c + ImVec2(-s * 0.75f, -s * 0.75f), c + ImVec2(s * 0.75f, s * 0.75f), col, 1.5f, 0, 1.3f);
      dl->AddCircleFilled(c + ImVec2(s * 0.15f, -s * 0.1f), s * 0.28f, col, 10);
      break;
    }
    case Icon::Mainline: {
      /* A timeline with its keys. */
      (void)on;
      dl->AddLine(c + ImVec2(-s, 0.0f), c + ImVec2(s, 0.0f), col, 1.3f);
      diamond(dl, c + ImVec2(-s * 0.5f, 0.0f), s * 0.38f, col);
      diamond(dl, c + ImVec2(s * 0.5f, 0.0f), s * 0.38f, col);
      break;
    }
    default:
      /* drawn from SVGs, icon_svg_draw */
      break;
  }
}

/* The header's icons drawn from SVGs (scripts/icons/timeline_*.svg), on the 16 grid in the toolbar's way: the
 * white parts in the theme's Icon (Icon on Accent on a button that is on), each coloured part a file of its own in
 * its named colour (Icon Parts' Onion Skins and Motion Path Soft, the record dot's red), with the Icon Shadow where
 * hard to see. `s` is a hand-drawn icon's half size; the SVG's square is 2.4 times it. False for an icon still drawn
 * by hand. */
struct IconSvgPart {
  const char *name;
  ImU32 col;
  /* drawn as it is (the record dot): no Icon colour laid on, no rim */
  bool as_is;
};

static std::vector<IconSvgPart> icon_svg_parts(Icon icon, bool on)
{
  const char *main = nullptr;
  switch (icon) {
    case Icon::Play: main = "timeline_play"; break;
    case Icon::PlayReverse: main = "timeline_play_reverse"; break;
    case Icon::Pause: main = "timeline_pause"; break;
    case Icon::JumpStart: main = "timeline_jump_start"; break;
    case Icon::JumpEnd: main = "timeline_jump_end"; break;
    case Icon::KeyPrev: main = "timeline_key_prev"; break;
    case Icon::KeyNext: main = "timeline_key_next"; break;
    case Icon::Stepped: main = "timeline_stepped"; break;
    case Icon::Onion: main = "timeline_onion"; break;
    case Icon::Path: main = "timeline_path"; break;
    case Icon::Record: main = "timeline_record_ring"; break;
    default: return {};
  }
  /* A coloured part, as the toolbar's (Icon Saturation, Keep Parts Readable); with Parts on Accent following the
   * accent, in the white parts' colour. */
  const auto part = [on](UiColor named) {
    if (on && preferences().theme.parts_on_accent == PARTS_FOLLOW_ON_ACCENT) {
      return ImU32(COL_ICON);
    }
    const unsigned int rgb = icon_part_color_shown(named, on);
    return IM_COL32((rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff, 255);
  };
  std::vector<IconSvgPart> parts;
  /* Parts behind the main one: the ghosts behind the frame shown, the path's dots before its end. */
  if (icon == Icon::Onion) {
    parts.push_back({"timeline_onion_ghosts", part(UiColor::IconPartOnion), false});
  }
  else if (icon == Icon::Path) {
    parts.push_back({"timeline_path_dots", part(UiColor::IconPartMotionPathSoft), false});
  }
  parts.push_back({main, icon == Icon::Record ? ImU32(ui_col(UiColor::TimelineRecordRing)) : ImU32(COL_ICON), false});
  if (icon == Icon::Record) {
    /* The red dot on the ring, as it is: no Icon colour laid on, and no rim cutting into the ring. */
    parts.push_back({"timeline_record_dot", COL_RECORD, true});
  }
  return parts;
}

static bool icon_svg_draw(ImDrawList *dl, Icon icon, ImVec2 c, float s, bool on)
{
  const std::vector<IconSvgPart> parts = icon_svg_parts(icon, on);
  if (parts.empty()) {
    return false;
  }
  const float px = std::round(s * 2.4f);
  for (const IconSvgPart &p : parts) {
    const IconOnScope as_is(p.as_is ? IconOn::Canvas : on ? IconOn::Accent : IconOn::Plain);
    ui_icon_centered(dl, p.name, c, px, p.col);
  }
  return true;
}

std::vector<TimelineIconPart> timeline_header_icon_parts(const std::string &button, bool on)
{
  static const std::map<std::string, Icon> ICONS = {
      {"onion", Icon::Onion},         {"path", Icon::Path},           {"record", Icon::Record},
      {"jump_start", Icon::JumpStart}, {"key_prev", Icon::KeyPrev},    {"play_reverse", Icon::PlayReverse},
      {"play", Icon::Play},           {"pause", Icon::Pause},         {"key_next", Icon::KeyNext},
      {"jump_end", Icon::JumpEnd},    {"stepped", Icon::Stepped}};
  std::vector<TimelineIconPart> out;
  const auto it = ICONS.find(button);
  if (it == ICONS.end()) {
    return out;
  }
  for (const IconSvgPart &p : icon_svg_parts(it->second, on)) {
    const unsigned int rgb = (p.col & 0xff) << 16 | (p.col & 0xff00) | ((p.col >> 16) & 0xff);
    out.push_back({p.name, rgb, p.as_is});
  }
  return out;
}

static void icon_draw(ImDrawList *dl, Icon icon, ImVec2 c, float s, bool on)
{
  if (icon_svg_draw(dl, icon, c, s, on)) {
    return;
  }
  /* The theme's Icon Brightness (Over Accent on a button that is on), and its Icon Shadow as a halo. */
  const ImU32 col = ui_icon_ink(COL_ICON, on);
  ImU32 rim = 0;
  float r = 0.0f;
  if (icon != Icon::Bone && ui_icon_halo(col, on, &rim, &r)) {
    for (const auto &way : UI_ICON_HALO_WAYS) {
      icon_shapes(dl, icon, c + ImVec2(float(way[0]) * r, float(way[1]) * r), s, on, col, &rim);
    }
  }
  icon_shapes(dl, icon, c, s, on, col, nullptr);
}

/* An arrow pointing to a ControllerSide (right, left, up or down) about `c`, `s` from the middle to its tip. */
static void arrow_draw(ImDrawList *dl, ImVec2 c, float s, int side, ImU32 col)
{
  const ImVec2 d = side == CONTROLLER_RIGHT ? ImVec2(1.0f, 0.0f)
                   : side == CONTROLLER_LEFT ? ImVec2(-1.0f, 0.0f)
                   : side == CONTROLLER_UP   ? ImVec2(0.0f, -1.0f)
                                             : ImVec2(0.0f, 1.0f);
  const ImVec2 n(-d.y, d.x), tip = c + d * s;
  const float t = std::max(1.3f, s * 0.2f);
  dl->AddLine(c - d * s, tip, col, t);
  dl->AddLine(tip, tip - d * (s * 0.6f) + n * (s * 0.55f), col, t);
  dl->AddLine(tip, tip - d * (s * 0.6f) - n * (s * 0.55f), col, t);
}

/* A header button as the viewport header's joined ones (ui_joined_button): the button's colour, the toggle's when on, no
 * outline, round only at the outer ends of the row it is `joined` in. */
static bool icon_button(const char *id, Icon icon, bool on, const char *tooltip, const std::string &shortcut,
                        Joined joined = Joined::Alone, float width = 0.0f)
{
  const float h = ImGui::GetFrameHeight();
  const float w = width > 0.0f ? width : h;
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const int corners = joined == Joined::Alone   ? ImDrawFlags_RoundCornersAll
                      : joined == Joined::First ? ImDrawFlags_RoundCornersLeft
                      : joined == Joined::Last  ? ImDrawFlags_RoundCornersRight
                                                : ImDrawFlags_RoundCornersNone;
  const bool pressed = ui_joined_button(id, nullptr, ImVec2(w, h), corners, on);
  icon_draw(ImGui::GetWindowDrawList(), icon, p + ImVec2(w * 0.5f, h * 0.5f), h * 0.3f, on);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    if (shortcut.empty()) {
      ImGui::SetTooltip("%s", tooltip);
    }
    else {
      ImGui::SetTooltip("%s\nShortcut: %s", tooltip, shortcut.c_str());
    }
  }
  return pressed;
}

/* A toggle above the timeline as the viewport header's are: the button's colour, the toggle's when on, no outline;
 * joined to its dropdown (panel_arrow) on the right unless `corners` says otherwise. */
static bool panel_toggle(const char *id, Icon icon, bool on, const char *tooltip,
                         int corners = ImDrawFlags_RoundCornersLeft)
{
  const float h = ImGui::GetFrameHeight();
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const bool pressed = ui_joined_button(id, nullptr, ImVec2(h, h), corners, on);
  icon_draw(ImGui::GetWindowDrawList(), icon, p + ImVec2(h * 0.5f, h * 0.5f), h * 0.3f, on);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", tooltip);
  }
  return pressed;
}

/* A panel toggle's dropdown arrow, `w` wide: darker than the header, lit while its `popup` is open (or `lit`). */
static bool panel_arrow(const char *id, const char *popup, const char *tooltip, float w, bool lit = false)
{
  const bool pressed = ui_joined_button(id, "arrow_down", ImVec2(w, ImGui::GetFrameHeight()),
                                        ImDrawFlags_RoundCornersRight, lit || ImGui::IsPopupOpen(popup), true, 12.0f);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", tooltip);
  }
  return pressed;
}

/* A button that runs an operator, with its name and shortcut as the tooltip. */
static void operator_icon_button(Context &C, const char *id, Icon icon, const char *idname,
                                 Joined joined = Joined::Alone)
{
  const OperatorType *ot = operators().find(idname);
  if (!ot) {
    return;
  }
  if (icon_button(id, icon, false, ot->name.c_str(), keymaps().shortcut_for(idname), joined)) {
    operator_call(C, idname);
  }
}

static void view_frame_all(Area &area, const Document &doc)
{
  const float span = float(std::max(doc.frame_end - doc.frame_start, 10));
  const float margin = span * 0.04f + 1.0f;
  area.view_start = float(doc.frame_start) - margin;
  area.view_end = float(doc.frame_end) + margin;
}

float timeline_rows_scrolled(float scroll, float wheel, float row_h, int rows, float rows_h)
{
  const float most = std::max(0.0f, float(std::max(rows, 0)) * row_h - rows_h);
  return std::clamp(scroll - wheel * row_h * 2.0f, 0.0f, most);
}

/* How thick the scroll bar under the keys is, and the gap left either side of it. */
static float scroll_bar_height()
{
  return std::max(6.0f, ImGui::GetFontSize() * 0.45f);
}
constexpr float SCROLL_BAR_GAP = 2.0f;

static std::array<float, 2> g_last_row = {};

std::array<float, 2> timeline_last_row()
{
  return g_last_row;
}

void timeline_trackpad(float &start, float &end, float at, float width, const TrackpadScroll &scroll, float pinch,
                       bool ctrl, bool invert)
{
  const float span = end - start;
  if (pinch != 0.0f || (ctrl && scroll.any())) {
    const float factor = trackpad_span_zoom(pinch, ctrl ? scroll : TrackpadScroll(), invert).x;
    const float now = std::clamp(span * factor, 10.0f, 200000.0f);
    start += at * (span - now);
    end = start + now;
  }
  if (!ctrl && scroll.x != 0.0f) {
    const float by = -scroll.x / std::max(width, 1.0f) * (end - start);
    start += by;
    end += by;
  }
}

std::pair<float, float> timeline_scrollbar_drag(float start, float end, int part, float frames)
{
  /* The bar's ends zoom that side, never closer than 10 frames; the bar itself pans. */
  constexpr float MIN_SPAN = 10.0f;
  if (part == 1) {
    start = std::min(start + frames, end - MIN_SPAN);
  }
  else if (part == 2) {
    end = std::max(end + frames, start + MIN_SPAN);
  }
  else {
    start += frames;
    end += frames;
  }
  return {start, end};
}

static void view_center_current(Area &area, const Document &doc)
{
  const float half = (area.view_end - area.view_start) * 0.5f;
  area.view_start = float(document_frame(doc)) - half;
  area.view_end = float(document_frame(doc)) + half;
}

/* An integer field that pushes an undo step when the user lets go of it. */
static void frame_field(Context &C, const char *id, int *value, const char *format, float width,
                        const char *undo_name, int *end = nullptr)
{
  ImGui::SetNextItemWidth(width);
  ui_drag_int(id, value, 0.25f, 0, 1048574, format, ImGuiSliderFlags_AlwaysClamp);
  static int was = 0, end_was = 0;
  static bool pushed = false;
  if (ImGui::IsItemActivated()) {
    was = *value;
    end_was = end ? *end : 0;
    pushed = false;
  }
  if (end && (ImGui::IsItemActive() || ImGui::IsItemDeactivated())) {
    /* Pushed along only as far as the start is past where it was: back there with the start (dragged back, or Esc). Until
     * then it is its own field's: what was typed there goes in after the start is taken (Shift Tab from it). */
    if (!pushed) {
      end_was = *end;
    }
    if (pushed || *value > end_was) {
      *end = std::max(end_was, *value);
      pushed = true;
    }
  }
  if (undo_name && ImGui::IsItemDeactivatedAfterEdit() && C.undo && (*value != was || (end && *end != end_was))) {
    C.undo->push(undo_name, *C.document);
  }
}

/* --- The action menu's rows --------------------------------------------------------------------------------------- */

/* The tab the menu was last on (the mainline opens on it). */
static int g_action_tab = 0;

static bool action_menu_match(const std::string &name, const std::string &filter)
{
  if (filter.empty()) {
    return true;
  }
  const auto low = [](std::string text) {
    for (char &ch : text) {
      ch = char(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
  };
  return low(name).find(low(filter)) != std::string::npos;
}

/* The bone layer whose actions the menu adds to: the one being edited, else the one the active layer is in. */
static Layer *action_menu_owner(Document &doc)
{
  Layer *owner = doc.action.empty() ? action_owner(doc, doc.active_layer) : layer_find(doc, doc.action_layer);
  return owner ? owner : action_owner(doc, doc.active_layer);
}

std::vector<ActionMenuRow> action_menu_rows(Document &doc, const std::string &filter)
{
  std::vector<ActionMenuRow> rows;
  ActionMenuRow mainline;
  mainline.tab = -1;
  rows.push_back(mainline);
  Layer *owner = action_menu_owner(doc);
  /* The bone layer it's in, and those around it: their actions animate this one too. */
  std::vector<Layer *> rigs = action_owners(doc, doc.active_layer);
  if (owner && std::find(rigs.begin(), rigs.end(), owner) == rigs.end()) {
    rigs.insert(rigs.begin(), owner);
  }
  const auto heading = [&](const Layer *rig) { return rig == rigs.front() ? std::string() : rig->name; };

  /* The Actions tab: New at the top, then each bone layer's ordinary actions. */
  if (owner) {
    ActionMenuRow add;
    add.rig = owner->id;
    add.add = true;
    rows.push_back(add);
  }
  for (Layer *rig : rigs) {
    for (const std::string &name : rig->actions) {
      if (!action_bone_of(*rig, name) && !bone_fix_find(*rig, name) && action_menu_match(name, filter)) {
        ActionMenuRow row;
        row.rig = rig->id;
        row.rig_heading = heading(rig);
        row.name = name;
        rows.push_back(row);
      }
    }
  }

  /* The Bone actions tab: each bone's in the order they were made, then the fixes. */
  const auto bone_rows = [&](Layer &rig, const Bone &bone) {
    const bool knob = bone_is_controller(bone);
    const BoneTurnSlots slots = knob ? BoneTurnSlots() : bone_turn_slots(doc, rig, bone);
    const bool bone_matches = action_menu_match(bone.name, filter);
    std::vector<ActionMenuRow> own;
    for (const std::string &name : rig.actions) {
      if (action_bone_of(rig, name) != &bone || bone_fix_find(rig, name)) {
        continue;
      }
      if (!bone_matches && !action_menu_match(name, filter)) {
        continue;
      }
      ActionMenuRow row;
      row.tab = 1;
      row.rig = rig.id;
      row.rig_heading = heading(&rig);
      row.group = bone.name;
      row.group_kind = knob ? 2 : 1;
      row.name = name;
      int side = -1;
      if (knob && controller_of_action(rig, name, &side) == &bone) {
        row.arrow = side;
      }
      else if (!knob) {
        row.arrow = name == slots.action[0] ? CONTROLLER_LEFT : name == slots.action[1] ? CONTROLLER_RIGHT : -1;
      }
      row.full_turn = action_bone_action_full_turn(rig, name);
      if (BoneDrive drive = BoneDrive::Turn; !knob && bone_drive_of_action(rig, name, &drive, &side)) {
        row.full_turn = action_loops(rig, name);
        char every[32];
        std::snprintf(every, sizeof(every), "%.2f", double(bone.slide_repeat));
        static const char *ways[BONE_DRIVES][2] = {
            {"", ""}, {"Slides forward", "Slides back"}, {"Slides left", "Slides right"}, {"Grows", "Shrinks"}};
        row.drive_tip = row.full_turn ? std::string("Slides along its X, once every ") + every + ", again and again"
                                      : std::string(ways[size_t(drive)][side == 0 ? 0 : 1]);
      }
      own.push_back(row);
    }
    /* A controller's sides in their order (Right, Left, Up, Down); a bone's turns counterclockwise first, then its
     * slides and sizes. */
    const auto order = [&](const ActionMenuRow &row) {
      return row.arrow < 0 ? CONTROLLER_SIDES : knob ? row.arrow : row.arrow == CONTROLLER_LEFT ? 0 : 1;
    };
    std::stable_sort(own.begin(), own.end(),
                     [&](const ActionMenuRow &a, const ActionMenuRow &b) { return order(a) < order(b); });
    rows.insert(rows.end(), own.begin(), own.end());
  };
  for (Layer *rig : rigs) {
    std::vector<const Bone *> seen;
    for (const std::string &name : rig->actions) {
      const Bone *bone = bone_fix_find(*rig, name) ? nullptr : action_bone_of(*rig, name);
      if (bone && std::find(seen.begin(), seen.end(), bone) == seen.end()) {
        seen.push_back(bone);
        bone_rows(*rig, *bone);
      }
    }
    for (const std::string &name : rig->actions) {
      const BoneFix *fix = bone_fix_find(*rig, name);
      if (!fix || !action_menu_match(name, filter)) {
        continue;
      }
      ActionMenuRow row;
      row.tab = 1;
      row.rig = rig->id;
      row.rig_heading = heading(rig);
      row.group = "Fixes";
      row.group_kind = 3;
      row.name = name;
      row.strength = bone_fix_play(*rig, *fix, doc.action == name && doc.action_layer == rig->id).strength;
      rows.push_back(row);
    }
  }
  return rows;
}

int action_menu_tab_opening(Document &doc)
{
  if (!doc.action.empty()) {
    for (const ActionMenuRow &row : action_menu_rows(doc, "")) {
      if (!row.add && row.tab >= 0 && row.name == doc.action && row.rig == doc.action_layer) {
        return row.tab;
      }
    }
  }
  return g_action_tab;
}

/* Which timeline is edited: the mainline, or an action of the bone layer the active layer is in or of
 * one around it, a switch between the mainline and an action. The + next to it adds an action.
 *
 * The list, opening above it: Mainline on top, a filter, then two tabs: Actions (New first), and Bone actions (each
 * bone's, with arrows for the way each goes; then the fixes, with how much each plays now). Right-click an action to
 * rename or delete it. */
static void action_menu(Context &C, float width)
{
  Document &doc = *C.document;
  const bool in_action = !doc.action.empty();
  Layer *owner = in_action ? layer_find(doc, doc.action_layer) : action_owner(doc, doc.active_layer);
  if (in_action && !owner) {
    owner = action_owner(doc, doc.active_layer);
  }
  const BoneFix *editing_fix = in_action && owner ? bone_fix_find(*owner, doc.action) : nullptr;
  const std::string preview = !in_action ? "Mainline" : editing_fix ? "Fix: " + doc.action : doc.action;

  /* A fix's name is the actions it ends on: wider, to read whole. */
  if (editing_fix) {
    const float h = ImGui::GetFrameHeight();
    width = std::max(width, std::min(ImGui::CalcTextSize(preview.c_str()).x + h * 2.5f, h * 14.0f));
  }
  const float plus_w = owner ? ImGui::GetFrameHeight() : 0.0f;
  /* Drawn as a combo, its list a popup that always opens above it (ImGui's combo picks above or below by the room). */
  bool open = false;
  float button_w = 0.0f;
  {
    const ImGuiStyle &style = ImGui::GetStyle();
    const float frame_h = ImGui::GetFrameHeight();
    const ImVec2 a = ImGui::GetCursorScreenPos(), b = a + ImVec2(width - plus_w - (owner ? 1.0f : 0.0f), frame_h);
    button_w = b.x - a.x;
    const bool pressed = ImGui::InvisibleButton("##action", b - a);
    const bool hovered = ImGui::IsItemHovered();
    if (pressed && !ImGui::IsPopupOpen("##action_list")) {
      ImGui::OpenPopup("##action_list");
    }
    const bool list_open = ImGui::IsPopupOpen("##action_list");
    ImDrawList *bar = ImGui::GetWindowDrawList();
    const float value_x2 = std::max(a.x, b.x - frame_h);
    /* As the viewport header's dropdowns: the name on the button's colour (an action's orange, a fix's colour), a
     * pixel from its arrow on the darker box, lit while the list is open; no outline. With a + after it, the group's
     * right end is the +'s. */
    const ImU32 frame_col = hovered      ? ImGui::GetColorU32(ImGuiCol_ButtonHovered)
                            : editing_fix ? COL_FIX_ACTIVE
                            : in_action   ? COL_ACTION_ACTIVE
                                          : ImGui::GetColorU32(ImGuiCol_Button);
    bar->AddRectFilled(a, ImVec2(value_x2, b.y), frame_col, style.FrameRounding, ImDrawFlags_RoundCornersLeft);
    bar->AddRectFilled(ImVec2(value_x2 + 1.0f, a.y), b,
                       list_open ? ImGui::GetColorU32(ImGuiCol_ButtonActive) :
                                   ImGui::ColorConvertFloat4ToU32(ui_dropdown_box_color(hovered)),
                       style.FrameRounding, owner ? ImDrawFlags_RoundCornersNone : ImDrawFlags_RoundCornersRight);
    ui_icon_centered(bar, "arrow_down", ImVec2((value_x2 + 1.0f + b.x) * 0.5f, (a.y + b.y) * 0.5f),
                     std::round(ui_space(12.0f)), ui_col(UiColor::Icon));
    ImGui::RenderTextClipped(a + style.FramePadding, ImVec2(value_x2, b.y), preview.c_str(), nullptr, nullptr);
    if (list_open) {
      /* Its bottom on the button's top, at least as wide, and as tall as ImGui's large combo lists at most. */
      ImGui::SetNextWindowPos(a, ImGuiCond_Always, ImVec2(0.0f, 1.0f));
      ImGui::SetNextWindowSizeConstraints(ImVec2(b.x - a.x, 0.0f),
                                          ImVec2(FLT_MAX, std::max(frame_h, a.y - ImGui::GetMainViewport()->WorkPos.y) -
                                                              style.WindowPadding.y));
      open = ImGui::BeginPopup("##action_list");
    }
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    if (editing_fix) {
      std::string bones;
      for (const uint64_t id : editing_fix->follows) {
        if (const Bone *b = bone_find(*owner, id)) {
          bones += (bones.empty() ? "" : " and ") + b->name;
        }
      }
      ImGui::SetTooltip("Editing the fix that follows %s%s", bones.c_str(),
                        preferences().python_tooltips ? "\n\nPython: oanim.data.document.action" : "");
    }
    else {
      ImGui::SetTooltip("Timeline being edited: the mainline or an action%s",
                        preferences().python_tooltips ? "\n\nPython: oanim.data.document.action" : "");
    }
  }
  /* Right-click Rename: the action, and the name being typed. */
  static std::string renaming, rename_to;
  static uint64_t renaming_layer = 0;
  /* The timeline whose list asked: another one open leaves its box alone. */
  static ImGuiID renaming_in = 0;
  const ImGuiID rename_box = ImGui::GetID("##rename_action");
  static char new_name[64] = "Action";
  bool want_new = false;
  if (open) {
    std::string doomed;
    uint64_t doomed_layer = 0;
    static std::string filter;
    const ImGuiStyle &style = ImGui::GetStyle();
    const float h = ImGui::GetTextLineHeight();
    /* Where rows draw: the popup's, then the scrolling list's. */
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const bool appearing = ImGui::IsWindowAppearing();
    int force_tab = -1;
    if (appearing) {
      filter.clear();
      force_tab = action_menu_tab_opening(doc);
    }
    const auto percent = [](float share) { return std::to_string(int(std::lround(share * 100.0f))) + "%"; };

    /* An action's row: its name, and at the right its tag (Loop, a fix's share) and arrow. */
    const auto action_item = [&](const ActionMenuRow &row) {
      Layer *rig = layer_find(doc, row.rig);
      if (!rig) {
        return;
      }
      const std::string &name = row.name;
      ImGui::PushID(int(rig->id));
      ImGui::PushID(name.c_str());
      const bool here = in_action && doc.action == name && doc.action_layer == rig->id;
      if (ImGui::Selectable(name.c_str(), here)) {
        operator_call(C, "anim.action_set", {{"name", name}, {"layer", std::to_string(rig->id)}});
      }
      const bool hovered = ImGui::IsItemHovered();
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        if (row.strength >= 0.0f) {
          std::string bones;
          for (const uint64_t id : bone_fix_find(*rig, name)->follows) {
            if (const Bone *b = bone_find(*rig, id)) {
              bones += (bones.empty() ? "" : " and ") + b->name;
            }
          }
          ImGui::SetTooltip("Follows %s along its line (%s now)", bones.c_str(), percent(row.strength).c_str());
        }
        else if (!row.drive_tip.empty()) {
          ImGui::SetTooltip("%s", row.drive_tip.c_str());
        }
        else if (row.arrow >= 0) {
          const char *way = row.group_kind == 2 ? controller_side_name(row.arrow)
                            : row.arrow == CONTROLLER_LEFT ? "Turns counterclockwise"
                                                            : "Turns clockwise";
          ImGui::SetTooltip("%s%s", way, row.full_turn ? ", a whole turn round and round" : "");
        }
      }
      const std::string tag = row.strength > 0.0f ? percent(row.strength) : row.full_turn ? "Loop" : "";
      const float arrow_w = row.arrow >= 0 ? h * 1.2f : 0.0f;
      const float tag_w = tag.empty() ? 0.0f : ImGui::CalcTextSize(tag.c_str()).x + (arrow_w > 0.0f ? h * 0.3f : 0.0f);
      if (arrow_w + tag_w > 0.0f) {
        ImGui::SameLine(std::max(ImGui::GetCursorPosX() + h * 0.5f, ImGui::GetWindowContentRegionMax().x - arrow_w - tag_w));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const ImU32 col = row.strength > 0.0f ? COL_FIX_TEXT : ImGui::GetColorU32(ImGuiCol_TextDisabled);
        if (!tag.empty()) {
          dl->AddText(p, col, tag.c_str());
        }
        if (row.arrow >= 0) {
          arrow_draw(dl, ImVec2(p.x + tag_w + arrow_w * 0.5f, p.y + h * 0.5f), h * 0.36f, row.arrow,
                     ImGui::GetColorU32(ImGuiCol_Text));
        }
        ImGui::Dummy(ImVec2(arrow_w + tag_w, h));
      }
      /* Right-click: the action's own menu. */
      if (hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
        ImGui::OpenPopup("##action_menu");
      }
      if (ui_menu_begin("##action_menu")) {
        /* A controller's own actions aren't named after anything. */
        const bool is_action_bone_action = controller_dial_of_action(*rig, name) != nullptr;
        if (ui_menu_item("Rename...", nullptr, false, !is_action_bone_action)) {
          renaming = name;
          renaming_layer = rig->id;
          renaming_in = rename_box;
          rename_to = name;
        }
        if (is_action_bone_action && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
          ImGui::SetTooltip("Named after its bone: rename the bone instead");
        }
        if (ui_menu_item("Delete")) {
          doomed = name;
          doomed_layer = rig->id;
        }
        ui_menu_end();
      }
      ImGui::PopID();
      ImGui::PopID();
    };

    /* Mainline, always on top: a row like the actions, with a line under it. */
    {
      const ImVec2 p = ImGui::GetCursorScreenPos();
      const float text_x = h * 1.6f;
      ImGui::Dummy(ImVec2(text_x + ImGui::CalcTextSize("Mainline").x, 0.0f));
      ImGui::SetCursorScreenPos(p);
      if (ImGui::Selectable("##mainline", !in_action)) {
        operator_call(C, "anim.action_set", {{"name", ""}});
      }
      icon_draw(dl, Icon::Mainline, ImVec2(p.x + h * 0.65f, p.y + h * 0.5f), h * 0.42f, false);
      dl->AddText(ImVec2(p.x + text_x, p.y), ImGui::GetColorU32(ImGuiCol_Text), "Mainline");
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("The scene's own timeline, outside every action");
      }
    }
    ImGui::Separator();
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (appearing) {
      ImGui::SetKeyboardFocusHere();
    }
    const bool typed = ui_input_with_hint("##action_filter", "Filter", &filter);
    const std::vector<ActionMenuRow> rows = action_menu_rows(doc, filter);
    int count[2] = {0, 0};
    for (const ActionMenuRow &row : rows) {
      if (row.tab >= 0 && !row.add) {
        count[row.tab]++;
      }
    }
    /* Typing: over to the other tab when only it has what was typed. */
    if (typed && count[g_action_tab] == 0 && count[1 - g_action_tab] > 0) {
      force_tab = 1 - g_action_tab;
    }

    /* A tab's rows, under headings for the bone layers after the first and for each bone (or the fixes). */
    const auto tab_rows = [&](int tab) {
      uint64_t last_rig = 0;
      const std::string none = "\x01";
      const std::string *last_group = &none;
      for (const ActionMenuRow &row : rows) {
        if (row.tab != tab) {
          continue;
        }
        if (row.rig != last_rig) {
          last_rig = row.rig;
          last_group = &none;
          if (!row.rig_heading.empty()) {
            ImGui::SeparatorText(row.rig_heading.c_str());
          }
        }
        if (row.group != *last_group) {
          last_group = &row.group;
          if (!row.group.empty()) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const Icon icon = row.group_kind == 2 ? Icon::Knob : row.group_kind == 3 ? Icon::Chain : Icon::Bone;
            icon_draw(dl, icon, ImVec2(p.x + h * 0.5f, p.y + h * 0.5f), h * 0.36f, false);
            ImGui::SetCursorScreenPos(ImVec2(p.x + h * 1.2f, p.y));
            ImGui::TextDisabled("%s", row.group.c_str());
          }
        }
        if (!row.group.empty()) {
          ImGui::Indent(h);
        }
        if (row.add) {
          if (ui_icon_selectable("+ New action##new_action_row", "plus", "New action")) {
            want_new = true;
          }
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::SetTooltip("New action for \"%s\"", owner ? owner->name.c_str() : "");
          }
        }
        else {
          action_item(row);
        }
        if (!row.group.empty()) {
          ImGui::Unindent(h);
        }
      }
    };

    /* The two tabs, as icons with how many each holds. */
    if (ImGui::BeginTabBar("##action_tabs")) {
      for (int tab = 0; tab < 2; tab++) {
        const std::string label = "      " + std::to_string(count[tab]) + (tab == 0 ? "###actions" : "###bone_actions");
        const bool shown = ImGui::BeginTabItem(label.c_str(), nullptr, force_tab == tab ? ImGuiTabItemFlags_SetSelected : 0);
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        icon_draw(dl, tab == 0 ? Icon::Actions : Icon::Bone,
                  ImVec2(a.x + style.FramePadding.x + h * 0.55f, (a.y + b.y) * 0.5f), h * 0.42f, false);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
          ImGui::SetTooltip(tab == 0 ? "Actions" : "Bone actions: action bone actions and fixes");
        }
        if (shown) {
          g_action_tab = tab;
          /* The list is always the same size: seven rows, scrolling past them, blank below fewer. */
          const float list_w = std::max(button_w - style.WindowPadding.x * 2.0f, ImGui::GetFontSize() * 13.0f);
          ImGui::BeginChild("##action_rows", ImVec2(list_w, ImGui::GetTextLineHeightWithSpacing() * 7.0f));
          ImDrawList *const popup_dl = dl;
          dl = ImGui::GetWindowDrawList();
          tab_rows(tab);
          dl = popup_dl;
          ImGui::EndChild();
          ImGui::EndTabItem();
        }
      }
      ImGui::EndTabBar();
    }
    /* After drawing the list, which the deletion changes. */
    if (!doomed.empty()) {
      operator_call(C, "anim.action_delete", {{"name", doomed}, {"layer", std::to_string(doomed_layer)}});
    }
    ImGui::EndPopup();
  }
  if (!renaming.empty() && renaming_in == rename_box) {
    ImGui::OpenPopup("##rename_action");
  }
  if (ImGui::BeginPopup("##rename_action")) {
    ImGui::TextUnformatted("Rename Action");
    if (ImGui::IsWindowAppearing()) {
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
    const bool entered = ImGui::InputText("##rename_to", &rename_to,
                                          ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    if ((entered || ImGui::Button("Rename")) && !rename_to.empty()) {
      operator_call(C, "anim.action_rename", {{"name", renaming}, {"to", rename_to}, {"layer", std::to_string(renaming_layer)}});
      renaming.clear();
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
  else if (renaming_in == rename_box) {
    renaming.clear();
  }
  if (!owner) {
    return;
  }
  /* The group's last part, a pixel from the arrow. */
  ImGui::SameLine(0, 1.0f);
  if (ui_joined_button("##new_action", "plus", ImVec2(plus_w, ImGui::GetFrameHeight()), ImDrawFlags_RoundCornersRight,
                       false) ||
      want_new)
  {
    std::snprintf(new_name, sizeof(new_name), "%s", "Action");
    ui_dropdown_open("##new_action_popup");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("New action for \"%s\"", owner->name.c_str());
  }
  if (ImGui::BeginPopup("##new_action_popup")) {
    ImGui::TextUnformatted("New Action");
    if (ImGui::IsWindowAppearing()) {
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
    const bool entered = ImGui::InputText("##action_name", new_name, sizeof(new_name),
                                          ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    if ((entered || ImGui::Button("Create")) && new_name[0] != '\0') {
      operator_call(C, "anim.action_new", {{"name", new_name}, {"layer", std::to_string(owner->id)}});
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
}

/* --- Interpolation: the header's mode menu (also T, and right-click > Interpolation), its
 * settings, and the shape each key takes by its mode. ------------------------------------------ */

/* The modes the menus offer, in groups (Bezier comes from dragging handles, Pose from actions). */
struct InterpGroup {
  const char *heading;
  Interp modes[4];
  int count;
};
static constexpr InterpGroup INTERP_GROUPS[] = {
    {nullptr, {Interp::Smooth, Interp::Linear, Interp::Step}, 3},
    {"Ease", {Interp::EaseIn, Interp::EaseOut, Interp::EaseInOut, Interp::Bezier}, 4},
    {"Bouncy", {Interp::Back, Interp::Bounce, Interp::Elastic}, 3},
    {"Special", {Interp::Noisy, Interp::Cycle, Interp::Cycle}, 2},
};

static const char *interp_tooltip(Interp interp)
{
  switch (interp) {
    case Interp::Smooth:
      return "Eases through each key and never goes past it (the default)";
    case Interp::Linear:
      return "Steady speed, turning sharply at each key";
    case Interp::Step:
      return "Holds the key before, then jumps to this one";
    case Interp::EaseIn:
      return "Slows down into this key";
    case Interp::EaseOut:
      return "Starts slowly from the key before";
    case Interp::EaseInOut:
      return "Starts slowly and slows down into this key";
    case Interp::Bezier:
      return "An ease shaped by two handles in Settings";
    case Interp::Back:
      return "Goes past this key, then settles back onto it";
    case Interp::Bounce:
      return "Bounces as it lands on this key";
    case Interp::Elastic:
      return "Wobbles about this key like a spring";
    case Interp::Noisy:
      return "Jitters about the straight path to this key";
    case Interp::Cycle:
      return "After this key, loops back to an earlier frame until the next key";
    default:
      return "";
  }
}

/* A mode's curve in the box a..b: progress up, time across, with room for overshoot. */
static void curve_draw(ImDrawList *dl, ImVec2 a, ImVec2 b, const KeySettings &s, ImU32 col, float thickness,
                       float lo = -0.3f, float hi = 1.3f)
{
  constexpr int N = 48;
  ImVec2 pts[N + 1];
  for (int i = 0; i <= N; i++) {
    const float t = float(i) / float(N);
    const float v = std::clamp(interp_curve(s, t), lo, hi);
    pts[i] = ImVec2(a.x + t * (b.x - a.x), b.y - (v - lo) / (hi - lo) * (b.y - a.y));
  }
  dl->AddPolyline(pts, N + 1, col, 0, thickness);
}

/* Spaces before a name in a menu or list, leaving room for its curve. */
static std::string curve_room()
{
  const float h = ImGui::GetFrameHeight();
  const float space = std::max(1.0f, ImGui::CalcTextSize(" ").x);
  return std::string(size_t(std::ceil((h * 1.5f + ImGui::GetFontSize() * 0.6f) / space)), ' ');
}

/* The settings popover was asked for from a menu (T, right-click) or a script: it opens at the
 * mouse on the header's next turn. */
/* The timeline asked (its window) to open the settings popover at its header: each one open draws a header, and has the menu. */
static ImGuiID g_settings_request = 0;

/* The window of the timeline being drawn, from a menu opened in it too. */
static ImGuiID timeline_window()
{
  return ImGui::GetCurrentWindow()->RootWindowPopupTree->RootWindow->ID;
}

/* A menu item (or, with `selectable`, a list entry) with a mode's curve before its name. */
static bool interp_item(const char *name, const KeySettings &shape, bool selected, bool enabled, const char *tooltip,
                        bool selectable = false)
{
  const std::string label = curve_room() + name;
  const bool chosen = selectable ? ImGui::Selectable(label.c_str(), selected, enabled ? 0 : ImGuiSelectableFlags_Disabled)
                                 : ui_menu_item(label.c_str(), nullptr, selected, enabled);
  const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
  const float h = b.y - a.y;
  const float x = a.x + (selectable ? 2.0f : ImGui::GetStyle().ItemSpacing.x * 0.5f);
  curve_draw(ImGui::GetWindowDrawList(), ImVec2(x, a.y + 2.0f), ImVec2(x + h * 1.5f, b.y - 2.0f), shape,
             enabled ? ui_col(UiColor::AccentFill) : ui_col(UiColor::TextHidden), 1.5f);
  if (tooltip && tooltip[0] && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("%s", tooltip);
  }
  return chosen;
}

/* What the menus and the header show: the selected keys' settings, or with none selected the
 * new-key settings. */
static KeySettings interp_shown(const SelectedKeys &sel)
{
  return sel.count > 0 ? sel.first : new_key_settings().settings;
}

void timeline_interp_modes(const KeySettings &current, bool mixed, bool mixed_ease, bool separators,
                           const std::function<void(const OpArgs &)> &set, bool new_keys)
{
  for (const InterpGroup &group : INTERP_GROUPS) {
    if (group.heading) {
      ImGui::SeparatorText(group.heading);
    }
    else if (separators) {
      ImGui::Separator();
    }
    for (int i = 0; i < group.count; i++) {
      const Interp mode = group.modes[i];
      KeySettings shape = current;
      shape.interp = mode;
      const bool left_out = new_keys && mode == Interp::Cycle;
      if (interp_item(interp_name(mode), shape, !mixed && current.interp == mode, !left_out,
                      left_out ? NO_NEW_CYCLES : interp_tooltip(mode)))
      {
        set({{"interp", interp_identifier(mode)}});
      }
    }
    if (group.modes[0] == Interp::EaseIn) {
      const std::string label = curve_room() + "Strength";
      if (ui_submenu_begin(label.c_str())) {
        for (int e = 0; e < EASE_COUNT; e++) {
          KeySettings shape = current;
          if (shape.interp != Interp::EaseIn && shape.interp != Interp::EaseOut) {
            shape.interp = Interp::EaseInOut;
          }
          shape.ease = Ease(e);
          if (interp_item(ease_name(Ease(e)), shape, !mixed_ease && current.ease == Ease(e), true,
                          "How strongly the Ease modes slow down"))
          {
            set({{"ease", ease_identifier(Ease(e))}});
          }
        }
        ui_submenu_end();
      }
    }
  }
}

/* The Interpolation menu's items. `prepare` (right-click on a key) selects the keys clicked
 * before anything is set. */
/* Key and Breakdown, for the selected keys (or new keys when none are). */
/* `edge` the rim; left out, the theme's rim for `fill` (theme_key_rim). */
static void key_draw(ImDrawList *dl, ImVec2 c, float r, KeyShape shape, ImU32 fill, ImU32 edge);
static void key_draw(ImDrawList *dl, ImVec2 c, float r, KeyShape shape, ImU32 fill)
{
  key_draw(dl, c, r, shape, fill, theme_key_rim(fill));
}
static void breakdown_draw(ImDrawList *dl, ImVec2 c, float r, bool selected, float a);
int timeline_selected_key_count(Context &C)
{
  return layers_selected_keys(timeline_layers(C)).count;
}

static void key_type_menu_items(Context &C, const std::function<void()> &prepare)
{
  const SelectedKeys sel = layers_selected_keys(timeline_layers(C));
  const bool for_keys = prepare || sel.count > 0;
  const KeyType current = for_keys ? sel.first.type : new_key_settings().settings.type;
  for (const KeyType t : {KeyType::Key, KeyType::Breakdown}) {
    const bool on = !(for_keys && sel.mixed_type) && current == t;
    /* Each with its look in the timeline: a key's diamond, a breakdown's small diamond. */
    const std::string label = std::string("     ") + key_type_name(t);
    const bool chosen = ui_menu_item(label.c_str(), nullptr, on);
    {
      const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
      const float ih = b.y - a.y;
      const ImVec2 icon(a.x + ImGui::GetStyle().ItemSpacing.x * 0.5f + ih * 0.5f, (a.y + b.y) * 0.5f);
      if (t == KeyType::Breakdown) {
        breakdown_draw(ImGui::GetWindowDrawList(), icon, ih * 0.26f, false, 1.0f);
      }
      else {
        key_draw(ImGui::GetWindowDrawList(), icon, ih * 0.26f, KEY_SHAPE_SMOOTH, COL_KEY);
      }
    }
    if (chosen) {
      if (prepare) {
        prepare();
      }
      operator_call(C, "anim.keys_interpolation_set", OpArgs{{"type", key_type_identifier(t)}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip(t == KeyType::Key ? "An ordinary key" : "A breakdown: a pose on the way");
    }
  }
}

static void interp_menu_items(Context &C, const std::function<void()> &prepare)
{
  const SelectedKeys sel = layers_selected_keys(timeline_layers(C));
  const KeySettings current = interp_shown(sel);
  const bool for_keys = prepare || sel.count > 0;
  const auto run = [&](const char *idname, OpArgs args = {}) {
    if (prepare) {
      prepare();
    }
    operator_call(C, idname, args);
  };
  if (!prepare) {
    if (sel.count > 0) {
      ImGui::TextDisabled("%d selected key%s", sel.count, sel.count == 1 ? "" : "s");
    }
    else {
      ImGui::TextDisabled("New keys (no keys selected)");
    }
  }
  timeline_interp_modes(current, sel.mixed, sel.mixed_ease, !prepare,
                        [&](const OpArgs &args) { run("anim.keys_interpolation_set", args); }, !prepare && sel.count == 0);
  if (!prepare) {
    /* The header's dropdown is the modes alone: the key type, copying and the settings have their own buttons beside
     * it and in the settings window. */
    return;
  }
  ImGui::Separator();
  if (ImGui::BeginMenu("Key Type")) {
    key_type_menu_items(C, prepare);
    ImGui::EndMenu();
  }
  ImGui::Separator();
  if (ui_menu_item("Copy Previous Key", nullptr, new_key_settings().copy_previous)) {
    operator_call(C, "anim.interpolation_copy_previous");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("New keys copy the interpolation of the key before them");
  }
  ImGui::Separator();
  if (ui_menu_item("Copy Interpolation", nullptr, false, for_keys)) {
    run("anim.interpolation_copy");
  }
  if (ui_menu_item("Paste Interpolation", nullptr, false, for_keys)) {
    run("anim.interpolation_paste");
  }
  if (ui_menu_item("Use for New Keys", nullptr, false, for_keys)) {
    run("anim.interpolation_use_for_new_keys");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("New keys get this key's interpolation and settings");
  }
  ImGui::Separator();
  if (ui_menu_item("Match Timing")) {
    operator_call(C, "anim.match_timing");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Key the other selected layers and bones on the active layer's frames");
  }
  ImGui::Separator();
  if (ui_menu_item("Settings...")) {
    if (prepare) {
      prepare();
    }
    g_settings_request = timeline_window();
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("The curve and the mode's own settings");
  }
}

ImU32 key_header_color(int mode, bool hovered);

/* What the header's key group edits (KeyHeaderFocus). With the Motion Path tool, the selected stretch (teal): the one
 * the picks are in (dots, path handles, selected path keys: motion_path_picked_stretches), or with nothing picked the
 * one under the playhead of the path being edited; with picks in different stretches, all of them (grey, "N
 * stretches"); with other keys selected too, those and the picks' (red). Their end keys are selected only while the
 * header draws and acts (KeyFocusScope), never into an undo step. */
struct KeyFocus {
  /* 0 new keys', 1 the selected keys' (red), 2 the selected stretch (teal), 3 picks in different stretches (grey). */
  int mode = 0;
  /* The end keys to select for the header. */
  std::vector<std::pair<MotionPathTarget, int>> keys;
  /* Selected path keys ending none of the picked stretches (a key picked with the playhead after it): left out while
   * the header acts, as a key's curve is the stretch arriving at it. */
  std::vector<std::pair<MotionPathTarget, int>> unkeys;
  /* Teal: the stretch, of every target in `targets` (the last picked on, or followed, is `target`). */
  MotionPathTarget target;
  std::vector<MotionPathTarget> targets;
  int start = 0, end = 0;
  /* Teal from picks, not from the playhead. */
  bool picked = false;
  /* Each stretch shaded teal (with picks in different stretches, every one), the active one (`target`'s, shown in Path
   * Timing, whose timing edits the others follow) lighter. */
  struct Teal {
    std::vector<MotionPathTarget> targets;
    int start = 0, end = 0;
    bool active = false;
  };
  std::vector<Teal> teals;
  std::string label;
  std::string signature() const
  {
    std::string s = std::to_string(mode) + ":" + std::to_string(start) + ":" + std::to_string(end);
    for (const auto &list : {keys, unkeys}) {
      for (const auto &[kt, kf] : list) {
        s += ";" + std::to_string(kt.layer) + "/" + std::to_string(kt.bone) + "/" + std::to_string(kt.point) + "/" +
             std::to_string(int(kt.drawing)) + "/" + kt.channel + "@" + std::to_string(kf);
      }
      s += "|";
    }
    return s;
  }
};

/* Whether the timeline's keys need summing again: an edit, a click or the shown layers changed since `r_changes` and
 * `r_layers` (walking a big rig's channels costs, so what they give is kept till then). */
static bool timeline_keys_stale(Context &C, const std::vector<Layer *> &layers, uint64_t &r_changes,
                                std::vector<uint64_t> &r_layers)
{
  std::vector<uint64_t> ids;
  for (const Layer *layer : layers) {
    ids.push_back(layer->id);
  }
  const uint64_t changes = C.undo ? C.undo->change_count() : 0;
  bool clicked = !ImGui::GetCurrentContext();
  if (ImGui::GetCurrentContext()) {
    for (int b = 0; b < ImGuiMouseButton_COUNT; b++) {
      clicked |= ImGui::IsMouseReleased(b);
    }
  }
  if (!C.undo || changes != r_changes || ids != r_layers || clicked) {
    r_changes = changes;
    r_layers = std::move(ids);
    return true;
  }
  return false;
}

/* Whether any key of the timeline's layers is selected. */
static bool timeline_any_key_selected(Context &C, const std::vector<Layer *> &layers)
{
  static bool any = false;
  static uint64_t changes_seen = ~uint64_t(0);
  static std::vector<uint64_t> layers_seen;
  if (timeline_keys_stale(C, layers, changes_seen, layers_seen)) {
    any = layers_selected_keys(layers).count > 0;
  }
  return any;
}

/* Whether a key is selected off `channels` (the paths' own), as layers_key_selected_outside; kept as the above. */
static bool timeline_keys_selected_outside(Context &C, const std::vector<Layer *> &layers,
                                           const std::set<const void *> &channels)
{
  static bool any = false;
  static uint64_t changes_seen = ~uint64_t(0);
  static std::vector<uint64_t> layers_seen;
  static std::set<const void *> channels_seen;
  if (timeline_keys_stale(C, layers, changes_seen, layers_seen) || channels != channels_seen) {
    any = layers_key_selected_outside(layers, channels);
    channels_seen = channels;
  }
  return any;
}

static KeyFocus key_focus(Context &C)
{
  OANIM_PROFILE("key_focus");
  KeyFocus f;
  Document &doc = *C.document;
  WindowManager &wm = *C.wm;
  const std::vector<Layer *> layers = timeline_layers(C);
  const bool any_selected = timeline_any_key_selected(C, layers);
  f.mode = any_selected ? 1 : 0;
  /* The tool shows the paths whether the Motion Paths overlay is on or not: the stretch with it, never without. */
  if (wm.tool_settings.tool != Tool::MotionPath) {
    return f;
  }
  const MotionPathPicks picks = motion_path_picks(C);
  if (!picks.stretches.empty()) {
    for (const MotionPathPickedStretch &p : picks.stretches) {
      if (std::none_of(f.keys.begin(), f.keys.end(),
                       [&](const auto &k) { return k.first.same(p.target) && k.second == p.end; }))
      {
        f.keys.push_back({p.target, p.end});
      }
    }
    /* Other keys selected as well (not the paths' own): red, the header editing them with the picks'. */
    const std::vector<MotionPathTarget> key_targets = motion_path_key_pick_targets(C);
    std::set<const void *> path_channels;
    for (const MotionPathTarget &kt : key_targets) {
      const std::set<const void *> own = layers_filtered_channel_set(motion_path_key_layers(doc, kt),
                                                                     motion_path_key_filter(doc, kt));
      path_channels.insert(own.begin(), own.end());
    }
    if (any_selected && timeline_keys_selected_outside(C, layers, path_channels)) {
      f.mode = 1;
      return f;
    }
    for (const auto &[kt, kf] : motion_path_selected_keys(doc, key_targets)) {
      if (std::none_of(f.keys.begin(), f.keys.end(), [&](const auto &k) { return k.first.same(kt) && k.second == kf; })) {
        f.unkeys.push_back({kt, kf});
      }
    }
    const MotionPathPickedStretch &shown = picks.stretches[size_t(picks.shown)];
    f.target = shown.target;
    f.start = shown.start;
    f.end = shown.end;
    f.picked = true;
    if (picks.spans > 1) {
      /* Picks in different stretches: each teal, the active one (shown in Path Timing) lighter; a change goes to them
       * all, and a timing edit to the active one is copied to the others. */
      f.mode = 3;
      f.label = std::to_string(picks.spans) + " stretches";
      f.targets = {shown.target};
      for (const MotionPathPickedStretch &p : picks.stretches) {
        f.teals.push_back({{p.target}, p.start, p.end, p == shown});
      }
      return f;
    }
    f.mode = 2;
    for (const MotionPathPickedStretch &p : picks.stretches) {
      if (std::none_of(f.targets.begin(), f.targets.end(), [&](const auto &tg) { return tg.same(p.target); })) {
        f.targets.push_back(p.target);
      }
    }
    /* One span on several paths: the active path's (picked last, shown in Path Timing) the lighter teal. */
    std::vector<MotionPathTarget> others;
    for (const MotionPathTarget &tg : f.targets) {
      if (!tg.same(shown.target)) {
        others.push_back(tg);
      }
    }
    f.teals.push_back({{shown.target}, f.start, f.end, true});
    if (!others.empty()) {
      f.teals.push_back({others, f.start, f.end, false});
    }
    f.label = (f.targets.size() == 1 ? motion_path_label(doc, f.target) : std::to_string(f.targets.size()) + " paths") +
              "  " + std::to_string(f.start) + "-" + std::to_string(f.end);
    return f;
  }
  if (f.mode == 1) {
    return f;
  }
  /* Nothing picked: the stretch under the playhead, of the path last picked on, else the first traced. */
  const std::vector<MotionPathTarget> targets = motion_path_key_pick_targets(C);
  if (targets.empty()) {
    return f;
  }
  MotionPathTarget target = targets.front();
  for (const MotionPathTarget &tg : targets) {
    if (tg.same(wm.path_timing_target)) {
      target = tg;
    }
  }
  if (!motion_path_stretch_at(doc, target, document_frame(doc), f.start, f.end)) {
    return f;
  }
  f.mode = 2;
  f.target = target;
  f.targets = {target};
  f.teals.push_back({f.targets, f.start, f.end, true});
  f.keys.push_back({target, f.end});
  f.label = motion_path_label(doc, target) + "  " + std::to_string(f.start) + "-" + std::to_string(f.end);
  return f;
}

/* The focus's end keys selected while the header draws and acts. An undo step pushed meanwhile takes them out first
 * (the step and the file never hold them), and they go back to unselected after. */
class KeyFocusScope {
 public:
  KeyFocusScope(Context &C, const KeyFocus &focus) : C_(C)
  {
    OANIM_PROFILE("key_focus_scope");
    for (const auto &[kt, kf] : focus.keys) {
      const std::vector<bool *> flags = motion_path_key_selected_flags(*C.document, kt, kf);
      /* Keys selected already are the user's: left alone. */
      if (!flags.empty() && std::none_of(flags.begin(), flags.end(), [](const bool *f) { return *f; })) {
        for (bool *flag : flags) {
          *flag = true;
        }
        keys_.push_back({kt, kf});
      }
    }
    for (const auto &[kt, kf] : focus.unkeys) {
      /* (A bone's Angle key picked, not its Transform key on the frame: each as it was.) */
      std::vector<bool> were;
      for (bool *flag : motion_path_key_selected_flags(*C.document, kt, kf)) {
        were.push_back(*flag);
        *flag = false;
      }
      unkeys_.push_back({kt, kf, std::move(were)});
    }
    if ((!keys_.empty() || !unkeys_.empty()) && C.undo) {
      hook_ = C.undo->before_push;
      hook_data_ = C.undo->before_push_data;
      C.undo->before_push = [](Document &doc, const std::function<const Document &()> &previous, void *data) {
        KeyFocusScope *scope = static_cast<KeyFocusScope *>(data);
        scope->clear();
        if (scope->hook_) {
          scope->hook_(doc, previous, scope->hook_data_);
        }
      };
      C.undo->before_push_data = this;
      hooked_ = true;
    }
  }
  ~KeyFocusScope()
  {
    clear();
    if (hooked_) {
      C_.undo->before_push = hook_;
      C_.undo->before_push_data = hook_data_;
    }
  }
  KeyFocusScope(const KeyFocusScope &) = delete;
  KeyFocusScope &operator=(const KeyFocusScope &) = delete;

 private:
  /* By target and frame, not by pointer: an edit may move or remove the keys. */
  void set(const MotionPathTarget &kt, int kf, bool select)
  {
    for (bool *flag : motion_path_key_selected_flags(*C_.document, kt, kf)) {
      *flag = select;
    }
  }
  void clear()
  {
    OANIM_PROFILE("key_focus_scope_clear");
    for (const auto &[kt, kf] : keys_) {
      set(kt, kf, false);
    }
    keys_.clear();
    /* The user's own picks back, the last taken off first: two paths can share a key (an IK End's its bones' angles), and
     * only the first found it picked. */
    for (auto it = unkeys_.rbegin(); it != unkeys_.rend(); ++it) {
      const auto &[kt, kf, were] = *it;
      const std::vector<bool *> flags = motion_path_key_selected_flags(*C_.document, kt, kf);
      for (size_t i = 0; i < flags.size(); i++) {
        /* (Keys made or taken there meanwhile: which is which isn't known, so all.) */
        *flags[i] = flags.size() != were.size() || were[i];
      }
    }
    unkeys_.clear();
  }
  Context &C_;
  struct Unkey {
    MotionPathTarget target;
    int frame;
    std::vector<bool> were;
  };
  std::vector<std::pair<MotionPathTarget, int>> keys_;
  std::vector<Unkey> unkeys_;
  void (*hook_)(Document &, const std::function<const Document &()> &, void *) = nullptr;
  void *hook_data_ = nullptr;
  bool hooked_ = false;
};

/* This frame's focus, for the rows and the timing chart to shade its stretch teal. */
static KeyFocus g_key_focus;

KeyHeaderFocus timeline_key_header_focus(Context &C)
{
  const KeyFocus f = key_focus(C);
  KeyHeaderFocus r{f.mode, f.label, f.start, f.end};
  r.picked = f.picked;
  r.targets = f.targets;
  return r;
}

bool timeline_key_header_call(Context &C, const std::string &idname, const OpArgs &args)
{
  const KeyFocus focus = key_focus(C);
  const KeyFocusScope scope(C, focus);
  return operator_call(C, idname, args) == OpStatus::Finished;
}

std::vector<KeyFocusSpan> timeline_key_focus_spans(const MotionPathTarget &target)
{
  std::vector<KeyFocusSpan> out;
  for (const KeyFocus::Teal &t : g_key_focus.teals) {
    if (std::any_of(t.targets.begin(), t.targets.end(), [&](const auto &o) { return o.same(target); })) {
      out.push_back({t.start, t.end, t.active});
    }
  }
  return out;
}

bool timeline_picked_stretch(Context &C, MotionPathTarget &r_target)
{
  OANIM_PROFILE("timeline_picked_stretch");
  if (!C.document || !C.wm) {
    return false;
  }
  /* Worked out afresh (not the header's from this frame), so it holds before the header is drawn and in a background
   * run. */
  const KeyFocus f = key_focus(C);
  if ((f.mode != 2 && f.mode != 3) || !f.picked) {
    return false;
  }
  r_target = f.target;
  return true;
}
/* Popovers open above the header, a small caret under them pointing at the button that opened them
 * (ui_popover_place and ui_popover_caret in editors.cc). */
static void popover_place(float x, float y, float pivot_x, ImGuiCond cond = ImGuiCond_Appearing)
{
  ui_popover_place(x, y, pivot_x, false, cond);
}

static void popover_caret(float x)
{
  ui_popover_caret(x, false);
}

/* Where the header's key group is (key_header): the settings window opens above its centre. */
static ImVec2 g_key_group_min, g_key_group_max;

/* The settings popover: the curve, the mode's own settings, hold and interval. Drags change the
 * keys (or the new-key settings) as they go; letting go makes one undo step. */
static void interp_settings_popup(Context &C)
{
  /* Above the key group's centre, growing upward as its rows change; exactly as wide as its rows, so they sit in its
   * middle. */
  /* (With no room above it stays where ui_popover_caret put it.) */
  static float last_h = 0.0f;
  const bool room = g_key_group_min.y - ui_popover_caret_size() - last_h >= ImGui::GetMainViewport()->Pos.y;
  popover_place((g_key_group_min.x + g_key_group_max.x) * 0.5f, g_key_group_min.y, 0.5f,
                room ? ImGuiCond_Always : ImGuiCond_Appearing);
  ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 14.0f + 2.0f * ImGui::GetStyle().WindowPadding.x, 0.0f),
                           ImGuiCond_Always);
  if (!ImGui::BeginPopup("##interp_settings")) {
    return;
  }
  last_h = ImGui::GetWindowSize().y;
  popover_caret((g_key_group_min.x + g_key_group_max.x) * 0.5f);
  Document &doc = *C.document;
  const std::vector<Layer *> layers = timeline_layers(C);
  const SelectedKeys sel = layers_selected_keys(layers);
  const bool keys = sel.count > 0;
  const KeySettings s = interp_shown(sel);
  const float fs = ImGui::GetFontSize();
  const float w = fs * 14.0f;

  const auto set = [&](const char *name, const std::string &value) {
    operator_call(C, "anim.keys_interpolation_set", {{name, value}});
  };
  const auto change_all = [&](const std::function<void(KeySettings &)> &change) {
    animation_record(doc);
    if (keys) {
      layers_change_selected_keys(doc, layers, change);
      animation_evaluate(doc, doc.frame_current);
    }
    else {
      change(new_key_settings().settings);
    }
  };
  /* The keys' settings before the drag going on, in their order: given up with Esc or a right click, each has its own back
   * (the field knows only the one it showed). */
  static std::vector<KeySettings> rest;
  bool given_up = false;
  if (ImGui::GetActiveID() == 0) {
    rest.clear();
  }
  const auto live = [&](const std::function<void(KeySettings &)> &change) {
    /* (A field dragged along with the one given up goes back too, to the value it showed.) */
    if (given_up) {
      return;
    }
    if (rest.empty()) {
      change_all([](KeySettings &k) { rest.push_back(k); });
    }
    change_all(change);
  };
  const auto done = [&]() {
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      if (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        size_t next = 0;
        change_all([&](KeySettings &k) {
          if (next < rest.size()) {
            k = rest[next++];
          }
        });
        given_up = true;
      }
      if (keys) {
        C.undo->push("Interpolation Settings", doc);
      }
      else {
        preferences_save();
      }
    }
  };

  /* A strip across the top saying what a change goes to: red while it edits the selected keys (as the header). */
  {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 size(w, ImGui::GetFrameHeight());
    const int mode = keys ? std::max(g_key_focus.mode, 1) : 0;
    dl->AddRectFilled(a, a + size, key_header_color(mode, false), ImGui::GetStyle().FrameRounding);
    char title[160];
    if (mode == 2 || mode == 3) {
      std::snprintf(title, sizeof(title), "Editing %s", g_key_focus.label.c_str());
    }
    else if (keys) {
      std::snprintf(title, sizeof(title), "Editing %d selected key%s%s", sel.count, sel.count == 1 ? "" : "s",
                    sel.mixed ? " (mixed)" : "");
    }
    else {
      std::snprintf(title, sizeof(title), "Interpolation of New Keys");
    }
    dl->AddText(a + ImVec2(ImGui::GetStyle().FramePadding.x, ImGui::GetStyle().FramePadding.y),
                ImGui::GetColorU32(ImGuiCol_Text), title);
    ImGui::Dummy(size);
    if (keys && sel.mixed && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Their curves differ: a change goes to all");
    }
  }

  /* Key or Breakdown. */
  {
    const float half = (w - ImGui::GetStyle().ItemSpacing.x) / 2.0f;
    for (const KeyType type : {KeyType::Key, KeyType::Breakdown}) {
      if (type == KeyType::Breakdown) {
        ImGui::SameLine();
      }
      const bool on = !(keys && sel.mixed_type) && s.type == type;
      if (on) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
      }
      const ImVec2 p = ImGui::GetCursorScreenPos();
      const std::string label = std::string("   ") + key_type_name(type);
      if (ui_button(label.c_str(), half)) {
        set("type", key_type_identifier(type));
      }
      if (on) {
        ImGui::PopStyleColor();
      }
      const float fh = ImGui::GetFrameHeight();
      const ImVec2 icon = p + ImVec2(fh * 0.55f, fh * 0.5f);
      if (type == KeyType::Breakdown) {
        breakdown_draw(ImGui::GetWindowDrawList(), icon, fh * 0.24f, false, 1.0f);
      }
      else {
        key_draw(ImGui::GetWindowDrawList(), icon, fh * 0.24f, KEY_SHAPE_SMOOTH, COL_KEY);
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip(type == KeyType::Key ? "An ordinary key" : "A breakdown: a pose on the way");
      }
    }
  }

  /* The curve: progress (0 at the key before, 1 at this one) over the time between them. Where two handles can shape
   * it they are drawn, and dragging one makes the curve Bezier: the same ease on every selected key, whatever its
   * length. */
  {
    static int drag = -1;
    static float drag_lo = 0.0f, drag_hi = 1.0f;
    /* The keys' settings as the drag began, in their order, for Esc or a right click. */
    static std::vector<KeySettings> drag_was;
    static KeySettings fit_for;
    static BezierHandles fit{};
    static bool fit_ok = false, fit_made = false;
    KeySettings fit_key = s;
    fit_key.type = KeyType::Key;
    fit_key.hold = 0;
    fit_key.interval = 1;
    if (!fit_made || !(fit_key == fit_for)) {
      fit_ok = interp_bezier_fit(fit_key, fit);
      fit_for = fit_key;
      fit_made = true;
    }
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 size(w, fs * 7.5f);
    ImGui::InvisibleButton("##curve", size);
    const bool active = ImGui::IsItemActive();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 b = a + size;
    dl->AddRectFilled(a, b, ui_col(UiColor::GraphBack), 3.0f);
    /* Tall enough for the whole curve (Elastic and Back swing past this key) and the handles; kept while dragging. */
    float lo = -0.15f, hi = 1.15f;
    if (drag >= 0) {
      lo = drag_lo;
      hi = drag_hi;
    }
    else {
      const auto take = [&](const KeySettings &k) {
        for (int i = 0; i <= 64; i++) {
          const float v = interp_curve(k, float(i) / 64.0f);
          lo = std::min(lo, v - 0.08f);
          hi = std::max(hi, v + 0.08f);
        }
      };
      take(s);
      for (const KeySettings &o : sel.others) {
        take(o);
      }
      if (fit_ok) {
        lo = std::min({lo, fit[1] - 0.1f, fit[3] - 0.1f});
        hi = std::max({hi, fit[1] + 0.1f, fit[3] + 0.1f});
      }
    }
    const float inset = fs * 0.6f;
    const auto to_screen = [&](float x, float y) {
      return ImVec2(a.x + inset + x * (size.x - 2.0f * inset), b.y - (y - lo) / (hi - lo) * size.y);
    };
    /* The lines of the key before's value (0) and this key's (1), labelled above, at the right. */
    for (const float v : {0.0f, 1.0f}) {
      const float y = to_screen(0.0f, v).y;
      dl->AddLine(ImVec2(a.x, y), ImVec2(b.x, y), ui_col(UiColor::GraphLine));
      const char *label = v == 0.0f ? "key before" : "this key";
      const float tw = ImGui::CalcTextSize(label).x;
      dl->AddText(ImVec2(b.x - tw - 4.0f, y - fs - 1.0f), ui_col(UiColor::TextHidden), label);
    }
    const ImVec2 c0 = to_screen(0.0f, 0.0f), c1 = to_screen(1.0f, 1.0f);
    for (const KeySettings &o : sel.others) {
      curve_draw(dl, ImVec2(c0.x, a.y), ImVec2(c1.x, b.y), o, ui_col(UiColor::TimelineAccent, 70), 1.5f, lo, hi);
    }
    curve_draw(dl, ImVec2(c0.x, a.y), ImVec2(c1.x, b.y), s, ui_col(UiColor::TimelineAccent), 2.0f, lo, hi);
    /* Where the frames of the first key's stretch land on it. */
    if (keys && sel.first_span > 1 && sel.first_span <= 240) {
      for (int f = 1; f < sel.first_span; f++) {
        const float x = float(f) / float(sel.first_span);
        dl->AddCircleFilled(to_screen(x, interp_curve(s, x)), 2.0f, ui_col(UiColor::TimelineGraphFrameDot));
      }
    }
    const ImU32 handle_col = keys ? ui_col(UiColor::TimelineGraphKeyHandle) : ui_col(UiColor::TimelineAccent);
    const ImVec2 h1 = to_screen(fit[0], fit[1]), h2 = to_screen(fit[2], fit[3]);
    if (fit_ok) {
      dl->AddLine(c0, h1, handle_col & 0xb0ffffff, 1.5f);
      dl->AddLine(c1, h2, handle_col & 0xb0ffffff, 1.5f);
      dl->AddCircleFilled(h1, fs * 0.3f, handle_col);
      dl->AddCircleFilled(h2, fs * 0.3f, handle_col);
    }
    for (const ImVec2 &end : {c0, c1}) {
      dl->AddQuadFilled(end + ImVec2(0, -fs * 0.35f), end + ImVec2(fs * 0.35f, 0), end + ImVec2(0, fs * 0.35f),
                        end + ImVec2(-fs * 0.35f, 0), ui_col(UiColor::TimelineGraphEnd));
    }
    if (ImGui::IsItemActivated() && fit_ok) {
      const ImVec2 m = ImGui::GetIO().MousePos;
      const auto dist = [&](ImVec2 p) { return std::hypot(p.x - m.x, p.y - m.y); };
      const float d1 = dist(h1), d2 = dist(h2);
      if (std::min(d1, d2) <= fs * 1.2f) {
        drag = d1 <= d2 ? 0 : 1;
        drag_lo = lo;
        drag_hi = hi;
        drag_was.clear();
        live([](KeySettings &k) { drag_was.push_back(k); });
      }
    }
    if (drag >= 0 && active && ui_drag_let_go()) {
      size_t next = 0;
      live([&](KeySettings &k) {
        if (next < drag_was.size()) {
          k = drag_was[next++];
        }
      });
      drag = -1;
    }
    if (drag >= 0 && active) {
      const ImVec2 m = ImGui::GetIO().MousePos;
      BezierHandles h = fit;
      h[size_t(drag) * 2] = std::clamp((m.x - a.x - inset) / (size.x - 2.0f * inset), 0.0f, 1.0f);
      h[size_t(drag) * 2 + 1] = lo + (b.y - m.y) / size.y * (hi - lo);
      h = bezier_clamped(h);
      if (h != fit || s.interp != Interp::Bezier) {
        live([h](KeySettings &k) {
          k.interp = Interp::Bezier;
          k.bezier = h;
        });
      }
    }
    if (ImGui::IsItemDeactivated() && drag >= 0) {
      drag = -1;
      if (keys) {
        C.undo->push("Bezier Handles", doc);
      }
      else {
        preferences_save();
      }
    }
    /* The shapes as handles. */
    const float quarter = (w - 3.0f * ImGui::GetStyle().ItemSpacing.x) / 4.0f;
    const std::pair<const char *, BezierHandles> presets[] = {
        {"Even", BEZIER_EVEN}, {"In", BEZIER_IN}, {"Out", BEZIER_OUT}, {"In-Out", BEZIER_DEFAULT}};
    for (size_t i = 0; i < 4; i++) {
      if (i > 0) {
        ImGui::SameLine();
      }
      const bool on = s.interp == Interp::Bezier && bezier_clamped(s.bezier) == bezier_clamped(presets[i].second);
      if (on) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
      }
      if (ui_button(presets[i].first, quarter)) {
        const BezierHandles &p = presets[i].second;
        char arg[96];
        std::snprintf(arg, sizeof(arg), "%g,%g,%g,%g", p[0], p[1], p[2], p[3]);
        set("bezier", arg);
      }
      if (on) {
        ImGui::PopStyleColor();
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        static const char *const tips[] = {"Steady speed", "Slows down into this key", "Starts slowly from the key before",
                                           "Starts slowly and slows down into this key"};
        ImGui::SetTooltip("%s (Bezier handles)", tips[i]);
      }
    }
  }

  const float label_w = fs * 5.5f;
  const auto row = [&](const char *label) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(label_w);
    ImGui::SetNextItemWidth(w - label_w + ImGui::GetStyle().WindowPadding.x * 0.0f);
  };

  row("Mode");
  if (ImGui::BeginCombo("##mode", keys && sel.mixed ? "Mixed" : interp_name(s.interp), ImGuiComboFlags_HeightLarge)) {
    for (const InterpGroup &group : INTERP_GROUPS) {
      if (group.heading) {
        ImGui::SeparatorText(group.heading);
      }
      for (int i = 0; i < group.count; i++) {
        KeySettings shape = s;
        shape.interp = group.modes[i];
        const bool left_out = !keys && group.modes[i] == Interp::Cycle;
        if (interp_item(interp_name(group.modes[i]), shape, !sel.mixed && s.interp == group.modes[i], !left_out,
                        left_out ? NO_NEW_CYCLES : interp_tooltip(group.modes[i]), true))
        {
          set("interp", interp_identifier(group.modes[i]));
        }
      }
    }
    ImGui::EndCombo();
  }
  if (s.interp == Interp::EaseIn || s.interp == Interp::EaseOut || s.interp == Interp::EaseInOut) {
    row("Strength");
    if (ImGui::BeginCombo("##strength", keys && sel.mixed_ease ? "Mixed" : ease_name(s.ease))) {
      for (int e = 0; e < EASE_COUNT; e++) {
        KeySettings shape = s;
        shape.ease = Ease(e);
        if (interp_item(ease_name(Ease(e)), shape, s.ease == Ease(e), true, nullptr, true)) {
          set("ease", ease_identifier(Ease(e)));
        }
      }
      ImGui::EndCombo();
    }
  }
  else if (s.interp == Interp::Back) {
    row("Overshoot");
    float v = s.overshoot;
    if (ui_drag_float("##overshoot", &v, 0.02f, 0.0f, 10.0f, "%.2f")) {
      live([v](KeySettings &k) { k.overshoot = v; });
    }
    done();
  }
  else if (s.interp == Interp::Elastic) {
    row("Amplitude");
    float amp = s.elastic_amplitude;
    if (ui_drag_float("##amplitude", &amp, 0.02f, 1.0f, 5.0f, "%.2f")) {
      live([amp](KeySettings &k) { k.elastic_amplitude = amp; });
    }
    done();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("How far the first swing goes past this key (1: as far as the move)");
    }
    row("Period");
    float period = s.elastic_period;
    if (ui_drag_float("##period", &period, 0.005f, 0.05f, 1.0f, "%.2f")) {
      live([period](KeySettings &k) { k.elastic_period = period; });
    }
    done();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("How long each wobble lasts, as a share of the time between the keys");
    }
  }
  else if (s.interp == Interp::Noisy) {
    row("Amount");
    float amount = s.noise_amplitude;
    if (ui_drag_float("##noise_amount", &amount, 0.005f, 0.0f, 1000.0f, "%.3f")) {
      live([amount](KeySettings &k) { k.noise_amplitude = amount; });
    }
    done();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("How far it jitters, in the property's own units");
    }
    row("Wiggles");
    float wiggles = s.noise_frequency;
    if (ui_drag_float("##noise_wiggles", &wiggles, 0.005f, 0.01f, 4.0f, "%.2f per frame")) {
      live([wiggles](KeySettings &k) { k.noise_frequency = wiggles; });
    }
    done();
  }
  else if (s.interp == Interp::Cycle) {
    row("Loop Back");
    int back = s.cycle_back;
    if (ui_drag_int("##cycle_back", &back, 0.2f, 0, 100000, back == 0 ? "to the first key" : "%d frames")) {
      live([back](KeySettings &k) { k.cycle_back = std::max(0, back); });
    }
    done();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("How many frames back each loop starts (0: from the first key)");
    }
  }

  ImGui::Separator();
  row("Hold");
  int hold = s.hold;
  if (ui_drag_int("##hold", &hold, 0.2f, 0, 100000, hold == 1 ? "%d frame" : "%d frames")) {
    live([hold](KeySettings &k) { k.hold = std::max(0, hold); });
  }
  done();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Frames it waits at this key before moving on");
  }
  row("Animate On");
  {
    const float bw = (w - label_w - 2.0f * ImGui::GetStyle().ItemSpacing.x) / 3.0f;
    for (int on = 1; on <= 3; on++) {
      if (on > 1) {
        ImGui::SameLine();
      }
      const bool active = s.interval == on;
      if (active) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
      }
      const std::string label = std::to_string(on) + "s";
      if (ui_button(label.c_str(), bw)) {
        set("interval", std::to_string(on));
      }
      if (active) {
        ImGui::PopStyleColor();
      }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("On 2s or 3s the motion only moves every second or third frame");
    }
  }

  ImGui::Separator();
  ImGui::BeginDisabled(!keys);
  const float half = (w - ImGui::GetStyle().ItemSpacing.x) / 2.0f;
  if (ImGui::Button("Copy", ImVec2(half, 0.0f))) {
    operator_call(C, "anim.interpolation_copy");
  }
  ImGui::SameLine();
  if (ImGui::Button("Paste", ImVec2(half, 0.0f))) {
    operator_call(C, "anim.interpolation_paste");
  }
  if (ImGui::Button("Use for New Keys", ImVec2(w, 0.0f))) {
    operator_call(C, "anim.interpolation_use_for_new_keys");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("New keys get this key's interpolation and settings");
  }
  ImGui::EndDisabled();
  bool copy_previous = new_key_settings().copy_previous;
  if (ImGui::Checkbox("Copy Previous Key", &copy_previous)) {
    operator_call(C, "anim.interpolation_copy_previous", {{"enable", copy_previous ? "1" : "0"}});
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("New keys copy the interpolation of the key before them");
  }
  ImGui::EndPopup();
}

/* The header's key group (key_header). */

std::vector<std::string> timeline_key_header_parts()
{
  return {"Animate On", "Interpolation", "Key Type", "Settings"};
}

ImU32 key_header_color(int mode, bool hovered)
{
  if (mode == 1) {
    return hovered ? ui_col(UiColor::TimelineKeyHeaderKeysHover) : ui_col(UiColor::TimelineKeyHeaderKeys);
  }
  if (mode == 2 || mode == 3) {
    return hovered ? path_pick_col(UiColor::TimelineKeyHeaderPathHover) : path_pick_col(UiColor::TimelineKeyHeaderPath);
  }
  return ImGui::GetCurrentContext() ? ImGui::GetColorU32(hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg)
                                    : ui_col(UiColor::ButtonHoverLit);
}

/* Animate On, the interpolation, the key type and the settings: one joined group without arrows, red while
 * keys are selected (a change edits them), grey otherwise (it sets what new keys get). */
static void key_header(Context &C)
{
  const KeyFocus focus = key_focus(C);
  g_key_focus = focus;
  const KeyFocusScope scope(C, focus);
  /* Visiting every channel of a big rig each frame costs tens of milliseconds, so the summary is kept until an
   * edit (key selection goes through operators, which push undo), a click, the focus or the shown layers change. */
  static SelectedKeys sel;
  static uint64_t sel_changes = ~uint64_t(0);
  static std::vector<uint64_t> sel_layers;
  static std::string sel_focus;
  const std::vector<Layer *> layers = timeline_layers(C);
  std::vector<uint64_t> ids;
  ids.reserve(layers.size());
  for (const Layer *layer : layers) {
    ids.push_back(layer->id);
  }
  const uint64_t changes = C.undo ? C.undo->change_count() : 0;
  bool clicked = false;
  for (int b = 0; b < ImGuiMouseButton_COUNT; b++) {
    clicked |= ImGui::IsMouseReleased(b);
  }
  const std::string focus_sig = focus.signature();
  if (!C.undo || changes != sel_changes || ids != sel_layers || clicked || focus_sig != sel_focus) {
    sel = layers_selected_keys(layers);
    sel_changes = changes;
    sel_layers = std::move(ids);
    sel_focus = focus_sig;
  }
  const int mode = sel.count > 0 ? std::max(focus.mode, 1) : 0;
  const bool keys = mode != 0;
  const KeySettings s = interp_shown(sel);
  const float h = ImGui::GetFrameHeight();
  const ImGuiStyle &style = ImGui::GetStyle();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float r = style.FrameRounding;
  /* One part: an invisible button with its background; the group's ends rounded. */
  const auto part = [&](const char *id, float width, ImDrawFlags corners, ImVec2 &r_at) {
    r_at = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(width, h));
    dl->AddRectFilled(r_at, r_at + ImVec2(width, h), key_header_color(mode, ImGui::IsItemHovered()), r, corners);
    return pressed;
  };
  ImVec2 p;
  g_key_group_min = ImGui::GetCursorScreenPos();

  /* Animate On: 1s, 2s or 3s. */
  char on[8];
  std::snprintf(on, sizeof(on), "%ds", s.interval);
  if (part("##animate_on", h * 1.25f, ImDrawFlags_RoundCornersLeft, p)) {
    ImGui::OpenPopup("##animate_on_menu");
  }
  {
    const ImVec2 tw = ImGui::CalcTextSize(on);
    dl->AddText(p + ImVec2((h * 1.25f - tw.x) * 0.5f, style.FramePadding.y), ImGui::GetColorU32(ImGuiCol_Text), on);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip(keys ? "Animate On for the selected keys: on 2s or 3s" : "Animate On for new keys: on 2s or 3s");
  }
  /* Each part's menu opens above it, a caret pointing at it. */
  const float on_x = p.x + h * 0.625f;
  popover_place(on_x, p.y, 0.5f);
  if (ImGui::BeginPopup("##animate_on_menu")) {
    popover_caret(on_x);
    for (int n = 1; n <= 3; n++) {
      char label[16];
      std::snprintf(label, sizeof(label), "On %ds", n);
      if (ui_menu_item(label, nullptr, s.interval == n)) {
        operator_call(C, "anim.keys_interpolation_set", {{"interval", std::to_string(n)}});
      }
    }
    ImGui::EndPopup();
  }

  /* The interpolation: its curve and name. A pixel between parts, a line of the header between them, as the viewport
   * header's shading buttons. */
  ImGui::SameLine(0.0f, 1.0f);
  const char *name = keys && sel.mixed ? "Mixed" : interp_name(s.interp);
  const float interp_w = h * 1.3f + style.FramePadding.x * 3.0f +
                         std::max(ImGui::CalcTextSize("Ease In/Out").x, ImGui::CalcTextSize(name).x);
  if (part("##interp_mode", interp_w, ImDrawFlags_RoundCornersNone, p)) {
    ImGui::OpenPopup("##key_interpolation_header");
  }
  const ImVec2 interp_at = p;
  {
    KeySettings shape = s;
    if (keys && sel.mixed) {
      shape.interp = Interp::Smooth;
    }
    curve_draw(dl, p + ImVec2(style.FramePadding.x, 3.0f), p + ImVec2(style.FramePadding.x + h * 1.3f, h - 3.0f), shape,
               mode == 2   ? path_pick_col(UiColor::TimelineKeyHeaderPathCurve)
               : mode == 3 ? ui_col(UiColor::Text)
               : keys      ? ui_col(UiColor::TimelineGraphKeyCurve)
                         : ui_col(UiColor::TimelineAccent),
               1.5f);
    dl->AddText(p + ImVec2(style.FramePadding.x * 2.0f + h * 1.3f, style.FramePadding.y),
                ImGui::GetColorU32(ImGuiCol_Text), name);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip(keys ? "Interpolation of the selected keys\nShortcut: T" :
                             "Interpolation new keys get (no keys selected)\nShortcut: T");
  }

  /* The key type: its diamond (or a breakdown's small diamond). */
  ImGui::SameLine(0.0f, 1.0f);
  if (part("##key_type", h, ImDrawFlags_RoundCornersNone, p)) {
    ImGui::OpenPopup("##key_type_menu");
  }
  if (s.type == KeyType::Breakdown && !(keys && sel.mixed_type)) {
    breakdown_draw(dl, p + ImVec2(h * 0.5f, h * 0.5f), h * 0.26f, false, 1.0f);
  }
  else {
    key_draw(dl, p + ImVec2(h * 0.5f, h * 0.5f), h * 0.26f, KEY_SHAPE_SMOOTH, COL_KEY);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip(keys ? "Key Type of the selected keys: Key or Breakdown"
                           : "Key Type of new keys: Key or Breakdown");
  }
  const float type_x = p.x + h * 0.5f;
  popover_place(type_x, p.y, 0.5f);
  if (ImGui::BeginPopup("##key_type_menu")) {
    popover_caret(type_x);
    key_type_menu_items(C, nullptr);
    ImGui::EndPopup();
  }

  /* The settings: the group's dropdown, as the header's others (darker, lit while open). */
  ImGui::SameLine(0.0f, 1.0f);
  const float settings_w = h * 0.75f;
  p = ImGui::GetCursorScreenPos();
  if (ui_joined_button("##interp_settings_button", "arrow_down", ImVec2(settings_w, h), ImDrawFlags_RoundCornersRight,
                       ImGui::IsPopupOpen("##interp_settings"), true, 12.0f))
  {
    ImGui::OpenPopup("##interp_settings");
  }
  g_key_group_max = p + ImVec2(settings_w, h);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Settings: key type, curve, hold, animating on 2s");
  }
  /* Teal: the selected stretch, which a change goes to; grey with picks in several. */
  if (mode == 2 || mode == 3) {
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(path_pick_col(UiColor::TimelineKeyHeaderPathText)), "%s", focus.label.c_str());
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      if (mode == 3) {
        ImGui::SetTooltip("Stretches picked: a change here goes to them all");
      }
      else if (focus.picked) {
        ImGui::SetTooltip("The stretch the picks are in (its key on frame %d)", focus.end);
      }
      else {
        ImGui::SetTooltip("The stretch under the playhead (its key on frame %d)", focus.end);
      }
    }
  }

  /* T over the timeline opens the same menu at the mouse (asked from a script with the mouse
   * outside the window, the timeline drawn first opens it); likewise the settings. */
  const bool here =
      ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) ||
      !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow);
  if (C.wm->menu_request == "key_interpolation" && here) {
    ImGui::OpenPopup("##key_interpolation");
    C.wm->menu_request.clear();
  }
  if (C.wm->menu_request == "key_interpolation_settings" && here) {
    g_settings_request = timeline_window();
    C.wm->menu_request.clear();
  }
  if (g_settings_request == timeline_window()) {
    ImGui::OpenPopup("##interp_settings");
    g_settings_request = 0;
  }
  /* From T or a script: at the mouse, as other menus. From its button: above it. */
  if (ui_menu_begin("##key_interpolation")) {
    interp_menu_items(C, nullptr);
    ui_menu_end();
  }
  popover_place(interp_at.x + interp_w * 0.5f, interp_at.y, 0.5f);
  if (ImGui::BeginPopup("##key_interpolation_header")) {
    popover_caret(interp_at.x + interp_w * 0.5f);
    interp_menu_items(C, nullptr);
    ImGui::EndPopup();
  }
  interp_settings_popup(C);
}



/* The picture a key of `shape`'s family is drawn with (scripts/icons/<name>.svg, its rim `<name>_rim` and the hole of
 * a key only some channels have `<name>_hole`): a diamond for Linear, a square for Step, a circle for every other mode,
 * each with round corners. */
static const char *key_picture(KeyShape shape)
{
  switch (shape) {
    case KEY_SHAPE_LINEAR:
      return "timeline_keyframe_linear";
    case KEY_SHAPE_STEP:
      return "timeline_keyframe_step";
    default:
      return "timeline_keyframe";
  }
}

std::string timeline_key_picture(const std::string &interp)
{
  Interp i;
  return interp_from_identifier(interp, &i) ? key_picture(interp_key_shape(i)) : "";
}

/* How big a key's pictures are drawn for a key `r` pixels from its middle to its top: their diamond is 6.2 of the 16
 * grid's half. All of a key's pictures, and a breakdown's, are drawn at that size on one centre, so they line up. */
static float key_picture_size(float r)
{
  return r * 16.0f / 6.2f;
}

/* `picture` and its rim (`picture`_rim, under it, in `edge`; none when `edge` is clear), as the timeline's markers are:
 * in their own colours, no icon tint or shadow. */
static void key_picture_draw(ImDrawList *dl, ImVec2 c, float r, const char *picture, ImU32 fill, ImU32 edge)
{
  IconOnScope over(IconOn::Canvas);
  const float px = key_picture_size(r);
  if ((edge & IM_COL32_A_MASK) != 0) {
    ui_icon_centered(dl, (std::string(picture) + "_rim").c_str(), c, px, edge);
  }
  ui_icon_centered(dl, picture, c, px, fill);
}

/* A key in the rows, its picture by its mode's family (key_picture), its rim in `edge`. */
static void key_draw(ImDrawList *dl, ImVec2 c, float r, KeyShape shape, ImU32 fill, ImU32 edge)
{
  key_picture_draw(dl, c, r, key_picture(shape), fill, edge);
}

/* A breakdown: a small diamond with round corners, Breakdown's colour or Breakdown Selected's, faded by `a`. `r` is
 * the key's beside it (the picture is on the keys' grid). */
static void breakdown_draw(ImDrawList *dl, ImVec2 c, float r, bool selected, float a = 1.0f)
{
  const ImU32 fill = selected ? COL_BREAKDOWN_SELECTED : COL_BREAKDOWN;
  const ImU32 alpha = ImU32(float((fill >> IM_COL32_A_SHIFT) & 0xff) * a + 0.5f);
  key_picture_draw(dl, c, r, "timeline_breakdown", (fill & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT),
                   theme_key_rim(fill, a));
}

/* `col` with its alpha times `a`. */
static ImU32 col_faded(ImU32 col, float a)
{
  const ImU32 alpha = ImU32(float((col >> IM_COL32_A_SHIFT) & 0xff) * a + 0.5f);
  return (col & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
}

/* How a frame's keys look in a row: `hollow` (on a folded row, nothing picked inside it keyed here, only other channels)
 * with a hole; a breakdown a small diamond; else the key's picture. Outside the playback range, faint. */
static void key_summary_draw(ImDrawList *dl, ImVec2 c, float r, const KeyFrameSummary &sum, bool in_range,
                             bool hollow = false)
{
  const float a = in_range ? 1.0f : 0.4f;
  const bool selected = sum.selected > 0;
  if (hollow) {
    const ImU32 fill = col_faded(selected ? COL_KEY_SELECTED : COL_KEY, a);
    key_draw(dl, c, r, sum.shape, fill, theme_key_rim(fill, a));
    key_picture_draw(dl, c, r, (std::string(key_picture(sum.shape)) + "_hole").c_str(),
                     col_faded(ui_col(UiColor::TimelineKeyHole), a), IM_COL32(0, 0, 0, 0));
  }
  else if (sum.breakdowns == sum.keys) {
    breakdown_draw(dl, c, r, selected, a);
  }
  else {
    const ImU32 fill = col_faded(selected ? COL_KEY_SELECTED : COL_KEY, a);
    key_draw(dl, c, r, sum.shape, fill, theme_key_rim(fill, a));
  }
}

void timeline_bent_wave_points(float x0, float x1, float y, float r, std::vector<ImVec2> &r_points)
{
  r_points.clear();
  if (x1 <= x0) {
    return;
  }
  /* For keys `r` 4 pixels from middle to top: 3 pixels high, a wave every 11, from the first key so it never crawls. */
  const float amp = r * 0.75f, length = r * 2.75f;
  if (x1 - x0 < r * 2.5f) {
    /* Too short for a wave: one small bump, still curved. */
    const ImVec2 a(x0, y + r * 0.15f), m((x0 + x1) * 0.5f, y - r * 0.65f), b(x1, y + r * 0.15f);
    for (int i = 0; i <= 8; i++) {
      const float t = float(i) / 8.0f, u = 1.0f - t;
      r_points.push_back(ImVec2(u * u * a.x + 2.0f * u * t * m.x + t * t * b.x, u * u * a.y + 2.0f * u * t * m.y + t * t * b.y));
    }
    return;
  }
  const int n = std::max(2, int(std::ceil((x1 - x0) / length * 12.0f)));
  for (int i = 0; i <= n; i++) {
    const float x = x0 + (x1 - x0) * float(i) / float(n);
    r_points.push_back(ImVec2(x, y + std::sin((x - x0) / length * 2.0f * PI) * amp));
  }
}

std::vector<WavePiece> timeline_wave_pieces(const std::vector<std::array<float, 3>> &spans)
{
  std::vector<int> order(spans.size());
  for (size_t i = 0; i < spans.size(); i++) {
    order[i] = int(i);
  }
  std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
    return spans[size_t(a)][2] != spans[size_t(b)][2] ? spans[size_t(a)][2] > spans[size_t(b)][2]
                                                      : spans[size_t(a)][0] < spans[size_t(b)][0];
  });
  std::vector<std::pair<float, float>> drawn;
  std::vector<WavePiece> out;
  for (const int i : order) {
    const float x0 = spans[size_t(i)][0], x1 = spans[size_t(i)][1];
    if (x1 <= x0) {
      continue;
    }
    /* What's left of it after the parts already drawn. */
    std::vector<std::pair<float, float>> left{{x0, x1}};
    for (const auto &[d0, d1] : drawn) {
      std::vector<std::pair<float, float>> next;
      for (const auto &[a, b] : left) {
        if (d1 <= a || d0 >= b) {
          next.push_back({a, b});
          continue;
        }
        if (d0 > a) {
          next.push_back({a, d0});
        }
        if (d1 < b) {
          next.push_back({d1, b});
        }
      }
      left = std::move(next);
    }
    for (const auto &[a, b] : left) {
      out.push_back({i, a, b});
    }
    drawn.push_back({x0, x1});
  }
  return out;
}

/* How a bent stretch's wave is coloured: grey, its keys picked (the picked keys' orange), or on a picked stretch of the
 * path (a light teal over its shade). */
enum class BentWaveLook { Plain, Keys, Stretch };

/* A picked stretch of the path shaded over the wave wins over its keys being picked. */
static BentWaveLook bent_wave_look(const BentStretch &b, const std::vector<KeyFocusSpan> &teals)
{
  for (const KeyFocusSpan &t : teals) {
    if (t.start < b.to && t.end > b.from) {
      return BentWaveLook::Stretch;
    }
  }
  return b.selected ? BentWaveLook::Keys : BentWaveLook::Plain;
}

/* A bent stretch's wave from key edge to key edge (after its first key's hold), coloured by `look`; faint outside the
 * playback range as the keys are. Only its part from `left` to `right` is drawn. */
static void bent_wave_draw(ImDrawList *dl, float xa, float xb, float y, float r, BentWaveLook look, float fade,
                           float left, float right)
{
  static std::vector<ImVec2> points;
  timeline_bent_wave_points(xa, xb, y, r, points);
  if (points.size() < 2) {
    return;
  }
  /* Long stretches zoomed in: only what shows (a point either side, for the line's ends). */
  size_t first = 0, last = points.size() - 1;
  while (first + 1 < points.size() && points[first + 1].x < left) {
    first++;
  }
  while (last > first && points[last - 1].x > right) {
    last--;
  }
  if (last <= first) {
    return;
  }
  const ImU32 col = look == BentWaveLook::Stretch ? path_pick_col(UiColor::TimelineBentPathPicked)
                    : look == BentWaveLook::Keys  ? ImU32(ui_col(UiColor::TimelineBentPathKeys))
                                                  : ImU32(ui_col(UiColor::TimelineBentPath));
  dl->AddPolyline(points.data() + first, int(last - first + 1), col_faded(col, fade), ImDrawFlags_None,
                  r * 0.375f);
}

static void timeline_header(Area &area, Context &C)
{
  Document &doc = *C.document;
  WindowManager &wm = *C.wm;
  const ImGuiStyle &style = ImGui::GetStyle();
  const float h = ImGui::GetFrameHeight();
  const float pad = style.ItemSpacing.x;
  const float top = 4.0f;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float width = ImGui::GetContentRegionAvail().x;
  const HeaderRow row = header_row_begin("header", ImVec2(at.x, at.y + top), ImVec2(at.x + width, at.y + top + h),
                                         ImGui::GetColorU32(ImGuiCol_WindowBg), !wm.modal_running);
  const ImVec2 origin(row.x, at.y);

  /* Left: editor type and the View, Marker and Playback menus. */
  ImGui::SetCursorScreenPos(origin + ImVec2(pad, top));
  area_editor_type_menu(area);
  /* Dropping from their buttons, as the viewport's (header_menu). */
  for (const char *menu : {"View", "Marker", "Playback"}) {
    ImGui::SameLine();
    header_menu_button(menu);
  }
  ImGui::SameLine(0.0f, pad * 2.0f);
  key_header(C);
  timeline_frames_header(C);
  const float menus_end = ImGui::GetItemRectMax().x;

  if (ImGui::BeginPopup("View")) {
    if (ImGui::MenuItem("Frame All", "Home")) {
      view_frame_all(area, doc);
    }
    if (ImGui::MenuItem("Go to Current Frame")) {
      view_center_current(area, doc);
    }
    ImGui::Separator();
    /* Saved with the preferences: every timeline the same, in every file. */
    Preferences &prefs = preferences();
    if (ImGui::MenuItem("Alternate Row Colours", nullptr, &prefs.timeline_alternate_rows)) {
      preferences_save();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Shade every other row lighter");
    }
    if (ImGui::MenuItem("Frame Gaps While Moving", nullptr, &prefs.timeline_move_gaps)) {
      preferences_save();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("While keys move, show the frame gaps either side of them");
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Clear Pins")) {
      operator_call(C, "anim.pins_clear");
    }
    ImGui::EndPopup();
  }
  if (ImGui::BeginPopup("Marker")) {
    ImGui::MenuItem("Add Marker", "M", false, false);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Arrives in milestone 3");
    }
    ImGui::EndPopup();
  }
  /* The Playback popover: headings on the left, the settings beside them. It drops from its button, or opens
   * above it where there's no room below (ui_dropdowns_place). */
  if (ImGui::BeginPopup("Playback")) {
    if (ImGui::BeginTable("##playback", 2, ImGuiTableFlags_SizingStretchProp, ImVec2(h * 11.0f, 0.0f))) {
      ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthStretch, 0.4f);
      ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.6f);
      const rna::PointerRNA ptr{&doc, &Document::rna()};
      const char *path = "oanim.data.document";
      ui_prop(C, ptr, "sync_mode", path);
      ui_prop_check(C, ptr, "use_audio_scrub", path, "Audio");
      ui_prop_check(C, ptr, "play_audio", path);
      ui_row("Playback", [&](float) { ImGui::Checkbox("Loop Playback", &wm.play_loop); });
      ui_row("", [&](float) {
        bool stepped = stepped_preview();
        if (ImGui::Checkbox("Stepped Preview", &stepped)) {
          operator_call(C, "screen.stepped_preview");
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("Play everything as Step, to judge the poses' timing");
        }
      });
      ui_prop_check(C, ptr, "auto_key", path, "Keying");
      ImGui::EndTable();
    }
    ImGui::EndPopup();
  }

  /* Centre: auto-keying, then the playback buttons. */
  const float spacing = std::max(1.0f, style.ItemSpacing.x * 0.35f);
  const float record_gap = h * 0.6f;
  const float keying_arrow_w = h * 0.75f;
  const float onion_gap = h * 0.25f;
  const float transport_w = 10.0f * h + 2.0f * record_gap + 3.0f * keying_arrow_w + 2.0f * onion_gap;
  /* The right's fields: the action being edited, the current frame and the range. */
  const float action_w = h * 6.0f;
  const float current_w = h * 2.6f;
  const float range_w = h * 4.0f;
  const float group_gap = h * 0.6f;
  const float fields_w = action_w + group_gap + current_w + group_gap + range_w * 2.0f;
  /* In the middle, or left of it where the fields need the room (the buttons' joins are 5 pixels more); one after the other when it doesn't all fit, the
   * header sliding. */
  const float transport_x = std::max(menus_end + pad * 2.0f,
                                     std::min(origin.x + (width - transport_w) * 0.5f,
                                              origin.x + width - fields_w - pad * 3.0f - transport_w - 5.0f));
  ImGui::SetCursorScreenPos(ImVec2(transport_x, origin.y + top));
  (void)spacing;
  /* Buttons in a group touch, as aligned rows. */
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, style.ItemSpacing.y));
  /* The panel buttons, each a toggle and its popover: onion skins, motion paths, then auto keying. */
  if (panel_toggle("##onion_skin", Icon::Onion, doc.onion_skin,
                   "Onion Skins\nShow the drawings on nearby keys, before and after this frame"))
  {
    doc.onion_skin = !doc.onion_skin;
    C.undo->mark_changed();
  }
  ImGui::SameLine(0.0f, 0.0f);
  const ImVec2 onion_arrow_at = ImGui::GetCursorScreenPos();
  if (panel_arrow("##onion_options", "##onion_popover", "Onion Skin options", keying_arrow_w)) {
    ImGui::OpenPopup("##onion_popover");
  }
  popover_place(onion_arrow_at.x - h * 3.0f, onion_arrow_at.y, 0.0f);
  if (ImGui::BeginPopup("##onion_popover")) {
    popover_caret(onion_arrow_at.x + keying_arrow_w * 0.5f);
    ImGui::TextDisabled("Onion Skins");
    const float seg_w = h * 4.2f;
    for (const auto &[look, label, tip] :
         {std::tuple{OnionStyle::Faded, "Faded", "Ghosts as faded pictures, behind the drawing"},
          std::tuple{OnionStyle::Wireframe, "Wireframe", "Ghosts as wires over the drawing (vector layers only)"}})
    {
      if (look == OnionStyle::Wireframe) {
        ImGui::SameLine(0.0f, 0.0f);
      }
      const bool on = doc.onion_style == look;
      if (on) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
      }
      if (ui_button(label, seg_w) && !on) {
        doc.onion_style = look;
        C.undo->mark_changed();
      }
      if (on) {
        ImGui::PopStyleColor();
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("%s", tip);
      }
    }
    for (const auto &[mode, label, tip] :
         {std::tuple{OnionMode::Keyframes, "Keyframes", "Step back and forward by the keys of the layers being edited"},
          std::tuple{OnionMode::Frames, "Frames", "Step back and forward by frames"}})
    {
      if (mode == OnionMode::Frames) {
        ImGui::SameLine(0.0f, 0.0f);
      }
      const bool on = doc.onion_mode == mode;
      if (on) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
      }
      if (ui_button(label, seg_w) && !on) {
        doc.onion_mode = mode;
        C.undo->mark_changed();
      }
      if (on) {
        ImGui::PopStyleColor();
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("%s", tip);
      }
    }
    if (ImGui::BeginTable("##onion", 2, ImGuiTableFlags_SizingStretchProp, ImVec2(seg_w * 2.0f, 0.0f))) {
      ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthStretch, 0.4f);
      ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.6f);
      const rna::PointerRNA ptr{&doc, &Document::rna()};
      const char *path = "oanim.data.document";
      /* Each side's count with its colour. */
      for (const bool after : {false, true}) {
        Color &color = after ? doc.onion_color_after : doc.onion_color_before;
        ui_row(after ? "After" : "Before", [&](float width) {
          const float swatch = h * 1.3f;
          ImGui::SetNextItemWidth(std::max(h, width - swatch - ImGui::GetStyle().ItemInnerSpacing.x));
          int &count = after ? doc.onion_after : doc.onion_before;
          if (ui_drag_int(after ? "##onion_after" : "##onion_before", &count, 0.1f, 0, 20,
                             doc.onion_mode == OnionMode::Frames ? "%d frames" : "%d keys")) {
            count = std::clamp(count, 0, 20);
            C.undo->mark_changed();
          }
          ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
          float rgba[4] = {color.r, color.g, color.b, color.a};
          if (ui_color_edit(after ? "##onion_color_after" : "##onion_color_before", rgba, false, nullptr, 0.0f,
                            swatch)) {
            color = {rgba[0], rgba[1], rgba[2], rgba[3]};
            C.undo->mark_changed();
          }
        });
      }
      ImGui::BeginDisabled(doc.onion_mode != OnionMode::Frames);
      ui_prop(C, ptr, "onion_step", path);
      ImGui::EndDisabled();
      ImGui::BeginDisabled(doc.onion_style != OnionStyle::Faded);
      for (const bool tint : {true, false}) {
        float &value = tint ? doc.onion_tint : doc.onion_opacity;
        ui_row(tint ? "Tint" : "Opacity", [&](float width) {
          ImGui::SetNextItemWidth(width);
          float percent = value * 100.0f;
          if (ui_slider_float(tint ? "##onion_tint" : "##onion_opacity", &percent, 0.0f, 100.0f, "%.0f%%")) {
            value = std::clamp(percent / 100.0f, 0.0f, 1.0f);
            C.undo->mark_changed();
          }
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::SetTooltip("%s", tint ? "How far the ghosts' own colours go to the colour of their side" :
                                           "How strong the nearest ghosts are");
          }
        });
      }
      ImGui::EndDisabled();
      ui_prop_check(C, ptr, "onion_fade", path, "Display");
      ui_prop_check(C, ptr, "onion_all_layers", path);
      ImGui::EndTable();
    }
    ImGui::EndPopup();
  }
  /* Motion paths: the toggle and its popover. */
  ImGui::SameLine(0.0f, onion_gap);
  if (panel_toggle("##motion_paths", Icon::Path, doc.motion_paths,
                   "Motion Paths\nShow the paths of the selected layers, bones and points"))
  {
    doc.motion_paths = !doc.motion_paths;
    C.undo->mark_changed();
  }
  ImGui::SameLine(0.0f, 0.0f);
  const ImVec2 path_arrow_at = ImGui::GetCursorScreenPos();
  if (panel_arrow("##path_options", "##path_popover", "Motion Path options", keying_arrow_w)) {
    ImGui::OpenPopup("##path_popover");
  }
  popover_place(path_arrow_at.x - h * 3.0f, path_arrow_at.y, 0.0f);
  if (ImGui::BeginPopup("##path_popover")) {
    popover_caret(path_arrow_at.x + keying_arrow_w * 0.5f);
    const float seg_w = h * 4.2f;
    /* Motion paths (anim/motion_path.hh): where the selected things go. */
    ImGui::TextDisabled("Motion Paths");
    /* The Motion Path tool's proportional editing: sliding a dot pulls its neighbours. */
    motion_path_proportional_settings(C);
    if (ImGui::BeginTable("##paths", 2, ImGuiTableFlags_SizingStretchProp, ImVec2(seg_w * 2.0f, 0.0f))) {
      ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthStretch, 0.4f);
      ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.6f);
      const rna::PointerRNA ptr{&doc, &Document::rna()};
      const char *path = "oanim.data.document";
      ImGui::BeginDisabled(!motion_paths_shown(C));
      ImGui::BeginDisabled(doc.path_all);
      ui_prop(C, ptr, "path_before", path);
      ui_prop(C, ptr, "path_after", path);
      ImGui::EndDisabled();
      ui_prop_check(C, ptr, "path_all", path, "Range");
      ui_prop(C, ptr, "path_step", path);
      ui_prop_check(C, ptr, "path_lines", path, "Display");
      ui_prop_check(C, ptr, "path_show_all", path);
      ui_prop(C, ptr, "path_dot_colors", path);
      ui_prop(C, ptr, "path_relative", path);
      if (doc.path_relative == PathRelative::Parent) {
        ui_row("Parent", [&](float width) {
          const Layer *parent = layer_find(doc, doc.path_relative_layer);
          std::string name = parent ? parent->name : "(none)";
          if (parent && doc.path_relative_bone) {
            for (const Bone &b : parent->bones) {
              if (b.id == doc.path_relative_bone) {
                name += " / " + b.name;
              }
            }
          }
          if (ImGui::Button((name + "##path_parent").c_str(), ImVec2(width, 0.0f))) {
            operator_call(C, "anim.motion_path_relative", {{"to", "PARENT"}});
          }
          if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::SetTooltip("Click to use the active layer (and its active bone)");
          }
        });
      }
      ImGui::EndDisabled();
      ImGui::EndTable();
    }
    if (motion_paths_shown(C)) {
      /* Each path traced now: its colour, a pin, and for a bone which end; with one shown at a time, clicking its
       * name shows it. */
      const std::vector<MotionPathTarget> targets = motion_path_targets_all(C);
      MotionPathTarget shown;
      const bool one = !doc.path_show_all && motion_path_active(C, targets, shown);
      for (size_t i = 0; i < targets.size() && i < 12; i++) {
        const MotionPathTarget &t = targets[i];
        ImGui::PushID(int(i));
        OpArgs args = motion_path_target_args(doc, t);
        args.erase("drawing");
        const Color c = motion_path_color(doc, t, i);
        float rgba[4] = {c.r, c.g, c.b, 1.0f};
        bool finished = false;
        if (ui_color_edit("##path_color", rgba, false, &finished, 0.0f, h * 1.3f, false) && finished) {
          OpArgs set = args;
          set["color"] = std::to_string(rgba[0]) + "," + std::to_string(rgba[1]) + "," + std::to_string(rgba[2]);
          operator_call(C, "anim.motion_path_style", set);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(t.pinned ? "Pinned" : "Pin")) {
          OpArgs set = args;
          set["pinned"] = t.pinned ? "0" : "1";
          operator_call(C, "anim.motion_path_pin", set);
        }
        ImGui::SameLine();
        if (one) {
          if (ImGui::Selectable(motion_path_label(doc, t).c_str(), t.same(shown))) {
            operator_call(C, "anim.motion_path_active_set", args);
          }
        }
        else {
          ImGui::TextUnformatted(motion_path_label(doc, t).c_str());
        }
        ImGui::PopID();
      }
      /* Bones picked whose place comes from the bones above them (connected): none has a path, which this says, so
       * a path missing reads as the rule and not a fault. */
      bool connected = false;
      for (const Layer *layer : document_layers_flat(doc)) {
        if (layer->is_bone_layer() && (layer->selected || layer->id == doc.active_layer)) {
          for (const Bone &b : layer->bones) {
            connected = connected || (b.selected && b.connected && !bone_is_point(b));
          }
        }
      }
      if (connected) {
        ImGui::TextDisabled("Connected bones have no path");
      }
      if (ImGui::Button(wm.path_snapshot.empty() ? "Snapshot" : "New Snapshot", ImVec2(seg_w, 0.0f))) {
        operator_call(C, "anim.motion_path_snapshot");
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Keep a faint copy of the paths as they are, to compare an edit against");
      }
      ImGui::SameLine(0.0f, 0.0f);
      ImGui::BeginDisabled(wm.path_snapshot.empty());
      if (ImGui::Button("Clear Snapshot", ImVec2(seg_w, 0.0f))) {
        operator_call(C, "anim.motion_path_snapshot", {{"clear", "1"}});
      }
      ImGui::EndDisabled();
      ImGui::TextDisabled("Alt Space plays just the paths' range");
    }
    ImGui::EndPopup();
  }
  /* Auto keying, last. */
  ImGui::SameLine(0.0f, onion_gap);
  if (panel_toggle("##auto_key", Icon::Record, doc.auto_key,
                   "Auto Keying\nEditing at a frame other than 0 keys what you change there"))
  {
    doc.auto_key = !doc.auto_key;
    C.undo->mark_changed();
  }
  /* The auto-keying popover beside the record button: the mode, and Auto-Freeze Keys. */
  ImGui::SameLine(0.0f, 0.0f);
  const ImVec2 arrow_at = ImGui::GetCursorScreenPos();
  if (panel_arrow("##auto_key_options", "##auto_key_popover", "Auto Keying options", keying_arrow_w)) {
    ImGui::OpenPopup("##auto_key_popover");
  }
  /* Opens above the timeline's header. */
  popover_place(arrow_at.x - h * 2.0f, arrow_at.y, 0.0f);
  if (ImGui::BeginPopup("##auto_key_popover")) {
    popover_caret(arrow_at.x + keying_arrow_w * 0.5f);
    const float seg_w = h * 4.2f;
    for (const auto &[mode, label, tip] :
         {std::tuple{AutoKeyMode::AddReplace, "Add & Replace", "Key whatever changes, adding keys where there are none"},
          std::tuple{AutoKeyMode::Replace, "Replace", "Only change keys already on the frame"}})
    {
      if (mode == AutoKeyMode::Replace) {
        ImGui::SameLine(0.0f, 0.0f);
      }
      const bool on = doc.auto_key_mode == mode;
      if (on) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
      }
      if (ui_button(label, seg_w) && !on) {
        doc.auto_key_mode = mode;
        C.undo->mark_changed();
      }
      if (on) {
        ImGui::PopStyleColor();
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("%s", tip);
      }
    }
    ImGui::BeginDisabled(doc.auto_key_mode == AutoKeyMode::Replace);
    if (ImGui::Checkbox("Auto-Freeze Keys", &doc.auto_freeze_keys)) {
      C.undo->mark_changed();
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Hold the layer's poses either side of an edit (not with Replace)");
    }
    ImGui::EndPopup();
  }
  ImGui::SameLine(0.0f, record_gap);
  /* A pixel apart, a line of the header between them, as the viewport header's shading buttons. */
  operator_icon_button(C, "##jump_start", Icon::JumpStart, "screen.frame_jump_start", Joined::First);
  ImGui::SameLine(0.0f, 1.0f);
  operator_icon_button(C, "##key_prev", Icon::KeyPrev, "screen.keyframe_jump_prev", Joined::Middle);
  ImGui::SameLine(0.0f, 1.0f);
  operator_icon_button(C, "##play_reverse", (wm.playing && wm.play_reverse) ? Icon::Pause : Icon::PlayReverse,
                       "screen.animation_play_reverse", Joined::Middle);
  ImGui::SameLine(0.0f, 1.0f);
  operator_icon_button(C, "##play", (wm.playing && !wm.play_reverse) ? Icon::Pause : Icon::Play,
                       "screen.animation_play", Joined::Middle);
  ImGui::SameLine(0.0f, 1.0f);
  operator_icon_button(C, "##key_next", Icon::KeyNext, "screen.keyframe_jump_next", Joined::Middle);
  ImGui::SameLine(0.0f, 1.0f);
  operator_icon_button(C, "##jump_end", Icon::JumpEnd, "screen.frame_jump_end", Joined::Last);
  ImGui::SameLine(0.0f, record_gap);
  if (panel_toggle("##stepped_preview", Icon::Stepped, stepped_preview(),
                   "Stepped Preview\nPlay everything as Step, to judge the poses' timing",
                   ImDrawFlags_RoundCornersAll))
  {
    operator_call(C, "screen.stepped_preview");
  }
  /* No Time Together button (never used); Document::time_together stays for scripts and
   * files that have it on. */
  ImGui::PopStyleVar();
  const float transport_end = ImGui::GetItemRectMax().x;

  /* Right: the action being edited (or Mainline), the current frame, then the Start and End of the range. */
  const float fields_x = std::max(transport_end + pad * 2.0f, origin.x + width - fields_w - pad);
  ImGui::SetCursorScreenPos(ImVec2(fields_x, origin.y + top));
  action_menu(C, action_w);
  ImGui::SameLine(0.0f, group_gap);
  {
    int frame = document_frame(doc);
    frame_field(C, "##frame_current", &frame, "%d", current_w, nullptr);
    document_frame_go(doc, frame);
  }
  ImGui::SameLine(0.0f, group_gap);
  /* The Preview Range's stopwatch, Start and End joined as one block, a pixel apart. While the preview is on the
   * fields are its own, tinted as the timeline outside it. */
  if (ui_joined_button("##preview_range", "preview_range", ImVec2(h, h), ImDrawFlags_RoundCornersLeft,
                       doc.use_preview_range))
  {
    operator_call(C, "anim.previewrange_toggle");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Preview Range: play within a range of its own (Ctrl Alt P sets, Alt P clears)");
  }
  ImGui::SameLine(0.0f, UI_JOIN_GAP);
  const bool preview = doc.use_preview_range;
  if (preview) {
    const ImVec4 tint = ImGui::ColorConvertU32ToFloat4(COL_PREVIEW_FIELD);
    for (const ImGuiCol col : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive}) {
      const ImVec4 c = ImGui::GetStyleColorVec4(col);
      ImGui::PushStyleColor(col, ImVec4(c.x + (tint.x - c.x) * tint.w, c.y + (tint.y - c.y) * tint.w,
                                        c.z + (tint.z - c.z) * tint.w, c.w));
    }
  }
  int &first = preview ? doc.frame_preview_start : doc.frame_start;
  int &last = preview ? doc.frame_preview_end : doc.frame_end;
  const float field_w = range_w - (h + UI_JOIN_GAP) * 0.5f;
  ui_join_next(ImDrawFlags_RoundCornersNone);
  frame_field(C, "##frame_start", &first, "Start %d", field_w, preview ? "Change Preview Start" : "Change Start",
              &last);
  ImGui::SameLine(0.0f, UI_JOIN_GAP);
  ui_join_next(ImDrawFlags_RoundCornersRight);
  frame_field(C, "##frame_end", &last, "End %d", field_w, preview ? "Change Preview End" : "Change End");
  last = std::max(last, first);
  if (preview) {
    ImGui::PopStyleColor(3);
  }

  header_row_end(pad);
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + top + h + top));
}

/* Frames between labelled ruler ticks, chosen so labels are at least min_px apart.
 * Steps follow the frame rate: at 24 fps that is 6, 12, 24, 48, ... */
static float ruler_step(float span, float width, float min_px, float fps)
{
  const float second = std::max(1.0f, std::round(fps));
  const float candidates[] = {1.0f, 2.0f, second / 4.0f, second / 2.0f, second};
  for (float step : candidates) {
    if (step >= 1.0f && std::floor(step) == step && width * step / span >= min_px) {
      return step;
    }
  }
  float step = second;
  while (width * step / span < min_px) {
    step *= 2.0f;
  }
  return step;
}

/* The timelines drawn: which has a press or drag that is one's alone (AreasDrawn::elsewhere). */
static AreasDrawn g_timelines_drawn;

/* A press in the timeline `area`: scrubbing (in the ruler) or picking keys (below it). */
struct TimelinePress {
  bool active = false;
  int area = 0;
  bool scrub = false;
  ImVec2 start;
};
static TimelinePress g_press;

bool timeline_scrubbing()
{
  return g_press.active && g_press.scrub;
}
/* The reference channel a right-click asked to sync (its menu's subject). */
static uint64_t g_sync_layer = 0;
static std::string g_sync_path;
/* The row right-clicked is a reference's own channel (its Reset items): else only its Affected By. */
static bool g_sync_reference = false;

/* The Keyed Here list (Ctrl-click or right-click a key): what a row has keyed on a frame. */
struct KeyedHere {
  std::vector<uint64_t> layers;
  KeyFilter filter;
  int frame = 0;
};
static KeyedHere g_keyed_here;

/* One line of the list: a property (or, for points, all the points keyed with that property, with
 * each one in `singles`), what to show it with, and the channels it stands for. */
struct KeyedEntry {
  uint64_t layer = 0;
  std::string label, value;
  std::vector<std::string> paths;
  std::vector<std::pair<std::string, std::string>> singles;
};

/* The key menu's top level: Interpolation first (the one used most), then what is keyed on the frame folded into a
 * submenu named for it (greyed out with nothing keyed there). Each: its label and whether it can open. */
static std::vector<std::pair<std::string, bool>> keyed_menu_top(int frame, size_t keyed)
{
  return {{"Interpolation", true}, {"Keyed on frame " + std::to_string(frame), keyed > 0}};
}

static Layer *keyed_layer(Document &doc, uint64_t id)
{
  Layer &simulation = document_simulation(doc);
  return id == simulation.id ? &simulation : layer_find(doc, id);
}

/* A key's value and interpolation, as the list shows it: "1.250  Smooth", "(0.12, 0.40)  Linear". */
/* The document the timeline shows (for naming Draw Order targets). */
static const Document *g_timeline_doc = nullptr;

static std::string keyed_value(Layer &layer, const std::string &path, int frame)
{
  ChannelRef ref;
  if (channel_path_is_color(path)) {
    /* A colour's four numbers as its code, "#E08040"; see-through ones with how solid, "#E08040 50%". */
    int parts[COLOR_PARTS] = {0, 0, 0, 255};
    Interp how = Interp::Smooth;
    const std::vector<std::string> paths = channel_path_parts(path);
    for (size_t i = 0; i < paths.size(); i++) {
      const Key<float> *k = layer_channel(layer, paths[i], &ref) ? ref.scalar->key_at(frame) : nullptr;
      if (!k) {
        return "";
      }
      parts[i] = int(std::lround(std::clamp(k->value, 0.0f, 1.0f) * 255.0f));
      how = k->interp;
    }
    char code[32];
    std::snprintf(code, sizeof(code), "#%02X%02X%02X", parts[0], parts[1], parts[2]);
    const std::string solid = parts[3] < 255 ? " " + std::to_string(int(std::lround(parts[3] / 2.55))) + "%" : "";
    return std::string(code) + solid + "  " + interp_name(how);
  }
  if (!layer_channel(layer, path, &ref)) {
    return "";
  }
  char text[96] = "";
  Interp interp = Interp::Smooth;
  if (ref.scalar) {
    if (const Key<float> *k = ref.scalar->key_at(frame)) {
      const bool turn = path.ends_with("angle") || path.ends_with("rotation") || path.ends_with("direction");
      if (path == "visible") {
        std::snprintf(text, sizeof(text), "%s", k->value > 0.5f ? "On" : "Off");
      }
      else if (path == "draw_order") {
        return g_timeline_doc ? draw_order_label(*g_timeline_doc, k->value) : std::string();
      }
      else if (path == "drawing") {
        return k->value > 0.5f ? frame_drawing_name(layer, int(std::lround(k->value))) : std::string("Empty");
      }
      else if (path == "switch") {
        return g_timeline_doc ? switch_key_label(*g_timeline_doc, layer, k->value) : switch_value_label(layer, k->value);
      }
      else {
        std::snprintf(text, sizeof(text), turn ? "%.1f\xC2\xB0" : "%.3f", turn ? k->value * 180.0f / PI : k->value);
      }
      interp = k->interp;
    }
  }
  else if (const Key<float2> *k = ref.vector->key_at(frame)) {
    std::snprintf(text, sizeof(text), "(%.3f, %.3f)", k->value.x, k->value.y);
    interp = k->interp;
  }
  return std::string(text) + "  " + interp_name(interp);
}

/* The points' kinds of property a drawing keys, grouped in the list. */
static const char *point_kind(const std::string &path, std::string *r_single)
{
  const bool curve = path.rfind("curves[", 0) == 0;
  if (!curve && path.rfind("points[", 0) != 0) {
    return nullptr;
  }
  const size_t dot = path.rfind('.');
  const std::string what = dot == std::string::npos ? path : path.substr(dot + 1);
  const std::string where = dot == std::string::npos ? path : path.substr(0, dot);
  if (r_single) {
    /* "Point 3", "Curve 0, point 2", and which handle. */
    int a = -1, b = -1;
    const size_t open = where.find('['), open2 = where.find('[', open + 1);
    a = open != std::string::npos ? std::atoi(where.c_str() + open + 1) : -1;
    b = open2 != std::string::npos ? std::atoi(where.c_str() + open2 + 1) : -1;
    *r_single = curve ? "Curve " + std::to_string(a) + ", point " + std::to_string(b) : "Point " + std::to_string(a);
    if (what.rfind("handle_in", 0) == 0) {
      *r_single += ": in";
    }
    else if (what.rfind("handle_out", 0) == 0) {
      *r_single += ": out";
    }
  }
  if (what == "pos") {
    return "Points: Position";
  }
  if (what == "radius") {
    return "Points: Width";
  }
  if (what == "offset") {
    return "Points: Offset";
  }
  if (what == "curvature") {
    return "Points: Curvature";
  }
  return "Handles";
}

static std::vector<KeyedEntry> keyed_entries(Document &doc, const KeyedHere &k)
{
  std::vector<Layer *> layers;
  for (const uint64_t id : k.layers) {
    if (Layer *l = keyed_layer(doc, id)) {
      layers.push_back(l);
    }
  }
  std::vector<KeyedEntry> entries;
  std::map<std::pair<uint64_t, std::string>, size_t> groups;
  const auto keyed = layers_keyed_at(layers, k.filter, k.frame);
  std::set<uint64_t> owners;
  for (const auto &[layer, path] : keyed) {
    owners.insert(layer->id);
  }
  std::set<std::pair<uint64_t, std::string>> colors;
  for (const auto &[layer, part] : keyed) {
    /* A colour's four numbers are one line. */
    const std::string path = channel_path_whole(part);
    if (path != part && !colors.insert({layer->id, path}).second) {
      continue;
    }
    std::string single;
    if (const char *kind = point_kind(path, &single)) {
      const auto key = std::make_pair(layer->id, std::string(kind));
      auto it = groups.find(key);
      if (it == groups.end()) {
        it = groups.emplace(key, entries.size()).first;
        KeyedEntry e;
        e.layer = layer->id;
        e.label = layer->name + ": " + kind;
        entries.push_back(std::move(e));
      }
      KeyedEntry &e = entries[it->second];
      e.paths.push_back(path);
      e.singles.push_back({single, path});
      continue;
    }
    KeyedEntry e;
    e.layer = layer->id;
    e.label = channel_label(*layer, path, true);
    /* A bone's or the document's own owner name; with several layers, say whose layer too. */
    if (owners.size() > 1 && path.rfind("bones[", 0) == 0) {
      e.label = layer->name + " > " + e.label;
    }
    e.value = keyed_value(*layer, path, k.frame);
    e.paths = {path};
    entries.push_back(std::move(e));
  }
  for (KeyedEntry &e : entries) {
    if (e.singles.size() == 1) {
      e.value = keyed_value(*keyed_layer(doc, e.layer), e.paths.front(), k.frame);
      e.label += " (" + e.singles.front().first + ")";
      e.singles.clear();
    }
  }
  return entries;
}

static std::string joined_paths(const std::vector<std::string> &paths)
{
  std::string joined;
  for (const std::string &p : paths) {
    joined += (joined.empty() ? "" : "|") + p;
  }
  return joined;
}

/* G or S on keys: from a copy of the document, the keys move by the mouse until a click. */
struct KeyTransform {
  bool active = false;
  int area = 0;
  char kind = 'G';
  float start_x = 0.0f;
  Document snapshot;
  /* Shift D: how far the copies are from the keys now. */
  int offset = 0;
  /* Time Together: how many linked channels went along. */
  int followed = 0;
  /* Dragged between two selected keys: they slide, a frame short of their neighbours, and let go to confirm. */
  bool slide = false;
  /* Started by dragging a key: let go to confirm. */
  bool drag = false;
  /* Frames (or the scale) typed while it runs (numeric input). */
  NumInput num;
};
static KeyTransform g_key_transform;
/* Ctrl Alt P's drag setting the Preview Range: armed until a drag in the keys' area ends (or Esc). */
static struct {
  bool armed = false;
  bool dragging = false;
  float x0 = 0.0f;
  uint64_t area = 0;
} g_preview_pick;
/* B (anim.keys_select_box): the next drag in the timeline `area` is a box picking keys, whatever it starts on. */
static struct {
  bool active = false, dragging = false;
  int area = 0;
} g_once_box;

/* A key pressed and not yet dragged: past a few pixels the selected keys move with the mouse (a
 * click-drag); let go first and `reselect` picks just that key (it was already selected, among others). */
struct KeyPress {
  bool armed = false;
  int area = 0;
  float x = 0.0f, y = 0.0f;
  int row = -1, frame = -1;
  bool reselect = false;
};
static KeyPress g_key_press;
/* The timeline a clip or a drawing's end was last pressed in, whose drag it is (timeline_media.hh, timeline_frames.hh). */
static int g_row_drag_area = 0;
/* How far the mouse goes before a pressed key drags. */
static constexpr float KEY_DRAG_PX = 4.0f;

/* The keys a timeline row shows, by its layers and filter, as anim.keys_select takes them. */
/* The arguments anim.keys_select and the other row operators take for a row's keys. With filters on, the Summary's
 * filter and a folder's carry a set of channels (what the rows shown hold): summary=1 has the operator work that set
 * out again. */
static OpArgs row_key_args(const std::vector<Layer *> &layers, const KeyFilter &filter)
{
  std::string ids;
  for (const Layer *l : layers) {
    ids += (ids.empty() ? "" : ",") + std::to_string(l->id);
  }
  OpArgs args{{"layers", ids},
              {"kinds", std::to_string(filter.kinds)},
              {"selected_only", filter.selected_only ? "1" : "0"},
              {"picked_bones", filter.picked_bones_only ? "1" : "0"},
              {"picked_bones_or_all", filter.picked_bones_or_all ? "1" : "0"},
              {"path", filter.path},
              {"pinned", filter.pinned_only ? "1" : "0"}};
  if (filter.pins_of) {
    std::string of;
    for (const uint64_t id : *filter.pins_of) {
      of += (of.empty() ? "" : ",") + std::to_string(id);
    }
    args["pins_of"] = of;
  }
  if (filter.channels) {
    args["summary"] = "1";
  }
  return args;
}

/* A click on a row's key at `frame` (`keys`/`selected`: how many keys the row has there, and how many are
 * selected): Ctrl takes it out of the selection, Shift adds it (or takes it out, all selected), a double-click
 * selects every key of the row (and the rows inside it), else it alone is picked, unless it is selected
 * already: then the selection stays for a drag to move, and `*r_reselect` asks for it alone on release.
 * Returns whether a drag may follow (no Ctrl or Shift). */
static bool timeline_key_click(Context &C, const std::vector<Layer *> &layers, const KeyFilter &filter, int frame,
                               int keys, int selected, bool ctrl, bool shift, bool double_click, bool *r_reselect)
{
  *r_reselect = false;
  timeline_hidden_keys_let_go(C); /* (Or a drag of the key would take them along.) */
  OpArgs args = row_key_args(layers, filter);
  if (double_click && !ctrl && !shift) {
    args["frame_start"] = std::to_string(-1000000);
    args["frame_end"] = std::to_string(1000000);
    operator_call(C, "anim.keys_select", args);
    return true;
  }
  args["frame_start"] = std::to_string(frame);
  if (ctrl) {
    args["extend"] = "1";
    args["deselect"] = "1";
    operator_call(C, "anim.keys_select", args);
    return false;
  }
  if (shift) {
    args["extend"] = "1";
    args["deselect"] = selected == keys ? "1" : "0";
    operator_call(C, "anim.keys_select", args);
    return false;
  }
  if (keys > 0 && selected == keys) {
    *r_reselect = true;
    return true;
  }
  operator_call(C, "anim.keys_select", args);
  return true;
}

/* What the selected keys' move is: the frames typed, else the mouse's. */
static int key_transform_offset(const NumInput &num, int mouse_offset)
{
  return num.any() ? int(std::lround(num.value(0, float(mouse_offset)))) : mouse_offset;
}

static bool modal_key_take(Context &C, const char *type)
{
  std::vector<ModalKey> &keys = C.wm->modal_keys;
  for (auto it = keys.begin(); it != keys.end(); ++it) {
    if (it->type == type) {
      keys.erase(it);
      return true;
    }
  }
  return false;
}

/* A row of the timeline. The rows follow the Layers editor:

     Summary                 every key of every row below, one diamond a frame
     Pinned                  properties pinned to the timeline, whatever is picked (red; with no
                             keys left too), each with its pin to unpin it
     each layer              in the Layers editor's order and nesting, folding to its own channels
                             (Position, Rotation, Scale, Opacity, Visibility, Draw Order, Switch,
                             masks), its Drawing (or Points, and the Selected Points in red), its
                             Bones (each bone a folder of its Angle, Transform, Scale and
                             constraints; picked bones red) and a Media layer's clips; then the
                             layers inside it
     Camera, Simulation      last

   A row with no keys under it isn't shown (but a pinned one is, under Pinned); a folding row shows the
   keys of all it holds. The picked layers start open, the rest folded; the project keeps each one's state. */
struct ChannelRow {
  std::string name;
  std::vector<Layer *> layers;
  KeyFilter filter;
  int depth = 0;
  /* Key of a folding row's open state, "" when it doesn't fold. */
  std::string fold;
  bool open = false;
  /* Open unless folded (its default, when the project keeps nothing for it). */
  bool fold_default = false;
  /* A copy's (reference layer's) channel changed from its original (drawn teal). */
  bool changed = false;
  /* Pinned, or a picked bone's or the selected points' (drawn red). */
  bool selected = false;
  /* A folding row holding what is picked (points or bones): open while the pick lasts, unless folded since. */
  bool holds_pick = false;
  /* A layer's own row: clicking its name makes that layer active. */
  uint64_t layer = 0;
  /* One pinned property's row: its pin (by its layer and path) unpins it. */
  uint64_t pin_layer = 0;
  std::string pin_path;
  /* A Media layer's clips (its id): bars to move and trim instead of keys, two rows tall (the second
   * row, part 1, is the bars' lower half). */
  uint64_t media = 0;
  int media_part = 0;
  /* The Summary row (drawn with a band behind it). */
  bool summary = false;
  /* A group not shown itself, holding shown layers: listed (dimmed) to show where they are. */
  bool dim = false;
  /* Keyed as one (a chain where the arrow would be; clicking it turns that off): Key Whole Drawing's Drawing row (its
   * layer, `chain_layer`). Never opens; Alt picks its one stretch. */
  enum class Chain : uint8_t { None, WholeDrawing };
  Chain chain = Chain::None;
  uint64_t chain_layer = 0;
  /* Frames where the picked bones and points inside this row have keys: the rest of its keys are drawn hollow. Null
   * while nothing inside is picked (all drawn full). On the Summary and on rows that show more than they hold open: a
   * chained or folded layer row. */
  std::shared_ptr<const std::set<int>> picked_frames;
  /* A switch layer's row: open, it shows only its own switch keys (which child shows), not what it holds. */
  Layer *open_switch = nullptr;
  /* A frame-by-frame layer's row: its drawings as blocks (timeline_frames.hh), its own properties' keys in rows under it. */
  Layer *frames = nullptr;
  /* Whether an Alt click picks a stretch here: one timing, a chained row or a single channel's. */
  bool stretch_pickable() const
  {
    return chain != Chain::None ||
           (!summary && !media && filter.kinds != 0 && !filter.path.empty() && filter.path.back() != '.');
  }
};

/* Clicking a bone's or point's row name (not its arrow) shows its path, one being shown at a time. */
static void path_of_row_show(Context &C, const ChannelRow &row, bool on_arrow)
{
  MotionPathTarget t;
  if (!on_arrow && !C.document->path_show_all && row.layers.size() == 1 && !row.filter.path.empty() &&
      motion_path_of_channel(C, *row.layers.front(), row.filter.path, t))
  {
    operator_call(C, "anim.motion_path_active_set", motion_path_target_args(*C.document, t));
  }
}

/* Whether row `row`'s keys on `frame` are drawn hollow: something picked inside it, but not keyed (of its own) here. */
static bool key_hollow(const ChannelRow &row, int frame)
{
  return row.picked_frames && !row.picked_frames->contains(frame);
}

/* The rows the selected stretch is shaded on: each holding a channel of `channels` (those moving the picked dots)
 * with no row under it shown that holds one too, so the most specific row shown (the channel's own, else the row it
 * is folded into); never the Summary. */
static std::vector<bool> focus_rows(const std::vector<ChannelRow> &rows, const std::set<const void *> &channels)
{
  std::vector<bool> among(rows.size(), false), out(rows.size(), false);
  if (channels.empty()) {
    return out;
  }
  for (size_t r = 0; r < rows.size(); r++) {
    among[r] = !rows[r].summary && !rows[r].media && rows[r].filter.kinds != 0 &&
               layers_channel_among(rows[r].layers, rows[r].filter, channels);
  }
  for (size_t r = 0; r < rows.size(); r++) {
    if (!among[r]) {
      continue;
    }
    bool below = false;
    for (size_t c = r + 1; c < rows.size() && rows[c].depth > rows[r].depth && !below; c++) {
      below = among[c];
    }
    out[r] = !below;
  }
  return out;
}

/* The teal stretches shaded on each row: on the rows of the channels moving their targets' dots. */
static std::vector<std::vector<KeyFocusSpan>> focus_teal_rows(const Document &doc, const std::vector<ChannelRow> &rows,
                                                              const KeyFocus &f)
{
  OANIM_PROFILE("focus_teal_rows");
  std::vector<std::vector<KeyFocusSpan>> out(rows.size());
  if (f.mode != 2 && f.mode != 3) {
    return out;
  }
  for (const KeyFocus::Teal &t : f.teals) {
    /* (One path's channels as kept: a whole drawing's are tens of thousands.) */
    std::shared_ptr<const std::set<const void *>> channels;
    for (const MotionPathTarget &target : t.targets) {
      std::shared_ptr<const std::set<const void *>> moving = motion_path_dot_channels(doc, target);
      if (!channels) {
        channels = std::move(moving);
        continue;
      }
      auto both = std::make_shared<std::set<const void *>>(*channels);
      both->insert(moving->begin(), moving->end());
      channels = std::move(both);
    }
    const std::vector<bool> on = channels ? focus_rows(rows, *channels) : std::vector<bool>(rows.size(), false);
    for (size_t r = 0; r < rows.size(); r++) {
      if (!on[r]) {
        continue;
      }
      /* A row both paths move (the Summary, a bone's tip and head) shades the frames once, lighter if either is. */
      auto same = std::find_if(out[r].begin(), out[r].end(),
                               [&](const KeyFocusSpan &s) { return s.start == t.start && s.end == t.end; });
      if (same != out[r].end()) {
        same->active = same->active || t.active;
      }
      else {
        out[r].push_back({t.start, t.end, t.active});
      }
    }
  }
  return out;
}

/* Folding rows open or folded as the project keeps them (saved with it, as panels are). */
static bool row_open(const Area &area, const std::string &key, bool fallback)
{
  (void)area;
  return ui_fold_state("Timeline/" + key, fallback);
}

/* Rows holding the pick that were folded while it lasted: they stay folded until the pick moves off them, then
 * go back to the fold the project keeps (which a pick never changes). */
static std::set<std::string> g_pick_folded;

static bool row_open(const Area &area, const std::string &key, bool fallback, bool holds_pick)
{
  return holds_pick ? !g_pick_folded.contains(key) : row_open(area, key, fallback);
}

void timeline_row_fold(const std::string &key, bool fold_default, bool holds_pick, bool open)
{
  if (holds_pick) {
    if (open) {
      g_pick_folded.erase(key);
    }
    else {
      g_pick_folded.insert(key);
    }
    return;
  }
  ui_fold_record("Timeline/" + key, fold_default, open);
}

static bool bone_picked_any(const Bone &b)
{
  return b.selected || b.select_head || b.select_tail;
}

/* What is picked on the motion paths, as the rows were last asked for (shown_layers): its bones and drawings count as
 * picked, as selected ones do. */
static MotionPathPickedOwners g_path_picked;

/* The layers the timeline shows, and what is picked on their paths. */
static std::vector<Layer *> shown_layers_now(Context &C)
{
  g_path_picked = motion_path_picked_owners(C);
  return timeline_shown_layers(C);
}

/* A bone picked: selected, or picked on its path. */
static bool bone_picked_in(const Layer &l, const Bone &b)
{
  return bone_picked_any(b) || g_path_picked.bones.contains({l.id, b.id});
}

bool timeline_bone_listed(const Layer &layer, const Bone &bone)
{
  return bone_picked_in(layer, bone);
}

/* `layers`: what the timeline shows. `open_all`: every folding row open (for listing them). `show_all`: a row
 * for every channel, keys or not (the filters' All). */
static std::vector<ChannelRow> channel_rows_built(const Area &area, const std::vector<Layer *> &layers, Document &doc,
                                                  const std::vector<uint64_t> &pinned_layers, bool open_all,
                                                  bool show_all)
{
  /* Lookups by an index while the rows are worked out (they change no layers). */
  const LayerIndexScope layer_index(doc);
  std::vector<ChannelRow> rows;
  /* The selected points are those in the layers being edited: a selection left in another layer
   * isn't one now. */
  const std::shared_ptr<const std::set<uint64_t>> edited = editable_layer_ids(doc);
  const auto now = [&](KeyFilter f) {
    if (f.selected_only) {
      f.point_layers = edited;
    }
    return f;
  };
  const auto keyed = [&](const std::vector<Layer *> &ls, const KeyFilter &f) {
    return layers_any_key(ls, now(f));
  };
  /* The frames the picked bones and points in `ls` have keys on; null with nothing picked in them. */
  const auto picked_frames = [&](const std::vector<Layer *> &ls) -> std::shared_ptr<const std::set<int>> {
    const bool any = std::any_of(ls.begin(), ls.end(), [&](const Layer *l) {
      return (edited->contains(l->id) &&
              std::any_of(l->drawing.points.begin(), l->drawing.points.end(),
                          [](const MeshPoint &p) { return p.selected; })) ||
             std::any_of(l->bones.begin(), l->bones.end(),
                         [](const Bone &b) { return b.selected || b.select_head || b.select_tail; });
    });
    if (!any) {
      return nullptr;
    }
    auto out = std::make_shared<std::set<int>>();
    for (const auto &[frame, s] : layers_key_summary(ls, now(KeyFilter{KEY_BONES | KEY_POINTS, true}))) {
      if (s.keys > 0) {
        out->insert(frame);
      }
    }
    return out;
  };
  const auto add = [&](std::string name, std::vector<Layer *> ls, KeyFilter f, int depth, std::string fold,
                       bool fold_default, bool red, uint64_t layer, bool pick = false) -> bool {
    ChannelRow row;
    row.holds_pick = pick && !fold.empty();
    row.name = std::move(name);
    row.layers = std::move(ls);
    row.filter = now(std::move(f));
    row.depth = depth;
    row.fold = fold;
    row.open = !fold.empty() && (open_all || row_open(area, fold, fold_default, row.holds_pick));
    row.fold_default = fold_default;
    row.selected = red;
    row.layer = layer;
    rows.push_back(std::move(row));
    return rows.back().open;
  };
  /* A row per animated property of `l` that passes `base` (and `keep`), named with its owner or not. */
  const auto property_rows = [&](Layer *l, const KeyFilter &base, int depth, bool owner, bool red,
                                 bool (*keep)(const std::string &) = nullptr) {
    /* Points get no row of their own: not listing them spares working out every point's channel. */
    KeyFilter listed = base;
    listed.kinds &= ~uint32_t(KEY_POINTS);
    std::string color;
    for (ChannelRef &ref : layer_filtered_channels(*l, listed)) {
      /* A colour's four numbers (one after another) are one row. */
      if (std::string whole = channel_path_whole(ref.path); whole != ref.path) {
        if (whole == color) {
          continue;
        }
        ref.path = color = std::move(whole);
      }
      const bool animated = ref.scalar ? ref.scalar->animated() : ref.vector->animated();
      if ((!animated && !show_all) || channel_kind(ref.path) == KEY_POINTS || (keep && !keep(ref.path))) {
        continue;
      }
      KeyFilter f = base;
      f.path = ref.path;
      /* Another's channel under a bone (a linked controller's knob): named with its owner. */
      const bool other = !base.path.empty() && ref.path.rfind(base.path, 0) != 0;
      add(channel_label(*l, ref.path, owner || other), {l}, f, depth, "", false, red, 0);
      rows.back().changed = l->is_reference() && l->reference.own_channels.count(ref.path) > 0;
      if (ref.scalar ? ref.scalar->pinned : ref.vector->pinned) {
        rows.back().pin_layer = l->id;
        rows.back().pin_path = ref.path;
      }
    }
  };
  const auto bone_filter = [](const Bone &b, uint32_t kinds, bool selected) {
    return KeyFilter{kinds, selected, "bones[\"" + b.name + "\"].", false};
  };

  /* Pinned: every pinned property in the document, keys or not. */
  std::vector<std::pair<Layer *, std::string>> pinned;
  const KeyFilter pins{KEY_ALL, false, "", true};
  for (const uint64_t id : pinned_layers) {
    Layer *l = layer_find(doc, id);
    if (!l) {
      continue;
    }
    for (const ChannelRef &ref : layer_filtered_channels(*l, pins)) {
      if (std::pair<Layer *, std::string> one{l, channel_path_whole(ref.path)}; pinned.empty() || pinned.back() != one) {
        pinned.push_back(std::move(one));
      }
    }
  }
  for (const ChannelRef &ref : layer_filtered_channels(document_simulation(doc), pins)) {
    pinned.push_back({&doc.simulation, ref.path});
  }

  /* With Only Selected (not locked), a picked layer's rows show its own keys and those of its picked bones only:
   * its unpicked bones' keys show nowhere, its name row there even without keys, for what is picked. */
  const bool sel_only = doc.timeline_only_selected && !doc.timeline_lock;
  KeyFilter layer_keys;
  layer_keys.picked_bones_only = sel_only;
  /* Locked, a rig with bones picked lists those alone (one with none, all of them): its name row and the Summary stand
   * for the same, or a click on their keys took keys no row shows. The rows themselves stay, whatever is picked. */
  const KeyFilter any_keys = layer_keys;
  if (doc.timeline_only_selected && doc.timeline_lock) {
    layer_keys.picked_bones_only = layer_keys.picked_bones_or_all = true;
  }
  const auto named = [&](const Layer &l) {
    return sel_only && (l.selected || (l.id == doc.active_layer && doc.active_unpicked != l.id));
  };

  /* Summary: everything the rows show, pinned or not. Always its own row, every key shown, never folding: the one
   * view of the whole shot's timing, keying nothing together (a lone layer still gets its own row under it). */
  std::vector<Layer *> all = layers;
  KeyFilter summed = layer_keys;
  if (!pinned.empty()) {
    /* (Of a layer that is here for its pins alone, those: its other keys have no row.) */
    auto pins_of = std::make_shared<std::set<uint64_t>>();
    for (const auto &[l, path] : pinned) {
      if (std::find(all.begin(), all.end(), l) == all.end()) {
        all.push_back(l);
        pins_of->insert(l->id);
      }
    }
    summed.pins_of = std::move(pins_of);
  }
  if (keyed(all, any_keys) || !pinned.empty() || (show_all && !layers.empty())) {
    add("Summary", all, summed, 0, "", false, false, 0);
    rows.back().summary = true;
    rows.back().picked_frames = picked_frames(all);
  }

  if (!pinned.empty()) {
    std::vector<Layer *> owners;
    for (const auto &[l, path] : pinned) {
      if (std::find(owners.begin(), owners.end(), l) == owners.end()) {
        owners.push_back(l);
      }
    }
    if (add("Pinned", owners, pins, 0, "pinned", true, true, 0)) {
      for (const auto &[l, path] : pinned) {
        add(channel_label(*l, path, true), {l}, KeyFilter{KEY_ALL, false, path, false}, 1, "", false, true, 0);
        rows.back().pin_layer = l->id;
        rows.back().pin_path = path;
      }
    }
  }
  if (layers.empty()) {
    return rows;
  }
  const std::set<const Layer *> shown(layers.begin(), layers.end());
  const auto picked = [&](const Layer &l) { return l.id == doc.active_layer || l.selected; };

  /* A layer's own rows, under its name: its channels, drawing, bones and clips. */
  const auto own_rows = [&](Layer *l, int depth) {
    const std::string id = std::to_string(l->id);
    if (l->is_media()) {
      add("Clips", {l}, KeyFilter{0, false}, depth, "", false, false, 0);
      rows.back().media = l->id;
      add("", {l}, KeyFilter{0, false}, depth, "", false, false, 0);
      rows.back().media = l->id;
      rows.back().media_part = 1;
    }
    /* The layer's own channels (not its bones', not its points'; a switch's keys are on its open row), in a row of
     * their own, folded by default, so they stand apart from the layers inside it as its Points and Bones do. Shown
     * only with some listed under it. */
    {
      const KeyFilter own{KEY_LAYER | KEY_SIMULATION, false};
      const size_t at = rows.size();
      const bool open = add("Layer", {l}, own, depth, "props:" + id, false, false, 0);
      property_rows(l, own, depth + 1, false, false, [](const std::string &path) { return path.rfind("bones[", 0) != 0; });
      if (rows.size() == at + 1) {
        rows.pop_back();
      }
      else if (!open) {
        rows.resize(at + 1);
      }
    }
    const KeyFilter points{KEY_POINTS, false};
    if ((show_all && l->has_drawing() && !l->drawing.points.empty()) || keyed({l}, points)) {
      /* Keyed as a whole drawing: all its points, whichever are selected; red while some of them are (as a
       * picked bone's rows are), there being no Selected Points row to show it. */
      const KeyFilter sel{KEY_POINTS, true};
      if (l->key_whole_drawing) {
        add("Drawing", {l}, points, depth, "", false, keyed({l}, sel) || g_path_picked.drawings.contains(l->id), 0);
        rows.back().chain = ChannelRow::Chain::WholeDrawing;
        rows.back().chain_layer = l->id;
        rows.back().picked_frames = picked_frames({l});
      }
      else {
        if (add("Points", {l}, points, depth, "pts:" + id, true, false, 0, keyed({l}, sel)) && keyed({l}, sel)) {
          add("Selected Points", {l}, sel, depth + 1, "", false, true, 0);
        }
      }
    }
    /* With Only Selected, a bone layer with bones picked lists just those (all of them when none is). */
    const bool any_picked = std::any_of(l->bones.begin(), l->bones.end(),
                                        [&](const Bone &b) { return bone_picked_in(*l, b); });
    const bool only_picked = doc.timeline_only_selected && any_picked;
    /* The Bones row's keys: the selected bones' (a bone picked only on its path isn't selected: then all of them). */
    const KeyFilter bones{KEY_BONES, only_picked && std::any_of(l->bones.begin(), l->bones.end(), bone_picked_any)};
    /* Only Selected with no bone picked: no bones (their keys aren't the layer's). */
    if (!(sel_only && !any_picked) && ((show_all && !l->bones.empty()) || keyed({l}, bones))) {
      if (add("Bones", {l}, bones, depth, "bones:" + id, any_picked, false, 0, any_picked)) {
        for (const Bone &b : l->bones) {
          const KeyFilter one = bone_filter(b, KEY_BONES, false);
          const bool red = bone_picked_in(*l, b);
          if (only_picked && !red) {
            continue;
          }
          if ((show_all || keyed({l}, one)) &&
              add(b.name, {l}, one, depth + 1, "bone:" + id + ":" + std::to_string(b.id), red, red, 0, red))
          {
            property_rows(l, one, depth + 2, false, red);
          }
        }
      }
    }
  };
  /* The shown layers under `l` (itself, when shown), for its row's keys. */
  const auto shown_under = [&](auto &&self, Layer &l, std::vector<Layer *> &out) -> void {
    if (shown.contains(&l)) {
      out.push_back(&l);
    }
    for (Layer &child : l.children) {
      self(self, child, out);
    }
  };
  /* The layer tree: each shown layer at the depth of its shown ancestors, its rows, then the shown layers
   * inside it (a layer not shown passes its shown ones up a level). */
  /* What is picked in a layer: its points (while it is being edited, as the Selected Points count them) or its
   * bones. The layer's name is red, and it and the groups it is in open, showing the
   * selected channels. */
  const auto picks_in = [&](const Layer &l) {
    return (edited->contains(l.id) && std::any_of(l.drawing.points.begin(), l.drawing.points.end(),
                                                  [](const MeshPoint &p) { return p.selected; })) ||
           std::any_of(l.bones.begin(), l.bones.end(), [&](const Bone &b) { return bone_picked_in(l, b); }) ||
           g_path_picked.drawings.contains(l.id);
  };
  const auto picks_under = [&](auto &&self, const Layer &l) -> bool {
    return picks_in(l) || std::any_of(l.children.begin(), l.children.end(),
                                      [&](const Layer &child) { return self(self, child); });
  };
  /* A layer's row. They fold as the project keeps them, a pick opening them while it lasts; groups and bone layers start
   * open, the rest open while picked. */
  const auto layer_row = [&](Layer &l, const std::vector<Layer *> &under, int depth, bool fold_default, bool red,
                             bool pick) -> bool {
    const std::string fold = "layer:" + std::to_string(l.id);
    const bool holds = l.type == LayerType::Group || l.type == LayerType::Bone;
    const bool open = add(l.name, under, layer_keys, depth, fold, holds || fold_default, red, l.id, pick);
    ChannelRow &row = rows.back();
    if (l.is_switch()) {
      row.open_switch = &l;
    }
    row.frames = layer_is_frames(l) ? &l : nullptr;
    row.picked_frames = picked_frames(under);
    return open;
  };
  /* A frame-by-frame layer always has its row, for its blocks (a group's, on its layers). */
  const auto has_rows = [&](const std::vector<Layer *> &ls) {
    return keyed(ls, any_keys) || std::any_of(ls.begin(), ls.end(), [](const Layer *l) { return layer_is_frames(*l); });
  };
  const auto tree = [&](auto &&self, std::vector<Layer> &list, int depth) -> void {
    for (Layer &l : list) {
      std::vector<Layer *> under;
      shown_under(shown_under, l, under);
      const bool pick = picks_under(picks_under, l);
      if (!shown.contains(&l)) {
        /* A group holding shown layers: dimmed, for where they are. */
        if (!under.empty() && (show_all || has_rows(under))) {
          if (layer_row(l, under, depth, true, false, pick)) {
            rows.back().dim = true;
            self(self, l.children, depth + 1);
          }
          else {
            rows.back().dim = true;
          }
        }
        continue;
      }
      if (!show_all && !has_rows(under) && !named(l)) {
        continue;
      }
      if (layer_row(l, under, depth, picked(l), picks_in(l), pick)) {
        own_rows(&l, depth + 1);
        self(self, l.children, depth + 1);
      }
    }
  };
  tree(tree, doc.layers, 0);
  /* The camera and the document's Simulation, last. */
  for (Layer *l : layers) {
    if ((l->id == CAMERA_LAYER_ID || l->id == SIMULATION_LAYER_ID) && (show_all || keyed({l}, KeyFilter{}))) {
      const bool camera = l->id == CAMERA_LAYER_ID;
      if (add(camera ? "Camera" : "Simulation", {l}, KeyFilter{}, 0, camera ? "camera" : "simulation",
              camera && l->selected, false, 0))
      {
        property_rows(l, KeyFilter{}, 1, false, false);
      }
    }
  }
  /* A row the pick has moved off forgets being folded while it held it. */
  std::erase_if(g_pick_folded,[&](const std::string &key) {
    return std::none_of(rows.begin(), rows.end(), [&](const ChannelRow &r) { return r.holds_pick && r.fold == key; });
  });
  return rows;
}

/* Open, a folding row is a heading with no keys of its own, what it holds showing them in its rows; folded, it shows
 * them all. A switch's row open keeps its own switch keys (which child shows). The Summary never folds and a chained
 * row never opens, so both always show theirs. Done once the rows' folds are known. */
static std::vector<ChannelRow> rows_headed(std::vector<ChannelRow> rows)
{
  for (ChannelRow &row : rows) {
    if (row.frames) {
      row.picked_frames = nullptr;
      row.layers = {row.frames};
      row.filter = KeyFilter{KEY_SWITCH, false, "drawing", false};
      continue;
    }
    if (row.fold.empty() || !row.open || row.summary || row.media || row.chain != ChannelRow::Chain::None) {
      continue;
    }
    row.picked_frames = nullptr;
    if (row.open_switch) {
      row.layers = {row.open_switch};
      row.filter = KeyFilter{KEY_SWITCH, false, "switch", false};
    }
    else {
      row.filter.kinds = 0;
    }
  }
  return rows;
}

/* Right-click on the timeline off any key: its menu, Clear Timeline (every key of the timeline being edited,
 * whatever is picked or shown), asking first with how many keys go; Copy Timeline and
 * Paste Timeline (which replaces them, asking first the same way). */
static struct {
  int keys = 0;
  std::string line;
  bool ask = false;
  bool ask_paste = false;
} g_space_menu;

static void timeline_space_menu_open(Document &doc)
{
  g_space_menu.keys = timeline_clear(doc, true);
  g_space_menu.line = timeline_edited_name(doc);
  g_space_menu.ask = false;
  g_space_menu.ask_paste = false;
  ImGui::OpenPopup("##timeline_space");
}

std::string timeline_clear_question(Document &doc)
{
  const int keys = timeline_clear(doc, true);
  return "Delete " + std::string(keys == 1 ? "the 1 key" : "all " + std::to_string(keys) + " keys") + " on " +
         timeline_edited_name(doc) + "?";
}

std::string timeline_paste_question(Document &doc)
{
  const int keys = timeline_clear(doc, true);
  const int copied = timeline_clipboard_count();
  return "Replace " + std::string(keys == 1 ? "the 1 key" : "all " + std::to_string(keys) + " keys") + " on " +
         timeline_edited_name(doc) + " with the " + (copied == 1 ? std::string("1 key") : std::to_string(copied) + " keys") +
         " copied from " + timeline_clipboard_name() + "?";
}

static void timeline_space_menus(Context &C)
{
  if (ui_menu_begin("##timeline_space")) {
    if (ui_menu_item("Clear Timeline", nullptr, false, g_space_menu.keys > 0)) {
      g_space_menu.ask = true;
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip(g_space_menu.keys > 0 ?
                            "Delete every key of %s; frame 0's setup pose stays" :
                            "%s has no keys",
                        g_space_menu.line.c_str());
    }
    if (ui_menu_item("Copy Timeline", nullptr, false, g_space_menu.keys > 0)) {
      operator_call(C, "anim.timeline_copy");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip(g_space_menu.keys > 0 ? "Copy every key of %s, to paste as a whole into another timeline" :
                                                "%s has no keys",
                        g_space_menu.line.c_str());
    }
    const bool can_paste = !timeline_clipboard_empty();
    if (ui_menu_item("Paste Timeline", nullptr, false, can_paste)) {
      if (g_space_menu.keys > 0) {
        g_space_menu.ask_paste = true;
      }
      else {
        operator_call(C, "anim.timeline_paste");
      }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      if (can_paste) {
        ImGui::SetTooltip("Replace the keys of %s with %s's, on the same frames", g_space_menu.line.c_str(),
                          timeline_clipboard_name().c_str());
      }
      else {
        ImGui::SetTooltip("Copy a timeline first");
      }
    }
    ui_menu_end();
  }
  if (g_space_menu.ask && !ImGui::IsPopupOpen("##timeline_space")) {
    g_space_menu.ask = false;
    ImGui::OpenPopup("##timeline_clear_confirm");
  }
  if (g_space_menu.ask_paste && !ImGui::IsPopupOpen("##timeline_space")) {
    g_space_menu.ask_paste = false;
    ImGui::OpenPopup("##timeline_paste_confirm");
  }
  if (ui_menu_begin("##timeline_paste_confirm")) {
    ImGui::TextUnformatted(timeline_paste_question(*C.document).c_str());
    ImGui::Separator();
    if (ui_menu_item("Paste Timeline")) {
      operator_call(C, "anim.timeline_paste");
    }
    ui_menu_end();
  }
  if (ui_menu_begin("##timeline_clear_confirm")) {
    ImGui::TextUnformatted(timeline_clear_question(*C.document).c_str());
    ImGui::Separator();
    if (ui_menu_item("Clear Timeline")) {
      operator_call(C, "anim.timeline_clear");
    }
    ui_menu_end();
  }
}

/* A chained row's chain clicked: its Key Whole Drawing turned off (an undo step, as it changes keys), the arrow back in
 * its place. */
static bool row_chain_release(Context &C, const ChannelRow &row)
{
  if (row.chain == ChannelRow::Chain::None) {
    return false;
  }
  return operator_call(C, "anim.key_whole_drawing_set", {{"layer", std::to_string(row.chain_layer)}, {"on", "0"}}) == OpStatus::Finished;
}

/* Whether `name` has the letters of `search` in order, whatever their case (a fuzzy match). */
static bool fuzzy_match(const std::string &name, const std::string &search)
{
  size_t at = 0;
  for (const char c : search) {
    if (c == ' ') {
      continue;
    }
    const char want = char(std::tolower(static_cast<unsigned char>(c)));
    while (at < name.size() && char(std::tolower(static_cast<unsigned char>(name[at]))) != want) {
      at++;
    }
    if (at == name.size()) {
      return false;
    }
    at++;
  }
  return true;
}

/* The kind of channel a row is, for the filters (0: a folder, which shows what's in it). */
static uint32_t row_timeline_kind(const ChannelRow &row)
{
  if (row.media) {
    return TIMELINE_KIND_MEDIA;
  }
  const std::string &path = row.filter.path;
  if (path.empty() || path.back() == '.') {
    return row.filter.kinds == KEY_POINTS ? uint32_t(TIMELINE_KIND_POINTS) : 0u;
  }
  if (path == "switch" || path == "drawing") {
    return TIMELINE_KIND_SWITCH;
  }
  switch (channel_kind(path)) {
    case KEY_BONE_ANGLE:
    case KEY_BONE_TRANSFORM:
    case KEY_CONSTRAINTS:
      return TIMELINE_KIND_BONES;
    case KEY_POINTS:
      return TIMELINE_KIND_POINTS;
    case KEY_OPACITY:
      return TIMELINE_KIND_OPACITY;
    case KEY_LAYER_ANGLE:
      return TIMELINE_KIND_TRANSFORM;
    case KEY_LAYER_TRANSFORM:
      return path == "position" || path == "scale" || path == "shear" ? TIMELINE_KIND_TRANSFORM : TIMELINE_KIND_OTHER;
    default:
      return TIMELINE_KIND_OTHER;
  }
}

/* Whether a channel's keys change it (don't all hold one value): the filters' Changed. */
static bool row_channel_changes(const ChannelRow &row)
{
  const std::string &path = row.filter.path;
  if (row.layers.size() != 1 || path.empty() || path.back() == '.') {
    return true;
  }
  ChannelRef ch;
  if (channel_path_is_color(path)) {
    const std::vector<std::string> parts = channel_path_parts(path);
    return std::any_of(parts.begin(), parts.end(), [&](const std::string &part) {
      return layer_channel(*row.layers[0], part, &ch) &&
             std::any_of(ch.scalar->keys.begin(), ch.scalar->keys.end(), [&](const Key<float> &k) {
               return std::fabs(k.value - ch.scalar->keys.front().value) > 1e-6f;
             });
    });
  }
  if (!layer_channel(*row.layers[0], path, &ch)) {
    return true;
  }
  if (ch.scalar) {
    const auto &keys = ch.scalar->keys;
    return std::any_of(keys.begin(), keys.end(), [&](const Key<float> &k) {
      return std::fabs(k.value - keys.front().value) > 1e-6f;
    });
  }
  if (ch.vector) {
    const auto &keys = ch.vector->keys;
    return std::any_of(keys.begin(), keys.end(), [&](const Key<float2> &k) {
      return std::fabs(k.value.x - keys.front().value.x) > 1e-6f || std::fabs(k.value.y - keys.front().value.y) > 1e-6f;
    });
  }
  return true;
}

/* Whether a chained row (which never opens) holds a layer or bone named with the search's letters: kept, found. */
static bool chain_holds_match(const ChannelRow &row, const std::string &search)
{
  if (row.chain == ChannelRow::Chain::None) {
    return false;
  }
  return std::any_of(row.layers.begin(), row.layers.end(), [&](const Layer *l) {
    return fuzzy_match(l->name, search) ||
           std::any_of(l->bones.begin(), l->bones.end(), [&](const Bone &b) { return fuzzy_match(b.name, search); });
  });
}

/* The timeline's rows with its filters: built whole (every folder open), each channel's row kept when it is of a
 * kind shown, changes (for Changed) and its name, or a folder's above it, has the search's letters; a folder is
 * kept with anything inside it; then folded as the project keeps them (not while searching, so what's found
 * shows). `r_hidden`: how many channels' rows the filters take away. */
static std::vector<ChannelRow> channel_rows(const Area &area, const std::vector<Layer *> &layers, Document &doc,
                                            const std::vector<uint64_t> &pinned_layers, bool open_all = false,
                                            int *r_hidden = nullptr)
{
  if (r_hidden) {
    *r_hidden = 0;
  }
  const uint32_t kinds = doc.timeline_kinds & TIMELINE_KIND_ALL;
  const std::string &search = doc.timeline_search;
  const bool filtering = doc.timeline_show != TIMELINE_SHOW_ANIMATED || kinds != TIMELINE_KIND_ALL || !search.empty();
  if (!filtering) {
    return rows_headed(channel_rows_built(area, layers, doc, pinned_layers, open_all, false));
  }
  std::vector<ChannelRow> full =
      channel_rows_built(area, layers, doc, pinned_layers, true, doc.timeline_show == TIMELINE_SHOW_ALL);
  const size_t n = full.size();
  /* Whether a folder above each row has the search's letters (then all it holds is found). */
  std::vector<bool> found_above(n, false);
  std::vector<std::pair<int, bool>> stack;
  for (size_t i = 0; i < n; i++) {
    while (!stack.empty() && stack.back().first >= full[i].depth) {
      stack.pop_back();
    }
    found_above[i] = !stack.empty() && stack.back().second;
    const bool folder = !full[i].fold.empty() && !full[i].summary && full[i].name != "Pinned";
    stack.push_back({full[i].depth, found_above[i] || (folder && !search.empty() && fuzzy_match(full[i].name, search))});
  }
  std::vector<bool> keep(n, false);
  int hidden = 0;
  for (size_t i = n; i-- > 0;) {
    const ChannelRow &row = full[i];
    const uint32_t kind = row_timeline_kind(row);
    bool inside = false;
    for (size_t j = i + 1; j < n && full[j].depth > row.depth; j++) {
      inside = inside || keep[j];
    }
    if (row.summary) {
      keep[i] = true;
    }
    else if (row.media && row.media_part == 1) {
      keep[i] = i > 0 && keep[i - 1];
    }
    else if (row.chain != ChannelRow::Chain::None) {
      /* A chained row never opens, so it stands for all it holds: kept by the search when it or a layer or bone in
       * it has the letters. (Its keys are the drawing's, so the kinds shown count for it as for the points' rows.) */
      keep[i] = (kind != 0 ? (kinds & kind) != 0 : kinds != 0) &&
                (search.empty() || found_above[i] || fuzzy_match(row.name, search) || chain_holds_match(row, search));
      keep[i] = keep[i] || inside;
      hidden += keep[i] ? 0 : 1;
    }
    else if (kind != 0) {
      const std::string &name = row.media ? std::string("Clips") : row.name;
      keep[i] = (kinds & kind) && (doc.timeline_show != TIMELINE_SHOW_CHANGED || row_channel_changes(row)) &&
                (search.empty() || found_above[i] || fuzzy_match(name, search));
      keep[i] = keep[i] || inside;
      hidden += keep[i] ? 0 : 1;
    }
    else {
      keep[i] = inside;
    }
  }
  /* A media row's lower half follows its upper half (worked out after it, going backwards). */
  for (size_t i = 1; i < n; i++) {
    if (full[i].media && full[i].media_part == 1) {
      keep[i] = keep[i - 1];
    }
  }
  /* The Summary shows and acts on only what the rows kept hold: the channels of each channel's or chained row kept
   * (a folder kept for what is inside it adds nothing of its own; folded later, its rows still show in it). */
  auto summed = std::make_shared<std::set<const void *>>();
  /* The rows something inside is hidden of: they stand for the rest of what they hold, never for what is hidden (a
   * click on their keys and Delete would take keys that don't show). */
  std::vector<bool> partly(n, false);
  for (size_t i = 0; i < n; i++) {
    for (size_t j = i + 1; j < n && full[j].depth > full[i].depth && !partly[i]; j++) {
      partly[i] = !keep[j];
    }
    const ChannelRow &row = full[i];
    if (keep[i] && !partly[i] && !row.summary && !row.media &&
        (row_timeline_kind(row) != 0 || row.chain != ChannelRow::Chain::None))
    {
      summed->merge(layers_filtered_channel_set(row.layers, row.filter));
    }
  }
  for (size_t i = 0; i < n; i++) {
    if (full[i].summary || (partly[i] && !full[i].media && full[i].filter.kinds != 0)) {
      full[i].filter.channels = summed;
    }
  }
  if (r_hidden) {
    *r_hidden = hidden;
  }
  std::vector<ChannelRow> rows;
  int folded_at = -1;
  for (size_t i = 0; i < n; i++) {
    if (!keep[i]) {
      continue;
    }
    ChannelRow row = std::move(full[i]);
    if (folded_at >= 0 && row.depth > folded_at) {
      continue;
    }
    folded_at = -1;
    if (!row.fold.empty()) {
      row.open = open_all || !search.empty() || row_open(area, row.fold, row.fold_default, row.holds_pick);
      if (!row.open) {
        folded_at = row.depth;
      }
    }
    rows.push_back(std::move(row));
  }
  return rows_headed(std::move(rows));
}

std::set<uint64_t> timeline_media_layers_shown(Context &C)
{
  Area area;
  ui_bind_project(C.document, C.undo);
  std::set<uint64_t> shown;
  for (const ChannelRow &row : channel_rows(area, shown_layers_now(C), *C.document, timeline_pinned_layer_ids(C))) {
    if (row.media) {
      shown.insert(row.media);
    }
  }
  return shown;
}

std::shared_ptr<const std::set<const void *>> timeline_summary_channels(Context &C,
                                                                        std::shared_ptr<const std::set<uint64_t>> *r_pins_of)
{
  Area area;
  for (const ChannelRow &row : channel_rows(area, shown_layers_now(C), *C.document, timeline_pinned_layer_ids(C), true)) {
    if (row.summary) {
      if (r_pins_of) {
        *r_pins_of = row.filter.pins_of;
      }
      return row.filter.channels;
    }
  }
  return std::make_shared<std::set<const void *>>();
}

std::vector<std::pair<std::string, bool>> timeline_key_menu_top(Context &C, int row, int frame)
{
  Area area;
  const std::vector<ChannelRow> rows =
      channel_rows(area, shown_layers_now(C), *C.document, timeline_pinned_layer_ids(C));
  if (row < 0 || row >= int(rows.size())) {
    return {};
  }
  KeyedHere k;
  for (const Layer *l : rows[size_t(row)].layers) {
    k.layers.push_back(l->id);
  }
  k.filter = rows[size_t(row)].filter;
  k.frame = frame;
  return keyed_menu_top(frame, keyed_entries(*C.document, k).size());
}

bool timeline_key_press_simulate(Context &C, int row, int frame, int to_frame, bool ctrl, bool shift,
                                 bool double_click, bool ripple, bool alt, const std::string &typed)
{
  Area area;
  ui_bind_project(C.document, C.undo);
  const std::vector<ChannelRow> rows =
      channel_rows(area, shown_layers_now(C), *C.document, timeline_pinned_layer_ids(C));
  if (row < 0 || row >= int(rows.size())) {
    return false;
  }
  const std::map<int, KeyFrameSummary> keys = layers_key_summary(rows[size_t(row)].layers, rows[size_t(row)].filter);
  const auto at = keys.find(frame);
  if (at == keys.end()) {
    return false;
  }
  bool reselect = false;
  const bool drag = timeline_key_click(C, rows[size_t(row)].layers, rows[size_t(row)].filter, frame, at->second.keys,
                                       at->second.selected, ctrl, shift, double_click, &reselect);
  if (!drag || (to_frame == frame && typed.empty())) {
    if (reselect) {
      OpArgs args = row_key_args(rows[size_t(row)].layers, rows[size_t(row)].filter);
      args["frame_start"] = std::to_string(frame);
      operator_call(C, "anim.keys_select", args);
    }
    return true;
  }
  /* Dragged: the selected keys move by the mouse's frames, or the frames typed, as the modal does. */
  NumInput num;
  for (const char ch : typed) {
    C.wm->modal_keys.push_back(ModalKey{ch == '-' ? std::string("MINUS") : std::string(1, ch)});
  }
  num_input_keys(C, num, 1);
  C.wm->modal_keys.clear();
  const int offset = key_transform_offset(num, to_frame - frame);
  Document &doc = *C.document;
  const int followed = keys_move_selected(doc, timeline_layers(C), [offset](int f) { return f + offset; }, ripple, !alt);
  keys_moved_report(followed);
  /* The frame shown as its keys now have it (as Move Keys does). */
  channel_keys_changed();
  animation_evaluate(doc, doc.frame_current);
  C.undo->push("Move Keys", doc);
  return true;
}

int timeline_hidden_count(Context &C)
{
  Area area;
  ui_bind_project(C.document, C.undo);
  int hidden = 0;
  channel_rows(area, shown_layers_now(C), *C.document, timeline_pinned_layer_ids(C), false, &hidden);
  return hidden;
}

bool timeline_row_fold_at(Context &C, int row, bool open)
{
  Area area;
  ui_bind_project(C.document, C.undo);
  const std::vector<ChannelRow> rows =
      channel_rows(area, shown_layers_now(C), *C.document, timeline_pinned_layer_ids(C));
  if (row < 0 || row >= int(rows.size()) || rows[row].fold.empty()) {
    return false;
  }
  timeline_row_fold(rows[row].fold, rows[row].fold_default, rows[row].holds_pick, open);
  return true;
}

bool timeline_row_path_show_at(Context &C, int row)
{
  Area area;
  ui_bind_project(C.document, C.undo);
  const std::vector<ChannelRow> rows =
      channel_rows(area, shown_layers_now(C), *C.document, timeline_pinned_layer_ids(C));
  if (row < 0 || row >= int(rows.size())) {
    return false;
  }
  path_of_row_show(C, rows[size_t(row)], false);
  return true;
}

bool timeline_row_chain_at(Context &C, int row)
{
  Area area;
  ui_bind_project(C.document, C.undo);
  const std::vector<ChannelRow> rows =
      channel_rows(area, shown_layers_now(C), *C.document, timeline_pinned_layer_ids(C));
  return row >= 0 && row < int(rows.size()) && row_chain_release(C, rows[size_t(row)]);
}

std::vector<TimelineRowInfo> timeline_rows_list(Context &C, bool as_shown)
{
  Area area;
  /* The project's fold states (bound while editors draw; a background run draws none). */
  ui_bind_project(C.document, C.undo);
  std::vector<TimelineRowInfo> list;
  const std::vector<ChannelRow> rows =
      channel_rows(area, shown_layers_now(C), *C.document, timeline_pinned_layer_ids(C), !as_shown);
  const KeyFocus focus = key_focus(C);
  const std::vector<std::vector<KeyFocusSpan>> teal = focus_teal_rows(*C.document, rows, focus);
  for (size_t r = 0; r < rows.size(); r++) {
    const ChannelRow &row = rows[r];
    TimelineRowInfo info{row.depth, row.name, row.selected, !row.pin_path.empty(), row.changed};
    for (const KeyFocusSpan &t : teal[r]) {
      /* The active one where the row has it, else its first. */
      if (t.active || info.teal.second <= info.teal.first) {
        info.teal = {t.start, t.end};
      }
      info.teal_spans.push_back({t.start, t.end, t.active});
    }
    info.layer = row.layer;
    info.fold = row.fold;
    info.open = row.open;
    info.summary = row.summary;
    info.label = row.name;
    info.dim = row.dim;
    info.holds_pick = row.holds_pick;
    info.chain = row.chain == ChannelRow::Chain::WholeDrawing ? "DRAWING" : "";
    info.stretch_pickable = row.stretch_pickable();
    if (row.filter.kinds != 0) {
      for (const BentStretch &b : layers_bent_stretches(row.layers, row.filter)) {
        const BentWaveLook look = bent_wave_look(b, teal[r]);
        info.waves.push_back({b.from, b.to,
                              look == BentWaveLook::Stretch ? "STRETCH" : look == BentWaveLook::Keys ? "KEYS" : "PLAIN"});
      }
      for (const auto &[frame, summary] : layers_key_summary(row.layers, row.filter)) {
        info.frames.push_back(frame);
        if (key_hollow(row, frame)) {
          info.hollow_frames.push_back(frame);
        }
      }
    }
    list.push_back(std::move(info));
  }
  return list;
}

/* anim.timeline_stretch_pick's arguments for an Alt click on `frame` of a row (its layers and channels). */
static OpArgs timeline_stretch_pick_args(const std::vector<Layer *> &layers, const KeyFilter &filter, int frame,
                                         bool extend)
{
  OpArgs args = row_key_args(layers, filter);
  args["frame"] = std::to_string(frame);
  args["extend"] = extend ? "1" : "0";
  return args;
}

bool timeline_double_click_keys(bool double_click, bool alt)
{
  /* Alt clicks pick stretches: two quickly are two picks, never keys. */
  return double_click && !alt;
}

bool timeline_row_alt_click(Context &C, int row, int frame, bool shift)
{
  Area area;
  ui_bind_project(C.document, C.undo);
  const std::vector<ChannelRow> rows =
      channel_rows(area, shown_layers_now(C), *C.document, timeline_pinned_layer_ids(C));
  if (row < 0 || row >= int(rows.size()) || !rows[size_t(row)].stretch_pickable()) {
    return false;
  }
  return operator_call(C, "anim.timeline_stretch_pick",
                       timeline_stretch_pick_args(rows[size_t(row)].layers, rows[size_t(row)].filter, frame, shift)) ==
         OpStatus::Finished;
}

static void timeline_body(Area &area, Context &C)
{
  Document &doc = *C.document;
  ImGuiIO &io = ImGui::GetIO();
  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  const ImVec2 avail = ImGui::GetContentRegionAvail();
  if (avail.x < 8.0f || avail.y < 8.0f) {
    return;
  }
  /* The Motion Path tool's timing chart takes the bottom (at most half), its clicks its own. */
  const float strip_h = [&] {
    OANIM_PROFILE("timeline_strip_height");
    return std::min(timeline_path_strip_height(C, ImGui::GetFrameHeight()), avail.y * 0.5f);
  }();
  const ImVec2 size(avail.x, avail.y - strip_h);
  const ImVec2 p1 = p0 + size;

  if (!area.view_initialized) {
    view_frame_all(area, doc);
    area.view_initialized = true;
  }

  g_timelines_drawn.add(area.id);
  const auto press_elsewhere = [&]() {
    return g_press.active && g_timelines_drawn.elsewhere(g_press.area, area.id);
  };

  g_timeline_doc = &doc;
  /* The Adjust Last Operation panel, drawn over it later, takes the clicks over it. */
  ImGui::SetNextItemAllowOverlap();
  ImGui::InvisibleButton("##timeline_region", size,
                         ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
  const bool hovered = ImGui::IsItemHovered();
  /* Held still over a key: its Keyed Here list shows as a tooltip. */
  const bool hovered_still = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal);
  const bool active = ImGui::IsItemActive();
  C.wm->keyed_hover = {};

  /* Channel rows: Pinned, All, then each animated (active or selected) layer, as
   * the selected objects are listed. The names sit in a column on the left. */
  int rows_hidden = 0;
  const std::vector<Layer *> shown_layers = shown_layers_now(C);
  /* Only Selected with nothing picked: a line saying so, where the rows would be. */
  const bool nothing_picked = doc.timeline_only_selected && !doc.timeline_lock && shown_layers.empty();
  std::vector<ChannelRow> rows = [&] {
    OANIM_PROFILE("timeline_rows");
    return channel_rows(area, shown_layers, doc, timeline_pinned_layer_ids(C), false, &rows_hidden);
  }();
  const float font_size = ImGui::GetFontSize();
  /* Wide enough for a property's name ("arm: Dynamics: Angle Bounce"); its edge drags. */
  const float names_w = std::clamp(area.timeline_names_w > 0.0f ? area.timeline_names_w : font_size * 13.0f,
                                   font_size * 5.0f, std::max(font_size * 5.0f, size.x * 0.6f));
  /* The keys region: right of the names. */
  const ImVec2 k0(p0.x + names_w, p0.y);
  const float keys_w = std::max(size.x - names_w, 8.0f);
  /* Room for the buttons over the names (Only Selected, Lock, the search): 7 pixels above them, 4 below. */
  const float ruler_h = ImGui::GetFrameHeight() + 11.0f;
  const float row_h = ImGui::GetFrameHeight();
  const float rows_top = p0.y + ruler_h + 2.0f;
  /* The scroll bar lies over the bottom of the keys: scrolled to the end, the last row stops above it. */
  const float scroll_bar_top = p1.y - scroll_bar_height() - SCROLL_BAR_GAP;
  const float rows_h = std::max(scroll_bar_top - SCROLL_BAR_GAP - rows_top, 1.0f);
  area.channel_scroll = timeline_rows_scrolled(area.channel_scroll, 0.0f, row_h, int(rows.size()), rows_h);
  const auto row_top = [&](size_t r) { return rows_top + float(r) * row_h - area.channel_scroll; };
  const auto row_at = [&](float y) -> int {
    if (y < rows_top) {
      return -1;
    }
    const int r = int(std::floor((y - rows_top + area.channel_scroll) / row_h));
    return r >= 0 && r < int(rows.size()) ? r : -1;
  };
  const bool over_names = io.MousePos.x < k0.x;
  /* The names column's edge drags to make it wider or narrower. */
  static int names_resized = 0;
  bool names_resizing = names_resized == area.id;
  const bool on_edge = hovered && !g_once_box.active && std::fabs(io.MousePos.x - k0.x) <= 4.0f && io.MousePos.y >= rows_top;
  if (on_edge || names_resizing) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
  }
  if (on_edge && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    names_resizing = true;
    names_resized = area.id;
  }
  if (names_resizing) {
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      area.timeline_names_w = io.MousePos.x - p0.x;
    }
    else {
      names_resizing = false;
      names_resized = 0;
    }
  }

  /* Navigation: over the keys the wheel zooms around the mouse, Ctrl+wheel (or a sideways
   * wheel) and middle-drag pan, Shift+wheel scrolls the rows; over the names the wheel scrolls the rows. The scroll
   * bar at the bottom pans and zooms, Home frames all. Over the timing chart the wheel zooms. On a trackpad two fingers
   * move the frames and the rows with them (over the names, the rows), Ctrl and two fingers sideways or a pinch zoom
   * around the mouse. */
  float span = area.view_end - area.view_start;
  /* Over the timing chart below, the wheel zooms the timeline too, unless a tick is being dragged there. */
  const bool over_strip = strip_h > 0.0f && !timeline_path_strip_busy() && ImGui::IsWindowHovered() &&
                          ImGui::IsMouseHoveringRect(ImVec2(k0.x, p1.y), ImVec2(p1.x, p1.y + strip_h));
  if (hovered || over_strip) {
    if (over_names || (io.KeyShift && !io.KeyCtrl && !over_strip)) {
      /* Held at the ends here, before the rows are drawn: held only at the next frame's start, a notch past the end
       * drew them a frame out of place and they sprang back (the list juddered at its ends, or whenever it fitted). */
      area.channel_scroll = timeline_rows_scrolled(area.channel_scroll, io.MouseWheel, row_h, int(rows.size()), rows_h);
    }
    if (!over_names) {
      const float mouse_frame = area.view_start + (io.MousePos.x - k0.x) / keys_w * span;
      if (io.MouseWheel != 0.0f && ((!io.KeyCtrl && !io.KeyShift) || over_strip)) {
        const float factor = std::pow(0.85f, io.MouseWheel);
        const float new_span = std::clamp(span * factor, 10.0f, 200000.0f);
        const float t = (mouse_frame - area.view_start) / span;
        area.view_start = mouse_frame - t * new_span;
        area.view_end = area.view_start + new_span;
      }
      const float pan_wheel = io.MouseWheelH + (io.KeyCtrl && !over_strip ? io.MouseWheel : 0.0f);
      if (pan_wheel != 0.0f) {
        const float delta = -pan_wheel * span * 0.1f;
        area.view_start += delta;
        area.view_end += delta;
      }
    }
    const TrackpadScroll scroll = trackpad_scroll_take();
    const float pinch = trackpad_pinch_take();
    if (scroll.y != 0.0f && !io.KeyCtrl && !over_strip) {
      area.channel_scroll =
          timeline_rows_scrolled(area.channel_scroll, scroll.y / (row_h * 2.0f), row_h, int(rows.size()), rows_h);
    }
    if (!over_names) {
      timeline_trackpad(area.view_start, area.view_end, (io.MousePos.x - k0.x) / keys_w, keys_w, scroll, pinch,
                        io.KeyCtrl, preferences().invert_zoom_wheel);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) {
      view_frame_all(area, doc);
    }
  }
  span = area.view_end - area.view_start;
  if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f)) {
    const float delta = -io.MouseDelta.x / keys_w * span;
    area.view_start += delta;
    area.view_end += delta;
  }

  const auto frame_x = [&](float frame) { return k0.x + (frame - area.view_start) / span * keys_w; };
  const auto x_frame = [&](float x) { return area.view_start + (x - k0.x) / keys_w * span; };
  const TimelineMediaView media_view{k0.x, p1.x, area.view_start, span, keys_w};
  /* A file dropped on the keys region starts on the frame under it. */
  C.wm->timeline_drop_areas.push_back({k0.x, p0.y, p1.x, p1.y, area.view_start, span / keys_w});
  const bool media_dragging =
      !g_timelines_drawn.elsewhere(g_row_drag_area, area.id) &&
      (timeline_media_drag_update(C, media_view) || timeline_frames_drag_update(C, media_view));
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float key_r = std::max(4.0f, std::min(font_size * 0.36f, row_h * 0.4f));
  /* Each row's keys are kept between frames: with every point of a big rig keyed, working them out is
   * tens of milliseconds a frame. They are worked out again after a change (an edit, undo, keys picked or
   * moved: all push undo), while keys are dragged here (they move without one), or for other rows. */
  struct KeptRows {
    uint64_t signature = 0;
    std::vector<std::map<int, KeyFrameSummary>> summaries;
    std::vector<std::optional<std::vector<std::pair<int, int>>>> holds;
    std::vector<std::vector<BentStretch>> bents;
  };
  static std::map<int, KeptRows> kept_rows;
  const auto rows_signature = [&]() {
    uint64_t h = std::hash<const void *>()(&doc) ^ (C.undo ? C.undo->change_count() * 0x9e3779b97f4a7c15ull : 0);
    const auto mix = [&](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
    mix(std::hash<std::string>()(doc.action));
    mix(doc.action_layer);
    /* (Folded rows hold only what the filters show.) */
    mix(doc.timeline_kinds);
    mix(uint64_t(doc.timeline_show));
    mix(std::hash<std::string>()(doc.timeline_search));
    mix(rows.size());
    for (const ChannelRow &row : rows) {
      mix(row.layers.size());
      for (const Layer *l : row.layers) {
        mix(l->id);
      }
      mix(row.filter.kinds | uint64_t(row.filter.selected_only) << 32 | uint64_t(row.filter.pinned_only) << 33);
      mix(std::hash<std::string>()(row.filter.path));
      if (row.filter.point_layers) {
        for (const uint64_t id : *row.filter.point_layers) {
          mix(id);
        }
      }
    }
    return h;
  };
  KeptRows &kept = kept_rows[area.id];
  std::vector<std::map<int, KeyFrameSummary>> &summaries = kept.summaries;
  const auto summarize = [&]() {
    summaries.assign(rows.size(), {});
    kept.bents.assign(rows.size(), {});
    for (size_t r = 0; r < rows.size(); r++) {
      summaries[r] = layers_key_summary(rows[r].layers, rows[r].filter);
      kept.bents[r] = layers_bent_stretches(rows[r].layers, rows[r].filter);
      /* A two-way link's driven side keeps no keys of its own: its row shows the ones it shares (the
       * other side's), where its motion changes. */
      if (rows[r].layers.size() == 1 && !rows[r].filter.path.empty()) {
        for (const Driver &d : doc.drivers) {
          if (!d.two_way || d.vars.size() != 1 || d.target.layer != rows[r].layers[0]->id || d.target.path != rows[r].filter.path) {
            continue;
          }
          Layer *source = layer_find(doc, d.vars.front().source.layer);
          ChannelRef ch;
          if (source && layer_channel(*source, d.vars.front().source.path, &ch)) {
            const auto add = [&](int frame) {
              KeyFrameSummary &sum = summaries[r][frame];
              sum.keys++;
            };
            if (ch.scalar) {
              for (const Key<float> &k : ch.scalar->keys) {
                add(k.frame);
              }
            }
            else if (ch.vector) {
              for (const Key<float2> &k : ch.vector->keys) {
                add(k.frame);
              }
            }
          }
        }
      }
    }
    kept.holds.assign(rows.size(), std::nullopt);
    kept.signature = C.undo && !g_key_transform.active ? rows_signature() : 0;
  };
  const auto hold_spans = [&](size_t r) -> const std::vector<std::pair<int, int>> & {
    if (kept.holds.size() != rows.size()) {
      kept.holds.assign(rows.size(), std::nullopt);
    }
    if (!kept.holds[r]) {
      kept.holds[r] = layers_hold_spans(rows[r].layers, rows[r].filter);
    }
    return *kept.holds[r];
  };
  if (kept.signature == 0 || g_key_transform.active || kept.signature != rows_signature() ||
      summaries.size() != rows.size())
  {
    OANIM_PROFILE("timeline_summarize");
    summarize();
  }
  /* The key under `m` (its frame, -1 for none), and its row. */
  const auto key_under = [&](ImVec2 m, int *r_row) -> int {
    const int r = m.x >= k0.x ? row_at(m.y) : -1;
    *r_row = r;
    int hit = -1;
    if (r >= 0) {
      const float ky = row_top(size_t(r)) + row_h * 0.5f;
      for (const auto &[f, sum] : summaries[size_t(r)]) {
        if (std::fabs(m.x - frame_x(float(f))) <= key_r + 2.0f && std::fabs(m.y - ky) <= key_r + 3.0f) {
          hit = f;
        }
      }
    }
    return hit;
  };
  const auto keyed_open = [&](int r, int frame) {
    g_keyed_here = {};
    for (const Layer *l : rows[size_t(r)].layers) {
      g_keyed_here.layers.push_back(l->id);
    }
    g_keyed_here.filter = rows[size_t(r)].filter;
    g_keyed_here.frame = frame;
    ImGui::OpenPopup("##keyed_here");
  };

  /* A pressed key dragged past a few pixels moves the selected keys (Ctrl: Ripple; Alt: just its channel;
   * numbers typed set the move); let go to confirm. Let go before then: a selected key's click picks it alone. */
  if (g_key_press.armed && !g_key_transform.active && g_timelines_drawn.elsewhere(g_key_press.area, area.id)) {
    /* Pressed in another timeline, whose frames the mouse goes by. */
  }
  else if (g_key_press.armed && !g_key_transform.active) {
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      if (g_key_press.reselect && g_key_press.row >= 0 && g_key_press.row < int(rows.size())) {
        OpArgs args = row_key_args(rows[size_t(g_key_press.row)].layers, rows[size_t(g_key_press.row)].filter);
        args["frame_start"] = std::to_string(g_key_press.frame);
        operator_call(C, "anim.keys_select", args);
      }
      g_key_press = {};
    }
    else if (std::fabs(io.MousePos.x - g_key_press.x) > KEY_DRAG_PX || std::fabs(io.MousePos.y - g_key_press.y) > KEY_DRAG_PX) {
      g_key_transform = {true, area.id, 'G', g_key_press.x, doc};
      g_key_transform.drag = true;
      C.wm->modal_running = true;
      C.wm->modal_keys.clear();
      g_key_press = {};
    }
  }
  else if (!g_key_transform.active) {
    g_key_press = {};
  }
  /* G and S on the selected keys follow the mouse, in the timeline under it (not the first one drawn). */
  const bool asked_last = g_timelines_drawn.last(area.id);
  if (C.wm->timeline_transform_request && hovered && !g_key_transform.active) {
    g_key_transform = {true, area.id, C.wm->timeline_transform_request, io.MousePos.x, doc};
    C.wm->modal_running = true;
    C.wm->modal_keys.clear();
    C.wm->timeline_transform_request = 0;
  }
  else if (asked_last) {
    C.wm->timeline_transform_request = 0;
  }
  /* Ctrl Alt P over the timeline: the next drag there sets the Preview Range. */
  if (C.wm->timeline_preview_request && hovered && !g_key_transform.active) {
    g_preview_pick = {true, false, 0.0f, uint64_t(area.id)};
    C.wm->modal_running = true;
    C.wm->modal_keys.clear();
    C.wm->timeline_preview_request = false;
  }
  else if (asked_last) {
    C.wm->timeline_preview_request = false;
  }
  if (C.wm->timeline_box_request && hovered) {
    C.wm->timeline_box_request = false;
    if (!C.wm->modal_running && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      g_once_box = {true, false, area.id};
      C.wm->modal_running = C.wm->box_selecting = true;
      C.wm->modal_keys.clear();
    }
  }
  std::string transform_info;
  if (g_preview_pick.armed && g_preview_pick.area == area.id) {
    transform_info = "Drag over the frames to preview (Esc or right-click cancels)";
    if (modal_key_take(C, "ESC") || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      g_preview_pick = {};
      C.wm->modal_running = false;
    }
    else if (!g_preview_pick.dragging && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && io.MousePos.x >= k0.x) {
      g_preview_pick.dragging = true;
      g_preview_pick.x0 = io.MousePos.x;
    }
    else if (g_preview_pick.dragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      const int a = std::max(0, int(std::lround(x_frame(g_preview_pick.x0))));
      const int b = std::max(0, int(std::lround(x_frame(io.MousePos.x))));
      g_preview_pick = {};
      C.wm->modal_running = false;
      operator_call(C, "anim.previewrange_set",
                    {{"frame_start", std::to_string(std::min(a, b))}, {"frame_end", std::to_string(std::max(a, b))}});
    }
    C.wm->modal_keys.clear();
  }
  else if (g_once_box.active && g_once_box.area == area.id) {
    const bool pressed = !g_once_box.dragging && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (hovered || g_once_box.dragging) {
      cursor_want(CursorSign::Cross);
    }
    if (modal_key_take(C, "ESC") || ImGui::IsMouseClicked(ImGuiMouseButton_Right) || (pressed && !hovered)) {
      g_once_box = {};
      g_press = {};
      C.wm->modal_running = C.wm->box_selecting = false;
    }
    else if (pressed) {
      g_once_box.dragging = true;
      g_press = {true, area.id, false, io.MousePos};
    }
    else if (g_once_box.dragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      /* Let go: the box picks, below. A click, with no box, changes nothing. */
      if (std::fabs(io.MousePos.x - g_press.start.x) + std::fabs(io.MousePos.y - g_press.start.y) <= 4.0f) {
        g_press = {};
      }
      g_once_box = {};
      C.wm->modal_running = C.wm->box_selecting = false;
    }
    C.wm->modal_keys.clear();
  }
  else if (g_press.active && !g_press.scrub && !press_elsewhere() && select_box_cancelled()) {
    /* The box dragged from empty space: the keys picked stay picked. */
    g_press = {};
  }
  else if (g_key_transform.active && g_key_transform.area == area.id) {
    const int frame = doc.frame_current;
    if (modal_key_take(C, "ESC") || ui_modal_clicked(ImGuiMouseButton_Right)) {
      document_restore(doc, Document(g_key_transform.snapshot));
      doc.frame_current = frame;
      g_key_transform.active = false;
      C.wm->modal_running = false;
    }
    else {
      document_restore(doc, Document(g_key_transform.snapshot));
      doc.frame_current = frame;
      const float frames_per_px = span / keys_w;
      num_input_keys(C, g_key_transform.num, 1);
      const NumInput &num = g_key_transform.num;
      if (g_key_transform.kind == 'D') {
        /* Shift D: copies of the selected keys follow the mouse; the originals stay. */
        const int offset = key_transform_offset(
            num, int(std::lround((io.MousePos.x - g_key_transform.start_x) * frames_per_px)));
        layers_duplicate_selected_keys(doc, timeline_layers(C), offset);
        g_key_transform.offset = offset;
        transform_info = "Duplicate Keys  " + (num.any() ? num.shown(0, float(offset), "%.0f") :
                                                           std::string(offset >= 0 ? "+" : "") + std::to_string(offset));
      }
      else if (g_key_transform.kind == 'G') {
        int offset = key_transform_offset(
            num, int(std::lround((io.MousePos.x - g_key_transform.start_x) * frames_per_px)));
        if (g_key_transform.slide) {
          offset = keys_offset_clamp(timeline_layers(C), offset, io.KeyCtrl);
        }
        g_key_transform.followed = keys_move_selected(doc, timeline_layers(C), [offset](int f) { return f + offset; },
                                                      io.KeyCtrl, !io.KeyAlt);
        transform_info = "Move Keys  " + (num.any() ? num.shown(0, float(offset), "%.0f") :
                                                      std::string(offset >= 0 ? "+" : "") + std::to_string(offset));
      }
      else {
        /* Scale about the playhead by how far the mouse is from it. */
        const float cx = frame_x(float(frame_number(frame)));
        const float start = std::max(std::fabs(g_key_transform.start_x - cx), 1.0f);
        const float factor = num.any() ? num.value(0, 1.0f) : std::fabs(io.MousePos.x - cx) / start;
        g_key_transform.followed = keys_move_selected(
            doc, timeline_layers(C), [&](int f) { return int(std::lround(float(frame_number(frame)) + float(f - frame_number(frame)) * factor)); },
            io.KeyCtrl, !io.KeyAlt);
        char text[48];
        std::snprintf(text, sizeof(text), "Scale Keys  %.2f", factor);
        transform_info = num.any() ? "Scale Keys  " + num.shown(0, factor, "%.2f") : std::string(text);
      }
      animation_evaluate(doc, frame);
      if (modal_key_take(C, "RET") || modal_key_take(C, "SPACE") ||
          (g_key_transform.slide || g_key_transform.drag ? !ImGui::IsMouseDown(ImGuiMouseButton_Left) :
                                                           ui_modal_clicked(ImGuiMouseButton_Left)))
      {
        g_key_transform.active = false;
        C.wm->modal_running = false;
        if (g_key_transform.kind == 'D') {
          /* Done again as Duplicate Keys by the offset the mouse gave (Ignore Bones as last set): its
           * options then show in the timeline's Adjust Last Operation panel. */
          document_restore(doc, Document(g_key_transform.snapshot));
          doc.frame_current = frame;
          operator_call(C, "anim.keys_duplicate", {{"frames", std::to_string(g_key_transform.offset)}});
        }
        else {
          keys_moved_report(g_key_transform.followed);
          C.undo->push(g_key_transform.slide ? "Slide Keys" : g_key_transform.kind == 'G' ? "Move Keys" : "Scale Keys",
                       doc);
          if (g_key_transform.drag) {
            channel_keys_changed();
          }
        }
        g_key_transform.snapshot = Document();
        /* The confirming click shouldn't also pick keys. */
        g_press = {};
      }
      C.wm->modal_keys.clear();
    }
    if (g_key_transform.active && !g_key_transform.slide && !g_key_transform.drag) {
      ui_modal_clicks_take();
    }
    /* The document was replaced: look the layers up again. */
    rows = channel_rows(area, shown_layers_now(C), doc, timeline_pinned_layer_ids(C));
    summaries.resize(rows.size());
    summarize();
  }
  else if (!names_resizing && over_names && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
    /* One property's row: what moves it besides its keys (Affected By), and a reference's own layer channel synced
     * (or all of them) to its original again. */
    const int r = row_at(io.MousePos.y);
    const std::string &path = r >= 0 ? rows[r].filter.path : std::string();
    const bool one = r >= 0 && rows[r].layers.size() == 1 && !path.empty() && path.back() != '.';
    const bool reference = one && rows[r].layers[0]->is_reference() && rows[r].layers[0]->reference.own_channels.count(path);
    if (one && (reference || ui_affected_available(doc, rows[r].layers[0]->id, path))) {
      g_sync_layer = rows[r].layers[0]->id;
      g_sync_path = path;
      g_sync_reference = reference;
      ImGui::OpenPopup("##reference_channel");
    }
  }
  else if (!names_resizing && !over_names && !media_dragging && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
    /* Right-click a key: what it has keyed (as Ctrl-click); on a Media row, the clip menu. */
    int r = -1;
    const int row = row_at(io.MousePos.y);
    if (row >= 0 && rows[row].media) {
      timeline_media_menu_open(C, media_view, *rows[row].layers[0]);
    }
    else if (row >= 0 && rows[row].frames && key_under(io.MousePos, &r) < 0) {
      timeline_frames_menu_open(C, media_view, *rows[row].frames);
    }
    else if (const int hit = key_under(io.MousePos, &r); hit >= 0) {
      keyed_open(r, hit);
    }
    else {
      timeline_space_menu_open(doc);
    }
  }
  else if (!names_resizing && ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
    if (over_names) {
      /* The arrow folds or opens a row; a layer's name makes it the active layer (the selection
       * stays); elsewhere a folding row's name folds it too. */
      const int r = row_at(io.MousePos.y);
      if (r >= 0) {
        const ChannelRow &row = rows[r];
        const float arrow_x = p0.x + 6.0f + float(row.depth) * font_size;
        const bool on_arrow = io.MousePos.x < arrow_x + font_size;
        if (!row.pin_path.empty() && io.MousePos.x >= k0.x - 4.0f - row_h) {
          operator_call(C, "anim.channel_pin",
                        {{"layer", std::to_string(row.pin_layer)}, {"paths", row.pin_path}, {"pinned", "0"}});
        }
        else if (row.chain != ChannelRow::Chain::None && on_arrow) {
          row_chain_release(C, row);
        }
        else if (!row.fold.empty() && (on_arrow || !row.layer)) {
          path_of_row_show(C, row, on_arrow);
          timeline_row_fold(row.fold, row.fold_default, row.holds_pick, !row.open);
        }
        else if (!row.layer && !row.media && !row.summary) {
          path_of_row_show(C, row, on_arrow);
        }
        else if (row.layer) {
          layer_pick_keep(doc, row.layer);
          C.undo->push("Active Layer", doc);
        }
      }
      g_press = {};
    }
    else {
      /* The ruler scrubs; below it a click picks keys of a row and a drag boxes them (a Media row's
       * clips are picked and dragged by their own code). */
      g_press = {true, area.id, io.MousePos.y < p0.y + ruler_h, io.MousePos};
      /* A double-click in a row keys its channels on that frame (the playhead goes there). */
      int under_row = -1;
      if (!g_press.scrub && timeline_double_click_keys(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left), io.KeyAlt) &&
          key_under(io.MousePos, &under_row) < 0)
      {
        const int r = row_at(io.MousePos.y);
        if (r >= 0 && !rows[size_t(r)].media) {
          const ChannelRow &row = rows[size_t(r)];
          OpArgs args = row_key_args(row.layers, row.filter);
          args["frame"] = std::to_string(std::max(0, int(std::lround(x_frame(io.MousePos.x)))));
          operator_call(C, "anim.keys_insert", args);
          g_press = {};
        }
      }
      /* Alt click between two keys: picks that stretch (with the Motion Path tool its dots on the frame clicked, on a
       * key that key; else the key ending it), the frame going there. */
      if (g_press.active && !g_press.scrub && io.KeyAlt && !io.KeyCtrl) {
        int on_row = -1;
        const int on_key = key_under(io.MousePos, &on_row);
        if (on_row >= 0 && rows[size_t(on_row)].stretch_pickable()) {
          const ChannelRow &row = rows[size_t(on_row)];
          operator_call(C, "anim.timeline_stretch_pick", timeline_stretch_pick_args(
              row.layers, row.filter, on_key >= 0 ? on_key : std::max(0, int(std::lround(x_frame(io.MousePos.x)))),
              io.KeyShift));
          g_press = {};
        }
      }
      const int media_row = g_press.scrub || !g_press.active ? -1 : row_at(io.MousePos.y);
      if (media_row >= 0 && rows[media_row].media &&
          timeline_media_row_press(C, media_view, *rows[media_row].layers[0],
                                   row_top(size_t(media_row - rows[media_row].media_part)), row_h * 2.0f))
      {
        g_row_drag_area = area.id;
        g_press = {};
      }
      const int frames_row = g_press.scrub || !g_press.active ? -1 : row_at(io.MousePos.y);
      if (frames_row >= 0 && rows[size_t(frames_row)].frames &&
          timeline_frames_press(C, media_view, *rows[size_t(frames_row)].frames, key_r))
      {
        g_row_drag_area = area.id;
        g_press = {};
      }
      if (g_press.active && !g_press.scrub) {
        const int r = row_at(io.MousePos.y);
        int hit = -1;
        if (r >= 0) {
          const float ky = row_top(r) + row_h * 0.5f;
          for (const auto &[f, sum] : summaries[r]) {
            if (std::fabs(io.MousePos.x - frame_x(float(f))) <= key_r + 2.0f && std::fabs(io.MousePos.y - ky) <= key_r + 3.0f) {
              hit = f;
            }
          }
        }
        /* On a drawing's block: its key, at its start. */
        if (hit < 0 && r >= 0 && rows[size_t(r)].frames) {
          if (const int start = timeline_frames_block_at(C, media_view, *rows[size_t(r)].frames);
              start >= 0 && summaries[size_t(r)].contains(start))
          {
            hit = start;
          }
        }
        if (hit < 0 && r >= 0 && !rows[size_t(r)].media) {
          /* Between two selected keys: dragging slides them, the stretch between keeping its length. */
          const float mf = x_frame(io.MousePos.x);
          int before = -1, after = -1;
          for (const auto &[f, sum] : summaries[size_t(r)]) {
            if (float(f) < mf) {
              before = sum.selected == sum.keys && sum.keys > 0 ? f : -1;
            }
            else {
              after = sum.selected == sum.keys && sum.keys > 0 ? f : -1;
              break;
            }
          }
          if (before >= 0 && after >= 0) {
            g_key_transform = {true, area.id, 'G', io.MousePos.x, doc};
            g_key_transform.slide = true;
            C.wm->modal_running = true;
            C.wm->modal_keys.clear();
            g_press = {};
          }
        }
        else if (hit >= 0) {
          /* Click a key to pick it (Shift adds, Ctrl takes away, a double-click picks the row's every key); drag
           * it to move the selected keys. */
          const KeyFrameSummary sum = summaries[r][hit];
          bool reselect = false;
          const bool drag = timeline_key_click(C, rows[r].layers, rows[r].filter, hit, sum.keys, sum.selected,
                                               io.KeyCtrl, io.KeyShift, ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left),
                                               &reselect);
          g_key_press = {drag, area.id, io.MousePos.x, io.MousePos.y, r, hit, reselect};
          g_press = {};
        }
      }
    }
  }
  /* The Keyed Here list: each property keyed on that frame under the row, by owner, with its value;
   * choosing one jumps to the frame and selects its bone or points, or shows it in Properties
   * (Shift adds to the selection, Alt keeps the frame). */
  if (ui_menu_begin("##keyed_here")) {
    const std::vector<KeyedEntry> entries = keyed_entries(doc, g_keyed_here);
    const auto go = [&](uint64_t layer, const std::vector<std::string> &paths) {
      operator_call(C, "anim.keyed_go",
                    {{"layer", std::to_string(layer)},
                     {"paths", joined_paths(paths)},
                     {"frame", std::to_string(io.KeyAlt ? -1 : g_keyed_here.frame)},
                     {"extend", io.KeyShift ? "1" : "0"}});
    };
    const auto hover = [&](uint64_t layer, const std::vector<std::string> &paths) {
      if (ImGui::IsItemHovered()) {
        C.wm->keyed_hover = {layer, paths};
      }
    };
    std::vector<Layer *> these;
    for (const uint64_t id : g_keyed_here.layers) {
      if (Layer *l = keyed_layer(doc, id)) {
        these.push_back(l);
      }
    }
    for (const auto &[label, enabled] : keyed_menu_top(g_keyed_here.frame, entries.size())) {
      if (label == "Interpolation") {
        /* Interpolation for the selection; these keys join it first unless they're all in it. */
        if (ui_submenu_begin("Interpolation")) {
          interp_menu_items(C, [&]() {
            const KeyFrameSummary sum = layers_key_summary(these, g_keyed_here.filter)[g_keyed_here.frame];
            if (sum.selected < sum.keys) {
              OpArgs args = row_key_args(these, g_keyed_here.filter);
              args["frame_start"] = std::to_string(g_keyed_here.frame);
              operator_call(C, "anim.keys_select", args);
            }
          });
          ui_submenu_end();
        }
        continue;
      }
      /* What is keyed here, each property under its row by owner with its value: choosing one jumps to the frame
       * and selects its bone or points, or shows it in Properties (Shift adds, Alt keeps the frame). */
      if (!ui_submenu_begin(label.c_str(), enabled)) {
        continue;
      }
      size_t shown = 0;
      for (const KeyedEntry &e : entries) {
        if (++shown > 40) {
          ImGui::TextDisabled("...and %d more", int(entries.size() - 40));
          break;
        }
        if (!e.singles.empty()) {
          /* Many points: all of them at once, or one at a time. */
          const std::string group = e.label + " (" + std::to_string(e.singles.size()) + ")";
          if (ui_submenu_begin(group.c_str())) {
            const std::string all = "All " + std::to_string(e.singles.size());
            if (ui_menu_item(all.c_str())) {
              go(e.layer, e.paths);
            }
            hover(e.layer, e.paths);
            ImGui::Separator();
            for (const auto &[name, path] : e.singles) {
              const std::string value = keyed_value(*keyed_layer(doc, e.layer), path, g_keyed_here.frame);
              if (ui_menu_item(name.c_str(), value.c_str())) {
                go(e.layer, {path});
              }
              hover(e.layer, {path});
            }
            ui_submenu_end();
          }
          hover(e.layer, e.paths);
          continue;
        }
        if (ui_menu_item(e.label.c_str(), e.value.c_str())) {
          go(e.layer, e.paths);
        }
        hover(e.layer, e.paths);
      }
      ui_submenu_end();
    }
    /* A position key with a key either side: a control point instead (greyed, saying why, on one that can't be). */
    std::string why;
    const std::vector<MotionPathTarget> convertible =
        motion_path_key_to_control_targets(doc, these, g_keyed_here.filter, g_keyed_here.frame, &why);
    if (!convertible.empty() || !why.empty()) {
      ImGui::Separator();
      const auto convert = [&](const MotionPathTarget &t) {
        OpArgs args = {{"layer", std::to_string(t.layer)}, {"frame", std::to_string(g_keyed_here.frame)}};
        if (const Layer *l = layer_find(doc, t.layer)) {
          for (const Bone &b : l->bones) {
            if (b.id == t.bone) {
              args["bone"] = b.name;
              args["head"] = "1";
            }
          }
        }
        if (t.point) {
          args["point"] = std::to_string(t.point);
        }
        operator_call(C, "anim.motion_path_key_to_control", args);
      };
      const char *tip = "Turn the key into a control point, keeping the path";
      if (convertible.size() > 1) {
        if (ui_submenu_begin("Convert to Control Point")) {
          for (const MotionPathTarget &t : convertible) {
            if (ui_menu_item(motion_path_label(doc, t).c_str())) {
              convert(t);
            }
          }
          ui_submenu_end();
        }
      }
      else {
        if (ui_menu_item("Convert to Control Point", nullptr, false, !convertible.empty())) {
          convert(convertible.front());
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
          ImGui::SetTooltip("%s", convertible.empty() ? why.c_str() : tip);
        }
      }
    }
    /* Straighten, for the stretches between selected keys on any path and those picked: shown on a position key, or
     * while there are some. */
    int reached = 0;
    motion_path_straighten(doc, motion_path_targets_every(doc), motion_path_picks(C).stretches, false, false,
                           &reached);
    if (reached > 0 || !convertible.empty() || !why.empty()) {
      ImGui::Separator();
      motion_path_straighten_items(C, true);
    }
    ui_menu_end();
  }
  else if (hovered_still && !g_press.active && !ImGui::IsAnyMouseDown()) {
    /* Held still over a key: the same list, to look at. */
    int r = -1;
    if (const int hit = key_under(io.MousePos, &r); hit >= 0) {
      KeyedHere look;
      for (const Layer *l : rows[size_t(r)].layers) {
        look.layers.push_back(l->id);
      }
      look.filter = rows[size_t(r)].filter;
      look.frame = hit;
      const std::vector<KeyedEntry> entries = keyed_entries(doc, look);
      ImGui::BeginTooltip();
      ImGui::TextDisabled("Keyed on frame %d", hit);
      size_t shown = 0;
      for (const KeyedEntry &e : entries) {
        if (++shown > 15) {
          ImGui::TextDisabled("...and %d more", int(entries.size() - 15));
          break;
        }
        if (!e.singles.empty()) {
          ImGui::Text("%s (%d)", e.label.c_str(), int(e.singles.size()));
        }
        else {
          ImGui::Text("%s", e.label.c_str());
          ImGui::SameLine();
          ImGui::TextDisabled("%s", e.value.c_str());
        }
      }
      ImGui::TextDisabled("Ctrl-click (or right-click) to go to one");
      ImGui::EndTooltip();
    }
  }
  timeline_frames_drop(C, media_view, k0, p1);
  timeline_media_menu(C);
  timeline_frames_menu(C);
  timeline_space_menus(C);
  if (ui_menu_begin("##reference_channel")) {
    if (g_sync_reference && ui_menu_item("Reset Channel to Original")) {
      operator_call(C, "layer.reference_sync", {{"layer", std::to_string(g_sync_layer)}, {"path", g_sync_path}});
    }
    if (g_sync_reference && ui_menu_item("Reset Layer Animation to Original")) {
      operator_call(C, "layer.reference_sync", {{"layer", std::to_string(g_sync_layer)}});
    }
    /* Last, as in a field's menu. */
    if (g_sync_reference && ui_affected_available(doc, g_sync_layer, g_sync_path)) {
      ImGui::Separator();
    }
    ui_affected_menu(C, g_sync_layer, g_sync_path, -1);
    ui_menu_end();
  }
  /* A press in another timeline is that one's: its frames are not where this one's are. */
  const bool pressed_here = g_press.active && !press_elsewhere();
  if (pressed_here && g_press.scrub && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    document_frame_go(doc, std::max(0, int(std::lround(x_frame(io.MousePos.x)))));
    C.wm->playing = false;
  }
  const bool boxing = pressed_here && !g_press.scrub &&
                      std::fabs(io.MousePos.x - g_press.start.x) + std::fabs(io.MousePos.y - g_press.start.y) > 4.0f;
  if (pressed_here && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    if (!g_press.scrub) {
      if (boxing) {
        /* Keys of the rows the box covers, each row's own kind: Shift adds, Ctrl takes away, as
         * any box select. */
        const float lo_y = std::min(g_press.start.y, io.MousePos.y), hi_y = std::max(g_press.start.y, io.MousePos.y);
        std::vector<size_t> boxed;
        for (size_t r = 0; r < rows.size(); r++) {
          const float ky = row_top(r) + row_h * 0.5f;
          if (ky >= lo_y - key_r && ky <= hi_y + key_r) {
            boxed.push_back(r);
          }
        }
        if (!boxed.empty()) {
          const int first = int(std::ceil(x_frame(std::min(g_press.start.x, io.MousePos.x))));
          const int last = int(std::floor(x_frame(std::max(g_press.start.x, io.MousePos.x))));
          const auto last_step = [&]() { return C.undo ? C.undo->step_serial(C.undo->active()) : 0; };
          const uint64_t before = last_step();
          for (size_t i = 0; i < boxed.size(); i++) {
            /* One box, one step to undo: a row's joins the one an earlier row of it made. */
            if (last_step() != before) {
              undo_join_next();
            }
            const ChannelRow &row = rows[boxed[i]];
            OpArgs args = row_key_args(row.layers, row.filter);
            args["frame_start"] = std::to_string(first);
            args["frame_end"] = std::to_string(last);
            /* Rows after the first add to what the first picked. */
            args["extend"] = io.KeyShift || i > 0 ? "1" : "0";
            args["deselect"] = io.KeyCtrl ? "1" : "0";
            operator_call(C, "anim.keys_select", args);
          }
        }
        else if (!io.KeyShift) {
          operator_call(C, "anim.keys_deselect_all");
        }
      }
      else if (!io.KeyShift) {
        operator_call(C, "anim.keys_deselect_all");
      }
      summarize();
    }
    g_press = {};
  }
  dl->AddRectFilled(p0, p1, COL_REGION);
  /* Alternate Row Colours: every other row lighter, on past the last row to the bottom (as the Layers editor), the
   * rows' own fills (picked, Selected) over them. Under the action's tint, which takes them too. */
  const bool rows_striped = preferences().timeline_alternate_rows;
  const auto stripes_draw = [&](float x0, float x1, ImU32 col) {
    const int first = std::max(0, int(std::floor(area.channel_scroll / row_h)));
    for (int r = first; row_top(size_t(r)) < p1.y; r++) {
      if (r % 2 == 1) {
        dl->AddRectFilled(ImVec2(x0, std::max(row_top(size_t(r)), rows_top)),
                          ImVec2(x1, std::min(row_top(size_t(r)) + row_h, p1.y)), col);
      }
    }
  };
  if (rows_striped && !nothing_picked) {
    stripes_draw(k0.x, p1.x, ui_col(UiColor::TimelineRowAlt));
  }
  if (!doc.action.empty()) {
    /* A warm tint is a constant reminder that keys go into the action, not the mainline. */
    dl->AddRectFilled(p0, p1, COL_ACTION_TINT);
  }

  /* Darken everything outside the frame range. */
  const float x_start = frame_x(float(doc.frame_start));
  const float x_end = frame_x(float(doc.frame_end));
  if (x_start > k0.x) {
    dl->AddRectFilled(k0, ImVec2(std::min(x_start, p1.x), p1.y), COL_OUTSIDE_RANGE);
  }
  if (x_end < p1.x) {
    dl->AddRectFilled(ImVec2(std::max(x_end, k0.x), p0.y), p1, COL_OUTSIDE_RANGE);
  }
  /* And outside the Preview Range while it is on, over the frames that don't play. */
  if (doc.use_preview_range) {
    const float xp0 = frame_x(float(document_play_first(doc)));
    const float xp1 = frame_x(float(document_play_last(doc)));
    if (xp0 > k0.x) {
      dl->AddRectFilled(k0, ImVec2(std::min(xp0, p1.x), p1.y), COL_OUTSIDE_PREVIEW);
    }
    if (xp1 < p1.x) {
      dl->AddRectFilled(ImVec2(std::max(xp1, k0.x), p0.y), p1, COL_OUTSIDE_PREVIEW);
    }
  }
  if (g_preview_pick.dragging && g_preview_pick.area == area.id) {
    const float xa = std::min(g_preview_pick.x0, io.MousePos.x), xb = std::max(g_preview_pick.x0, io.MousePos.x);
    dl->AddRectFilled(ImVec2(std::max(xa, k0.x), p0.y), ImVec2(std::min(xb, p1.x), p1.y), COL_PREVIEW_DRAG);
  }

  /* Grid lines and ruler numbers. */
  dl->PushClipRect(k0, p1, true);
  const float step = ruler_step(span, keys_w, ImGui::GetFontSize() * 4.0f, doc.fps);
  for (float f = std::floor(area.view_start / step) * step; f <= area.view_end; f += step) {
    const float x = frame_x(f);
    if (step >= 2.0f) {
      const float xm = frame_x(f + step * 0.5f);
      dl->AddLine(ImVec2(xm, p0.y + ruler_h), ImVec2(xm, p1.y), COL_GRID_MINOR);
    }
    if (x < k0.x) {
      continue;
    }
    dl->AddLine(ImVec2(x, p0.y + ruler_h), ImVec2(x, p1.y), COL_GRID);
    const std::string label = std::to_string(int(f));
    const float tw = ImGui::CalcTextSize(label.c_str()).x;
    dl->AddText(ImVec2(x - tw * 0.5f, p0.y + (ruler_h - font_size) * 0.5f), COL_RULER_TEXT, label.c_str());
  }
  dl->PopClipRect();

  /* The playhead's line, under the keys so a key on the frame shown stays in sight (its frame box goes on the ruler
   * after them). */
  {
    const float x = frame_x(float(document_frame(doc)));
    dl->PushClipRect(k0, p1, true);
    dl->AddLine(ImVec2(x, p0.y + ruler_h * 0.5f), ImVec2(x, p1.y),
                doc.frame_current == 0            ? COL_RECORD :
                doc.frame_current == FRAME_POSE ? COL_POSE_FRAME :
                                                  COL_PLAYHEAD,
                2.0f);
    dl->PopClipRect();
  }

  /* The selected stretches (teal, the active one lighter): on the rows of the channels moving their dots. */
  const std::vector<std::vector<KeyFocusSpan>> teal_rows = focus_teal_rows(doc, rows, g_key_focus);
  /* The rows: hold bars between neighbouring keys where nothing changes, and a diamond per keyed
   * frame, orange when selected. */
  g_last_row = {row_top(rows.size()), scroll_bar_top};
  dl->PushClipRect(ImVec2(p0.x, rows_top), p1, true);
  for (size_t r = 0; r < rows.size(); r++) {
    const float top = row_top(r);
    if (top + row_h < rows_top || top > p1.y) {
      continue;
    }
    const float ky = top + row_h * 0.5f;
    if (rows[r].selected) {
      /* The Selected section: red rows, marking the selected bones' and points' keys. */
      dl->AddRectFilled(ImVec2(k0.x, top), ImVec2(p1.x, top + row_h), ui_col(UiColor::TimelineSelectedRowBack));
      if (!rows[r].media) {
        dl->AddLine(ImVec2(k0.x, ky), ImVec2(p1.x, ky), ui_col(UiColor::TimelineSelectedRowLine));
      }
    }
    if (!(rows[r].media && rows[r].media_part == 0)) {
      dl->AddLine(ImVec2(p0.x, top + row_h), ImVec2(p1.x, top + row_h), ui_col(UiColor::TimelineRowLine));
    }
    std::map<int, KeyFrameSummary> &sum_row = summaries[r];
    if (rows[r].media) {
      /* Two rows tall: drawn with its first row, or with the second when the first is scrolled off. */
      const bool first = rows[r].media_part == 0;
      if (first || row_top(r - 1) + row_h < rows_top) {
        const float bar_top = first ? top : top - row_h;
        C.wm->timeline_drop_areas.push_back({k0.x, std::max(bar_top, rows_top), p1.x, std::min(bar_top + row_h * 2.0f, p1.y),
                                             area.view_start, span / keys_w, rows[r].media});
        dl->PushClipRect(ImVec2(k0.x, rows_top), p1, true);
        timeline_media_row_draw(C, dl, media_view, *rows[r].layers[0], bar_top, row_h * 2.0f);
        dl->PopClipRect();
        if (hovered && !media_dragging && !g_press.active && io.MousePos.x >= k0.x) {
          timeline_media_row_hover(C, media_view, *rows[r].layers[0], bar_top, row_h * 2.0f);
        }
      }
      continue;
    }
    dl->PushClipRect(ImVec2(k0.x, rows_top), p1, true);
    for (const KeyFocusSpan &t : teal_rows[r]) {
      /* A selected stretch. */
      dl->AddRectFilled(ImVec2(frame_x(float(t.start)), top + 1.0f), ImVec2(frame_x(float(t.end)), top + row_h - 1.0f),
                        t.active ? KEY_FOCUS_FILL : KEY_FOCUS_FILL_OTHER);
    }
    const bool order_row = rows[r].filter.path == "draw_order" && rows[r].layers.size() == 1;
    if (order_row) {
      /* Draw Order: between keys, a bar naming the rule in effect (none while Normal). */
      const Layer &owner = *rows[r].layers[0];
      const std::vector<Key<float>> &keys = owner.draw_order_keys.keys;
      for (size_t i = 0; i < keys.size(); i++) {
        const DrawOrderRule rule = draw_order_rule(keys[i].value);
        if (rule.mode == DrawOrderMode::Normal) {
          continue;
        }
        const float xa = frame_x(float(keys[i].frame)) + key_r * 0.6f;
        const float xb = i + 1 < keys.size() ? frame_x(float(keys[i + 1].frame)) - key_r * 0.6f : p1.x;
        if (xb <= xa || xb < k0.x || xa > p1.x) {
          continue;
        }
        const bool front = rule.mode == DrawOrderMode::Front;
        const bool missing = layer_find(doc, rule.target) == nullptr;
        const ImU32 fill = missing ? ui_col(UiColor::TimelineBarMissing)
                           : front ? ui_col(UiColor::TimelineBarOrderFront)
                                   : ui_col(UiColor::TimelineBarOrderBack);
        const ImVec2 bmin(xa, ky - row_h * 0.32f), bmax(xb, ky + row_h * 0.32f);
        dl->AddRectFilled(bmin, bmax, fill, 3.0f);
        const std::string label = draw_order_label(doc, keys[i].value);
        dl->PushClipRect(bmin, bmax, true);
        const float text_x = std::max(xa, k0.x) + 5.0f;
        if (ImGui::CalcTextSize(label.c_str()).x <= bmax.x - text_x - 3.0f) {
          dl->AddText(ImVec2(text_x, ky - font_size * 0.5f), ui_col(UiColor::TimelineBarText), label.c_str());
        }
        else {
          /* Too short for the words: an arrow (up in front, down behind) and the layer's name. */
          const float s = font_size * 0.28f, d = front ? -1.0f : 1.0f, cx = text_x + s;
          dl->AddTriangleFilled(ImVec2(cx, ky + d * s), ImVec2(cx + s, ky - d * s * 0.6f), ImVec2(cx - s, ky - d * s * 0.6f),
                                ui_col(UiColor::TimelineBarText));
          const Layer *target = layer_find(doc, rule.target);
          dl->AddText(ImVec2(cx + s + 4.0f, ky - font_size * 0.5f), ui_col(UiColor::TimelineBarText),
                      target ? target->name.c_str() : "?");
        }
        dl->PopClipRect();
        if (hovered && io.MousePos.x >= bmin.x && io.MousePos.x < bmax.x && io.MousePos.y >= bmin.y &&
            io.MousePos.y < bmax.y && !g_press.active)
        {
          const int last = i + 1 < keys.size() ? keys[i + 1].frame - 1 : -1;
          ImGui::SetTooltip("%s %s, frame %d%s", owner.name.c_str(), label.c_str(), keys[i].frame,
                            last >= 0 ? (" to " + std::to_string(last)).c_str() : " on");
          C.wm->keyed_hover.boxes = {owner.id, rule.target};
        }
      }
    }
    if (rows[r].frames) {
      timeline_frames_draw(C, dl, media_view, *rows[r].frames, ky, row_h, key_r, hovered);
    }
    const bool switch_row = rows[r].filter.path == "switch" && rows[r].layers.size() == 1 && rows[r].layers[0]->is_switch();
    if (switch_row) {
      /* Switch: between keys, a bar naming the child shown, coloured by who decides there: a key made by
       * hand (teal), the rig (orange: a Rig key, or the stretch from frame 0 when action bone actions key it),
       * the default (grey); red for a child that is gone. */
      const Layer &sw = *rows[r].layers[0];
      const std::vector<Key<float>> &keys = sw.switch_keys.keys;
      const bool rigged = switch_keyed_by_actions(sw);
      /* A linked group's keys (on its lead) read as names, for the member being worked in: one lacking a
       * name says what it keeps showing. */
      const SwitchLink *link = switch_link_of(doc, sw);
      const Layer *viewer = &sw;
      if (link) {
        for (const Layer *l = document_active_layer(doc); l; l = layer_parent(doc, l->id)) {
          if (l->is_switch() && l->switch_link == link->id) {
            viewer = l;
            break;
          }
        }
      }
      const std::string fallback = switch_key_label(doc, *viewer, switch_default(sw));
      for (size_t i = 0; i < keys.size(); i++) {
        const float xa = frame_x(float(keys[i].frame)) + key_r * 0.6f;
        const float xb = i + 1 < keys.size() ? frame_x(float(keys[i + 1].frame)) - key_r * 0.6f : p1.x;
        if (xb <= xa || xb < k0.x || xa > p1.x) {
          continue;
        }
        const float v = keys[i].value;
        const bool rig = v < -0.5f || (keys[i].frame == 0 && rigged);
        const bool by_hand = keys[i].frame > 0 && v > -0.5f;
        const bool missing = !link && v > 0.5f && !switch_child(sw, v);
        const std::string held = link && switch_key_missing(doc, *viewer, v) ? switch_key_held(doc, *viewer, v, keys[i].frame) : "";
        const ImU32 fill = missing   ? ui_col(UiColor::TimelineBarMissing)
                           : rig     ? ui_col(UiColor::TimelineBarRig)
                           : by_hand ? ui_col(UiColor::TimelineBarByHand)
                                     : ui_col(UiColor::TimelineSwitchKey, 220);
        const std::string name = switch_key_label(doc, *viewer, v);
        std::string label = v < -0.5f ? "Rig, else " + fallback
                            : rig     ? "Rig, else " + name
                            : by_hand ? name
                                      : name + " (default)";
        if (!held.empty()) {
          label += " (not here: keeps " + held + ")";
        }
        const ImVec2 bmin(xa, ky - row_h * 0.32f), bmax(xb, ky + row_h * 0.32f);
        dl->AddRectFilled(bmin, bmax, fill, 3.0f);
        dl->PushClipRect(bmin, bmax, true);
        dl->AddText(ImVec2(std::max(xa, k0.x) + 5.0f, ky - font_size * 0.5f), ui_col(UiColor::TimelineBarText), label.c_str());
        dl->PopClipRect();
        if (hovered && io.MousePos.x >= bmin.x && io.MousePos.x < bmax.x && io.MousePos.y >= bmin.y &&
            io.MousePos.y < bmax.y && !g_press.active)
        {
          const int last = i + 1 < keys.size() ? keys[i + 1].frame - 1 : -1;
          const char *who = missing ? " (a child that is gone: the default shows)"
                            : rig   ? " (its action bones pick, else the default)"
                            : by_hand ? " (keyed by hand: wins over action bones)"
                                      : " (the default)";
          ImGui::SetTooltip("%s shows %s, frame %d%s%s\nDrag a key to retime",
                            viewer->name.c_str(), label.c_str(), keys[i].frame,
                            last >= 0 ? (" to " + std::to_string(last)).c_str() : " on", who);
        }
      }
    }
    /* An IK End's or IK Base's Pinned row: a bar between keys where pinned (orange, lighter where pinned to a bone;
     * violet for a base). */
    const std::string &row_path = rows[r].filter.path;
    const Bone *pin_bone = nullptr;
    const BoneConstraint *pin_c = nullptr;
    if (rows[r].layers.size() == 1 && rows[r].layers[0]->is_bone_layer() && row_path.rfind("bones[\"", 0) == 0 &&
        row_path.size() > 4 && row_path.compare(row_path.size() - 4, 4, ".pin") == 0)
    {
      const size_t end = bone_path_name_end(row_path, "\"].constraints[");
      if (end != std::string::npos) {
        pin_bone = bone_find_by_name(*rows[r].layers[0], row_path.substr(7, end - 7));
        const size_t ci = size_t(std::strtoull(row_path.c_str() + end + 15, nullptr, 10));
        if (pin_bone && ci < pin_bone->constraints.size() &&
            (pin_bone->constraints[ci].type == BoneConstraintType::IKEnd ||
             pin_bone->constraints[ci].type == BoneConstraintType::IKBase))
        {
          pin_c = &pin_bone->constraints[ci];
        }
      }
    }
    if (pin_c) {
      const Layer &rig = *rows[r].layers[0];
      const bool base = pin_c->type == BoneConstraintType::IKBase;
      std::vector<std::pair<int, float>> spans;
      for (const Key<float> &k : pin_c->pin_keys.keys) {
        spans.emplace_back(k.frame, k.value);
      }
      if (spans.empty()) {
        spans.emplace_back(0, pin_c->pin);
      }
      for (size_t i = 0; i < spans.size(); i++) {
        const float v = spans[i].second;
        const float xa = frame_x(float(spans[i].first)) + key_r * 0.6f;
        const float xb = i + 1 < spans.size() ? frame_x(float(spans[i + 1].first)) - key_r * 0.6f : p1.x;
        if (v == IK_PIN_NONE || xb <= xa || xb < k0.x || xa > p1.x) {
          continue;
        }
        const Bone *to = v > 0.0f ? bone_find(rig, uint64_t(v)) : nullptr;
        const ImU32 fill = base ? ui_col(UiColor::TimelineBarIkBase)
                           : to ? ui_col(UiColor::TimelineBarIkBone)
                                : ui_col(UiColor::TimelineBarIkScene);
        const std::string label = base ? "Pinned" : to ? "Pinned to " + to->name : "Pinned to the scene";
        const ImVec2 bmin(xa, ky - row_h * 0.32f), bmax(xb, ky + row_h * 0.32f);
        dl->AddRectFilled(bmin, bmax, fill, 3.0f);
        dl->PushClipRect(bmin, bmax, true);
        dl->AddText(ImVec2(std::max(xa, k0.x) + 5.0f, ky - font_size * 0.5f), ui_col(UiColor::TextDark), label.c_str());
        dl->PopClipRect();
        if (hovered && io.MousePos.x >= bmin.x && io.MousePos.x < bmax.x && io.MousePos.y >= bmin.y &&
            io.MousePos.y < bmax.y && !g_press.active)
        {
          const int last = i + 1 < spans.size() ? spans[i + 1].first - 1 : -1;
          ImGui::SetTooltip("%s %s: %s, frame %d%s", pin_bone->name.c_str(), base ? "IK Base" : "IK End", label.c_str(),
                            spans[i].first, last >= 0 ? (" to " + std::to_string(last)).c_str() : " on");
        }
      }
    }
    for (const auto &[a, b] : order_row || switch_row || rows[r].frames || pin_c ? std::vector<std::pair<int, int>>() : hold_spans(r)) {
      const float xa = frame_x(float(a)), xb = frame_x(float(b));
      if (xb < k0.x || xa > p1.x) {
        continue;
      }
      const bool selected = sum_row[a].selected > 0 && sum_row[b].selected > 0;
      dl->AddRectFilled(ImVec2(xa, ky - key_r * 0.45f), ImVec2(xb, ky + key_r * 0.45f),
                        selected ? ui_col(UiColor::TimelineHoldSelected) : ui_col(UiColor::TimelineHold));
    }
    const float kr = rows[r].depth == 0 ? key_r : key_r * 0.85f;
    /* Bent stretches: a wave between their keys, under them. Where a row's waves overlap (a Summary gathering
     * several rows' stretches from the same key) each part is drawn once, or the copies' soft edges stack into a
     * heavier line: each wave keeps its own phase, cut where another was drawn. */
    if (r < kept.bents.size()) {
      const float gap = key_picture_size(kr) * 0.42f + 1.5f;
      std::vector<std::array<float, 3>> spans;
      std::vector<BentWaveLook> looks;
      for (const BentStretch &b : kept.bents[r]) {
        const BentWaveLook look = bent_wave_look(b, teal_rows[r]);
        looks.push_back(look);
        spans.push_back({std::max(frame_x(float(b.from)) + gap, frame_x(float(b.start))), frame_x(float(b.to)) - gap,
                         look == BentWaveLook::Stretch ? 2.0f : look == BentWaveLook::Keys ? 1.0f : 0.0f});
      }
      const std::vector<WavePiece> pieces = timeline_wave_pieces(spans);
      for (const WavePiece &piece : pieces) {
        if (piece.x1 < k0.x || piece.x0 > p1.x) {
          continue;
        }
        const BentStretch &b = kept.bents[r][size_t(piece.index)];
        const std::array<float, 3> &s = spans[size_t(piece.index)];
        const bool in_range = b.to > doc.frame_start && b.from < doc.frame_end;
        const bool whole = piece.x0 <= s[0] && piece.x1 >= s[1];
        if (!whole) {
          dl->PushClipRect(ImVec2(piece.x0, top), ImVec2(piece.x1, top + row_h), true);
        }
        bent_wave_draw(dl, s[0], s[1], ky, kr, looks[size_t(piece.index)], in_range ? 1.0f : 0.4f,
                       std::max(k0.x, piece.x0), std::min(p1.x, piece.x1));
        if (!whole) {
          dl->PopClipRect();
        }
      }
    }
    for (const auto &[f, sum] : sum_row) {
      const float kx = frame_x(float(f));
      if (kx < k0.x - kr || kx > p1.x + kr) {
        continue;
      }
      key_summary_draw(dl, ImVec2(kx, ky), kr, sum, f >= doc.frame_start && f <= doc.frame_end,
                       (f == 0 && sum.posed > 0) || key_hollow(rows[r], f));
    }
    /* Moving keys: how many frames to the keys either side of the selected ones (animBot's). */
    if (g_key_transform.active && g_key_transform.kind != 'D' && preferences().timeline_move_gaps) {
      int prev = -1;
      bool prev_selected = false;
      for (const auto &[f, sum] : sum_row) {
        const bool sel = sum.selected > 0;
        if (prev >= 0 && (sel || prev_selected)) {
          const std::string gap = std::to_string(f - prev);
          const float mx = (frame_x(float(prev)) + frame_x(float(f))) * 0.5f;
          const ImVec2 gap_size = ImGui::CalcTextSize(gap.c_str());
          if (frame_x(float(f)) - frame_x(float(prev)) > gap_size.x + kr * 2.0f) {
            dl->AddText(ImVec2(mx - gap_size.x * 0.5f, ky - row_h * 0.5f - gap_size.y * 0.15f), COL_KEY_SELECTED, gap.c_str());
          }
        }
        prev = f;
        prev_selected = sel;
      }
    }
    dl->PopClipRect();
  }
  dl->PopClipRect();

  /* Time Together: the rows whose channels the selected keys carry along, marked with a chain. */
  std::vector<bool> linked_row(rows.size(), false);
  if (doc.time_together) {
    OANIM_PROFILE("timeline_together");
    const std::set<const void *> linked = time_together_linked(doc, timeline_layers(C));
    for (size_t r = 0; r < rows.size() && !linked.empty(); r++) {
      linked_row[r] = layers_channel_among(rows[r].layers, rows[r].filter, linked);
    }
  }

  /* The names column. */
  dl->AddRectFilled(p0, ImVec2(k0.x, p1.y), ui_col(UiColor::TimelineChannels));
  dl->AddLine(ImVec2(k0.x, p0.y), ImVec2(k0.x, p1.y), ui_col(UiColor::TimelineChannelsEdge));
  if (rows_striped && !nothing_picked) {
    stripes_draw(p0.x, k0.x, ui_col(UiColor::TimelineChannelsAlt));
  }
  dl->PushClipRect(ImVec2(p0.x, rows_top), ImVec2(k0.x - 4.0f, p1.y), true);
  /* Rows whose name didn't fit (shown whole on hover). */
  std::vector<bool> cut(rows.size(), false);
  for (size_t r = 0; r < rows.size(); r++) {
    const float top = row_top(r);
    if (top + row_h < rows_top || top > p1.y) {
      continue;
    }
    const ChannelRow &row = rows[r];
    const float ky = top + row_h * 0.5f;
    const bool is_active = row.layer != 0 && row.layer == doc.active_layer;
    if (is_active) {
      dl->AddRectFilled(ImVec2(p0.x, top), ImVec2(k0.x, top + row_h), ui_col(UiColor::AccentListsFill));
    }
    else if (row.summary) {
      /* Summary: a band set apart from the rows it sums up. */
      dl->AddRectFilled(ImVec2(p0.x, top), ImVec2(k0.x, top + row_h), ui_col(UiColor::TimelineRowBack));
    }
    else if (row.selected) {
      dl->AddRectFilled(ImVec2(p0.x, top), ImVec2(k0.x, top + row_h), ui_col(UiColor::TimelineSelectedRowChannel));
    }
    /* (Pale words on the row's tint, or the Accent Color, don't show on a high contrast theme's.) */
    const ImU32 col = row.dim           ? ui_col(UiColor::TextHidden)
                      : row.changed     ? ui_col(UiColor::TimelineChannelChanged)
                      : row.depth == 0 ? (row.selected ? ui_contrast_or(is_active ? UiColor::AccentListsOn : UiColor::Text,
                                                                        ui_col(UiColor::TimelineSelectedRowText))
                                          : ui_col(is_active ? UiColor::AccentListsOn : UiColor::Text))
                      : is_active      ? ui_contrast_or(UiColor::AccentListsOn, ui_col(UiColor::TextPicked))
                                       : ui_col(UiColor::TimelineQuiet);
    float x = p0.x + 6.0f + float(row.depth) * font_size;
    if (row.chain != ChannelRow::Chain::None) {
      /* Keyed as one: a chain where the arrow would be (it never opens); clicking it turns that off. */
      const ImVec2 c(x + font_size * 0.3f, ky);
      chain_draw(dl, c, font_size * 0.44f, col);
      if (io.MousePos.x >= x && io.MousePos.x < x + font_size && io.MousePos.y >= top && io.MousePos.y < top + row_h) {
        ImGui::SetTooltip("Key Whole Drawing: all points keyed as one (Alt click picks its stretch)");
      }
    }
    else if (!row.fold.empty()) {
      /* The fold arrow: pointing down when open, right when folded. */
      ui_icon_centered(dl, row.open ? "arrow_down" : "arrow_right", ImVec2(x + font_size * 0.4f, ky),
                       std::round(font_size * 0.9f), col);
    }
    x += font_size;
    /* The name, cut short with "..." where it would run into the pin or the keys. */
    const float text_right = k0.x - 6.0f - (row.pin_path.empty() ? 0.0f : row_h) - (linked_row[r] ? row_h : 0.0f);
    if (linked_row[r]) {
      chain_draw(dl, ImVec2(text_right + row_h * 0.5f, top + row_h * 0.5f), row_h * 0.3f, COL_KEY_SELECTED);
      if (io.MousePos.x >= text_right && io.MousePos.x < text_right + row_h && io.MousePos.y >= top &&
          io.MousePos.y < top + row_h)
      {
        ImGui::SetTooltip("Time Together: moves and retimes with the selected keys");
      }
    }
    const std::string &shown_name = row.name;
    cut[r] = ImGui::CalcTextSize(shown_name.c_str()).x > text_right - x;
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::RenderTextEllipsis(dl, ImVec2(x, top + (row_h - font_size) * 0.5f), ImVec2(text_right, top + row_h),
                              text_right, shown_name.c_str(), nullptr, nullptr);
    ImGui::PopStyleColor();
    if (!row.pin_path.empty()) {
      /* Its pin, red: click to unpin. */
      const ImVec2 at(k0.x - 4.0f - row_h, top);
      const bool over = io.MousePos.x >= at.x && io.MousePos.x < k0.x && io.MousePos.y >= top && io.MousePos.y < top + row_h;
      ui_pin_draw(dl, at, row_h, over ? ui_col(UiColor::TimelinePinHover) : ui_col(UiColor::TimelinePin));
    }
  }
  dl->PopClipRect();
  if (hovered && over_names && io.MousePos.y >= rows_top) {
    const int r = row_at(io.MousePos.y);
    if (r >= 0 && !rows[r].pin_path.empty() && io.MousePos.x >= k0.x - 4.0f - row_h &&
        ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
    {
      ImGui::SetTooltip("Unpin from the Timeline");
    }
    else if (r >= 0 && rows[r].layer && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s\nClick to make it the active layer; the arrow folds it", rows[r].name.c_str());
    }
    else if (r >= 0 && cut[r] && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s", rows[r].name.c_str());
    }
  }

  if (boxing) {
    select_box_draw(dl, g_press.start, io.MousePos, select_box_kind_now());
  }
  if (!transform_info.empty()) {
    dl->AddText(ImVec2(k0.x + 8.0f, p0.y + ruler_h + 4.0f), ui_col(UiColor::TimelineTransformInfo), transform_info.c_str());
  }

  /* A file dragged in from Explorer: where it would land, live. On a Media layer's clips row it joins
   * that layer; anywhere else it makes a new Media layer (shown under the ruler). */
  if (const FileDrag &drag = file_drag();
      drag.active && drag.x >= k0.x && drag.x < p1.x && drag.y >= p0.y && drag.y < p1.y)
  {
    const int r = row_at(drag.y);
    if (r >= 0 && rows[r].media) {
      timeline_media_drop_preview(C, dl, media_view, rows[r].layers[0], row_top(size_t(r - rows[r].media_part)),
                                  row_h * 2.0f);
    }
    else {
      /* At the mouse's height, kept below the ruler. */
      const float band = row_h * 2.0f;
      timeline_media_drop_preview(C, dl, media_view, nullptr,
                                  std::clamp(drag.y - band * 0.5f, rows_top, std::max(rows_top, p1.y - band)), band);
    }
  }

  /* The frames onion skins show, tinted faintly in their side's colour. */
  if (doc.onion_skin && !C.wm->playing) {
    const float half = std::max(2.0f, (frame_x(1.0f) - frame_x(0.0f)) * 0.5f);
    dl->PushClipRect(ImVec2(k0.x, p0.y + ruler_h), p1, true);
    for (const OnionGhost &g : onion_ghosts(doc, onion_layers(doc, editable_layers(C)))) {
      const Color &c = g.after ? doc.onion_color_after : doc.onion_color_before;
      const float fx = frame_x(float(g.frame));
      dl->AddRectFilled(ImVec2(fx - half, p0.y + ruler_h), ImVec2(fx + half, p1.y),
                        ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, 0.22f * onion_ghost_alpha(doc, g))));
    }
    dl->PopClipRect();
  }

  /* The frames Alt Space plays, shaded under the keys with edges at both ends while it plays. (Motion paths' own range
   * isn't shaded: the band was in the way.) */
  if (C.wm->playing && C.wm->play_range_last > 0) {
    const int first = C.wm->play_range_first, last = C.wm->play_range_last;
    if (last > first) {
      const float half = (frame_x(1.0f) - frame_x(0.0f)) * 0.5f;
      const float x0 = frame_x(float(first)) - half, x1 = frame_x(float(last)) + half;
      dl->PushClipRect(ImVec2(k0.x, p0.y), p1, true);
      dl->AddRectFilled(ImVec2(x0, p0.y + ruler_h), ImVec2(x1, p1.y), ui_col(UiColor::TimelineRangeBand));
      dl->AddRectFilled(ImVec2(x0, p0.y + ruler_h - 3.0f), ImVec2(x1, p0.y + ruler_h), ui_col(UiColor::TimelineRangeEdge));
      dl->PopClipRect();
    }
  }

  /* Playhead: a blue line with the frame number in a box on the ruler; red on the setup frame (0), orange posing there.
   * The timeline is edged as the viewport is: red where edits change the setup, orange where they change the pose on
   * frame 0. */
  const bool posing = doc.frame_current == FRAME_POSE;
  const ImU32 playhead = doc.frame_current == 0 ? COL_RECORD : posing ? COL_POSE_FRAME : COL_PLAYHEAD;
  if (posing || document_edits_setup(doc)) {
    dl->AddRect(p0 + ImVec2(1, 1), p1 - ImVec2(1, 1), posing ? COL_POSE_FRAME : COL_RECORD, 0.0f, 0, 2.0f);
  }
  const float x = frame_x(float(document_frame(doc)));
  if (x >= k0.x - 40.0f && x <= p1.x + 40.0f) {
    dl->PushClipRect(k0, p1, true);
    const std::string label = std::to_string(document_frame(doc));
    /* Sized from a button, not the ruler (taller for the buttons over the names), centred on the ruler's numbers. */
    const float frame_h = ImGui::GetFrameHeight();
    const float box_h = frame_h - 2.0f, box_y = p0.y + std::round((ruler_h - box_h) * 0.5f);
    const float box_w = std::max(ImGui::CalcTextSize(label.c_str()).x + font_size * 0.8f, frame_h + 2.0f);
    const ImVec2 box_min(x - box_w * 0.5f, box_y);
    const ImVec2 box_max(x + box_w * 0.5f, box_y + box_h);
    dl->AddRectFilled(box_min, box_max, playhead, ImGui::GetStyle().FrameRounding);
    const float tw = ImGui::CalcTextSize(label.c_str()).x;
    dl->AddText(ImVec2(x - tw * 0.5f, p0.y + (ruler_h - font_size) * 0.5f), ui_col(UiColor::TimelinePlayheadText), label.c_str());
    dl->PopClipRect();
  }

  if (strip_h > 0.0f) {
    OANIM_PROFILE("timeline_path_strip");
    timeline_path_strip(C, area.id, ImVec2(p0.x, p1.y), ImVec2(p1.x, p1.y + strip_h), k0.x, area.view_start,
                        area.view_end - area.view_start, row_h, ImGui::IsWindowHovered());
  }

  /* The scroll bar under the keys: the view among the frames there are (the range and the view, a margin round
   * them); drag it to pan, its ends to zoom that side. */
  {
    static int part_held = -1, held_area = 0;
    int scroll_part = held_area == area.id ? part_held : -1;
    const float bar_h = scroll_bar_height();
    const float y0 = scroll_bar_top, y1 = scroll_bar_top + bar_h;
    const float margin = std::max(10.0f, float(doc.frame_end - doc.frame_start) * 0.1f);
    const float lo = std::min(area.view_start, float(doc.frame_start) - margin);
    const float hi = std::max(area.view_end, float(doc.frame_end) + margin);
    const float track_x0 = k0.x + 4.0f, track_x1 = p1.x - 4.0f;
    const float track_w = std::max(track_x1 - track_x0, 1.0f);
    const auto bar_x = [&](float f) { return track_x0 + (f - lo) / std::max(hi - lo, 1.0f) * track_w; };
    const float bx0 = bar_x(area.view_start), bx1 = std::max(bar_x(area.view_end), bx0 + 12.0f);
    const ImVec2 back = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(track_x0, y0));
    ImGui::InvisibleButton("##timeline_scroll", ImVec2(track_w, y1 - y0));
    const bool over = ImGui::IsItemHovered() || scroll_part >= 0;
    dl->AddRectFilled(ImVec2(track_x0, y0), ImVec2(track_x1, y1), ui_col(UiColor::ScrollTrackDark, over ? 200 : 120), bar_h * 0.5f);
    dl->AddRectFilled(ImVec2(bx0, y0), ImVec2(bx1, y1), over ? ui_col(UiColor::TimelineScrollThumbHover) : ui_col(UiColor::ScrollThumb, 200),
                      bar_h * 0.5f);
    const float grip = std::min(8.0f, (bx1 - bx0) * 0.3f);
    if (over) {
      dl->AddRectFilled(ImVec2(bx0, y0), ImVec2(bx0 + grip, y1), ui_col(UiColor::TimelineZoomGrip), bar_h * 0.5f);
      dl->AddRectFilled(ImVec2(bx1 - grip, y0), ImVec2(bx1, y1), ui_col(UiColor::TimelineZoomGrip), bar_h * 0.5f);
    }
    if (ImGui::IsItemActivated()) {
      const float mx = io.MousePos.x;
      scroll_part = mx < bx0 || mx > bx1 ? 3 : mx < bx0 + grip ? 1 : mx > bx1 - grip ? 2 : 0;
      if (scroll_part == 3) {
        /* Off the bar: the view jumps to centre there. */
        const float f = lo + (mx - track_x0) / track_w * (hi - lo);
        const float half = (area.view_end - area.view_start) * 0.5f;
        area.view_start = f - half;
        area.view_end = f + half;
        scroll_part = 0;
      }
      held_area = area.id;
    }
    if (scroll_part >= 0) {
      if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const float frames = io.MouseDelta.x / track_w * (hi - lo);
        const auto [s, e] = timeline_scrollbar_drag(area.view_start, area.view_end, scroll_part, frames);
        area.view_start = s;
        area.view_end = e;
      }
      else {
        scroll_part = -1;
      }
      g_press = {};
    }
    if (held_area == area.id) {
      part_held = scroll_part;
    }
    ImGui::SetCursorScreenPos(back);
  }
  /* Over the names, beside the ruler: Only Selected and Lock (Only Show Selected; a lock). */
  {
    const ImVec2 back = ImGui::GetCursorScreenPos();
    const float bh = ImGui::GetFrameHeight();
    ImGui::SetCursorScreenPos(ImVec2(p0.x + 6.0f, p0.y + std::max(0.0f, ruler_h - bh - 4.0f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGui::BeginDisabled(doc.timeline_lock);
    if (panel_toggle("##only_selected", Icon::Pointer, doc.timeline_only_selected,
                     "Only Selected\nRows only for the picked layers and bones"))
    {
      doc.timeline_only_selected = !doc.timeline_only_selected;
      C.undo->mark_changed();
    }
    ImGui::EndDisabled();
    /* A pixel apart, a line of the header between them, as the header's joined buttons. */
    ImGui::SameLine(0.0f, 1.0f);
    if (panel_toggle("##timeline_lock", Icon::Lock, doc.timeline_lock,
                     "Lock\nKeep the layers shown now, whatever is picked after",
                     ImDrawFlags_RoundCornersNone))
    {
      operator_call(C, "anim.timeline_lock");
    }
    ImGui::SameLine(0.0f, 1.0f);
    const bool filtered = doc.timeline_show != TIMELINE_SHOW_ANIMATED || doc.timeline_kinds != TIMELINE_KIND_ALL;
    /* Their dropdown, lit while a filter is on. */
    if (panel_arrow("##timeline_filters", "##timeline_filters_menu",
                    "Filters\nWhich channels and kinds get rows",
                    bh * 0.75f, filtered))
    {
      ui_dropdown_open("##timeline_filters_menu");
    }
    ImGui::PopStyleVar();
    /* The search fills the rest of the names column's top. */
    ImGui::SameLine(0.0f, 6.0f);
    const float search_w = k0.x - 6.0f - ImGui::GetCursorScreenPos().x;
    if (search_w > font_size * 2.0f) {
      /* The search box Properties has: dark, a magnifying glass before the text. */
      std::string text = doc.timeline_search;
      if (ui_search_field("##timeline_search", &text, search_w)) {
        operator_call(C, "anim.timeline_filter", {{"search", text}});
      }
    }
    if (ImGui::BeginPopup("##timeline_filters_menu")) {
      const char *show_names[] = {"Animated", "Changed", "All"};
      const char *show_ids[] = {"ANIMATED", "CHANGED", "ALL"};
      const char *show_tips[] = {"Rows for the channels with keys", "Rows for the channels whose keys don't all hold one value",
                                 "Rows for every channel, keys or not"};
      for (int i = 0; i < 3; i++) {
        if (ImGui::RadioButton(show_names[i], doc.timeline_show == i)) {
          operator_call(C, "anim.timeline_filter", {{"show", show_ids[i]}});
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("%s", show_tips[i]);
        }
      }
      ImGui::Separator();
      static const std::tuple<const char *, uint32_t, const char *> KINDS[] = {
          {"Transform", TIMELINE_KIND_TRANSFORM, "TRANSFORM"}, {"Bones", TIMELINE_KIND_BONES, "BONES"},
          {"Points", TIMELINE_KIND_POINTS, "POINTS"},          {"Opacity", TIMELINE_KIND_OPACITY, "OPACITY"},
          {"Switch", TIMELINE_KIND_SWITCH, "SWITCH"},          {"Media", TIMELINE_KIND_MEDIA, "MEDIA"},
          {"Other", TIMELINE_KIND_OTHER, "OTHER"}};
      for (const auto &[label, bit, id] : KINDS) {
        bool on = (doc.timeline_kinds & bit) != 0;
        if (ImGui::Checkbox(label, &on)) {
          std::string list;
          for (const auto &[l2, b2, id2] : KINDS) {
            if (b2 == bit ? on : (doc.timeline_kinds & b2) != 0) {
              list += (list.empty() ? "" : ",") + std::string(id2);
            }
          }
          operator_call(C, "anim.timeline_filter", {{"kinds", list}});
        }
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Show Everything")) {
        operator_call(C, "anim.timeline_filter", {{"clear", "1"}});
      }
      ImGui::EndPopup();
    }
    /* What the filters take away, in red under the rows: clicked, they all go back. */
    if (rows_hidden > 0) {
      const float top = std::max(row_top(rows.size()), rows_top);
      if (top + row_h <= p1.y) {
        const std::string label = std::to_string(rows_hidden) + " hidden";
        ImGui::SetCursorScreenPos(ImVec2(p0.x + 6.0f, top));
        if (ImGui::InvisibleButton("##timeline_hidden", ImVec2(names_w - 12.0f, row_h))) {
          operator_call(C, "anim.timeline_filter", {{"clear", "1"}});
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("Rows the filters and the search take away: click to show everything");
        }
        ImGui::GetWindowDrawList()->AddText(ImVec2(p0.x + 6.0f + font_size, top + (row_h - font_size) * 0.5f),
                                            ui_col(UiColor::TimelineFilteredText), label.c_str());
      }
    }
    if (nothing_picked) {
      const float top = std::max(row_top(rows.size()), rows_top) + row_h * 0.25f;
      if (top + row_h <= p1.y) {
        ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), font_size, ImVec2(p0.x + 6.0f + font_size * 0.5f, top),
                                            ui_col(UiColor::TextMissing),
                                            "Nothing selected: pick a layer, bones or points", nullptr,
                                            names_w - 12.0f - font_size * 0.5f);
      }
    }
    /* Back under the keys, where nothing else is placed: ImGui wants an item after the cursor moves there. */
    ImGui::SetCursorScreenPos(back);
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
  }

  /* Adjust Last Operation, over the keys' bottom-left corner (as in the viewport). */
  ui_action_panel_draw(C, "Timeline", "Timeline/Adjust Last Operation", ImVec2(k0.x, p0.y), p1 - ImVec2(k0.x, p0.y),
                       4.0f);
}

void timeline_draw(Area &area, Context &C)
{
  OANIM_PROFILE("timeline_draw");
  {
    OANIM_PROFILE("timeline_header");
    timeline_header(area, C);
  }
  OANIM_PROFILE("timeline_body");
  timeline_body(area, C);
}

}  // namespace oanim
