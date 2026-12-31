/* The Properties editor's Gradient tab: a gradient layer's shape, its stops and how each span blends. */

#define IMGUI_DEFINE_MATH_OPERATORS
#include "editors/gradient_panel.hh"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <string>

#include "imgui.h"
#include "imgui_internal.h"

#include "anim/gradient_shown.hh"
#include "data/document.hh"
#include "data/gradient.hh"
#include "data/layer.hh"
#include "editors/editors.hh"
#include "editors/ui.hh"
#include "ui/icons.hh"
#include "ui/ui_colors.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "rna/rna.hh"
#include "wm/context.hh"

namespace oanim {

/* The picked stop follows the points picked in the viewport: the first stop whose point is selected, when the picked
 * one's isn't. */
static void active_stop_follow_selection(Layer &layer)
{
  GradientSettings &g = layer.gradient;
  const int n = int(g.stops.size());
  const auto selected = [&](int i) {
    const int p = drawing_point_index(layer.drawing, g.stops[size_t(i)].point);
    return p >= 0 && layer.drawing.points[size_t(p)].selected;
  };
  g.active_stop = std::clamp(g.active_stop, 0, n - 1);
  g.active_span = std::clamp(g.active_span, 0, n - 2);
  if (selected(g.active_stop)) {
    return;
  }
  for (int i = 0; i < n; i++) {
    if (selected(i)) {
      g.active_stop = i;
      g.active_span = std::min(i, n - 2);
      return;
    }
  }
}

/* A stop's colour dragged in the Stops list (its index), and a drag Esc let go of (till the button is up). */
static constexpr const char *STOP_PAYLOAD = "OANIM_GRADIENT_STOP";
static bool g_stop_drag_cancelled = false;
/* A tick dragged on the bar: its span and midpoint at the press. */
static int g_tick_span = -1;
static float g_tick_start = 0.5f;

/* A stop's colour drawn straight over a checkerboard where it is see-through. */
static void stop_swatch(ImDrawList *dl, ImVec2 lo, ImVec2 hi, const Color &c, float rounding)
{
  const ImU32 col = ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, c.a));
  if (c.a < 1.0f) {
    ImGui::RenderColorRectWithAlphaCheckerboard(dl, lo, hi, col, std::round((hi.y - lo.y) / 2.0f), ImVec2(0.0f, 0.0f),
                                                rounding);
  }
  else {
    dl->AddRectFilled(lo, hi, col, rounding);
  }
}

/* The Stops section: the gradient as a bar (a mark under it for each stop, a tick on it for each span's midpoint,
 * dragged to move it), the stops as a list like the Layers editor's (dragging a row moves its colour to that place in
 * the order; the stops' places on the path and the spans' blends stay), + - and a menu beside it, then the picked
 * stop's Color and Opacity and the blend from it to the next stop. */
