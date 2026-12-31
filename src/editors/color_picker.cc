#define IMGUI_DEFINE_MATH_OPERATORS
#include "core/app_files.hh"
#include "editors/color_picker.hh"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>

#include <nlohmann/json.hpp>

#include "imgui.h"
#include "imgui_internal.h"
#include "misc/cpp/imgui_stdlib.h"

#include "data/color_pick.hh"
#include "editors/ui.hh"
#include "ops/undo.hh"
#include "ops/user_settings.hh"
#include "ui/color_rules.hh"
#include "ui/icons.hh"
#include "ui/theme.hh"
#include "ui/ui_colors.hh"

namespace oanim {

/* Sizes at the interface's normal scale (ui_space). */
static constexpr float PICKER_WIDTH = 224.0f, PICKER_PAD = 8.0f;
static constexpr float TAB_HEIGHT = 26.0f, TRACK_HEIGHT = 13.0f, RECENT_HEIGHT = 17.0f;
static constexpr float LABEL_WIDTH = 31.0f, NUMBER_WIDTH = 42.0f, HEX_WIDTH = 82.0f, HUE_WIDTH = 16.0f;
static constexpr float GAP = 6.0f, ROW_GAP = 2.0f, GROUP_GAP = 8.0f, SECTION_GAP = 10.0f;
/* The square as tall as the six sliders beside its page, so those two pages are one height. */
static constexpr float SQUARE_HEIGHT = 6.0f * UI_FRAME_HEIGHT + 4.0f * ROW_GAP + GROUP_GAP - (SECTION_GAP - GROUP_GAP);
/* A track's mark, kept inside its ends. */
static constexpr float MARK_HALF = 3.0f;
/* What a letter's colour is kept to, against the button it is on. */
static constexpr float LETTER_CONTRAST = 3.0f;

enum class Page { Square, HsvRgb, Lab };
struct PageInfo {
  Page page;
  const char *name, *tooltip;
};
static constexpr PageInfo PAGES[] = {{Page::Square, "Square", "Colour Square"},
                                     {Page::HsvRgb, "HSVRGB", "HSV and RGB Sliders"},
                                     {Page::Lab, "Lab", "Lab Sliders"}};

struct ChannelInfo {
  PickChannel channel;
  const char *name, *letter, *format;
  float speed;
};
static constexpr ChannelInfo HSV_ROWS[] = {{PickChannel::Hue, "Hue", "H", "%.0f\xC2\xB0", 1.0f},
                                           {PickChannel::Saturation, "Saturation", "S", "%.0f%%", 0.5f},
                                           {PickChannel::Value, "Value", "V", "%.0f%%", 0.5f}};
static constexpr ChannelInfo RGB_ROWS[] = {{PickChannel::Red, "Red", "R", "%.0f", 1.0f},
                                           {PickChannel::Green, "Green", "G", "%.0f", 1.0f},
                                           {PickChannel::Blue, "Blue", "B", "%.0f", 1.0f}};
static constexpr ChannelInfo LAB_ROWS[] = {{PickChannel::Lightness, "Lightness", "L", "%.0f", 0.5f},
                                           {PickChannel::LabA, "Green to Red", "a", "%.0f", 1.0f},
                                           {PickChannel::LabB, "Blue to Yellow", "b", "%.0f", 1.0f}};
static constexpr ChannelInfo ALPHA_ROW = {PickChannel::Alpha, "Alpha", "Alpha", "%.0f%%", 0.5f};

namespace {

/* The picker open now (one at a time). */
struct OpenPicker {
  ImGuiID id = 0;
  bool alpha = true;
  ColorPick now, was;
  /* The colour it opened with as its owner has it, put back to the last bit; and what the owner gave last frame. */
  float was_rgba[4] = {0, 0, 0, 1}, given[4] = {0, 0, 0, 1};
  bool changed = false;
  /* The undo steps made when it opened, and whether its colour, as it is now, has its step already. */
  int steps = 0;
  bool stepped = false;
  /* It begins again from the colour given next, whatever that is (another frame's); and what was changed before it did has
   * no step yet: it gets one as the picker closes, whatever else is done. */
  bool again = false, owed = false;
  /* Something other than the Alpha row changed it since it opened. */
  bool color_changed = false;
  int frame = 0;
  ImVec2 place;
  /* A drag across a track or the square: where it has gone, past the ends too, and where the mouse was. */
  ImVec2 drag, mouse;
  /* What the mouse or typing holds as the frame begins, and whether that is a field (a number, the hex). */
  ImGuiID held = 0;
  bool field_held = false;
  /* The hex being typed. */
  std::string hex;
};
OpenPicker g_open;
/* One went with its swatch (another workspace, its editor closed), its colour changed: nobody is left to make the step. */
bool g_step_owed = false;

/* What is kept in the settings: read when first wanted, which only a window's picker does. */
struct Kept {
  bool read = false;
  Page page = Page::Square;
  std::vector<std::string> recent;
};
Kept g_kept;
std::map<std::string, ImVec4> g_places;

std::filesystem::path kept_path()
{
  const std::string dir = settings_dir();
  return std::filesystem::path(std::u8string(dir.begin(), dir.end())) / "color-picker.json";
}

/* `again`: another window of the app may have added to it since. */
void kept_read(bool again = false)
{
  if (g_kept.read && !again) {
    return;
  }
  const bool first = !g_kept.read;
  g_kept.read = true;
  std::ifstream in(kept_path());
  const nlohmann::json j = in ? nlohmann::json::parse(in, nullptr, false) : nlohmann::json();
  if (!j.is_object()) {
    return;
  }
  if (const auto recent = j.find("recent"); recent != j.end() && recent->is_array()) {
    g_kept.recent.clear();
    for (const auto &hex : *recent) {
      ColorPick c;
      if (hex.is_string() && g_kept.recent.size() < RECENT_COLORS && c.hex_set(hex.get<std::string>())) {
        g_kept.recent.push_back(c.hex());
      }
    }
  }
  if (const auto page = j.find("page"); first && page != j.end() && page->is_string()) {
    for (const PageInfo &p : PAGES) {
      if (page->get<std::string>() == p.name) {
        g_kept.page = p.page;
      }
    }
  }
}

void kept_write()
{
  file_replace(kept_path(),
               nlohmann::json{{"page", PAGES[size_t(g_kept.page)].name}, {"recent", g_kept.recent}}.dump(2) + "\n");
}

void recent_add(const std::string &hex)
{
  kept_read(true);
  recent_colors_add(g_kept.recent, hex);
  kept_write();
}

/* --- Drawing ----------------------------------------------------------------------------------- */

ImU32 col_of(const std::array<double, 3> &rgb, double alpha = 1.0)
{
  return ImGui::ColorConvertFloat4ToU32(ImVec4(float(rgb[0]), float(rgb[1]), float(rgb[2]), float(alpha)));
}

ImU32 col_of(RuleColor c)
{
  return IM_COL32((c.rgb >> 16) & 0xff, (c.rgb >> 8) & 0xff, c.rgb & 0xff, c.alpha);
}

/* One of the theme's colours, opaque. */
uint32_t style_rgb(ImGuiCol which)
{
  const ImU32 c = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(which));
  return ((c >> IM_COL32_R_SHIFT) & 0xff) << 16 | ((c >> IM_COL32_G_SHIFT) & 0xff) << 8 | ((c >> IM_COL32_B_SHIFT) & 0xff);
}

/* The vertices drawn since `from` in colour `drawn` (others, a text's shadow, are left alone) shaded from `a` at `p0` to
 * `b` at `p1`, their soft edges kept. */
void shade(ImDrawList *dl, int from, ImU32 drawn, ImVec2 p0, ImVec2 p1, ImU32 a, ImU32 b)
{
  const ImVec2 along = p1 - p0;
  const float length2 = std::max(along.x * along.x + along.y * along.y, 1e-6f);
  const ImVec4 ca = ImGui::ColorConvertU32ToFloat4(a), cb = ImGui::ColorConvertU32ToFloat4(b);
  for (int i = from; i < dl->VtxBuffer.Size; i++) {
    ImDrawVert &v = dl->VtxBuffer[i];
    if ((v.col & ~IM_COL32_A_MASK) != (drawn & ~IM_COL32_A_MASK)) {
      continue;
    }
    const ImVec2 d = v.pos - p0;
    const float t = std::clamp((d.x * along.x + d.y * along.y) / length2, 0.0f, 1.0f);
    ImVec4 c = ImLerp(ca, cb, t);
    c.w *= float((v.col >> IM_COL32_A_SHIFT) & 0xff) / 255.0f;
    v.col = ImGui::ColorConvertFloat4ToU32(c);
  }
}

/* A rounded box from colour `a` to `b`, across or down. */
void gradient_box(ImDrawList *dl, ImVec2 min, ImVec2 max, ImU32 a, ImU32 b, bool down, float rounding,
                  ImDrawFlags corners = ImDrawFlags_RoundCornersAll)
{
  const ImU32 solid = a | IM_COL32_A_MASK;
  const int from = dl->VtxBuffer.Size;
  dl->AddRectFilled(min, max, solid, rounding, corners);
  shade(dl, from, solid, min, down ? ImVec2(min.x, max.y) : ImVec2(max.x, min.y), a, b);
}

/* The same through many colours, evenly apart. */
void gradient_boxes(ImDrawList *dl, ImVec2 min, ImVec2 max, const std::vector<ImU32> &colors, bool down, float rounding)
{
  const int n = int(colors.size()) - 1;
  for (int i = 0; i < n; i++) {
    ImVec2 a = min, b = max;
    const auto at = [&](float lo, float hi, int k) { return k == n ? hi : std::round(lo + (hi - lo) * float(k) / float(n)); };
    ImDrawFlags corners = ImDrawFlags_RoundCornersNone;
    if (down) {
      a.y = at(min.y, max.y, i), b.y = at(min.y, max.y, i + 1);
      corners = i == 0 ? ImDrawFlags_RoundCornersTop : i == n - 1 ? ImDrawFlags_RoundCornersBottom : corners;
    }
    else {
      a.x = at(min.x, max.x, i), b.x = at(min.x, max.x, i + 1);
      corners = i == 0 ? ImDrawFlags_RoundCornersLeft : i == n - 1 ? ImDrawFlags_RoundCornersRight : corners;
    }
    gradient_box(dl, a, b, colors[size_t(i)], colors[size_t(i + 1)], down, rounding, corners);
  }
}

void checkerboard(ImDrawList *dl, ImVec2 min, ImVec2 max, ImU32 color, float rounding,
                  ImDrawFlags corners = ImDrawFlags_RoundCornersAll)
{
  ImGui::RenderColorRectWithAlphaCheckerboard(dl, min, max, color, ui_space(4.0f), ImVec2(0.0f, 0.0f), rounding, corners);
}

std::vector<ImU32> rainbow(bool down)
{
  std::vector<ImU32> colors;
  for (int i = 0; i <= 6; i++) {
    colors.push_back(col_of(color_hsv_to_rgb(down ? 1.0 - i / 6.0 : i / 6.0, 1.0, 1.0)));
  }
  return colors;
}

/* A mark: a light outline with a dark rim either side, the colour under it seen through. */
void mark_box(ImDrawList *dl, ImVec2 min, ImVec2 max, float rounding)
{
  const float line = ui_space(1.5f);
  dl->AddRect(min, max, ui_col(UiColor::PickerMarkRim), rounding, ImDrawFlags_RoundCornersAll, line + ui_space(2.0f));
  dl->AddRect(min, max, ui_col(UiColor::PickerMark), rounding, ImDrawFlags_RoundCornersAll, line);
}

/* --- Its parts --------------------------------------------------------------------------------- */

void place(const std::string &name)
{
  color_picker_place_add(name, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
}

void tip(const char *text)
{
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", text);
  }
}

/* A word on a page's button: each letter from one colour to the next across it, kept readable on `back`. */
float word_draw(ImDrawList *dl, ImVec2 at, const char *text, const std::vector<std::pair<UiColor, UiColor>> &letters,
                uint32_t back)
{
  float x = at.x;
  for (size_t i = 0; i < letters.size(); i++) {
    const char *c = text + i;
    const float w = ImGui::CalcTextSize(c, c + 1).x;
    const ImU32 a = col_of(color_readable({ui_rgb(letters[i].first)}, back, LETTER_CONTRAST));
    const ImU32 b = col_of(color_readable({ui_rgb(letters[i].second)}, back, LETTER_CONTRAST));
    const int from = dl->VtxBuffer.Size;
    dl->AddText(ImVec2(x, at.y), a, c, c + 1);
    shade(dl, from, a, ImVec2(x, at.y), ImVec2(x + w, at.y), a, b);
    x += w;
  }
  return x - at.x;
}

bool pages_draw()
{
  using enum UiColor;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float width = ui_space(PICKER_WIDTH), h = ui_space(TAB_HEIGHT), gap = ui_space(1.0f);
  const float w = (width - gap * 2.0f) / 3.0f, font = ImGui::GetFontSize();
  bool changed = false;
  for (int i = 0; i < 3; i++) {
    const PageInfo &p = PAGES[i];
    const ImVec2 min(std::round(at.x + float(i) * (w + gap)), at.y);
    const ImVec2 max(i == 2 ? at.x + width : std::round(at.x + float(i + 1) * (w + gap) - gap), at.y + h);
    ImGui::SetCursorScreenPos(min);
    if (ImGui::InvisibleButton(p.name, max - min) && g_kept.page != p.page) {
      g_kept.page = p.page;
      changed = true;
    }
    place(std::string("page:") + p.name);
    tip(p.tooltip);
    const bool on = g_kept.page == p.page;
    const uint32_t back = on ? ui_rgb(AccentTabsFill)
                             : style_rgb(ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
    ui_join_in_row(i, 3);
    dl->AddRectFilled(min, max, col_of(RuleColor{back}), ImGui::GetStyle().FrameRounding, ui_join_take());
    const ImVec2 middle = (min + max) * 0.5f;
    const float y = std::round(middle.y - font * 0.5f);
    if (p.page == Page::Square) {
      const float size = std::round(ui_space(18.0f));
      ui_icon_layered(dl, "picker_square", middle - ImVec2(size, size) * 0.5f, ImVec2(size, size), 1.0f, on);
    }
    else if (p.page == Page::Lab) {
      const float x = std::round(middle.x - ImGui::CalcTextSize("Lab").x * 0.5f);
      word_draw(dl, ImVec2(x, y), "Lab", {{Text, Text}, {PickerLabA, PickerLabA}, {PickerLabB, PickerLabB}}, back);
    }
    else {
      /* Both words, a thin line between them. */
      const float apart = std::round(ui_space(6.0f));
      const float total = ImGui::CalcTextSize("HSV").x + ImGui::CalcTextSize("RGB").x + apart * 2.0f + gap;
      float x = std::round(middle.x - total * 0.5f);
      x += word_draw(dl, ImVec2(x, y), "HSV",
                     {{PickerRed, PickerYellow}, {PickerYellow, PickerCyan}, {PickerCyan, PickerViolet}}, back);
      x = std::round(x + apart);
      const float tall = std::round(font * 0.5f);
      const RuleColor line = color_mix_oklab({back}, {ui_rgb(on ? TextOnAccent : Text)}, 0.4f);
      dl->AddRectFilled(ImVec2(x, std::round(middle.y) - tall), ImVec2(x + gap, std::round(middle.y) + tall), col_of(line));
      word_draw(dl, ImVec2(std::round(x + gap + apart), y), "RGB",
                {{PickerRed, PickerRed}, {PickerGreen, PickerGreen}, {PickerBlue, PickerBlue}}, back);
    }
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + h));
  return changed;
}

/* The item just drawn (a track, the square, the hue bar) followed as it is dragged: where along each way of `min` to `max`
 * the drag is, past the ends too. A press goes there at once; Shift then goes a tenth as fast. False while not held. */
bool drag_follow(ImVec2 min, ImVec2 max, ImVec2 *r_t)
{
  if (!ImGui::IsItemActive()) {
    return false;
  }
  const ImGuiIO &io = ImGui::GetIO();
  if (ImGui::IsItemActivated()) {
    g_open.drag = (io.MousePos - min) / (max - min);
  }
  else {
    g_open.drag += (io.MousePos - g_open.mouse) / (max - min) * (io.KeyShift ? 0.1f : 1.0f);
  }
  g_open.mouse = io.MousePos;
  *r_t = g_open.drag;
  return true;
}

/* The colour square (saturation across, value up) and the hue bar beside it. */
bool square_draw()
{
  ColorPick &c = g_open.now;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float rounding = ImGui::GetStyle().FrameRounding;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float height = ui_space(SQUARE_HEIGHT), hue_w = ui_space(HUE_WIDTH);
  const ImVec2 max(at.x + ui_space(PICKER_WIDTH) - hue_w - ui_space(GAP), at.y + height);
  bool changed = false;
  ImVec2 t;
  ImGui::InvisibleButton("##square", max - at);
  place("square");
  if (drag_follow(at, max, &t)) {
    c.hsv_set(c.hsv[0], t.x, 1.0 - t.y);
    changed = true;
  }
  gradient_box(dl, at, max, col_of({1.0, 1.0, 1.0}), col_of(color_hsv_to_rgb(c.hsv[0], 1.0, 1.0)), false, rounding);
  gradient_box(dl, at, max, col_of({0.0, 0.0, 0.0}, 0.0), col_of({0.0, 0.0, 0.0}), true, rounding);

  const ImVec2 bar(at.x + ui_space(PICKER_WIDTH) - hue_w, at.y), bar_max(at.x + ui_space(PICKER_WIDTH), max.y);
  ImGui::SetCursorScreenPos(bar);
  ImGui::InvisibleButton("##hue", bar_max - bar);
  place("hue");
  tip("Hue");
  if (drag_follow(bar, bar_max, &t)) {
    c.channel_set(PickChannel::Hue, 1.0 - t.y);
    changed = true;
  }
  gradient_boxes(dl, bar, bar_max, rainbow(true), true, rounding);
  const float y = bar.y + float(1.0 - c.hsv[0]) * height, half = ui_space(2.5f), out = ui_space(1.0f);
  mark_box(dl, ImVec2(bar.x - out, y - half), ImVec2(bar_max.x + out, y + half), ui_space(2.0f));

  const ImVec2 ring(at.x + float(c.hsv[1]) * (max.x - at.x), at.y + float(1.0 - c.hsv[2]) * height);
  dl->AddCircleFilled(ring, ui_space(5.5f), ui_col(UiColor::PickerMarkRim), 24);
  dl->AddCircleFilled(ring, ui_space(4.75f), ui_col(UiColor::PickerMark), 24);
  dl->AddCircleFilled(ring, ui_space(3.0f), col_of(c.rgb), 24);
  ImGui::SetCursorScreenPos(ImVec2(at.x, max.y));
  return changed;
}

/* The colours a channel goes through along its track. */
void track_draw(ImDrawList *dl, const ChannelInfo &info, ImVec2 min, ImVec2 max)
{
  const ColorPick &c = g_open.now;
  const float rounding = ImGui::GetStyle().FrameRounding;
  switch (info.channel) {
    case PickChannel::Hue:
      gradient_boxes(dl, min, max, rainbow(false), false, rounding);
      break;
    case PickChannel::Alpha:
      checkerboard(dl, min, max, IM_COL32(0, 0, 0, 0), rounding);
      gradient_box(dl, min, max, col_of(c.rgb, 0.0), col_of(c.rgb), false, rounding);
      break;
    case PickChannel::Lightness:
    case PickChannel::LabA:
    case PickChannel::LabB: {
      std::vector<ImU32> colors;
      for (int i = 0; i <= 16; i++) {
        colors.push_back(col_of(c.with_channel(info.channel, i / 16.0)));
      }
      gradient_boxes(dl, min, max, colors, false, rounding);
      /* Dimmed where a screen can't show the colour. */
      const int steps = 56;
      const ImVec4 back = ImGui::GetStyle().Colors[ImGuiCol_PopupBg];
      const ImU32 dim = ImGui::ColorConvertFloat4ToU32(ImVec4(back.x, back.y, back.z, 0.68f));
      int from = -1;
      for (int i = 0; i <= steps; i++) {
        bool shown = true;
        if (i < steps) {
          c.with_channel(info.channel, (i + 0.5) / steps, &shown);
        }
        if (!shown && from < 0) {
          from = i;
        }
        if (shown && from >= 0) {
          const auto x = [&](int k) { return std::round(min.x + (max.x - min.x) * float(k) / float(steps)); };
          ImDrawFlags corners = 0;
          corners |= from == 0 ? ImDrawFlags_RoundCornersLeft : 0;
          corners |= i == steps ? ImDrawFlags_RoundCornersRight : 0;
          dl->AddRectFilled(ImVec2(x(from), min.y), ImVec2(x(i), max.y), dim, rounding,
                            corners ? corners : ImDrawFlags_RoundCornersNone);
          from = -1;
        }
      }
      break;
    }
    default:
      gradient_box(dl, min, max, col_of(c.with_channel(info.channel, 0.0)), col_of(c.with_channel(info.channel, 1.0)),
                   false, rounding);
      break;
  }
}

/* A press outside the picker, which closes it at this frame's end: what is being typed is taken now. */
bool pressed_outside()
{
  return (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) &&
         !ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
}

/* A slider: its letter, its track and its number. */
bool slider_row(const ChannelInfo &info)
{
  ColorPick &c = g_open.now;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float h = ImGui::GetFrameHeight(), width = ui_space(PICKER_WIDTH), number_w = ui_space(NUMBER_WIDTH);
  bool changed = false;
  ImGui::PushID(info.name);
  dl->AddText(ImVec2(at.x, std::round(at.y + (h - ImGui::GetFontSize()) * 0.5f)), ui_col(UiColor::LabelQuiet), info.letter);

  const float track_h = std::round(ui_space(TRACK_HEIGHT));
  const float y = std::round(at.y + (h - track_h) * 0.5f), mark = ui_space(MARK_HALF);
  const ImVec2 min(at.x + ui_space(LABEL_WIDTH + GAP), y), max(at.x + width - number_w - ui_space(GAP), y + track_h);
  ImGui::SetCursorScreenPos(ImVec2(min.x, at.y));
  ImGui::InvisibleButton("##track", ImVec2(max.x - min.x, h));
  place(std::string("track:") + info.name);
  tip(info.name);
  ImVec2 t;
  if (drag_follow(ImVec2(min.x + mark, min.y), ImVec2(max.x - mark, max.y), &t)) {
    c.channel_set(info.channel, t.x);
    changed = true;
  }
  track_draw(dl, info, min, max);
  const float x = min.x + mark + float(c.channel(info.channel)) * (max.x - min.x - mark * 2.0f);
  mark_box(dl, ImVec2(x - ui_space(2.25f), min.y - ui_space(1.25f)), ImVec2(x + ui_space(2.25f), max.y + ui_space(1.25f)),
           ui_space(2.5f));

  ImGui::SetCursorScreenPos(ImVec2(at.x + width - number_w, at.y));
  ImGui::SetNextItemWidth(number_w);
  NumberField f;
  f.soft_min = f.hard_min = ColorPick::number_min(info.channel);
  f.soft_max = f.hard_max = ColorPick::number_max(info.channel);
  f.speed = info.speed;
  f.step = 1.0;
  f.format = info.format;
  double v = c.number(info.channel);
  const ImGuiID id = ImGui::GetID("##number");
  g_open.field_held |= g_open.held == id;
  ImGui::PushStyleColor(ImGuiCol_FrameBg, theme_text_field(false));
  ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, theme_text_field(true));
  ImGui::PushStyleColor(ImGuiCol_FrameBgActive, theme_text_field(true));
  if (ui_number("##number", &v, f)) {
    c.number_set(info.channel, v);
    changed = true;
  }
  ImGui::PopStyleColor(3);
  place(std::string("number:") + info.name);
  if (ImGui::TempInputIsActive(id) && pressed_outside()) {
    if (const ImGuiInputTextState *typed = ImGui::GetInputTextState(id);
        typed && typed->EditedBefore && ui_number_evaluate(typed->TextA.Data, &v))
    {
      c.number_set(info.channel, v);
      changed = true;
    }
  }
  ImGui::PopID();
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + h));
  return changed;
}

