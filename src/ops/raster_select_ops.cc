/* The raster selection's operators (data/raster_mask.hh): making it (Box, Lasso, Magic Wand), changing it, and what is
 * done to the pixels it holds. Places are the document's pixels from the camera frame's top left corner, y down. */

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

#include "core/log.hh"
#include "anim/deform.hh"
#include "anim/edit_pose.hh"
#include "data/document.hh"
#include "data/layer.hh"
#include "data/raster_mask.hh"
#include "data/raster_trace.hh"
#include "gpu/raster_wand.hh"
#include "anim/edit_frame_zero.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"

namespace oanim {

static Layer *active_raster(Context &C)
{
  Layer *layer = C.document ? document_active_layer(*C.document) : nullptr;
  return layer && layer->is_raster() ? layer : nullptr;
}

static bool raster_poll(Context &C)
{
  return active_raster(C) != nullptr;
}

static bool selection_poll(Context &C)
{
  return active_raster(C) && C.document->raster_selection;
}

/* Whether the active layer's pixels can be changed here, saying why not. */
bool raster_pixels_editable(Context &C, const Layer &layer)
{
  const Document &doc = *C.document;
  /* Edit is on already: what still refuses here has no way to frame 0 from another frame, so ` would be no help. */
  const std::string setup = doc.frame_current != FRAME_POSE && document_edits_drawing(doc) ?
                                "This works on the drawing on frame 0 only: here, paint, fill, clear or copy its pixels" :
                                setup_only_text(doc, "change pixels", doc.frame_current == FRAME_POSE || !doc.edit_frame_zero);
  const char *why = C.document->frame_current != 0 ? setup.c_str()
                    : layer.locked                 ? "The layer is locked: unlock it in the Layers editor"
                    : !layer.shown()               ? "The layer is hidden: show it in the Layers editor"
                                                   : nullptr;
  if (why) {
    report_banner(ReportType::Warning, why);
  }
  return !why;
}

/* The grid a pick is made on: a new selection's pixels are the document's, one joined to another is on that one's. */
float raster_pick_pixel_size(const Document &doc, RasterMaskMode mode)
{
  return mode != RasterMaskMode::New && doc.raster_selection ? doc.raster_selection->pixel_size
                                                             : raster_mask_pixel_size(doc);
}

float2 raster_pick_point(const Document &doc, float pixel_size, float2 p)
{
  const float s = raster_mask_pixel_size(doc) / pixel_size;
  return {(p.x - float(doc.width) * 0.5f) * s, (float(doc.height) * 0.5f - p.y) * s};
}

static const std::pair<const char *, const char *> MODES[] = {{"NEW", "New"},
                                                              {"ADD", "Add"},
                                                              {"SUBTRACT", "Subtract"},
                                                              {"INVERT", "Invert"},
                                                              {"INTERSECT", "Intersect"}};
static const std::pair<const char *, const char *> SAMPLES[] = {
    {"ACTIVE", "Active Layer"}, {"ALL", "All Layers"}, {"LINE_ART", "Line Art Layers"}};

const char *raster_mode_identifier(RasterMaskMode mode)
{
  return MODES[int(mode)].first;
}

/* An enum argument as its place among `items`; `fallback` when it wasn't given, -1 (saying so) when it isn't one. */
template<size_t N>
static int arg_enum(Context &C, const char *name, const std::pair<const char *, const char *> (&items)[N], int fallback)
{
  const std::string value = op_arg(C, name);
  if (value.empty()) {
    return fallback;
  }
  for (size_t i = 0; i < N; i++) {
    if (value == items[i].first) {
      return int(i);
    }
  }
  report(ReportType::Error, std::string("Unknown ") + name + " '" + value + "'");
  return -1;
}

static int arg_mode(Context &C)
{
  return arg_enum(C, "mode", MODES, int(C.wm->tool_settings.raster_mode));
}

static std::string number(float v)
{
  char text[32];
  std::snprintf(text, sizeof(text), "%g", double(v));
  return text;
}

static bool arg_bool_or(Context &C, const char *name, bool fallback)
{
  return op_has_arg(C, name) ? op_arg_bool(C, name) : fallback;
}

/* The selection made so; a pick that leaves everything as it was still counts (its options can be changed). */
static OpStatus selected(Context &C, RasterMaskPtr mask)
{
  C.document->raster_selection = std::move(mask);
  return OpStatus::Finished;
}

static OpProperty int_property(const char *name, const char *label, const char *description, int fallback, int min,
                               int max)
{
  OpProperty p;
  p.name = name;
  p.label = label;
  p.description = description;
  p.kind = OpProperty::Kind::Int;
  p.fallback = std::to_string(fallback);
  p.min = float(min);
  p.max = float(max);
  p.step = 0.1f;
  return p;
}

static OperatorType operator_type(const char *idname, const char *name, const char *description,
                                  std::function<bool(Context &)> poll, std::function<OpStatus(Context &)> exec)
{
  OperatorType ot;
  ot.idname = idname;
  ot.name = name;
  ot.description = description;
  ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  ot.poll = std::move(poll);
  ot.exec = std::move(exec);
  return ot;
}

/* The last raster.select_box: what it joined, and how. */
static RasterMaskPtr g_box_base;
static RasterMaskMode g_box_mode = RasterMaskMode::New;

static RasterMaskPtr box_selected(const Document &doc, float x, float y, float w, float h, bool circle)
{
  const float ps = g_box_mode != RasterMaskMode::New && g_box_base ? g_box_base->pixel_size : raster_mask_pixel_size(doc);
  const float2 a = raster_pick_point(doc, ps, {x, y}), b = raster_pick_point(doc, ps, {x + w, y + h});
  return raster_mask_combine(g_box_base, raster_mask_box(ps, a.x, a.y, b.x, b.y, circle), g_box_mode);
}

RasterMaskPtr raster_box_preview(const Document &doc, const int box[4], bool circle)
{
  return box_selected(doc, float(box[0]), float(box[1]), float(box[2]), float(box[3]), circle);
}

static void select_operators_register()
{
  {
    OperatorType ot = operator_type(
        "raster.select_box", "Box Select",
        "Select a box or ellipse of pixels",
        raster_poll, [](Context &C) {
          Document &doc = *C.document;
          ToolSettings &ts = C.wm->tool_settings;
          const int mode = arg_mode(C);
          if (mode < 0) {
            return OpStatus::Cancelled;
          }
          const bool circle = arg_bool_or(C, "circle", ts.raster_circle);
          const float x = op_arg_float(C, "x", 0.0f), y = op_arg_float(C, "y", 0.0f);
          const float w = std::max(op_arg_float(C, "width", 1.0f), 1.0f);
          const float h = std::max(op_arg_float(C, "height", 1.0f), 1.0f);
          ts.raster_circle = circle;
          op_arg_used(C, "mode", MODES[mode].first);
          op_arg_used(C, "circle", circle ? "1" : "0");
          g_box_base = doc.raster_selection;
          g_box_mode = RasterMaskMode(mode);
          return selected(C, box_selected(doc, x, y, w, h, circle));
        });
    ot.props = {int_property("x", "X", "The box's left side, from the frame's", 0, -RASTER_MASK_REACH, RASTER_MASK_REACH),
                int_property("y", "Y", "The box's top, from the frame's", 0, -RASTER_MASK_REACH, RASTER_MASK_REACH),
                int_property("width", "Width", "How wide the box is", 1, 1, RASTER_MASK_REACH * 2),
                int_property("height", "Height", "How tall the box is", 1, 1, RASTER_MASK_REACH * 2)};
    operators().add(std::move(ot));
  }
  operators().add(operator_type(
      "raster.select_lasso", "Lasso Select",
      "Select inside a closed line",
      raster_poll, [](Context &C) {
        Document &doc = *C.document;
        const int mode = arg_mode(C);
        if (mode < 0) {
          return OpStatus::Cancelled;
        }
        const float ps = raster_pick_pixel_size(doc, RasterMaskMode(mode));
        std::vector<float2> points;
        std::istringstream in(op_arg(C, "points"));
        float2 p;
        char comma = 0;
        while (in >> p.x >> comma >> p.y) {
          points.push_back(raster_pick_point(doc, ps, p));
        }
        if (points.size() < 3) {
          report(ReportType::Error, "raster.select_lasso takes points= with three or more");
          return OpStatus::Cancelled;
        }
        const bool antialias = arg_bool_or(C, "antialias", C.wm->tool_settings.raster_wand.antialias);
        return selected(C, raster_mask_combine(doc.raster_selection, raster_mask_polygon(ps, points, antialias),
                                               RasterMaskMode(mode)));
      }));
  {
    OperatorType ot = operator_type(
        "raster.select_wand", "Magic Wand",
        "Select pixels of a similar colour",
        raster_poll, [](Context &C) {
          Document &doc = *C.document;
          ToolSettings &ts = C.wm->tool_settings;
          const int mode = arg_mode(C);
          const int sample = arg_enum(C, "sample", SAMPLES, int(ts.raster_wand.sample));
          if (mode < 0 || sample < 0) {
            return OpStatus::Cancelled;
          }
          RasterWand wand;
          wand.tolerance = std::clamp(op_arg_float(C, "tolerance", ts.raster_wand.tolerance), 0.0f, 100.0f);
          wand.expand = std::clamp(op_arg_int(C, "expand", ts.raster_wand.expand), -4, 8);
          wand.contiguous = arg_bool_or(C, "contiguous", ts.raster_wand.contiguous);
          wand.antialias = arg_bool_or(C, "antialias", ts.raster_wand.antialias);
          wand.sample = RasterSample(sample);
          /* The next pick takes them. */
          ts.raster_wand = wand;
          op_arg_used(C, "mode", MODES[mode].first);
          op_arg_used(C, "tolerance", number(wand.tolerance));
          op_arg_used(C, "expand", std::to_string(wand.expand));
          op_arg_used(C, "contiguous", wand.contiguous ? "1" : "0");
          op_arg_used(C, "antialias", wand.antialias ? "1" : "0");
          op_arg_used(C, "sample", SAMPLES[sample].first);
          const float ps = raster_pick_pixel_size(doc, RasterMaskMode(mode));
          const float2 p = raster_pick_point(doc, ps, {std::floor(op_arg_float(C, "x", 0.0f)) + 0.5f,
                                                       std::floor(op_arg_float(C, "y", 0.0f)) + 0.5f});
          return selected(C, raster_mask_combine(doc.raster_selection,
                                                 raster_wand(doc, *active_raster(C), ps, int64_t(std::floor(p.x)),
                                                             int64_t(std::floor(p.y)), wand, !C.wm->background),
                                                 RasterMaskMode(mode)));
        });
    OpProperty expand = int_property("expand", "Expand",
                                     "Grow past what was found, taking in line art edges; below 0 shrinks",
                                     0, -4, 8);
    expand.step = 0.04f;
    OpProperty sample;
    sample.name = "sample";
    sample.label = "Sample";
    sample.description = "What it reads: the active layer, everything shown, or Line Art layers";
    sample.fallback = "ALL";
    for (const int i : {1, 0, 2}) {
      sample.items.emplace_back(SAMPLES[i].first, SAMPLES[i].second);
    }
    ot.props = {op_float_property("tolerance", "Tolerance", "How far a pixel's colour may be from the one pressed", "20",
                                  0.0f, 100.0f, 0.25f),
                expand,
                op_bool_property("contiguous", "Contiguous", "Only pixels touching, one to the next, the one pressed",
                                 "1"),
                op_bool_property("antialias", "Anti-alias", "A soft edge, fading over the colours just past the Tolerance",
                                 "1"),
                sample};
    operators().add(std::move(ot));
  }
  {
    /* The Fill Bucket: on a raster layer the fill is painted in, behind half-transparent
     * paint; on a vector layer it is a filled shape traced from it, under the layer's lines. */
    OperatorType ot = operator_type(
        "draw.fill_bucket", "Fill Bucket",
        "Fill the area round a point",
        [](Context &C) {
          const Layer *layer = C.document ? document_active_layer(*C.document) : nullptr;
          return layer && (layer->is_raster() || layer->type == LayerType::Vector);
        },
        [](Context &C) {
          Document &doc = *C.document;
          ToolSettings &ts = C.wm->tool_settings;
          Layer &layer = *document_active_layer(doc);
          const int sample = arg_enum(C, "sample", SAMPLES, int(ts.fill_bucket.sample));
          if (sample < 0) {
            return OpStatus::Cancelled;
          }
          /* The other sample's Tolerance is kept as it was: tolerance= is the one this sample reads. */
          RasterBucket bucket = ts.fill_bucket;
          bucket.sample = RasterSample(sample);
          bucket_tolerance(bucket) = std::clamp(op_arg_float(C, "tolerance", bucket_tolerance(bucket)), 0.0f, 100.0f);
          bucket.close_gaps = std::clamp(op_arg_float(C, "close_gaps", ts.fill_bucket.close_gaps), 0.0f,
                                         BUCKET_GAPS_MAX);
          bucket.contiguous = arg_bool_or(C, "contiguous", ts.fill_bucket.contiguous);
          bucket.antialias = arg_bool_or(C, "antialias", ts.fill_bucket.antialias);
          ts.fill_bucket = bucket;
          op_arg_used(C, "tolerance", number(bucket_tolerance(bucket)));
          op_arg_used(C, "close_gaps", number(bucket.close_gaps));
          op_arg_used(C, "contiguous", bucket.contiguous ? "1" : "0");
          op_arg_used(C, "antialias", bucket.antialias ? "1" : "0");
          op_arg_used(C, "sample", SAMPLES[sample].first);
          if (!raster_pixels_editable(C, layer)) {
            return OpStatus::Cancelled;
          }
          const float ps = raster_mask_pixel_size(doc);
          const float2 p = raster_pick_point(doc, ps, {std::floor(op_arg_float(C, "x", 0.0f)) + 0.5f,
                                                       std::floor(op_arg_float(C, "y", 0.0f)) + 0.5f});
          /* A vector layer filled from vector line art: the lines' curves are read, gaps closed by bridges between
           * their ink, and the fill shape made of the curves themselves (data/vector_fill.hh). */
          std::vector<VectorFillSource> sources;
          int target = -1;
          /* (Read as it all shows on the frame it is filled for, in Edit Frame 0: live copies and what fades too.) */
          const Document &there = doc.placed_from && layer_find(*doc.placed_from, layer.id) ? *doc.placed_from : doc;
          const Layer &seen = *layer_find(there, layer.id);
          if (bucket_vector_sources(there, seen, bucket.sample, sources, &target)) {
            /* Lines a deform bends, for a layer none does: as they are drawn there, their handles fitted to the bend. */
            std::vector<VectorDrawing> fitted;
            fitted.reserve(sources.size());
            const auto lines_as_drawn = [&]() {
              fitted.clear();
              for (VectorFillSource &src : sources) {
                src.drawing = &layer_find(doc, src.layer)->drawing;
                const Layer &bent = *layer_find(there, src.layer);
                if (&there != &doc && src.layer != layer.id && !layer_is_deformed(there, seen) && layer_is_deformed(there, bent)) {
                  drawing_fits_add(fitted.emplace_back(*src.drawing), drawing_drawn(there, bent));
                  src.drawing = &fitted.back();
                }
              }
            };
            lines_as_drawn();
            VectorFillPlan plan;
            if (!vector_fill_plan(sources, p * ps, bucket.close_gaps * ps, ps, plan)) {
              report_banner(ReportType::Warning, "Nothing closes the area there: raise Close Gaps");
              return OpStatus::Cancelled;
            }
            Style style = ts.style;
            std::vector<Layer *> lines = {&layer};
            for (const VectorFillSource &src : sources) {
              lines.push_back(layer_find(doc, src.layer));
            }
            const RestKnown rest(doc, lines, &layer);
            lines_as_drawn();
            const VectorFillMade made = vector_fill_apply(doc, layer, target, sources, plan, style);
            if (made.copied == 0) {
              return OpStatus::Cancelled;
            }
            layer_touch(layer);
            return OpStatus::Finished;
          }
          RasterMaskPtr mask = raster_bucket(there, seen, ps, int64_t(std::floor(p.x)), int64_t(std::floor(p.y)),
                                             bucket, !C.wm->background);
          if (mask && doc.raster_selection && layer.is_raster()) {
            /* Only inside the selection, as every edit to pixels. */
            mask = raster_mask_combine(doc.raster_selection, mask, RasterMaskMode::Intersect);
          }
          if (!mask || raster_mask_count(mask) == 0) {
            report_banner(ReportType::Warning, "Nothing to fill there: it is on a line");
            return OpStatus::Cancelled;
          }
          if (layer.is_raster()) {
            RasterClip clip;
            clip.mask = mask;
            const float layer_ps = std::max(layer.raster.pixel_size, 1e-9f);
            clip.to_mask = Transform2D::scaling({1.0f / mask->pixel_size, 1.0f / mask->pixel_size}) *
                           layer_world_transform(doc, layer.id) * Transform2D::scaling({layer_ps, layer_ps});
            raster_fill(layer.raster, clip, doc, ts.style.line, true);
            layer_touch(layer);
            return OpStatus::Finished;
          }
          /* A vector layer: the fill traced (in the document's space), its points then put in the layer's, and the
           * shapes made laid under the layer's own. */
          const RasterMask &m = *mask;
          TracePicture picture;
          picture.w = m.w;
          picture.h = m.h;
          picture.origin = float2(float(m.x0), float(m.y0)) * m.pixel_size;
          picture.pixel = {m.pixel_size, m.pixel_size};
          picture.rgba.resize(size_t(m.w) * size_t(m.h) * 4);
          const Color c = ts.style.fill;
          for (size_t i = 0; i < m.px.size(); i++) {
            const float k = float(m.px[i]) / 255.0f;
            uint8_t *o = &picture.rgba[i * 4];
            o[0] = uint8_t(std::lround(std::clamp(c.r, 0.0f, 1.0f) * k * 255.0f));
            o[1] = uint8_t(std::lround(std::clamp(c.g, 0.0f, 1.0f) * k * 255.0f));
            o[2] = uint8_t(std::lround(std::clamp(c.b, 0.0f, 1.0f) * k * 255.0f));
            o[3] = m.px[i];
          }
          VectorDrawing &drawing = layer.drawing;
          const size_t points0 = drawing.points.size(), curves0 = drawing.curves.size(), shapes0 = drawing.shapes.size();
          TraceSettings settings;
          settings.smoothness = 30.0f;
          Style style = ts.style;
          if (trace_shapes(picture, settings, style, drawing) == 0) {
            report_banner(ReportType::Warning, "Nothing to fill there");
            return OpStatus::Cancelled;
          }
          const Transform2D to_layer = layer_world_transform(doc, layer.id).inverted();
          const float2 zero = to_layer.apply({0.0f, 0.0f});
          for (size_t i = points0; i < drawing.points.size(); i++) {
            drawing.points[i].pos = to_layer.apply(drawing.points[i].pos);
          }
          for (size_t i = curves0; i < drawing.curves.size(); i++) {
            for (CurvePoint &cp : drawing.curves[i].points) {
              cp.handle_in = to_layer.apply(cp.handle_in) - zero;
              cp.handle_out = to_layer.apply(cp.handle_out) - zero;
            }
          }
          for (size_t i = shapes0; i < drawing.shapes.size(); i++) {
            /* The fill's own colour, not the picture's edge-weighted one. */
            drawing.shapes[i].style.fill = c;
          }
          std::rotate(drawing.shapes.begin(), drawing.shapes.begin() + ptrdiff_t(shapes0), drawing.shapes.end());
          layer_touch(layer);
          return OpStatus::Finished;
        });
    ot.flag |= OPTYPE_DRAWS;
    OpProperty sample;
    sample.name = "sample";
    sample.label = "Sample";
    sample.description = "What it reads: this layer, everything shown, or Line Art layers";
    sample.fallback = "ACTIVE";
    for (const int i : {0, 1, 2}) {
      sample.items.emplace_back(SAMPLES[i].first, i == 0 ? "This Layer" : SAMPLES[i].second);
    }
    ot.props = {sample,
                op_float_property("tolerance", "Tolerance",
                                  "Higher fills more",
                                  "", 0.0f, 100.0f, 0.25f),
                op_float_property("close_gaps", "Close Gaps", "Gaps in the lines up to this many pixels are shut", "0",
                                  0.0f, BUCKET_GAPS_MAX, 0.1f),
                op_bool_property("contiguous", "Contiguous", "Only pixels joined to the one clicked", "1"),
                op_bool_property("antialias", "Anti-alias", "Soft edges where the fill meets other colours", "1")};
    operators().add(std::move(ot));
  }
  operators().add(operator_type("raster.select_all", "Select All", "Select every pixel", raster_poll, [](Context &C) {
    return selected(C, raster_mask_all(raster_mask_pixel_size(*C.document)));
  }));
  operators().add(operator_type("raster.select_none", "Deselect", "Select nothing", selection_poll,
                                [](Context &C) { return selected(C, nullptr); }));
  operators().add(operator_type("raster.select_invert", "Invert Selection", "Select what isn't, and the other way round",
                                raster_poll, [](Context &C) {
                                  return selected(C, raster_mask_inverted(C.document->raster_selection,
                                                                          raster_mask_pixel_size(*C.document)));
                                }));
  /* Done to the selection there is, by an amount kept for the next time. */
  struct Modify {
    const char *idname, *name, *description, *arg, *label, *tip;
    int min, max;
    int ToolSettings::*kept;
    RasterMaskPtr (*apply)(const RasterMaskPtr &, int);
  };
  static const Modify modifies[] = {
      {"raster.select_expand", "Expand Selection", "Grow or shrink the selection's edge", "amount", "Amount",
       "How many pixels out; below 0, in", -40, 40, &ToolSettings::raster_expand, raster_mask_expanded},
      {"raster.select_border", "Border Selection", "Turn the selection into a band along its edge", "width", "Width",
       "How wide the band is", 1, 60, &ToolSettings::raster_border, raster_mask_border},
      {"raster.select_smooth", "Smooth Selection", "Round the selection's corners", "radius", "Radius",
       "How big a corner is rounded", 1, 30, &ToolSettings::raster_smooth, raster_mask_smooth},
      {"raster.select_feather", "Feather Selection", "Fade the selection's edge", "radius", "Radius",
       "How far the edge fades", 1, 40, &ToolSettings::raster_feather, raster_mask_feather},
  };
  for (const Modify &m : modifies) {
    OperatorType ot = operator_type(m.idname, m.name, m.description, selection_poll, [&m](Context &C) {
      int &kept = C.wm->tool_settings.*(m.kept);
      kept = std::clamp(op_arg_int(C, m.arg, kept), m.min, m.max);
      op_arg_used(C, m.arg, std::to_string(kept));
      return selected(C, m.apply(C.document->raster_selection, kept));
    });
    ot.props = {int_property(m.arg, m.label, m.tip, ToolSettings().*(m.kept), m.min, m.max)};
    operators().add(std::move(ot));
  }
  {
    OperatorType ot = operator_type(
        "raster.select_grow", "Grow",
        "Grow the selection into touching pixels of similar colour",
        selection_poll, [](Context &C) {
          RasterWand &wand = C.wm->tool_settings.raster_wand;
          wand.tolerance = std::clamp(op_arg_float(C, "tolerance", wand.tolerance), 0.0f, 100.0f);
          op_arg_used(C, "tolerance", number(wand.tolerance));
          return selected(C, raster_grow(*C.document, *active_raster(C), C.document->raster_selection, wand,
                                         !C.wm->background));
        });
    ot.props = {op_float_property("tolerance", "Tolerance", "How far a pixel's colour may be from those selected", "20",
                                  0.0f, 100.0f, 0.25f)};
    operators().add(std::move(ot));
  }
}

static void pixel_operators_register()
{
  operators().add(operator_type("raster.fill", "Fill with the Brush Colour",
                                "Paint the selected pixels with the brush's colour", selection_poll, [](Context &C) {
                                  Document &doc = *C.document;
                                  Layer &layer = *active_raster(C);
                                  if (!raster_pixels_editable(C, layer)) {
                                    return OpStatus::Cancelled;
                                  }
                                  raster_fill(layer.raster, *raster_clip(doc, layer), doc, C.wm->tool_settings.style.line);
                                  layer_touch(layer);
                                  return OpStatus::Finished;
                                }));
  operators().add(operator_type("raster.clear", "Clear", "Take the paint off the selected pixels", selection_poll,
                                [](Context &C) {
                                  Layer &layer = *active_raster(C);
                                  if (!raster_pixels_editable(C, layer)) {
                                    return OpStatus::Cancelled;
                                  }
                                  raster_clear(layer.raster, *raster_clip(*C.document, layer));
                                  layer_touch(layer);
                                  return OpStatus::Finished;
                                }));
  operators().add(operator_type(
      "raster.copy_to_layer", "Copy to New Layer", "Copy the selected pixels to a raster layer above this one",
      selection_poll, [](Context &C) {
        Document &doc = *C.document;
        const Layer source = *active_raster(C);
        if (doc.frame_current != 0) {
          report_banner(ReportType::Warning, setup_only_text(doc, "change pixels"));
          return OpStatus::Cancelled;
        }
        RasterImage copied = raster_copy(source.raster, *raster_clip(doc, source));
        if (copied.tiles.empty()) {
          report_banner(ReportType::Warning, "Nothing is painted where it is selected");
          return OpStatus::Cancelled;
        }
        std::string name = source.name + " Copy";
        const std::vector<const Layer *> all = document_layers_flat(doc);
        if (std::any_of(all.begin(), all.end(), [&](const Layer *l) { return l->name == name; })) {
          name = document_layer_unique_name(doc, name);
        }
        Layer &layer = document_add_layer(doc, LayerType::Raster, name);
        /* Its pixels where the layer's are. */
        layer.position = source.position;
        layer.rotation = source.rotation;
        layer.scale = source.scale;
        layer.shear = source.shear;
        copied.strokes = 0;
        layer.raster = std::move(copied);
        return OpStatus::Finished;
      }));
  operators().add(operator_type(
      "raster.move_pixels", "Move Pixels",
      "Move the selected pixels with the selection", selection_poll,
      [](Context &C) {
        Document &doc = *C.document;
        Layer &layer = *active_raster(C);
        if (!raster_pixels_editable(C, layer)) {
          return OpStatus::Cancelled;
        }
        int dx = 0, dy = 0;
        raster_move_offset(doc, layer, {op_arg_float(C, "x", 0.0f), -op_arg_float(C, "y", 0.0f)}, dx, dy);
        if (dx == 0 && dy == 0) {
          return OpStatus::Cancelled;
        }
        const std::shared_ptr<const RasterClip> clip = raster_clip(doc, layer);
        const RasterImage lifted = raster_copy(layer.raster, *clip);
        raster_clear(layer.raster, *clip);
        layer.raster = raster_laid(layer.raster, lifted, dx, dy);
        layer_touch(layer);
        return selected(C, raster_selection_moved(doc, layer, dx, dy));
      }));
}

void raster_move_offset(const Document &doc, const Layer &layer, float2 pixels, int &r_dx, int &r_dy)
{
  const float ps = raster_mask_pixel_size(doc), its = std::max(layer.raster.pixel_size, 1e-9f);
  const float2 d = layer_world_transform(doc, layer.id).inverted().apply_vector(pixels * ps) * (1.0f / its);
  const auto whole = [](float v) { return int(std::lround(std::clamp(v, -65536.0f, 65536.0f))); };
  r_dx = whole(d.x);
  r_dy = whole(d.y);
}

RasterMaskPtr raster_selection_moved(const Document &doc, const Layer &layer, int dx, int dy)
{
  const RasterMaskPtr &mask = doc.raster_selection;
  if (!mask) {
    return nullptr;
  }
  const float2 d = raster_clip(doc, layer)->to_mask.apply_vector({float(dx), float(dy)});
  return raster_mask_shifted(mask, int(std::lround(d.x)), int(std::lround(d.y)));
}

static void tool_operators_register()
{
  const auto tool = [](const char *idname, const char *name, const char *description,
                       std::function<OpStatus(Context &)> exec) {
    OperatorType ot = operator_type(idname, name, description, raster_poll, std::move(exec));
    ot.flag = 0;
    operators().add(std::move(ot));
  };
  tool("raster.select_tool_next", "Next Select Tool",
       "Step through the raster select tools", [](Context &C) {
         ToolSettings &ts = C.wm->tool_settings;
         if (ts.tool == Tool::Select) {
           ts.raster_select = RasterSelect((int(ts.raster_select) + 1) % 3);
         }
         ts.tool = Tool::Select;
         ts.tool_temporary = false;
         return OpStatus::Finished;
       });
  const auto setup_tool = [](Tool t) {
    return [t](Context &C) {
      if (C.document->frame_current != 0) {
        report_banner(ReportType::Warning, setup_only_text(*C.document));
        return OpStatus::Cancelled;
      }
      C.wm->tool_settings.tool = t;
      C.wm->tool_settings.tool_temporary = false;
      return OpStatus::Finished;
    };
  };
  tool("raster.tool_brush", "Brush", "Switch to the Draw tool, which paints inside the selection", setup_tool(Tool::Draw));
}

void raster_select_operators_register()
{
  select_operators_register();
  pixel_operators_register();
  tool_operators_register();
}

}  // namespace oanim