static void stops_section(Context &C, Layer &layer)
{
  if (!ui_collapsing_header("Stops", true)) {
    return;
  }
  Document &doc = *C.document;
  GradientSettings &g = layer.gradient;
  const int n = int(g.stops.size());
  const std::string id = std::to_string(layer.id);
  const GradientShown shown = gradient_shown(doc, layer, false);
  const GradientField &f = shown.field;
  const ImGuiStyle &style = ImGui::GetStyle();
  const ImGuiIO &io = ImGui::GetIO();
  const float h = ImGui::GetFrameHeight();
  const float side_gap = std::round(ui_space(6.0f));
  const float list_outer_w = std::max(h * 4.0f, ImGui::GetContentRegionAvail().x - h - side_gap);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  /* How far along the path a stop is (0-1), as the viewport shows it. */
  const auto share = [&](int i) {
    if (f.valid && f.total > 0.0f && size_t(i) < f.stop_arc.size()) {
      return f.stop_arc[size_t(i)] / f.total;
    }
    return n > 1 ? float(i) / float(n - 1) : 0.0f;
  };
  /* One operator a click chose, run once everything is drawn (it may add or take away stops). */
  std::string call;
  OpArgs args;
  const auto later = [&](const char *op, OpArgs a) {
    call = op;
    args = std::move(a);
    args["layer"] = id;
  };

  /* --- The bar ------------------------------------------------------------------------------------------------ */
  {
    IconOnScope over(IconOn::Canvas);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    /* The drops and diamonds are scripts/icons' gradient_stop and gradient_tick, each over its _rim, drawn whole under
     * it: a rim with a hole cut for the body leaves a seam of background where the two edges meet. */
    const float pin = std::round(h * 0.76f);
    const float tick = std::round(h * 0.62f);
    const float bar_h = std::round(h * 0.85f);
    const ImVec2 lo(std::round(at.x + pin * 0.5f), std::round(at.y)),
        hi(std::round(at.x + list_outer_w - pin * 0.5f), std::round(at.y + bar_h));
    const float bar_w = hi.x - lo.x;
    const float rounding = std::round(style.FrameRounding);
    /* No outline, the fields' rounding. The checkerboard is pulled in from the rounded edge: drawn the gradient's own
     * size, both edges are partly covered pixels and its light squares show through as a rim. */
    const float inset = std::max(1.0f, std::round(ui_space(1.0f)));
    ImGui::RenderColorRectWithAlphaCheckerboard(dl, lo + ImVec2(inset, inset), hi - ImVec2(inset, inset),
                                                IM_COL32(0, 0, 0, 0), std::round(bar_h / 2.0f), ImVec2(0.0f, 0.0f),
                                                std::max(0.0f, rounding - inset));
    if (f.valid && !f.lut.empty() && bar_w > rounding * 2.0f) {
      const auto col_at = [&](float t) {
        const std::array<float, 4> c = gradient_color_along(f, std::clamp(t, 0.0f, 1.0f) * f.total);
        const float a = c[3];
        return a > 1e-6f ? ImGui::ColorConvertFloat4ToU32(ImVec4(c[0] / a, c[1] / a, c[2] / a, a)) : 0u;
      };
      /* The rounded ends in their end colours, the rest in slices a few pixels wide between them (a slice's colours
       * can't follow a rounded corner): the ends are only `rounding` wide, too short for the colour to show a step. */
      dl->AddRectFilled(lo, ImVec2(lo.x + rounding, hi.y), col_at(0.0f), rounding, ImDrawFlags_RoundCornersLeft);
      dl->AddRectFilled(ImVec2(hi.x - rounding, lo.y), hi, col_at(1.0f), rounding, ImDrawFlags_RoundCornersRight);
      const float x0 = lo.x + rounding, x1 = hi.x - rounding;
      const int steps = std::max(1, int((x1 - x0) / 3.0f));
      for (int k = 0; k < steps; k++) {
        const float sx0 = std::round(x0 + (x1 - x0) * float(k) / float(steps));
        const float sx1 = std::round(x0 + (x1 - x0) * float(k + 1) / float(steps));
        const ImU32 c0 = col_at((sx0 - lo.x) / bar_w), c1 = col_at((sx1 - lo.x) / bar_w);
        dl->AddRectFilledMultiColor(ImVec2(sx0, lo.y), ImVec2(sx1, hi.y), c0, c1, c1, c0);
      }
    }

    /* Each span's diamond on the bar's lower edge: dragged, where its colours meet; the picked stop's lit. */
    for (int i = 0; i + 1 < n; i++) {
      const float a0 = share(i), a1 = share(i + 1);
      const float x = lo.x + bar_w * (a0 + (a1 - a0) * g.stops[size_t(i)].midpoint);
      const ImVec2 c(std::round(x), hi.y);
      ImGui::PushID(1000 + i);
      ImGui::SetCursorScreenPos(c - ImVec2(tick * 0.5f, tick * 0.5f));
      ImGui::InvisibleButton("##tick", ImVec2(tick, tick));
      if (ImGui::IsItemActivated()) {
        g_tick_span = i;
        g_tick_start = g.stops[size_t(i)].midpoint;
        operator_call(C, "gradient.pick", {{"layer", id}, {"span", std::to_string(i)}});
      }
      if (ImGui::IsItemActive() && g_tick_span == i && a1 > a0) {
        /* From where it was, by how far the mouse has gone: pressed off its middle, it doesn't jump. */
        const float t = g_tick_start + (io.MousePos.x - io.MouseClickedPos[0].x) / bar_w / (a1 - a0);
        g.stops[size_t(i)].midpoint = io.MousePos.x == io.MouseClickedPos[0].x ? g_tick_start : std::clamp(t, 0.02f, 0.98f);
        if (ui_drag_let_go()) {
          g.stops[size_t(i)].midpoint = g_tick_start;
          ImGui::ClearActiveID();
          g_tick_span = -1;
        }
      }
      if (ImGui::IsItemDeactivated() && g_tick_span == i) {
        if (g.stops[size_t(i)].midpoint != g_tick_start) {
          C.undo->push("Gradient Midpoint", doc);
        }
        g_tick_span = -1;
      }
      if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Where Stop %d's and Stop %d's colours meet half way: drag it along", i + 1, i + 2);
      }
      const bool on = i == g.active_stop;
      ui_icon_centered(dl, "gradient_tick_rim", c, tick,
                       ui_col(on ? UiColor::GradientTickPicked : UiColor::GradientTickRim));
      ui_icon_centered(dl, "gradient_tick", c, tick, ui_col(on ? UiColor::GradientTickPicked : UiColor::GradientTick));
      ImGui::PopID();
    }

    /* Each stop's drop under the bar, pointing up at its place in its colour: clicked, it is picked. */
    const float top = hi.y + 1.0f;
    for (int i = 0; i < n; i++) {
      const float x = std::round(lo.x + bar_w * share(i));
      ImGui::PushID(2000 + i);
      ImGui::SetCursorScreenPos(ImVec2(x - pin * 0.5f, top));
      if (ImGui::InvisibleButton("##mark", ImVec2(pin, pin))) {
        later("gradient.pick", {{"stop", std::to_string(i)}});
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Stop %d", i + 1);
      }
      const bool on = i == g.active_stop;
      /* A see-through colour shown as it looks over the checkerboard, on average (too small a drop for squares). */
      const Color &sc = g.stops[size_t(i)].color;
      const float a = std::clamp(sc.a, 0.0f, 1.0f), back = 0.65f * (1.0f - a);
      const ImU32 body = ImGui::ColorConvertFloat4ToU32(ImVec4(sc.r * a + back, sc.g * a + back, sc.b * a + back, 1.0f));
      const ImVec2 box(x - pin * 0.5f, top);
      ui_icon(dl, "gradient_stop_rim", box, pin, ui_col(on ? UiColor::GradientStopRimPicked : UiColor::GradientStopRim));
      ui_icon(dl, "gradient_stop", box, pin, body);
      ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x, top + pin + style.ItemSpacing.y));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
  }

  /* --- The list ----------------------------------------------------------------------------------------------- */
  const ImGuiPayload *carried = ImGui::GetDragDropPayload();
  const bool carrying = carried && carried->IsDataType(STOP_PAYLOAD);
  g_stop_drag_cancelled = g_stop_drag_cancelled && ImGui::IsMouseDown(ImGuiMouseButton_Left);
  if (carrying && ui_drag_let_go()) {
    ImGui::ClearDragDrop();
    ImGui::ClearActiveID();
    g_stop_drag_cancelled = true;
  }
  const ImVec2 list_min = ImGui::GetCursorScreenPos();
  const float shown_h = std::round(float(std::min(std::max(n, 2), 10)) * h);
  ImGui::PushStyleColor(ImGuiCol_ChildBg, ui_col(UiColor::ListBack));
  ImGui::BeginChild("##stops", ImVec2(list_outer_w, shown_h), ImGuiChildFlags_None,
                    n > 10 ? ImGuiWindowFlags_None : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleColor();
  /* Rows one under another with no gap, h apart (the drop's gaps count on it). */
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, 0.0f));
  {
    ImDrawList *rows_dl = ImGui::GetWindowDrawList();
    const float list_w = ImGui::GetContentRegionAvail().x;
    const float rows_top = ImGui::GetCursorScreenPos().y;
    const float rows_x = ImGui::GetCursorScreenPos().x;
    for (int i = 0; i < n; i++) {
      const GradientStop &s = g.stops[size_t(i)];
      ImGui::PushID(i);
      const ImVec2 row_at = ImGui::GetCursorScreenPos();
      const bool picked = i == g.active_stop;
      rows_dl->AddRectFilled(row_at, row_at + ImVec2(list_w, h), ui_col(i % 2 == 0 ? UiColor::ListBack : UiColor::ListRowAlt));
      ImGui::PushStyleColor(ImGuiCol_Header, 0u);
      ImGui::PushStyleColor(ImGuiCol_HeaderHovered, 0u);
      ImGui::PushStyleColor(ImGuiCol_HeaderActive, 0u);
      ImGui::Selectable("##row", picked, ImGuiSelectableFlags_NoPadWithHalfSpacing, ImVec2(list_w, h));
      ImGui::PopStyleColor(3);
      if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !picked) {
        later("gradient.pick", {{"stop", std::to_string(i)}});
      }
      if (picked) {
        rows_dl->AddRectFilled(row_at, row_at + ImVec2(list_w, h), ui_col(UiColor::AccentListsFill));
      }
      else if (ImGui::IsItemHovered()) {
        rows_dl->AddRectFilled(row_at, row_at + ImVec2(list_w, h), ui_col(UiColor::ListRowGlow, 14));
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && !carrying) {
        ImGui::SetTooltip("Drag to reorder; right-click for more");
      }
      if (ImGui::BeginPopupContextItem("##stop_menu")) {
        if (ImGui::MenuItem("Duplicate Stop")) {
          later("gradient.stop_duplicate", {{"stop", std::to_string(i)}});
        }
        if (ImGui::MenuItem("Remove Stop", nullptr, false, n > 2)) {
          later("gradient.stop_remove", {{"stop", std::to_string(i)}});
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Reverse Stops")) {
          later("gradient.stops_reverse", {});
        }
        ImGui::EndPopup();
      }
      if (!g_stop_drag_cancelled && ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload(STOP_PAYLOAD, &i, sizeof(i));
        const ImVec2 sw = ImGui::GetCursorScreenPos();
        stop_swatch(ImGui::GetWindowDrawList(), sw + ImVec2(0.0f, 2.0f), sw + ImVec2(h * 1.2f, h - 2.0f), s.color, 2.0f);
        ImGui::Dummy(ImVec2(h * 1.2f, h));
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Stop %d", i + 1);
        ImGui::EndDragDropSource();
      }
      /* Swatch, name, and how far along on the right. */
      const float pad = std::round(h * 0.2f);
      const ImVec2 sw_lo(row_at.x + 8.0f, row_at.y + pad), sw_hi(row_at.x + 8.0f + h * 1.3f, row_at.y + h - pad);
      stop_swatch(rows_dl, sw_lo, sw_hi, s.color, 2.0f);
      rows_dl->AddRect(sw_lo, sw_hi, ui_col(UiColor::ListBack), 2.0f, 0, 1.0f);
      const ImU32 text = picked ? ui_col(picked_row_text(true, false)) : ui_col(UiColor::Text);
      const ImU32 off = picked ? ui_col(picked_row_text(true, true)) : ImGui::GetColorU32(ImGuiCol_TextDisabled);
      char name[32], pct[16];
      std::snprintf(name, sizeof(name), "Stop %d", i + 1);
      std::snprintf(pct, sizeof(pct), "%d%%", int(std::lround(share(i) * 100.0f)));
      const float ty = row_at.y + (h - ImGui::GetTextLineHeight()) * 0.5f;
      rows_dl->AddText(ImVec2(sw_hi.x + std::round(h * 0.35f), ty), text, name);
      rows_dl->AddText(ImVec2(row_at.x + list_w - ImGui::CalcTextSize(pct).x - 8.0f, ty), off, pct);
      ImGui::PopID();
    }

    /* The whole list takes a dragged stop: the gap under the pointer is where its colour goes. */
    if (carrying && !io.KeyAlt) {
      ImGuiWindow *window = ImGui::GetCurrentWindow();
      if (ImGui::BeginDragDropTargetCustom(window->InnerRect, ImGui::GetID("##stops_drop"))) {
        int from = 0;
        std::memcpy(&from, carried->Data, sizeof(from));
        const int gap = std::clamp(int(std::lround((io.MousePos.y - rows_top) / h)), 0, n);
        const int to = gap > from ? gap - 1 : gap;
        if (to != from) {
          const float y = std::round(rows_top + float(gap) * h);
          const float r = std::round(h * 0.15f);
          const ImU32 col = ui_col(UiColor::ListDrop);
          ImDrawList *wdl = ImGui::GetWindowDrawList();
          wdl->AddLine(ImVec2(rows_x + 4.0f + r * 2.0f, y), ImVec2(rows_x + list_w, y), col, 2.0f);
          wdl->AddCircleFilled(ImVec2(rows_x + 4.0f + r, y), r, ui_col(UiColor::ListBack));
          wdl->AddCircle(ImVec2(rows_x + 4.0f + r, y), r, col, 0, 2.0f);
        }
        if (ImGui::AcceptDragDropPayload(STOP_PAYLOAD, ImGuiDragDropFlags_AcceptNoDrawDefaultRect) && to != from) {
          later("gradient.stop_move", {{"stop", std::to_string(from)}, {"to", std::to_string(to)}});
        }
        ImGui::EndDragDropTarget();
      }
    }
  }
  ImGui::PopStyleVar();
  ImGui::EndChild();

  /* Beside it: +, - and a menu of the rest. */
  {
    const float sx = list_min.x + list_outer_w + side_gap;
    float sy = list_min.y;
    ImGui::SetCursorScreenPos(ImVec2(sx, sy));
    if (ui_icon_button("+", "plus", h, h)) {
      later("gradient.stop_add", {});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Add a stop at the picked stop's tick");
    }
    sy += h + style.ItemSpacing.y;
    ImGui::SetCursorScreenPos(ImVec2(sx, sy));
    ImGui::BeginDisabled(n <= 2);
    if (ui_icon_button("-", "minus", h, h)) {
      later("gradient.stop_remove", {});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Remove the picked stop (a gradient keeps at least two)");
    }
    ImGui::EndDisabled();
    sy += h + style.ItemSpacing.y;
    ImGui::SetCursorScreenPos(ImVec2(sx, sy));
    if (ui_button("##stops_more", h, h)) {
      ui_dropdown_open("##stops_more_menu");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Duplicate the picked stop, or reverse the stops");
    }
    ui_icon_centered(ImGui::GetWindowDrawList(), "arrow_down", ImVec2(sx + h * 0.5f, sy + h * 0.5f),
                     std::round(ui_space(12.0f)), ui_col(UiColor::Text));
    if (ImGui::BeginPopup("##stops_more_menu")) {
      if (ImGui::MenuItem("Duplicate Stop")) {
        later("gradient.stop_duplicate", {});
      }
      if (ImGui::MenuItem("Reverse Stops")) {
        later("gradient.stops_reverse", {});
      }
      ImGui::EndPopup();
    }
    ImGui::SetCursorScreenPos(ImVec2(list_min.x, std::max(list_min.y + shown_h, sy + h) + style.ItemSpacing.y));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
  }

  /* --- The picked stop, and the blend from it to the next --------------------------------------------------- */
  if (ImGui::BeginTable("##stop_rows", 2, ImGuiTableFlags_SizingStretchProp)) {
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthStretch, 0.4f);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 0.6f);
    const int picked = std::clamp(g.active_stop, 0, n - 1);
    GradientStop &stop = g.stops[size_t(picked)];
    float rgba[4] = {stop.color.r, stop.color.g, stop.color.b, stop.color.a};
    bool finished = false;
    if (ui_color(C, "Color", rgba, &finished)) {
      stop.color = {rgba[0], rgba[1], rgba[2], rgba[3]};
    }
    if (finished) {
      C.undo->push("Gradient Stop Color", doc);
    }
    ui_row("Opacity", [&](float width) {
      float a = stop.color.a;
      ImGui::SetNextItemWidth(width);
      if (ui_drag_float("##stop_opacity", &a, 0.005f, 0.0f, 1.0f, "%.3f", 0, 0.0f, 1.0f)) {
        stop.color.a = std::clamp(a, 0.0f, 1.0f);
      }
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        C.undo->push("Gradient Stop Opacity", doc);
      }
    });

    ui_group_rule();
    /* The last stop has no span after it: its rows greyed. */
    const bool last = picked + 1 >= n;
    ui_row("Blend", [&](float) {
      if (last) {
        ImGui::TextDisabled("Last stop: no blend after it");
      }
      else {
        ImGui::AlignTextToFramePadding();
        ImGui::Text("To Stop %d", picked + 2);
      }
    });
    GradientStop &span = g.stops[size_t(last ? std::max(0, picked - 1) : picked)];
    ImGui::BeginDisabled(last);
    ui_row("Falloff", [&](float) {
      static const char *const NAMES[] = {"Smooth", "Linear", "Hard"};
      static const char *const IDS[] = {"SMOOTH", "LINEAR", "HARD"};
      static const char *const TIPS[] = {"Smoothly through the stops, with no line where a stop is",
                                         "Evenly from one stop's colour to the next", "At once, at the tick"};
      static const int CORNERS[] = {ImDrawFlags_RoundCornersLeft, ImDrawFlags_RoundCornersNone,
                                    ImDrawFlags_RoundCornersRight};
      for (int k = 0; k < 3; k++) {
        if (k > 0) {
          ImGui::SameLine(0.0f, 1.0f);
        }
        const bool on = !last && int(span.falloff) == k;
        if (ui_joined_text(IDS[k], nullptr, NAMES[k], h, CORNERS[k], on) && !on && !last) {
          later("gradient.span_set", {{"span", std::to_string(picked)}, {"falloff", IDS[k]}});
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("%s", TIPS[k]);
        }
      }
    });
    ui_row("Midpoint", [&](float width) {
      float pct = (last ? 0.5f : span.midpoint) * 100.0f;
      ImGui::SetNextItemWidth(width);
      if (ui_drag_float("##midpoint", &pct, 0.25f, 2.0f, 98.0f, "%.0f%%", 0, 2.0f, 98.0f) && !last) {
        span.midpoint = std::clamp(pct / 100.0f, 0.02f, 0.98f);
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Where along the span its colours meet half way");
      }
      if (ImGui::IsItemDeactivatedAfterEdit() && !last) {
        C.undo->push("Gradient Midpoint", doc);
      }
    });
    ImGui::EndDisabled();
    ImGui::EndTable();
  }

  if (!call.empty()) {
    operator_call(C, call, args);
  }
}

void properties_gradient_tab(Context &C)
{
  Document &doc = *C.document;
  Layer *found = document_active_layer(doc);
  if (!found || !found->is_gradient()) {
    ImGui::TextDisabled("Select a gradient layer.");
    return;
  }
  Layer &layer = *found;
  GradientSettings &g = layer.gradient;
  if (g.stops.size() < 2) {
    return;
  }
  if (layer.locked) {
    ImGui::TextDisabled("The layer is locked.");
    return;
  }
  active_stop_follow_selection(layer);
  const rna::PointerRNA ptr{&layer, &Layer::rna()};
  const char *path = "oanim.data.layers.active";
  const std::string id = std::to_string(layer.id);

  if (ui_panel_begin("Gradient")) {
    ui_prop(C, ptr, "gradient_type", path);
    ui_prop(C, ptr, "gradient_ends", path);
    ui_prop(C, ptr, "gradient_mix", path);
    if (g.type == GradientType::Radial) {
      ui_prop(C, ptr, "gradient_squash", path);
    }
    ui_panel_end();
  }

  stops_section(C, layer);
}

}  // namespace oanim