/* Room before the next part, `pixels` tall. */
void gap_down(float pixels)
{
  ImGui::SetCursorScreenPos(ImGui::GetCursorScreenPos() + ImVec2(0.0f, ui_space(pixels)));
}

template<size_t N> bool sliders(const ChannelInfo (&rows)[N])
{
  bool changed = false;
  for (size_t i = 0; i < N; i++) {
    if (i > 0) {
      gap_down(ROW_GAP);
    }
    changed |= slider_row(rows[i]);
  }
  return changed;
}

/* The last colours picked, newest first; places not used yet are hollow. */
bool recent_draw()
{
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float width = ui_space(PICKER_WIDTH), h = std::round(ui_space(RECENT_HEIGHT)), gap = ui_space(2.0f);
  const float step = (width + gap) / float(RECENT_COLORS), rounding = ui_space(3.0f);
  bool changed = false;
  for (size_t i = 0; i < RECENT_COLORS; i++) {
    const ImVec2 min(std::round(at.x + float(i) * step), at.y);
    const ImVec2 max(std::round(at.x + float(i + 1) * step - gap), at.y + h);
    if (i >= g_kept.recent.size()) {
      dl->AddRect(min, max, ImGui::GetColorU32(ImGuiCol_Button), rounding);
      continue;
    }
    ColorPick c;
    c.hex_set(g_kept.recent[i]);
    ImGui::SetCursorScreenPos(min);
    ImGui::PushID(int(i));
    if (ImGui::InvisibleButton("##recent", max - min)) {
      g_open.now.hex_set(g_kept.recent[i], g_open.alpha);
      changed = true;
    }
    ImGui::PopID();
    place("recent:" + std::to_string(i));
    checkerboard(dl, min, max, col_of(c.rgb, c.alpha), rounding);
    if (ImGui::IsItemHovered()) {
      dl->AddRect(min, max, ui_col(UiColor::PickerMark), rounding, ImDrawFlags_RoundCornersAll, ui_space(1.5f));
    }
    tip(g_kept.recent[i].c_str());
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + h));
  return changed;
}

