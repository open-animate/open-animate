/* The Properties editor's Text tab: a text layer's words, their font and look, and the layout. */

#include "editors/text_panel.hh"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"

#include "data/color_pick.hh"
#include "data/document.hh"
#include "data/material.hh"
#include "data/text.hh"
#include "editors/text_tool.hh"
#include "editors/ui.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "rna/rna.hh"
#include "text/text_layer.hh"
#include "text/text_outline.hh"
#include "ui/ui_colors.hh"
#include "wm/context.hh"

namespace oanim {

/* The stretch the style rows change: the selection while it is being typed in, else all of it. */
static void style_range(const Layer &layer, int *r_from, int *r_to)
{
  uint64_t editing = 0;
  int from = 0, to = 0;
  if (text_tool_editing(&editing, &from, &to) && editing == layer.id && from != to) {
    *r_from = from;
    *r_to = to;
    return;
  }
  *r_from = 0;
  *r_to = text_length(layer.text);
}

static bool contains_nocase(const std::string &text, const char *part)
{
  if (!*part) {
    return true;
  }
  const auto it = std::search(text.begin(), text.end(), part, part + std::strlen(part), [](char a, char b) {
    return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
  });
  return it != text.end();
}

static const char *weight_name(int weight)
{
  static const char *const NAMES[] = {"Thin", "Extra Light", "Light", "Regular", "Medium",
                                      "Semibold", "Bold", "Extra Bold", "Black"};
  return NAMES[std::clamp((weight + 50) / 100 - 1, 0, 8)];
}

/* The words' box last typed in (each Properties editor's Text tab has its own). */
static ImGuiID g_words_box = 0;

bool properties_words_typed()
{
  return g_words_box != 0 && ImGui::GetActiveID() == g_words_box;
}

/* The windows it was last drawn in (one for each Properties editor showing it), on which frame, and whether the eyedropper
 * was picking one of its colours there. */
struct ShownTab {
  ImGuiWindow *window = nullptr;
  int frame = -2;
  bool eyedropper = false;
};
static std::vector<ShownTab> g_tabs;

/* The current window's, new on this frame; those no longer drawn go. */
static ShownTab &tab_drawn()
{
  ImGuiWindow *window = ImGui::GetCurrentWindow();
  const int frame = ImGui::GetFrameCount();
  std::erase_if(g_tabs, [&](const ShownTab &tab) { return tab.window == window || frame - tab.frame > 1; });
  return g_tabs.emplace_back(ShownTab{window, frame, false});
}

static bool any_tab(const std::function<bool(const ShownTab &)> &is)
{
  const int frame = ImGui::GetFrameCount();
  return std::any_of(g_tabs.begin(), g_tabs.end(), [&](const ShownTab &tab) { return frame - tab.frame <= 1 && is(tab); });
}

/* Whether `window` is `tab`, or a child, list or picker of its. */
static bool window_of_tab(const ImGuiWindow *window, const ImGuiWindow *tab)
{
  while (window && window != tab) {
    window = window->ParentWindow;
  }
  return window != nullptr;
}

/* The letters the field in use changes, as they were when it was taken hold of: a click on the canvas leaves the field
 * and drops what is picked there at once, and what was typed still goes where it was meant to. */
struct FieldRange {
  ImGuiWindow *tab = nullptr;
  ImGuiID field = 0;
  uint64_t layer = 0;
  /* The frame it was last in use on: it takes what was typed on the next one at the latest. */
  int frame = -2;
  int from = 0, to = 0;
  bool all = false;
};
static FieldRange g_field;

static void field_range_keep(uint64_t layer, int from, int to, bool all)
{
  const ImGuiContext &g = *ImGui::GetCurrentContext();
  ImGuiWindow *tab = ImGui::GetCurrentWindow();
  if (g.ActiveId == 0 || properties_words_typed() || !window_of_tab(g.ActiveIdWindow, tab)) {
    return;
  }
  if (g_field.tab != tab || g_field.field != g.ActiveId || g_field.layer != layer || g_field.frame < g.FrameCount - 1) {
    g_field = {tab, g.ActiveId, layer, g.FrameCount, from, to, all};
  }
  g_field.frame = g.FrameCount;
}

/* The text as it was when the drag or the colour picker in use began, and as a change through it last left it: each change is
 * made on the first, so the letters picked keep their own values when it is given up, and their colours when only Alpha
 * changes. */
struct TextRest {
  uint64_t layer = 0;
  TextSettings was, now;
  /* The looks of the shared materials its letters have, as they were then too. */
  std::map<uint64_t, Style> looks;
};
static TextRest g_rest;

static std::map<uint64_t, Style> looks_of(const Document &doc, const TextSettings &text)
{
  std::map<uint64_t, Style> looks;
  for (const TextRun &run : text.runs) {
    if (const Material *material = run.material ? material_find(doc, run.material) : nullptr) {
      looks.emplace(material->id, material->style);
    }
  }
  return looks;
}

bool text_panel_hovered()
{
  const ImGuiWindow *hovered = ImGui::GetCurrentContext()->HoveredWindow;
  return any_tab([&](const ShownTab &tab) { return window_of_tab(hovered, tab.window); });
}

bool text_panel_eyedropper()
{
  return any_tab([](const ShownTab &tab) { return tab.eyedropper; });
}

void properties_text_tab(Context &C)
{
  Document &doc = *C.document;
  Layer *found = document_active_layer(doc);
  if (!found || !found->is_text()) {
    ImGui::TextDisabled("Select a text layer.");
    return;
  }
  if (found->locked) {
    ImGui::TextDisabled("The layer is locked.");
    return;
  }
  Layer &layer = *found;
  ShownTab &tab = tab_drawn();
  const rna::PointerRNA ptr{&layer, &Layer::rna()};
  const char *path = "oanim.data.layers.active";

  if (ui_panel_begin("Text")) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TableSetColumnIndex(1);
    std::string body = text_string(layer.text);
    const float h = ImGui::GetTextLineHeight() * std::clamp(float(std::count(body.begin(), body.end(), '\n') + 2), 3.0f, 12.0f);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextMultiline("##body", &body, ImVec2(-FLT_MIN, h))) {
      text_set_string(layer.text, body);
      document_sync_text(doc);
    }
    if (ImGui::IsItemActive()) {
      g_words_box = ImGui::GetItemID();
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      C.undo->push("Edit Text", doc);
    }
    for (const std::string &missing : text_missing_fonts(layer.text)) {
      ImGui::TableNextRow();
      ImGui::TableSetColumnIndex(1);
      ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningWarningText)), "%s isn't installed: another font is drawn",
                         missing.c_str());
    }
    ui_panel_end();
  }

  int from = 0, to = 0;
  style_range(layer, &from, &to);
  const uint64_t layer_id = layer.id;
  const int length = text_length(layer.text);
  const int picked_from = from, picked_to = to;
  if (g_field.tab == ImGui::GetCurrentWindow() && g_field.layer == layer_id && g_field.frame >= ImGui::GetFrameCount() - 1) {
    from = g_field.all ? 0 : std::min(g_field.from, length);
    to = g_field.all ? length : std::min(g_field.to, length);
  }
  /* What it shows: the first selected letter's run (the run after a join, not the one before it). */
  const int run_index = text_run_at(layer.text, from < to ? from + 1 : from);
  TextRun shown = layer.text.runs.empty() ? TextRun() : layer.text.runs[size_t(run_index)];
  /* Changes every run of the range, one undo step when the change is done. */
  const auto restyle = [&](const char *undo_name, bool finished, auto &&change) {
    for (TextRun *run : text_runs_between(layer.text, from, to)) {
      change(*run);
    }
    text_tidy(layer.text);
    document_sync_text(doc);
    if (finished) {
      C.undo->push(undo_name, doc);
    }
  };
  const auto rest_here = [&] { g_rest = {layer_id, layer.text, layer.text, looks_of(doc, layer.text)}; };
  if (g_rest.layer != layer_id || !(g_rest.now == layer.text) ||
      (ImGui::GetCurrentContext()->ActiveId == 0 && ImGui::GetCurrentContext()->OpenPopupStack.empty() &&
       (!(g_rest.was == layer.text) || g_rest.looks != looks_of(doc, layer.text))))
  {
    rest_here();
  }
  /* A value's change is over: the next one, which Tab goes to at once, is made on the text as it is now. (The colour picker's is
   * over only as it closes.) */
  const auto done = [&](const char *undo_name) {
    C.undo->push(undo_name, doc);
    if (ImGui::GetCurrentContext()->OpenPopupStack.empty()) {
      rest_here();
    }
  };
  /* The same while a value is dragged, typed or picked: `put` on each run, none where the value is `same` as the one it began with. */
  const auto restyle_live = [&](bool same, auto &&put) {
    layer.text = g_rest.was;
    if (!same) {
      for (TextRun *run : text_runs_between(layer.text, from, to)) {
        put(*run);
      }
    }
    text_tidy(layer.text);
    document_sync_text(doc);
    g_rest.now = layer.text;
  };
  const int rest_index = text_run_at(g_rest.was, from < to ? from + 1 : from);
  const TextRun rest = g_rest.was.runs.empty() ? TextRun() : g_rest.was.runs[size_t(rest_index)];
  const bool part = from != 0 || to != text_length(layer.text);
  if (ui_panel_begin("Font", part ? "Font: the selected letters" : "Font", 0u)) {
    ui_row("Font", [&](float width) {
      ImGui::SetNextItemWidth(width);
      if (ImGui::BeginCombo("##font", shown.font.c_str(), ImGuiComboFlags_HeightLarge)) {
        static char filter[64] = {};
        if (ImGui::IsWindowAppearing()) {
          filter[0] = '\0';
          ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        ui_input_with_hint("##filter", "Search fonts", filter, sizeof(filter));
        for (const std::string &family : text_font_families()) {
          if (!contains_nocase(family, filter)) {
            continue;
          }
          if (ImGui::Selectable(family.c_str(), family == shown.font)) {
            restyle("Text Font", true, [&](TextRun &r) { r.font = family; });
          }
        }
        ImGui::EndCombo();
      }
    });
    ui_row("Weight", [&](float width) {
      ImGui::SetNextItemWidth(width);
      if (ImGui::BeginCombo("##weight", weight_name(shown.weight))) {
        for (int w = 100; w <= 900; w += 100) {
          if (ImGui::Selectable(weight_name(w), (shown.weight + 50) / 100 * 100 == w)) {
            restyle("Text Weight", true, [&](TextRun &r) { r.weight = w; });
          }
        }
        ImGui::EndCombo();
      }
    });
    ui_checks_row();
    bool italic = shown.italic;
    if (ui_checkbox("Italic", &italic)) {
      restyle("Text Italic", true, [&](TextRun &r) { r.italic = italic; });
    }
    ui_row("Size", [&](float width) {
      float size = shown.size;
      ImGui::SetNextItemWidth(width);
      if (ui_drag_float("##size", &size, 0.001f, 0.001f, 100.0f, "%.3f")) {
        restyle_live(size == rest.size, [&](TextRun &r) { r.size = std::max(size, 1e-4f); });
      }
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        done("Text Size");
      }
    });
    ui_panel_end();
  }

  /* The look, as a shape's: fill and outline, its own colours and width, or a shared material's. */
  const Material *material = material_find(doc, shown.material);
  if (ui_panel_begin("Look", material ? "Look: " + material->name + " (shared)" : std::string("Look: Own look"), 0u)) {
    ui_row("Show", [&](float) {
      bool fill = shown.has_fill, outline = shown.has_outline;
      if (ui_checkbox("Fill", &fill)) {
        restyle("Text Fill", true, [&](TextRun &r) { r.has_fill = fill; });
      }
      ImGui::SameLine(0.0f, ui_space(UI_CHECK_GAP));
      if (ui_checkbox("Outline", &outline)) {
        restyle("Text Outline", true, [&](TextRun &r) { r.has_outline = outline; });
      }
    });
    ui_group_gap();
    ui_row("Material", [&](float width) {
      ImGui::SetNextItemWidth(width);
      if (ImGui::BeginCombo("##material", material ? material->name.c_str() : "Own look")) {
        if (ImGui::Selectable("Own look", !material)) {
          restyle("Unlink Material", true, [&](TextRun &r) {
            if (r.material) {
              r.material_last = material ? material->name : r.material_last;
            }
            r.material = 0;
          });
        }
        for (const Material &m : doc.materials) {
          if (ImGui::Selectable(m.name.c_str(), material && material->id == m.id)) {
            const uint64_t id = m.id;
            const Style style = m.style;
            restyle("Link Material", true, [&](TextRun &r) {
              r.material = id;
              r.style = style;
            });
          }
        }
        ImGui::EndCombo();
      }
    });
    ui_group_gap();
    /* A shared look changes its material, so every shape and text using it changes too. */
    const auto set_look = [&](bool same, auto &&change) {
      if (Material *m = shown.material ? material_find(doc, shown.material) : nullptr) {
        const auto was = g_rest.looks.find(m->id);
        Style style = was != g_rest.looks.end() ? was->second : m->style;
        if (!same) {
          change(style);
        }
        material_set_style(doc, *m, style);
        restyle_live(same, [&](TextRun &r) {
          if (r.material == m->id) {
            r.style = style;
          }
        });
      }
      else {
        restyle_live(same, [&](TextRun &r) { change(r.style); });
      }
    };
    float fill[4] = {shown.style.fill.r, shown.style.fill.g, shown.style.fill.b, shown.style.fill.a};
    bool finished = false;
    if (ui_color(C, "Fill Color", fill, &finished)) {
      const Color now = {fill[0], fill[1], fill[2], fill[3]};
      const bool alpha = ui_color_edit_alpha_only();
      set_look(ui_color_edit_given_back(), [&](Style &s) { s.fill = color_taken(s.fill, rest.style.fill, now, alpha); });
    }
    if (finished) {
      done("Text Fill Color");
    }
    const auto eyedropper_seen = [&](const char *label) {
      ImGui::PushID(label);
      tab.eyedropper |= ui_color_eyedropper_running("##color");
      ImGui::PopID();
    };
    eyedropper_seen("Fill Color");
    float line[4] = {shown.style.line.r, shown.style.line.g, shown.style.line.b, shown.style.line.a};
    finished = false;
    if (ui_color(C, "Line Color", line, &finished)) {
      const Color now = {line[0], line[1], line[2], line[3]};
      const bool alpha = ui_color_edit_alpha_only();
      set_look(ui_color_edit_given_back(), [&](Style &s) { s.line = color_taken(s.line, rest.style.line, now, alpha); });
    }
    if (finished) {
      done("Text Line Color");
    }
    eyedropper_seen("Line Color");
    ui_group_gap();
    ui_row("Line Width", [&](float width) {
      float w = shown.style.line_width;
      ImGui::SetNextItemWidth(width);
      if (ui_drag_float("##line_width", &w, 0.0002f, 0.0f, 1.0f, "%.4f")) {
        set_look(w == rest.style.line_width, [&](Style &s) { s.line_width = std::max(w, 0.0f); });
      }
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        done("Text Line Width");
      }
    });
    ui_panel_end();
  }

  if (ui_panel_begin("Layout")) {
    ui_prop(C, ptr, "text_align", path);
    ui_prop(C, ptr, "text_line_spacing", path);
    ui_prop(C, ptr, "text_letter_spacing", path);
    ui_prop(C, ptr, "text_word_spacing", path);
    ui_prop(C, ptr, "text_shear", path);
    ui_prop(C, ptr, "text_box_width", path);
    ui_prop(C, ptr, "text_dont_auto_key", path);
    ui_panel_end();
  }

  if (ui_panel_begin("Convert")) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(1);
    const float w = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
    if (ImGui::Button("To Vectors", ImVec2(w, 0))) {
      operator_call(C, "text.convert_to_vectors");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Turn the letters into an ordinary vector layer (one way)");
    }
    ImGui::SameLine();
    if (ImGui::Button("To Letters", ImVec2(w, 0))) {
      operator_call(C, "text.convert_to_vectors", {{"split", "LETTERS"}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("A vector layer for each letter, in a group");
    }
    ImGui::SameLine();
    if (ImGui::Button("To Words", ImVec2(w, 0))) {
      operator_call(C, "text.convert_to_vectors", {{"split", "WORDS"}});
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("A vector layer for each word, in a group");
    }
    ui_panel_end();
  }
  field_range_keep(layer_id, picked_from, picked_to, picked_from == 0 && picked_to == length);
}

}  // namespace oanim
