#include "ui/colour_sample.hh"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>

#include "imgui_internal.h"

#include "assets/asset_library.hh"
#include "ui/ui_colors.hh"
#include "wm/trackpad.hh"

namespace oanim {

namespace {

const char *const OVERLAY_WINDOW = "##colour_sample_overlay";

/* A shape of the last frame drawn: where, in what, on which window's list. */
struct Shape {
  ImVec2 min, max;
  int source = -1;
  unsigned int fixed = 0;
  const ImDrawList *list = nullptr;
};

bool g_on = false;
bool g_restyle = false;
/* This frame's marked colours (0xBBGGRR as ImU32 keeps them) and where each came from. */
std::unordered_map<unsigned int, int> g_marks;
/* The style's sources, marked again each frame. */
std::vector<int> g_style_sources;
std::vector<Shape> g_notes, g_shapes;
/* The overlay: the thing picked from the stack under the pointer (0 the smallest), and that stack's smallest. */
int g_level = 0;
ImVec2 g_level0_min{-1, -1}, g_level0_max{-1, -1};
ColourPick g_pick;
bool g_pick_ready = false;

/* A source as 1 to 1023: three bits in red's and green's lowest, four in blue's (the eye's least keen). */
int source_code(int source)
{
  if (source >= 0 && source < UI_COLOR_COUNT) {
    return source + 1;
  }
  if (source >= UI_SOURCE_MAIN && source < UI_SOURCE_MAIN + UI_MAIN_COUNT) {
    return UI_COLOR_COUNT + 1 + (source - UI_SOURCE_MAIN);
  }
  return 0;
}
static_assert(UI_COLOR_COUNT + UI_MAIN_COUNT < 1023, "sources fit in ten bits");

unsigned int rgb_of(unsigned int col)
{
  return col & 0x00FFFFFFu;
}

float area(ImVec2 min, ImVec2 max)
{
  return std::max(0.0f, max.x - min.x) * std::max(0.0f, max.y - min.y);
}

bool contains(ImVec2 min, ImVec2 max, ImVec2 p, float slack)
{
  return p.x >= min.x - slack && p.x <= max.x + slack && p.y >= min.y - slack && p.y <= max.y + slack;
}

bool inside(const Shape &s, ImVec2 min, ImVec2 max)
{
  return s.min.x >= min.x - 1.0f && s.min.y >= min.y - 1.0f && s.max.x <= max.x + 1.0f && s.max.y <= max.y + 1.0f;
}

/* Two triangles of one colour are one shape where they touch, or sit side by side on a line (a word's letters). */
bool joins(const Shape &a, ImVec2 min, ImVec2 max, float letter_gap)
{
  const bool touching = !(min.x > a.max.x + 1.0f || max.x < a.min.x - 1.0f || min.y > a.max.y + 1.0f ||
                          max.y < a.min.y - 1.0f);
  if (touching) {
    return true;
  }
  const float overlap = std::min(a.max.y, max.y) - std::max(a.min.y, min.y);
  const float gap = std::max(min.x - a.max.x, a.min.x - max.x);
  return overlap >= 0.5f * std::min(a.max.y - a.min.y, max.y - min.y) && gap < letter_gap;
}

/* A window's name as shown: what comes before ImGui's "##". */
std::string window_name(const ImGuiWindow *w)
{
  for (; w; w = w->ParentWindow) {
    std::string n = w->Name;
    if (const size_t hash = n.find("##"); hash != std::string::npos) {
      n = n.substr(0, hash);
    }
    if (const size_t slash = n.find('/'); slash != std::string::npos && slash > 0) {
      n = n.substr(0, slash);
    }
    if (!n.empty()) {
      return n;
    }
  }
  return "Window";
}

void label_line(ImDrawList *dl, ImVec2 at, unsigned int swatch_rgb, bool swatch, const std::string &text,
                ImU32 text_col)
{
  const float fs = ImGui::GetFontSize();
  float x = at.x;
  if (swatch) {
    const ImU32 c = IM_COL32((swatch_rgb >> 16) & 0xff, (swatch_rgb >> 8) & 0xff, swatch_rgb & 0xff, 255);
    dl->AddRectFilled(ImVec2(x, at.y + 1.0f), ImVec2(x + fs, at.y + fs + 1.0f), c, 2.0f);
    dl->AddRect(ImVec2(x, at.y + 1.0f), ImVec2(x + fs, at.y + fs + 1.0f), ui_col(UiColor::FindSwatchEdge), 2.0f);
    x += fs + 6.0f;
  }
  dl->AddText(ImVec2(x, at.y), text_col, text.c_str());
}

}  // namespace

std::string colour_source_name(int source)
{
  if (source >= 0 && source < UI_COLOR_COUNT) {
    return ui_color_name(UiColor(source));
  }
  if (source >= UI_SOURCE_MAIN && source < UI_SOURCE_MAIN + UI_MAIN_COUNT) {
    return ui_main_label(source - UI_SOURCE_MAIN);
  }
  return "";
}

unsigned int colour_source_rgb(int source)
{
  if (source >= 0 && source < UI_COLOR_COUNT) {
    return ui_rgb(UiColor(source));
  }
  if (source >= UI_SOURCE_MAIN && source < UI_SOURCE_MAIN + UI_MAIN_COUNT) {
    return ui_main_ref(preferences().theme, source - UI_SOURCE_MAIN) & 0xFFFFFF;
  }
  return 0;
}

bool colour_sample_on()
{
  return g_on;
}

void colour_sample_start()
{
  g_on = true;
  g_restyle = true;
  g_level = 0;
  g_marks.clear();
  g_notes.clear();
  g_shapes.clear();
}

void colour_sample_cancel()
{
  if (g_on) {
    g_restyle = true;
  }
  g_on = false;
  g_marks.clear();
  g_notes.clear();
  g_shapes.clear();
}

bool colour_sample_restyle_take()
{
  const bool r = g_restyle;
  g_restyle = false;
  return r;
}

unsigned int colour_sample_mark(unsigned int col, int source)
{
  /* Not sampling, or from nowhere: as it is. */
  const int code = g_on ? source_code(source) : 0;
  if (code == 0) {
    return col;
  }
  /* R's and G's lowest three bits the code's top six, B's lowest four its bottom four. */
  const unsigned int bits = unsigned((code >> 7) & 7) | unsigned((code >> 4) & 7) << 8 | unsigned(code & 15) << 16;
  const unsigned int marked = (col & ~0x000F0707u) | bits;
  g_marks[rgb_of(marked)] = source;
  return marked;
}

void colour_sample_mark_style(ImVec4 *colors, const int *style_sources, int count)
{
  g_style_sources.assign(style_sources, style_sources + count);
  if (!g_on) {
    return;
  }
  for (int i = 0; i < count; i++) {
    if (style_sources[i] >= 0) {
      colors[i] = ImGui::ColorConvertU32ToFloat4(
          colour_sample_mark(ImGui::ColorConvertFloat4ToU32(colors[i]), style_sources[i]));
    }
  }
}

int colour_sample_source(unsigned int col)
{
  const auto it = g_marks.find(rgb_of(col));
  return it == g_marks.end() ? -1 : it->second;
}

void colour_sample_note(const ImDrawList *dl, ImVec2 min, ImVec2 max, int source, unsigned int fixed)
{
  if (!g_on || (source < 0 && rgb_of(fixed) == 0)) {
    return;
  }
  Shape s;
  s.min = min;
  s.max = max;
  s.source = source;
  s.fixed = source >= 0 ? 0u : rgb_of(fixed);
  s.list = dl;
  g_notes.push_back(s);
}

void colour_sample_frame_begin()
{
  if (!g_on) {
    return;
  }
  g_marks.clear();
  g_notes.clear();
  /* The style's colours were marked when set: known again for this frame. */
  const ImGuiStyle &style = ImGui::GetStyle();
  for (int i = 0; i < int(g_style_sources.size()) && i < ImGuiCol_COUNT; i++) {
    if (g_style_sources[size_t(i)] >= 0) {
      g_marks[rgb_of(ImGui::ColorConvertFloat4ToU32(style.Colors[i]))] = g_style_sources[size_t(i)];
    }
  }
}

void colour_sample_collect(const ImDrawData *data)
{
  if (!g_on || data == nullptr) {
    return;
  }
  g_shapes.clear();
  const ImTextureID font = ImGui::GetIO().Fonts->TexRef.GetTexID();
  const ImDrawList *front = ImGui::GetForegroundDrawList(ImGui::GetMainViewport());
  const ImGuiWindow *overlay = ImGui::FindWindowByName(OVERLAY_WINDOW);
  const float letter_gap = ImGui::GetFontSize() * 0.8f;
  for (const ImDrawList *list : data->CmdLists) {
    if (list == front || (overlay && list == overlay->DrawList)) {
      continue;
    }
    for (const ImDrawCmd &cmd : list->CmdBuffer) {
      /* Shapes and letters (on the font's picture): pictures are told by their notes. */
      if (cmd.UserCallback != nullptr || cmd.ElemCount == 0 || cmd.GetTexID() != font) {
        continue;
      }
      Shape *cur = nullptr;
      for (unsigned int k = 0; k + 2 < cmd.ElemCount; k += 3) {
        const ImDrawVert *v[3];
        int strongest = 0;
        for (int j = 0; j < 3; j++) {
          v[j] = &list->VtxBuffer[int(cmd.VtxOffset + list->IdxBuffer[int(cmd.IdxOffset + k) + j])];
          if ((v[j]->col >> IM_COL32_A_SHIFT) > (v[strongest]->col >> IM_COL32_A_SHIFT)) {
            strongest = j;
          }
        }
        const unsigned int col = v[strongest]->col;
        if ((col >> IM_COL32_A_SHIFT) == 0) {
          continue;
        }
        const int source = colour_sample_source(col);
        const unsigned int fixed = source >= 0 ? 0u : rgb_of(col);
        /* Plain black is the text's shadow (and icons' rims), not something a colour draws. */
        if (source < 0 && fixed == 0) {
          continue;
        }
        ImVec2 mn(std::min({v[0]->pos.x, v[1]->pos.x, v[2]->pos.x}), std::min({v[0]->pos.y, v[1]->pos.y, v[2]->pos.y}));
        ImVec2 mx(std::max({v[0]->pos.x, v[1]->pos.x, v[2]->pos.x}), std::max({v[0]->pos.y, v[1]->pos.y, v[2]->pos.y}));
        mn = ImVec2(std::max(mn.x, cmd.ClipRect.x), std::max(mn.y, cmd.ClipRect.y));
        mx = ImVec2(std::min(mx.x, cmd.ClipRect.z), std::min(mx.y, cmd.ClipRect.w));
        if (mx.x <= mn.x || mx.y <= mn.y) {
          continue;
        }
        if (cur && cur->source == source && cur->fixed == fixed && joins(*cur, mn, mx, letter_gap)) {
          cur->min = ImVec2(std::min(cur->min.x, mn.x), std::min(cur->min.y, mn.y));
          cur->max = ImVec2(std::max(cur->max.x, mx.x), std::max(cur->max.y, mx.y));
          continue;
        }
        Shape s;
        s.min = mn;
        s.max = mx;
        s.source = source;
        s.fixed = fixed;
        s.list = list;
        g_shapes.push_back(s);
        cur = &g_shapes.back();
      }
    }
  }
  g_shapes.insert(g_shapes.end(), g_notes.begin(), g_notes.end());
  g_notes.clear();
}

std::vector<ColourLevel> colour_sample_levels(ImVec2 p)
{
  std::vector<ColourLevel> out;
  ImGuiContext *ctx = GImGui;
  if (ctx == nullptr) {
    return out;
  }
  /* The front window under the pointer: what lies in windows behind it isn't under the pointer. */
  const ImGuiWindow *top = nullptr;
  for (int i = ctx->Windows.Size - 1; i >= 0; i--) {
    const ImGuiWindow *w = ctx->Windows[i];
    if (!w->WasActive || w->Hidden || std::string(w->Name) == OVERLAY_WINDOW) {
      continue;
    }
    if (w->Rect().Contains(p)) {
      top = w;
      break;
    }
  }
  if (top == nullptr) {
    return out;
  }
  std::unordered_map<const ImDrawList *, const ImGuiWindow *> lists;
  for (const ImGuiWindow *w : ctx->Windows) {
    if (w->WasActive && w->RootWindowDockTree == top->RootWindowDockTree) {
      lists[w->DrawList] = w;
    }
  }
  struct Candidate {
    ImVec2 min, max;
    const ImGuiWindow *window;
  };
  std::vector<Candidate> rects;
  for (const Shape &s : g_shapes) {
    const auto it = lists.find(s.list);
    if (it != lists.end() && contains(s.min, s.max, p, 0.5f)) {
      rects.push_back({s.min, s.max, it->second});
    }
  }
  for (const ImGuiWindow *w = top; w; w = w->ParentWindow) {
    const ImRect r = w->Rect();
    rects.push_back({r.Min, r.Max, w});
  }
  std::stable_sort(rects.begin(), rects.end(),
                   [](const Candidate &a, const Candidate &b) { return area(a.min, a.max) < area(b.min, b.max); });
  for (const Candidate &c : rects) {
    if (area(c.min, c.max) < 4.0f) {
      continue;
    }
    const bool same = std::any_of(out.begin(), out.end(), [&](const ColourLevel &l) {
      return std::abs(l.min.x - c.min.x) < 1.5f && std::abs(l.min.y - c.min.y) < 1.5f &&
             std::abs(l.max.x - c.max.x) < 1.5f && std::abs(l.max.y - c.max.y) < 1.5f;
    });
    if (same) {
      continue;
    }
    ColourLevel level;
    level.min = c.min;
    level.max = c.max;
    level.window = window_name(c.window);
    for (const Shape &s : g_shapes) {
      if (!lists.count(s.list) || !inside(s, c.min, c.max)) {
        continue;
      }
      if (s.source >= 0) {
        if (std::find(level.sources.begin(), level.sources.end(), s.source) == level.sources.end()) {
          level.sources.push_back(s.source);
        }
      }
      else {
        /* ImGui keeps 0xBBGGRR. */
        const unsigned int rgb = ((s.fixed & 0xff) << 16) | (s.fixed & 0xff00) | ((s.fixed >> 16) & 0xff);
        if (std::find(level.fixed.begin(), level.fixed.end(), rgb) == level.fixed.end()) {
          level.fixed.push_back(rgb);
        }
      }
    }
    if (!level.sources.empty() || !level.fixed.empty()) {
      out.push_back(std::move(level));
    }
  }
  return out;
}

bool colour_sample_pick_at(ImVec2 p, int level_index)
{
  const std::vector<ColourLevel> levels = colour_sample_levels(p);
  if (levels.empty()) {
    return false;
  }
  const ColourLevel &level = levels[size_t(std::clamp(level_index, 0, int(levels.size()) - 1))];
  char size[64];
  std::snprintf(size, sizeof(size), "%d x %d", int(std::lround(level.max.x - level.min.x)),
                int(std::lround(level.max.y - level.min.y)));
  g_pick.sources = level.sources;
  g_pick.fixed = level.fixed;
  g_pick.label = level.window + ", " + size;
  g_pick_ready = true;
  colour_sample_cancel();
  return true;
}

bool colour_sample_take(ColourPick *r_pick)
{
  if (!g_pick_ready) {
    return false;
  }
  g_pick_ready = false;
  *r_pick = g_pick;
  return true;
}

void colour_sample_overlay()
{
  if (!g_on) {
    return;
  }
  const ImGuiIO &io = ImGui::GetIO();
  const ImVec2 m = io.MousePos;
  const std::vector<ColourLevel> levels = colour_sample_levels(m);
  /* Another stack under the pointer starts again from its smallest. */
  if (levels.empty() || std::abs(levels[0].min.x - g_level0_min.x) > 0.5f ||
      std::abs(levels[0].min.y - g_level0_min.y) > 0.5f || std::abs(levels[0].max.x - g_level0_max.x) > 0.5f ||
      std::abs(levels[0].max.y - g_level0_max.y) > 0.5f)
  {
    g_level = 0;
    g_level0_min = levels.empty() ? ImVec2(-1, -1) : levels[0].min;
    g_level0_max = levels.empty() ? ImVec2(-1, -1) : levels[0].max;
  }

  /* A clear window over everything takes the clicks and the wheel, so nothing underneath reacts to them. */
  const ImGuiViewport *viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(viewport->Pos);
  ImGui::SetNextWindowSize(viewport->Size);
  ImGui::SetNextWindowFocus();
  ImGui::Begin(OVERLAY_WINDOW, nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::InvisibleButton("##catch", viewport->Size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
  const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
  const bool cancelled = ImGui::IsItemClicked(ImGuiMouseButton_Right) || ImGui::IsKeyPressed(ImGuiKey_Escape);
  const float wheel = io.MouseWheel + float(trackpad_notch());
  if (wheel > 0.0f) {
    g_level++;
  }
  else if (wheel < 0.0f) {
    g_level--;
  }
  g_level = levels.empty() ? 0 : std::clamp(g_level, 0, int(levels.size()) - 1);
  ImGui::End();

  if (cancelled) {
    colour_sample_cancel();
    return;
  }
  if (levels.empty()) {
    if (clicked) {
      colour_sample_cancel();
    }
    return;
  }
  const ColourLevel &level = levels[size_t(g_level)];
  char size[64];
  std::snprintf(size, sizeof(size), "%d x %d", int(std::lround(level.max.x - level.min.x)),
                int(std::lround(level.max.y - level.min.y)));
  if (clicked) {
    colour_sample_pick_at(m, g_level);
    return;
  }

  /* What will be picked, outlined, and beside the pointer what colours it. */
  ImDrawList *dl = ImGui::GetForegroundDrawList(ImGui::GetMainViewport());
  dl->AddRectFilled(level.min, level.max, ui_col(UiColor::FindPicked, 40));
  dl->AddRect(ImVec2(level.min.x - 1.0f, level.min.y - 1.0f), ImVec2(level.max.x + 1.0f, level.max.y + 1.0f),
              ui_col(UiColor::FindPicked), 0.0f, 0, 2.0f);
  const ImGuiStyle &style = ImGui::GetStyle();
  const ImU32 text = ImGui::ColorConvertFloat4ToU32(style.Colors[ImGuiCol_Text]);
  const ImU32 dim = ImGui::ColorConvertFloat4ToU32(style.Colors[ImGuiCol_TextDisabled]);
  std::vector<std::pair<std::string, unsigned int>> rows;
  constexpr size_t ROWS_MOST = 10;
  for (const int s : level.sources) {
    rows.emplace_back(colour_source_name(s), colour_source_rgb(s));
  }
  for (const unsigned int f : level.fixed) {
    char hex[32];
    std::snprintf(hex, sizeof(hex), "#%06X (fixed)", f);
    rows.emplace_back(hex, f);
  }
  const size_t shown = std::min(rows.size(), ROWS_MOST);
  char step[96];
  std::snprintf(step, sizeof(step), "%d of %d: wheel for bigger or smaller, click to pick", g_level + 1,
                int(levels.size()));
  const std::string title = level.window + ", " + size;
  const float fs = ImGui::GetFontSize(), line = fs + 5.0f, pad = 8.0f;
  float w = std::max(ImGui::CalcTextSize(title.c_str()).x, ImGui::CalcTextSize(step).x);
  for (size_t i = 0; i < shown; i++) {
    w = std::max(w, fs + 6.0f + ImGui::CalcTextSize(rows[i].first.c_str()).x);
  }
  const float more = rows.size() > shown ? 1.0f : 0.0f;
  const ImVec2 box(w + pad * 2.0f, pad * 2.0f + line * (2.0f + float(shown) + more));
  ImVec2 at(m.x + 18.0f, m.y + 18.0f);
  if (at.x + box.x > viewport->Pos.x + viewport->Size.x) {
    at.x = m.x - 18.0f - box.x;
  }
  if (at.y + box.y > viewport->Pos.y + viewport->Size.y) {
    at.y = m.y - 18.0f - box.y;
  }
  dl->AddRectFilled(at, ImVec2(at.x + box.x, at.y + box.y),
                    ImGui::ColorConvertFloat4ToU32(ImVec4(style.Colors[ImGuiCol_PopupBg].x,
                                                          style.Colors[ImGuiCol_PopupBg].y,
                                                          style.Colors[ImGuiCol_PopupBg].z, 1.0f)),
                    4.0f);
  dl->AddRect(at, ImVec2(at.x + box.x, at.y + box.y), ui_col(UiColor::FindPicked), 4.0f);
  ImVec2 y(at.x + pad, at.y + pad);
  label_line(dl, y, 0, false, title, text);
  y.y += line;
  label_line(dl, y, 0, false, step, dim);
  y.y += line;
  for (size_t i = 0; i < shown; i++) {
    label_line(dl, y, rows[i].second, true, rows[i].first, text);
    y.y += line;
  }
  if (more > 0.0f) {
    char n[48];
    std::snprintf(n, sizeof(n), "and %d more", int(rows.size() - shown));
    label_line(dl, y, 0, false, n, dim);
  }
}

}  // namespace oanim