/* The eyedropper, the colour there is with the one it opened with at its end, and its hex. */
bool chosen_draw(bool *r_eyedropper, bool *r_back)
{
  ColorPick &c = g_open.now;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float h = ImGui::GetFrameHeight(), gap = ui_space(GAP), hex_w = ui_space(HEX_WIDTH);
  const float rounding = ImGui::GetStyle().FrameRounding;
  bool changed = false;
  if (ImGui::Button("##eyedropper", ImVec2(h, h))) {
    *r_eyedropper = true;
  }
  place("eyedropper");
  ui_eyedropper_icon(dl, at + ImVec2(h, h) * 0.5f, h * 0.32f, ui_col(UiColor::Text));
  tip("Pick a colour from the screen (Alt: a shape's stored colour; Esc cancels)");

  const ImVec2 min(at.x + h + gap, at.y), max(at.x + ui_space(PICKER_WIDTH) - hex_w - gap, at.y + h);
  const float split = max.x - h;
  ImGui::SetCursorScreenPos(min);
  ImGui::InvisibleButton("##current", ImVec2(split - min.x, h));
  place("current");
  tip("Current colour");
  ImGui::SetCursorScreenPos(ImVec2(split, min.y));
  *r_back = ImGui::InvisibleButton("##original", ImVec2(h, h));
  place("original");
  tip("Original colour: click to go back to it");
  checkerboard(dl, min, ImVec2(split, max.y), col_of(c.rgb, c.alpha), rounding, ImDrawFlags_RoundCornersLeft);
  checkerboard(dl, ImVec2(split, min.y), max, col_of(g_open.was.rgb, g_open.was.alpha), rounding,
               ImDrawFlags_RoundCornersRight);

  ImGui::SetCursorScreenPos(ImVec2(max.x + gap, at.y));
  ImGui::SetNextItemWidth(hex_w);
  const ImGuiID id = ImGui::GetID("##hex");
  g_open.field_held |= g_open.held == id;
  if (ImGui::GetActiveID() != id) {
    g_open.hex = c.hex(g_open.alpha);
  }
  const std::string before = g_open.hex;
  ui_input_text("##hex", &g_open.hex, ImGuiInputTextFlags_AutoSelectAll);
  place("hex");
  tip("The colour as hex: #RRGGBB, with its alpha after it where it has some");
  /* Taken once typed; Esc puts back what it was. */
  const bool leaving = ImGui::IsItemActive() && pressed_outside();
  if ((ImGui::IsItemDeactivatedAfterEdit() || leaving) && g_open.hex != c.hex(g_open.alpha)) {
    changed |= c.hex_set(g_open.hex, g_open.alpha);
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + h));
  return changed;
}

