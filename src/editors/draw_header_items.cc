/* The Draw tool's header as a description (draw_header_items.hh): built here once for the viewport's header and the
 * iPad's page alike. */

#include "editors/draw_header_items.hh"

#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>

#include "data/document.hh"
#include "data/vector.hh"
#include "assets/brush_presets.hh"
#include "editors/brush_editor.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "wm/context.hh"

namespace oanim {

using json = nlohmann::json;

namespace {

HeaderItem item(HeaderKind kind, std::string id, std::string label = {}, std::string tip = {})
{
  HeaderItem it;
  it.kind = kind;
  it.id = std::move(id);
  it.label = std::move(label);
  it.tip = std::move(tip);
  return it;
}

/* Text before the next item, which sits 4 pixels after it (as erase_header had them). */
HeaderItem label(std::string id, std::string text)
{
  return item(HeaderKind::Label, std::move(id), std::move(text));
}

HeaderItem after_label(HeaderItem it)
{
  it.gap = 4.0f;
  it.gap_dpi = true;
  return it;
}

HeaderItem bar(std::string id, std::string key, float *v, float min, float max, std::string format, std::string tip)
{
  HeaderItem it = item(HeaderKind::Bar, std::move(id), std::move(format), std::move(tip));
  it.key = std::move(key);
  it.value = *v;
  it.min = min;
  it.max = max;
  it.set = [v](float x) { *v = x; };
  return it;
}

HeaderItem check(std::string id, std::string key, bool *v, std::string label, std::string tip, bool enabled = true)
{
  HeaderItem it = item(HeaderKind::Check, std::move(id), std::move(label), std::move(tip));
  it.key = std::move(key);
  it.on = *v;
  it.enabled = enabled;
  it.press = [v]() { *v = !*v; };
  return it;
}

HeaderItem choice(std::string id, std::string key, std::vector<HeaderOption> options, int current,
                  std::function<void(int)> choose)
{
  HeaderItem it = item(HeaderKind::Choice, std::move(id));
  it.key = std::move(key);
  it.options = std::move(options);
  it.current = current;
  it.choose = std::move(choose);
  return it;
}

std::string quoted(const char *name)
{
  return json(name).dump();
}

/* The eraser's own choices (EraseSettings): what it erases, how much of a line goes and where a cut line ends. */
void erase_items(ToolSettings &ts, std::vector<HeaderItem> &out)
{
  EraseSettings &erase = ts.ink.erase;
  out.push_back(label("erase_what_label", "Erase"));
  out.push_back(after_label(choice("erase_what", "erase",
                                   {{"Lines", "", "Erases lines (outlines and strokes)", quoted("LINES")},
                                    {"Fills", "", "Erases fills, cutting the brushed area out of them", quoted("FILLS")},
                                    {"Both", "", "Erases lines and fills together, as a raster eraser would",
                                     quoted("BOTH")}},
                                   int(erase.what), [&erase](int i) { erase.what = EraseWhat(i); })));
  if (erase.lines()) {
    out.push_back(label("erase_line_label", "Line"));
    out.push_back(after_label(choice(
        "erase_line", "erase_line",
        {{"Touched", "erase_touched", "Touched Part: only what the eraser passes over", quoted("TOUCHED")},
         {"Whole", "erase_whole", "Whole Line: every line it touches goes whole", quoted("WHOLE")},
         {"To Crossings", "erase_crossings",
          "To Crossings: the touched piece goes, out to the nearest crossings",
          quoted("TO_CROSSINGS")}},
        int(erase.line), [&erase](int i) { erase.line = EraseLine(i); })));
    if (erase.line == EraseLine::ToCrossings) {
      out.push_back(label("erase_crossings_label", "Crossings"));
      out.push_back(after_label(choice(
          "erase_crossings", "erase_crossings_all_layers",
          {{"This Layer", "", "Only lines in the same drawing count as crossings", "false"},
           {"All Layers", "", "Lines in every shown layer count as crossings", "true"}},
          erase.crossings_all_layers ? 1 : 0, [&erase](int i) { erase.crossings_all_layers = i == 1; })));
    }
    if (erase.line == EraseLine::Touched) {
      out.push_back(label("erase_ends_label", "Ends"));
      out.push_back(after_label(choice(
          "erase_ends", "erase_ends",
          {{"Round", "", "Cut ends take the line's round caps", quoted("ROUND")},
           {"Eraser Edge", "",
            "Cut ends taper to the eraser's edge",
            quoted("ERASER_EDGE")}},
          int(erase.ends), [&erase](int i) { erase.ends = EraseEnds(i); })));
    }
  }
  HeaderItem selected = item(HeaderKind::Toggle, "erase_selected", "Selected Only", "Erase only the selected shapes");
  selected.key = "erase_selected";
  selected.on = ts.draw_erase_selected;
  selected.send = selected.on ? "false" : "true";
  selected.press = [&ts]() { ts.draw_erase_selected = !ts.draw_erase_selected; };
  out.push_back(std::move(selected));
}

/* The Advanced dropdown of the pens that have no brush (the Fill Pen, the erasers' own Advanced is none): their
 * pressure, dynamics and nib. The Stroke Pen's are its brush's Drawing settings (Brush Settings). */
HeaderItem advanced_dropdown(ToolSettings &ts)
{
  InkSettings &ink = ts.ink;
  HeaderItem d = item(HeaderKind::Dropdown, "draw_advanced", "Advanced", "Pressure, dynamics and the nib");
  HeaderItem pressure = item(HeaderKind::Folder, "draw_pressure", "Pressure");
  pressure.children.push_back(check("size_by_pressure", "use_pressure", &ink.use_pressure, "Size by Pressure",
                                    "Pen pressure sets the size, with Use Pressure on"));
  HeaderItem curve = item(HeaderKind::Curve, "pressure_curve", "",
                          "Pen pressure (across) to size (up)");
  curve.key = "pressure_curve";
  curve.a = ink.pressure_curve_a;
  curve.b = ink.pressure_curve_b;
  curve.linear = true;
  curve.set_curve = [&ink](float2 a, float2 b) {
    ink.pressure_curve_a = a;
    ink.pressure_curve_b = b;
  };
  pressure.children.push_back(std::move(curve));
  pressure.children.push_back(bar("min_size", "min_size", &ink.min_size, 0.0f, 1.0f, "Min Size %.2f",
                                  "The thinnest the line gets, as a part of its width"));
  d.children.push_back(std::move(pressure));
  HeaderItem dynamics = item(HeaderKind::Folder, "draw_dynamics", "Dynamics");
  dynamics.children.push_back(bar("speed_width", "speed_width", &ink.speed_width, -1.0f, 1.0f, "Width / Speed %.2f",
                                  "Above 0 a fast pen draws thinner, below 0 a slow one does"));
  dynamics.children.push_back(bar("tilt_width", "tilt_width", &ink.tilt_width, 0.0f, 1.0f, "Width / Tilt %.2f",
                                  "A leaning pen draws wider, as the side of a pencil"));
  d.children.push_back(std::move(dynamics));
  HeaderItem nib = item(HeaderKind::Folder, "draw_nib", "Nib");
  nib.children.push_back(bar("nib_angle", "nib_angle", &ink.nib_angle, 0.0f, 180.0f, "Angle %.0f\xc2\xb0",
                             "The way the flat nib is held, from across, anticlockwise"));
  nib.children.push_back(bar("nib_direction", "nib_direction", &ink.nib_direction, 0.0f, 1.0f, "Width / Direction %.2f",
                             "How much thinner the line is along the nib's edge than across it"));
  d.children.push_back(std::move(nib));
  return d;
}

/* The Options dropdown at the strip's right end: what every pen shares, and how the tool makes points of a line
 * (Fidelity) and measures its size (Size Unit). */
HeaderItem options_dropdown(Context &C, ToolSettings &ts)
{
  const DrawMode mode = ts.draw_mode;
  const bool lines = mode == DrawMode::Freehand;
  HeaderItem d = item(HeaderKind::Dropdown, "draw_options", "Options",
                      "Line, paint and cursor options");
  std::vector<HeaderItem> &out = d.children;
  out.push_back(item(HeaderKind::Section, "options_line", "Line"));
  if (mode != DrawMode::Pen) {
    InkSettings &ink = ts.ink;
    /* A line has a point for each of the pen's samples; a fill's edge is fitted to the hand. */
    if (draw_mode_paints(mode)) {
      out.push_back(bar("fidelity", "fidelity", &ink.fidelity, 0.0f, 1.0f, "Fidelity %.2f",
                        "How closely a fill's edge follows the hand"));
    }
    out.push_back(label("size_unit_label", "Size Unit"));
    HeaderItem view = item(HeaderKind::Toggle, "size_unit_view", "View",
                           "Size is on screen: the line looks as wide at any zoom");
    view.key = "size_view";
    view.on = ink.size_view;
    view.send = "true";
    view.same_line = true;
    view.press = [&ink]() { ink.size_view = true; };
    out.push_back(std::move(view));
    HeaderItem scene = item(HeaderKind::Toggle, "size_unit_scene", "Scene",
                            "Size is in the drawing: the line grows as you zoom in");
    scene.key = "size_view";
    scene.on = !ink.size_view;
    scene.send = "false";
    scene.same_line = true;
    scene.gap = 1.0f;
    scene.press = [&ink]() { ink.size_view = false; };
    out.push_back(std::move(scene));
  }
  out.push_back(check("close_fill", "fill", &ts.draw_fill,
                      mode == DrawMode::Pen ? "Close and Fill (Auto Fill)" : "Close and Fill",
                      "A stroke ending where it started closes and fills"));
  if (mode == DrawMode::Pen) {
    out.push_back(check("pen_join", "pen_join", &ts.pen_join, "Join Points",
                        "A point put on an existing one joins it"));
  }
  out.push_back(check("weld", "weld", &ts.draw_weld, "Weld Ends",
                      "A stroke's ends join a point they finish on, so the two move together", lines));
  out.push_back(check("trim", "trim", &ts.draw_trim, "Trim Overshoots",
                      "A stroke's ends past the last line they crossed go, on lifting", lines));
  out.push_back(check("hold_shape", "hold_shape", &ts.draw_hold_shape, "Hold to Shape",
                      "Hold the pen still at a line's end to make it straight or an ellipse",
                      lines));
  out.push_back(item(HeaderKind::Section, "options_paint", "Paint"));
  {
    /* With lines picked, theirs (the first one's shown): each line keeps the setting it was drawn with. */
    bool inside = ts.draw_stay_inside_line_art;
    int picked = 0;
    for (Layer *layer : editable_layers(C)) {
      const std::vector<bool> sel = drawing_selected_shapes(layer->drawing);
      for (size_t s = 0; s < sel.size(); s++) {
        if (sel[s]) {
          inside = picked == 0 ? layer->drawing.shapes[s].style.brush.stay_inside_line_art : inside;
          picked++;
        }
      }
    }
    HeaderItem stay = item(HeaderKind::Check, "stay_inside_line_art", "Stay Inside Line Art",
                           picked > 0 ? "Paint only inside the Line Art around where the stroke starts.\n"
                                        "Set for the selected lines too"
                                      : "Paint only inside the Line Art around where the stroke starts");
    stay.key = "stay_inside_line_art";
    stay.on = inside;
    stay.press = [&C, &ts, inside, picked]() {
      ts.draw_stay_inside_line_art = !inside;
      draw_brush_sync(ts);
      if (picked > 0) {
        operator_call(C, "brush.setting_set", {{"setting", "stayInsideLineArt"}, {"value", inside ? "0" : "1"}});
      }
    };
    out.push_back(std::move(stay));
  }
  out.push_back(item(HeaderKind::Section, "options_cursor", "Cursor"));
  out.push_back(check("cursor_circle", "cursor_circle", &ts.draw_cursor_circle, "Width Circle",
                      "Show the size as a circle round the mouse"));
  return d;
}

/* Use Pressure, as the timeline's Auto Keying: the toggle joined to an arrow opening its popover: the Pen Pressure
 * curve, over each brush's own, and Mouse Pressure. */
HeaderItem pressure_buttons(ToolSettings &ts)
{
  HeaderItem p = item(HeaderKind::Pressure, "use_pressure", "",
                      "Use Pressure\nPen pressure sets the size and opacity");
  p.key = "tool_pressure";
  p.on = ts.draw_pressure;
  p.send = p.on ? "false" : "true";
  p.press = [&ts]() { ts.draw_pressure = !ts.draw_pressure; };
  p.children.push_back(item(HeaderKind::Note, "pen_pressure_label", "Pen Pressure"));
  HeaderItem curve = item(HeaderKind::Curve, "tool_pressure_curve", "",
                          "Pen pressure (across) to the pressure brushes read (up)");
  curve.key = "tool_pressure_curve";
  curve.a = ts.draw_pressure_curve_a;
  curve.b = ts.draw_pressure_curve_b;
  curve.set_curve = [&ts](float2 a, float2 b) {
    ts.draw_pressure_curve_a = a;
    ts.draw_pressure_curve_b = b;
  };
  p.children.push_back(std::move(curve));
  HeaderItem note = item(HeaderKind::Note, "pen_pressure_note", "Applies on top of each brush's own pressure curve.");
  note.same_line = true;
  note.width = 5.5f;
  p.children.push_back(std::move(note));
  p.children.push_back(item(HeaderKind::Space, "mouse_pressure_space"));
  p.children.push_back(item(HeaderKind::Note, "mouse_pressure_label", "Mouse Pressure"));
  p.children.push_back(choice(
      "mouse_pressure", "mouse_pressure",
      {{"None", "", "The mouse draws at full pressure", quoted("NONE")},
       {"Faster = Heavier", "", "The faster the mouse moves, the harder it presses",
        quoted("FASTER_HEAVIER")},
       {"Faster = Lighter", "",
        "The faster the mouse moves, the lighter it presses",
        quoted("FASTER_LIGHTER")}},
      int(ts.draw_mouse_pressure), [&ts](int i) { ts.draw_mouse_pressure = MousePressure(i); }));
  return p;
}

HeaderItem swatch(std::string id, std::string key, Color &color, std::string tip)
{
  HeaderItem it = item(HeaderKind::Swatch, std::move(id), "", std::move(tip));
  it.key = std::move(key);
  it.color = color;
  it.set_color = [&color](const Color &c) { color = c; };
  return it;
}

/* Brush Options, after Stabilization, shown only for a brush with something there: the colour of each brush layer
 * whose Layer Color is on (Brush Settings turns it on and sets its Strength and Color Blend), for the lines drawn
 * next (each line keeps its own), and Reset back to the brush preset's colours. Changing them doesn't change the
 * preset. */
HeaderItem brush_options_dropdown(Document &doc, ToolSettings &ts)
{
  BrushSettings &brush = ts.style.brush;
  HeaderItem d = item(HeaderKind::Dropdown, "brush_options", "Brush Options",
                      "Layer Colors: the brush's layer colours, for the lines drawn next");
  std::vector<HeaderItem> &out = d.children;
  out.push_back(item(HeaderKind::Section, "layer_colors_section", "Layer Colors"));
  const int count = 1 + int(brush.dual.tip.size());
  for (int i = 0; i < count; i++) {
    BrushSettings &layer = i == 0 ? brush : brush.dual.tip[size_t(i - 1)];
    if (!layer.layer_color_on) {
      continue;
    }
    const std::string n = std::to_string(i);
    const std::string name = count == 1 ? std::string("Color") :
                             i == 0     ? std::string("Base") :
                                          "Layer " + std::to_string(i + 1) +
                                              (layer.name.empty() ? "" : ": " + layer.name);
    d.swatches.push_back({layer.layer_color_r, layer.layer_color_g, layer.layer_color_b, 1.0f});
    out.push_back(label("layer_color_label" + n, name));
    HeaderItem sw = item(HeaderKind::Swatch, "layer_color" + n, "", "The colour this brush layer's stamps take");
    sw.color = {layer.layer_color_r, layer.layer_color_g, layer.layer_color_b, 1.0f};
    sw.same_line = true;
    sw.set_color = [&layer](const Color &c) {
      layer.layer_color_r = std::clamp(c.r, 0.0f, 1.0f);
      layer.layer_color_g = std::clamp(c.g, 0.0f, 1.0f);
      layer.layer_color_b = std::clamp(c.b, 0.0f, 1.0f);
    };
    out.push_back(std::move(sw));
  }
  out.push_back(item(HeaderKind::Space, "brush_options_space"));
  const BrushSettings *saved = brush_preset_settings_find(doc, brush.preset);
  HeaderItem reset = item(HeaderKind::Toggle, "layer_colors_reset", "Reset",
                          saved ? "Back to the colours the brush was saved with" :
                                  "Only a brush loaded from a preset has colours to go back to");
  reset.enabled = saved && !brush_layer_color_rgbs_same(*saved, brush);
  reset.send = "true";
  reset.press = [&doc, &brush]() {
    if (const BrushSettings *saved = brush_preset_settings_find(doc, brush.preset)) {
      brush_layer_color_rgbs_copy(*saved, brush);
    }
  };
  out.push_back(std::move(reset));
  return d;
}

}  // namespace

DrawHeader draw_header_items(Context &C)
{
  const Document &doc = *C.document;
  ToolSettings &ts = C.wm->tool_settings;
  const DrawMode mode = ts.draw_mode;
  const bool bezier = mode == DrawMode::Pen, fill_pen = mode == DrawMode::FillPen, eraser = draw_mode_cuts(mode);
  draw_brush_sync(ts);
  DrawHeader header;
  std::vector<HeaderItem> &left = header.left;
  if (!fill_pen && !eraser) {
    left.push_back(item(HeaderKind::Brush, "draw_brush", brush_shown_name(doc, ts.style.brush),
                        "The line brush: " + brush_shown_name(doc, ts.style.brush)));
  }
  {
    /* The line's width in pixels of the document's height (as the Shape tool's Width), or with Size Unit View its
     * width on screen. An eraser's has its pressure toggle joined, the brush pens' is their brush's (its dynamics). */
    const bool view = ts.ink.size_view;
    const float units_to_pixels = float(doc.height) * 0.5f;
    HeaderItem size = item(HeaderKind::Size, "draw_size", view ? "Size %.1f px on screen" : "Size %.1f px",
                           view                     ? "How wide the line is on screen, at any zoom (F)"
                           : draw_mode_paints(mode) ? "How wide the brush is, in pixels of the document's height (F)"
                                                    : "How wide the line is, in pixels of the document's height (F)");
    size.key = "size_px";
    size.value = view ? ts.ink.view_size : draw_width(ts, mode) * units_to_pixels;
    size.min = 0.0f;
    size.max = 500.0f;
    size.speed = 0.1f;
    size.slider = false;
    size.width = eraser ? 6.0f : 5.0f;
    size.set = [&ts, mode, view, units_to_pixels](float px) {
      if (view) {
        ts.ink.view_size = px;
      }
      else {
        draw_width(ts, mode) = px / units_to_pixels;
      }
    };
    if (!view) {
      size.keep = "size";
    }
    if (eraser) {
      size.pressure = true;
      size.pressure_on = ts.ink.use_pressure;
      size.pressure_key = "use_pressure";
      size.pressure_tip = "Pen pressure sets the size";
      size.pressure_press = [&ts]() { ts.ink.use_pressure = !ts.ink.use_pressure; };
    }
    left.push_back(std::move(size));
  }
  if (!eraser) {
    /* Pen pressure's say in the size and opacity is the brush's (Brush Settings), and whether it has any at all
     * Use Pressure's, at the strip's right end. */
    float &alpha = fill_pen ? ts.style.fill.a : ts.style.line.a;
    HeaderItem opacity = item(HeaderKind::Number, "opacity", "Opacity %.2f",
                              fill_pen ? "How solid the fill is (Shift F)" : "How solid the line is (Shift F)");
    opacity.key = "opacity";
    opacity.value = alpha;
    opacity.width = 4.6f;
    opacity.keep = "opacity";
    opacity.set = [&alpha](float v) { alpha = v; };
    left.push_back(std::move(opacity));
  }
  if (const Layer *active = document_active_layer(*C.document); active && active->is_raster() && mode == DrawMode::Freehand)
  {
    /* On a raster layer the brush lays paint down or takes it away. */
    left.push_back(choice("raster_erase", "raster_erase",
                          {{"Paint", "", "The brush lays paint down (Ctrl or the pen's eraser: erase)",
                            "false"},
                           {"Erase", "",
                            "The brush takes paint away (Ctrl or the pen's eraser: paint)",
                            "true"}},
                          ts.raster_erase ? 1 : 0, [&ts](int i) { ts.raster_erase = i == 1; }));
  }
  if (bezier) {
    HeaderItem fill = item(HeaderKind::Toggle, "auto_fill", "Auto Fill", "Fill curves closed on their first point");
    fill.key = "fill";
    fill.on = ts.draw_fill;
    fill.send = fill.on ? "false" : "true";
    fill.press = [&ts]() { ts.draw_fill = !ts.draw_fill; };
    left.push_back(std::move(fill));
  }
  else {
    /* The Stroke Pen's stabilizer is its brush's window of samples; the rest of how it draws is in the brush's
     * Drawing settings. */
    if (mode == DrawMode::Freehand) {
      HeaderItem s = item(HeaderKind::Number, "stabilize_window", "Stabilization %d",
                          "How many of the pen's newest samples the line averages");
      s.key = "stabilize_window";
      s.value = float(ts.style.brush.stabilize_window);
      s.max = 100.0f;
      s.integer = true;
      s.width = 6.2f;
      s.keep = "stabilize";
      s.set = [&ts](float v) { ts.style.brush.stabilize_window = std::clamp(int(std::lround(v)), 0, 100); };
      left.push_back(std::move(s));
      if (brush_layer_colors_any(ts.style.brush)) {
        left.push_back(brush_options_dropdown(*C.document, ts));
      }
    }
    else {
      HeaderItem s = item(HeaderKind::Number, "stabilize", "Stabilization %.0f%%",
                          "How far the line trails the pen, smoothing a shaky hand");
      s.key = "stabilization";
      s.value = draw_ink(ts).stabilization * 100.0f;
      s.max = 100.0f;
      s.scale = 100.0f;
      s.width = 6.2f;
      s.set = [&ts](float percent) {
        InkSettings ink = draw_ink(ts);
        const InkSettings before = ink;
        ink.stabilization = std::clamp(percent / 100.0f, 0.0f, 1.0f);
        if (!(ink == before)) {
          draw_ink_set(ts, ink);
        }
      };
      left.push_back(std::move(s));
    }
    /* An eraser (every one picked in the Layers editor is cut): what it takes and how, after Stabilization; it has
     * no Advanced. */
    if (eraser) {
      erase_items(ts, left);
    }
    else if (mode != DrawMode::Freehand) {
      left.push_back(advanced_dropdown(ts));
    }
  }
  /* The strip at the header's right end, shared by every pen: Use Pressure (but with the Bezier Pen, which has
   * none), Options, then the line's colour and, while Close and Fill is on or with the Fill Pen, the fill's. */
  std::vector<HeaderItem> &right = header.right;
  if (mode != DrawMode::Pen) {
    right.push_back(pressure_buttons(ts));
  }
  right.push_back(options_dropdown(C, ts));
  right.back().gap = 6.0f;
  right.push_back(swatch("line_color", "line_color", ts.style.line, "Line colour, for every pen"));
  right.back().gap = 6.0f;
  if (ts.draw_fill || fill_pen) {
    right.push_back(swatch("fill_color", "fill_color", ts.style.fill,
                           fill_pen ? "The colour the Fill Pen paints" : "Fill colour, for strokes that close"));
    right.back().gap = 2.0f;
  }
  return header;
}

namespace {

const char *kind_name(HeaderKind kind)
{
  switch (kind) {
    case HeaderKind::Brush: return "brush";
    case HeaderKind::Size: return "size";
    case HeaderKind::Number: return "number";
    case HeaderKind::Bar: return "bar";
    case HeaderKind::Choice: return "choice";
    case HeaderKind::Toggle: return "toggle";
    case HeaderKind::Check: return "check";
    case HeaderKind::Label: return "label";
    case HeaderKind::Note: return "note";
    case HeaderKind::Section: return "section";
    case HeaderKind::Space: return "space";
    case HeaderKind::Folder: return "folder";
    case HeaderKind::Dropdown: return "dropdown";
    case HeaderKind::Curve: return "curve";
    case HeaderKind::Swatch: return "swatch";
    case HeaderKind::Pressure: return "pressure";
  }
  return "label";
}

/* A number written as it reads, without float noise (0.3 not 0.30000001192092896). */
double tidy(float v)
{
  return std::round(double(v) * 1e6) / 1e6;
}

json item_json(const HeaderItem &it)
{
  json j;
  j["kind"] = kind_name(it.kind);
  j["id"] = it.id;
  if (!it.key.empty()) {
    j["key"] = it.key;
  }
  if (!it.label.empty()) {
    j["label"] = it.label;
  }
  if (!it.tip.empty()) {
    j["tip"] = it.tip;
  }
  if (it.width > 0.0f) {
    j["width"] = tidy(it.width);
  }
  if (it.same_line) {
    j["same_line"] = true;
  }
  if (!it.enabled) {
    j["enabled"] = false;
  }
  for (const Color &c : it.swatches) {
    j["swatches"].push_back({tidy(c.r), tidy(c.g), tidy(c.b)});
  }
  if (!it.keep.empty()) {
    j["keep"] = it.keep;
  }
  switch (it.kind) {
    case HeaderKind::Size:
    case HeaderKind::Number:
    case HeaderKind::Bar:
      j["value"] = tidy(it.value);
      j["min"] = tidy(it.min);
      j["max"] = tidy(it.max);
      j["speed"] = tidy(it.speed);
      j["scale"] = tidy(it.scale);
      j["integer"] = it.integer;
      j["slider"] = it.kind == HeaderKind::Bar || it.slider;
      if (it.pressure) {
        j["pressure"] = {{"on", it.pressure_on}, {"key", it.pressure_key}, {"tip", it.pressure_tip}};
      }
      break;
    case HeaderKind::Toggle:
    case HeaderKind::Pressure:
      j["on"] = it.on;
      if (!it.send.empty()) {
        j["send"] = json::parse(it.send);
      }
      break;
    case HeaderKind::Check:
      j["on"] = it.on;
      break;
    case HeaderKind::Choice: {
      json options = json::array();
      for (const HeaderOption &o : it.options) {
        json oj = {{"label", o.label}, {"value", json::parse(o.value)}};
        if (!o.icon.empty()) {
          oj["icon"] = o.icon;
        }
        if (!o.tip.empty()) {
          oj["tip"] = o.tip;
        }
        options.push_back(std::move(oj));
      }
      j["options"] = std::move(options);
      j["current"] = it.current;
      break;
    }
    case HeaderKind::Swatch:
      j["value"] = {tidy(it.color.r), tidy(it.color.g), tidy(it.color.b), tidy(it.color.a)};
      break;
    case HeaderKind::Curve:
      j["value"] = {tidy(it.a.x), tidy(it.a.y), tidy(it.b.x), tidy(it.b.y)};
      if (it.linear) {
        /* What Linear puts it back to. */
        const InkSettings even;
        j["linear"] = {tidy(even.pressure_curve_a.x), tidy(even.pressure_curve_a.y), tidy(even.pressure_curve_b.x),
                       tidy(even.pressure_curve_b.y)};
      }
      break;
    default:
      break;
  }
  if (!it.children.empty()) {
    json children = json::array();
    for (const HeaderItem &c : it.children) {
      children.push_back(item_json(c));
    }
    j["children"] = std::move(children);
  }
  return j;
}

}  // namespace

namespace {

const HeaderItem *item_find(const std::vector<HeaderItem> &items, const std::string &id)
{
  for (const HeaderItem &it : items) {
    if (it.id == id) {
      return &it;
    }
    if (const HeaderItem *found = item_find(it.children, id)) {
      return found;
    }
  }
  return nullptr;
}

/* `n` finite numbers from a JSON array, each held to 0-1. */
bool unit_numbers(const json &j, int n, float *out)
{
  if (!j.is_array() || int(j.size()) != n) {
    return false;
  }
  for (int i = 0; i < n; i++) {
    if (!j[size_t(i)].is_number() || !std::isfinite(j[size_t(i)].get<double>())) {
      return false;
    }
    out[i] = std::clamp(j[size_t(i)].get<float>(), 0.0f, 1.0f);
  }
  return true;
}

}  // namespace

std::string draw_header_apply(Context &C, const std::string &id, const std::string &value)
{
  const json j = json::parse(value, nullptr, false);
  if (j.is_discarded()) {
    return "the value isn't JSON";
  }
  const DrawHeader header = draw_header_items(C);
  const bool pressure = id.size() > 9 && id.compare(id.size() - 9, 9, ".pressure") == 0;
  const std::string name = pressure ? id.substr(0, id.size() - 9) : id;
  const HeaderItem *it = item_find(header.left, name);
  it = it ? it : item_find(header.right, name);
  if (!it) {
    return "the header has no '" + name + "' now";
  }
  if (!it->enabled) {
    return "'" + name + "' is off for this pen";
  }
  if (pressure) {
    if (!it->pressure || !j.is_boolean()) {
      return "'" + name + "' has no pressure toggle to set to true or false";
    }
    if (j.get<bool>() != it->pressure_on) {
      it->pressure_press();
    }
    return {};
  }
  switch (it->kind) {
    case HeaderKind::Size:
    case HeaderKind::Number:
    case HeaderKind::Bar: {
      if (!j.is_number() || !std::isfinite(j.get<double>())) {
        return "'" + name + "' takes a finite number";
      }
      float v = std::clamp(j.get<float>(), it->min, it->max);
      if (it->integer) {
        v = std::round(v);
      }
      it->set(v);
      return {};
    }
    case HeaderKind::Toggle:
    case HeaderKind::Check:
    case HeaderKind::Pressure:
      if (!j.is_boolean()) {
        return "'" + name + "' takes true or false";
      }
      if (j.get<bool>() != it->on) {
        it->press();
      }
      return {};
    case HeaderKind::Choice: {
      if (!j.is_number_integer() || j.get<int>() < 0 || j.get<int>() >= int(it->options.size())) {
        return "'" + name + "' takes an option's place, 0 to " + std::to_string(int(it->options.size()) - 1);
      }
      if (j.get<int>() != it->current) {
        it->choose(j.get<int>());
      }
      return {};
    }
    case HeaderKind::Curve: {
      float v[4];
      if (!unit_numbers(j, 4, v)) {
        return "'" + name + "' takes four numbers";
      }
      it->set_curve({v[0], v[1]}, {v[2], v[3]});
      return {};
    }
    case HeaderKind::Swatch: {
      float v[4];
      if (!unit_numbers(j, 4, v)) {
        return "'" + name + "' takes four numbers";
      }
      it->set_color({v[0], v[1], v[2], v[3]});
      return {};
    }
    default:
      return "'" + name + "' takes no value";
  }
}

std::string draw_header_json(const DrawHeader &header)
{
  json j = {{"left", json::array()}, {"right", json::array()}};
  for (const HeaderItem &it : header.left) {
    j["left"].push_back(item_json(it));
  }
  for (const HeaderItem &it : header.right) {
    j["right"].push_back(item_json(it));
  }
  return j.dump();
}

}  // namespace oanim
