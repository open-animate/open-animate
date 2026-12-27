/* The Sculpt tool on a raster layer, its live warp (data/raster_warp.hh): raster.warp_stroke for a stroke given as
 * places (the view's brush, editors/raster_sculpt.cc, makes its own as the pen goes and pushes the same undo step),
 * and Apply, Reconstruct... and Restore All. */

#include <algorithm>
#include <cmath>
#include <sstream>
#include <string>

#include "core/log.hh"
#include "data/document.hh"
#include "data/layer.hh"
#include "data/raster_warp.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "wm/context.hh"

namespace oanim {

static const char *const BRUSH_IDS[] = {"PUSH", "RECONSTRUCT", "SMOOTH", "TWIRL", "PINCH"};

const char *raster_sculpt_brush_identifier(RasterSculptBrush brush)
{
  return BRUSH_IDS[int(brush)];
}

bool raster_sculpt_brush_timed(RasterSculptBrush brush)
{
  return brush == RasterSculptBrush::Reconstruct || brush == RasterSculptBrush::Twirl ||
         brush == RasterSculptBrush::Pinch;
}

bool raster_sculpt_brush_way(const ToolSettings &ts, RasterSculptBrush brush)
{
  return brush == RasterSculptBrush::Twirl ? ts.warp_twirl_ccw : brush == RasterSculptBrush::Pinch && ts.warp_bloat;
}

static Layer *warp_layer(Context &C)
{
  Layer *layer = C.document ? document_active_layer(*C.document) : nullptr;
  return layer && layer->is_raster() ? layer : nullptr;
}

static bool warp_kept(Context &C)
{
  return C.document && C.document->raster_warp;
}

void raster_warp_apply_before(Context &C, const OperatorType &ot)
{
  if (!C.document || !C.document->raster_warp) {
    return;
  }
  const bool own = ot.idname.rfind("raster.warp_", 0) == 0;
  const bool save = ot.idname.rfind("wm.save", 0) == 0;
  if (!own && ((ot.flag & OPTYPE_UNDO) || save)) {
    /* The pixels already show it: applying is letting go of the field. */
    C.document->raster_warp = nullptr;
  }
}

float raster_warp_layer_pixels(const Document &doc, const Layer &layer, float2 at_doc, float2 &r_pixel)
{
  const float ps = std::max(layer.raster.pixel_size, 1e-9f);
  const Transform2D to_layer = layer_world_transform(doc, layer.id).inverted();
  r_pixel = to_layer.apply(at_doc) * (1.0f / ps) - float2(0.5f, 0.5f);
  /* How many of the layer's pixels one of the document's units is (its scale, along x). */
  const float2 unit = to_layer.apply({1.0f, 0.0f}) - to_layer.apply({0.0f, 0.0f});
  return length(unit) / ps;
}

void raster_warp_operators_register()
{
  {
    OperatorType ot;
    ot.idname = "raster.warp_stroke";
    ot.name = "Sculpt Pixels";
    ot.description =
        "Warp the active raster layer's pixels with a Sculpt brush";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return warp_layer(C) != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const ToolSettings &ts = C.wm->tool_settings;
      Layer &layer = *warp_layer(C);
      RasterSculptBrush brush = ts.raster_sculpt_brush;
      if (op_has_arg(C, "brush")) {
        const std::string id = op_arg(C, "brush");
        const auto it = std::find_if(std::begin(BRUSH_IDS), std::end(BRUSH_IDS), [&](const char *b) { return id == b; });
        if (it == std::end(BRUSH_IDS)) {
          report(ReportType::Error, "brush is PUSH, RECONSTRUCT, SMOOTH, TWIRL or PINCH");
          return OpStatus::Cancelled;
        }
        brush = RasterSculptBrush(it - std::begin(BRUSH_IDS));
      }
      std::vector<float2> points;
      {
        std::string text = op_arg(C, "points");
        std::replace(text.begin(), text.end(), ',', ' ');
        std::istringstream in(text);
        float x = 0.0f, y = 0.0f;
        while (in >> x >> y) {
          points.push_back({x, y});
        }
      }
      if (points.empty()) {
        report(ReportType::Error, "points needs at least one place, \"x y x y\"");
        return OpStatus::Cancelled;
      }
      std::vector<float> pressures;
      {
        std::istringstream in(op_arg(C, "pressures"));
        float p = 1.0f;
        while (in >> p) {
          pressures.push_back(std::clamp(p, 0.0f, 1.0f));
        }
      }
      if (!raster_pixels_editable(C, layer)) {
        return OpStatus::Cancelled;
      }
      const float radius_doc = std::max(op_arg_float(C, "radius", 0.1f), 1e-6f);
      const float pressure = std::clamp(op_arg_float(C, "pressure", ts.warp_pressure), 0.0f, 1.0f);
      const float rate = std::clamp(op_arg_float(C, "rate", ts.warp_rate), 0.0f, 1.0f);
      const int ticks = std::clamp(op_arg_int(C, "ticks", 1), 0, 10000);
      WarpDab dab;
      dab.brush = brush;
      dab.falloff = ts.warp_falloff;
      if (op_has_arg(C, "falloff") &&
          (!proportional_falloff_from_identifier(op_arg(C, "falloff"), &dab.falloff) ||
           dab.falloff == ProportionalFalloff::Random))
      {
        report(ReportType::Error, "falloff is SMOOTH, SPHERE, ROOT, INVERSE_SQUARE, SHARP, LINEAR or CONSTANT");
        return OpStatus::Cancelled;
      }
      dab.other_way = op_has_arg(C, "other_way") ? op_arg_bool(C, "other_way") : raster_sculpt_brush_way(ts, brush);
      dab.pin = op_has_arg(C, "pin") ? op_arg_bool(C, "pin") : ts.warp_pin;

      RasterWarp warp = raster_warp_for(doc, layer);
      const auto tiles_before = warp.tiles;
      float2 last;
      raster_warp_layer_pixels(doc, layer, points[0], last);
      for (size_t i = 0; i < points.size(); i++) {
        float2 at;
        const float scale = raster_warp_layer_pixels(doc, layer, points[i], at);
        const float pen = i < pressures.size() ? pressures[i] : 1.0f;
        const bool pen_pressure = ts.warp_pressure_pen;
        dab.radius = radius_doc * scale * (ts.warp_radius_pen ? std::max(0.1f, pen) : 1.0f);
        WarpBox shown;
        const auto grow = [&](const WarpBox &b) {
          if (b.empty()) {
            return;
          }
          shown = shown.empty() ? b
                                : WarpBox{std::min(shown.x0, b.x0), std::min(shown.y0, b.y0), std::max(shown.x1, b.x1),
                                          std::max(shown.y1, b.y1)};
        };
        if (i > 0 && (brush == RasterSculptBrush::Push || brush == RasterSculptBrush::Smooth)) {
          /* Moving: Push along the pen's way in steps of a quarter of the radius; Smooth by Pressure. */
          const float2 way = at - last;
          const int n = brush == RasterSculptBrush::Push
                            ? std::max(1, int(std::ceil(distance(points[i], points[i - 1]) * scale /
                                                                 std::max(dab.radius * 0.25f, 0.5f))))
                            : 1;
          for (int k = 0; k < n; k++) {
            dab.center = brush == RasterSculptBrush::Push ? last + way * (float(k) / float(n)) : at;
            dab.move = way * (1.0f / float(n));
            dab.amount = pressure * (pen_pressure ? pen : 1.0f);
            grow(raster_warp_dab(warp, doc, layer, dab));
          }
        }
        if (raster_sculpt_brush_timed(brush) || brush == RasterSculptBrush::Smooth) {
          /* Held: the brushes that work over time, by Rate a frame. */
          dab.center = at;
          dab.amount = rate * (pen_pressure ? pen : 1.0f);
          for (int t = 0; t < ticks; t++) {
            grow(raster_warp_dab(warp, doc, layer, dab));
          }
        }
        raster_warp_show(doc, warp, shown);
        last = at;
      }
      if (warp.tiles == tiles_before) {
        /* Nothing moved: the pixels are as they were. */
        return OpStatus::Cancelled;
      }
      warp.strokes++;
      doc.raster_warp = std::make_shared<const RasterWarp>(std::move(warp));
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "raster.warp_apply";
    ot.name = "Apply Warp";
    ot.description = "Write the Sculpt tool's live warp into the layer's pixels";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = warp_kept;
    ot.exec = [](Context &C) {
      C.document->raster_warp = nullptr;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    /* The header's Apply and Cancel, and Enter: the warp written or dropped, and the Sculpt tool left for the select
     * tools it sits with. */
    OperatorType ot;
    ot.idname = "raster.sculpt_finish";
    ot.name = "Finish Sculpt";
    ot.description = "Apply or drop the Sculpt warp and go back to the select tools";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) {
      return warp_kept(C) || (C.wm && C.wm->tool_settings.tool == Tool::Sculpt && warp_layer(C) != nullptr);
    };
    ot.exec = [](Context &C) {
      const bool cancel = op_has_arg(C, "cancel") && op_arg_bool(C, "cancel");
      if (warp_kept(C)) {
        const OpStatus done = operator_call(C, cancel ? "raster.warp_restore" : "raster.warp_apply");
        if (done != OpStatus::Finished) {
          return done;
        }
      }
      ToolSettings &ts = C.wm->tool_settings;
      if (ts.tool == Tool::Sculpt && warp_layer(C)) {
        ts.tool = Tool::Select;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "raster.warp_restore";
    ot.name = "Restore All";
    ot.description = "Drop every Sculpt stroke since the warp was last applied";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = warp_kept;
    ot.exec = [](Context &C) {
      RasterWarp warp = *C.document->raster_warp;
      warp.tiles.clear();
      raster_warp_show_all(*C.document, warp);
      C.document->raster_warp = nullptr;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "raster.warp_reconstruct";
    ot.name = "Reconstruct";
    ot.description = "Take the live warp back by an amount";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = warp_kept;
    ot.exec = [](Context &C) {
      const float amount = std::clamp(op_arg_float(C, "amount", 0.5f), 0.0f, 1.0f);
      RasterWarp warp = *C.document->raster_warp;
      raster_warp_scale(warp, amount);
      raster_warp_show_all(*C.document, warp);
      C.document->raster_warp = std::make_shared<const RasterWarp>(std::move(warp));
      return OpStatus::Finished;
    };
    ot.props = {op_float_property("amount", "Amount", "How much of the warp stays: 100% all of it, 0 none", "0.5", 0.0f,
                                  1.0f, 0.01f)};
    operators().add(std::move(ot));
  }
}

}  // namespace oanim