void take(const float rgba[4])
{
  std::copy(rgba, rgba + 4, g_open.was_rgba);
  std::copy(rgba, rgba + 4, g_open.given);
  g_open.now.rgb_set(rgba[0], rgba[1], rgba[2]);
  g_open.now.alpha = g_open.alpha ? std::clamp(double(rgba[3]), 0.0, 1.0) : 1.0;
  g_open.was = g_open.now;
  g_open.changed = false;
}

/* The same colour, as near as eight bits a channel keep it (a theme's colours are kept so). */
bool same(const float a[4], const float b[4])
{
  for (int i = 0; i < (g_open.alpha ? 4 : 3); i++) {
    if (std::fabs(a[i] - b[i]) > 0.6f / 255.0f) {
      return false;
    }
  }
  return true;
}

void now_rgba(float r_rgba[4])
{
  for (int i = 0; i < 3; i++) {
    r_rgba[i] = float(g_open.now.rgb[size_t(i)]);
  }
  r_rgba[3] = g_open.alpha ? float(g_open.now.alpha) : g_open.given[3];
}

float picker_height(Page page)
{
  const float row = UI_FRAME_HEIGHT;
  const float three = row * 3.0f + ROW_GAP * 2.0f;
  float h = TAB_HEIGHT + GROUP_GAP;
  h += page == Page::Square ? SQUARE_HEIGHT : page == Page::Lab ? three : three * 2.0f + GROUP_GAP;
  h += g_open.alpha ? (page == Page::Square ? SECTION_GAP : GROUP_GAP) + row : 0.0f;
  return h + SECTION_GAP + RECENT_HEIGHT + GAP + row + PICKER_PAD * 2.0f;
}

}  // namespace

void color_picker_open(const char *popup, const float rgba[4], bool alpha)
{
  const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
  color_picker_frame_end();
  g_open = {};
  g_open.id = ImGui::GetID(popup);
  g_open.alpha = alpha;
  g_open.frame = ImGui::GetFrameCount();
  g_open.steps = undo_steps_made();
  take(rgba);
  kept_read(true);
  /* Under its swatch, or above where there is no room, by the tallest page: its buttons then stay where they are as the
   * pages change. */
  const ImGuiViewport *screen = ImGui::GetWindowViewport();
  const ImVec2 lo = screen->WorkPos, hi = screen->WorkPos + screen->WorkSize;
  const ImVec2 size(ui_space(PICKER_WIDTH + PICKER_PAD * 2.0f),
                    ui_space(std::max(picker_height(Page::Square), picker_height(Page::HsvRgb))));
  float y = max.y + ui_space(2.0f);
  if (y + size.y > hi.y && min.y - ui_space(2.0f) - size.y >= lo.y) {
    y = min.y - ui_space(2.0f) - size.y;
  }
  g_open.place = ImVec2(std::round(std::max(lo.x, std::min(min.x, hi.x - size.x))),
                        std::round(std::max(lo.y, std::min(y, hi.y - size.y))));
  ImGui::OpenPopup(popup);
}

/* The picker is gone: a colour changed in it goes with the last ones. */
static void closed()
{
  const std::string hex = g_open.now.hex(g_open.alpha);
  if (g_open.changed && hex != g_open.was.hex(g_open.alpha)) {
    recent_add(hex);
  }
  g_open = {};
}

/* The frame one last began again on. */
static int g_began_again = -1;

bool color_picker_began_again()
{
  return g_began_again == ImGui::GetFrameCount();
}

ColorPickerResult color_picker_draw(const char *popup, float rgba[4], bool alpha)
{
  ColorPickerResult result;
  const ImGuiID id = ImGui::GetID(popup);
  if (g_open.id != id) {
    return result;
  }
  g_open.frame = ImGui::GetFrameCount();
  float now[4];
  now_rgba(now);
  /* Changed by something else (undo, another thing picked, another frame): that is the colour it goes on from. */
  if (g_open.again || (!same(rgba, now) && !same(rgba, g_open.given))) {
    g_open.owed = color_picker_changed();
    g_open.again = false;
    g_open.steps = undo_steps_made();
    g_open.alpha = alpha;
    take(rgba);
    now_rgba(now);
    result.began_again = true;
    g_began_again = ImGui::GetFrameCount();
  }
  std::copy(rgba, rgba + 4, g_open.given);

  ImGui::SetNextWindowPos(g_open.place, ImGuiCond_Appearing);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui_space(PICKER_PAD), ui_space(PICKER_PAD)));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
  const bool open = ImGui::BeginPopup(popup);
  if (!open) {
    ImGui::PopStyleVar(2);
    if (ImGui::IsPopupOpen(popup)) {
      return result;
    }
    result.finished = g_open.changed || g_open.owed;
    /* An owner that takes the colour only once it is settled has had none of the changes yet. */
    if (g_open.changed && !same(rgba, now)) {
      std::copy(now, now + 4, rgba);
      result.changed = true;
    }
    closed();
    return result;
  }
  /* Esc is a field's own while it is typed into or its number dragged. */
  const bool esc = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  g_open.held = ImGui::GetActiveID();
  g_open.field_held = false;

  bool changed = false, back = false;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  if (pages_draw()) {
    kept_write();
  }
  gap_down(GROUP_GAP);
  const float alpha_gap = g_kept.page == Page::Square ? SECTION_GAP : GROUP_GAP;
  switch (g_kept.page) {
    case Page::Square:
      changed |= square_draw();
      break;
    case Page::HsvRgb: {
      changed |= sliders(HSV_ROWS);
      const ImVec2 line = ImGui::GetCursorScreenPos() + ImVec2(0.0f, std::floor(ui_space(GROUP_GAP * 0.5f)));
      ImGui::GetWindowDrawList()->AddRectFilled(line, line + ImVec2(ui_space(PICKER_WIDTH), ui_space(1.0f)),
                                                ui_col(UiColor::TimelineGrid));
      gap_down(GROUP_GAP);
      changed |= sliders(RGB_ROWS);
      break;
    }
    case Page::Lab:
      changed |= sliders(LAB_ROWS);
      break;
  }
  g_open.color_changed |= changed;
  if (g_open.alpha) {
    gap_down(alpha_gap);
    changed |= slider_row(ALPHA_ROW);
  }
  gap_down(SECTION_GAP);
  bool chosen = recent_draw();
  gap_down(GAP);
  chosen |= chosen_draw(&result.eyedropper, &back);
  g_open.color_changed |= chosen;
  changed |= chosen;
  /* (Its size: everything above is placed by hand.) */
  const ImVec2 end = ImGui::GetCursorScreenPos();
  ImGui::SetCursorScreenPos(at);
  ImGui::Dummy(ImVec2(ui_space(PICKER_WIDTH), end.y - at.y));

  result.alpha_only = !g_open.color_changed;
  if (changed) {
    now_rgba(rgba);
    g_open.changed = result.changed = true;
    g_open.stepped = false;
  }
  if (back) {
    g_open.now = g_open.was;
    std::copy(g_open.was_rgba, g_open.was_rgba + 4, rgba);
    result.changed = result.given_back = true;
  }
  if (esc && !g_open.field_held) {
    if (g_open.changed) {
      std::copy(g_open.was_rgba, g_open.was_rgba + 4, rgba);
      result.changed = result.given_back = true;
    }
    /* A step made meanwhile (another edit's, a save's) holds the picked colour: putting it back is an edit too. */
    result.finished = g_open.owed || (g_open.changed && undo_steps_made() != g_open.steps);
    g_open = {};
    ImGui::CloseCurrentPopup();
  }
  else if (result.eyedropper) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
  ImGui::PopStyleVar(2);
  return result;
}

void color_picker_recent_add(const float rgba[4], bool alpha)
{
  ColorPick c;
  c.rgb_set(rgba[0], rgba[1], rgba[2]);
  c.alpha = rgba[3];
  recent_add(c.hex(alpha));
}

void color_picker_frame_end()
{
  if (g_open.id != 0 && g_open.frame < ImGui::GetFrameCount() - 1) {
    g_step_owed |= color_picker_changed();
    closed();
  }
}

const std::map<std::string, ImVec4> &color_picker_places()
{
  return g_places;
}

void color_picker_place_add(const std::string &name, ImVec2 min, ImVec2 max)
{
  static int frame = -1;
  if (frame != ImGui::GetFrameCount()) {
    frame = ImGui::GetFrameCount();
    g_places.clear();
  }
  g_places[name] = ImVec4(min.x, min.y, max.x, max.y);
}

bool color_picker_step_take()
{
  return std::exchange(g_step_owed, false);
}

bool color_picker_changed()
{
  return g_open.id != 0 && ((g_open.changed && !g_open.stepped) || g_open.owed);
}

void color_picker_stepped()
{
  g_open.stepped = true;
  g_open.owed = false;
}

void color_picker_begin_again()
{
  g_open.again = g_open.id != 0;
}

bool color_picker_is_open()
{
  return g_open.id != 0;
}

std::string color_picker_page()
{
  return PAGES[size_t(g_kept.page)].name;
}

std::vector<std::string> color_picker_recent()
{
  return g_kept.recent;
}

}  // namespace oanim
