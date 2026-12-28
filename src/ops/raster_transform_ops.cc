/* Transform Pixels' operators (data/pixel_transform.hh): raster.transform_start puts the box on the selected pixels,
 * each change after is an operator of its own (one undo step, its values in the ViewportActionPanel, done again from
 * where it started when they are changed there), and raster.transform_apply or raster.transform_cancel ends it.
 * Distances are the document's pixels (y down, as the other raster operators'), angles degrees (counter-clockwise).
 * The arguments the panel doesn't show (where a pivot, a corner or a grab was) are in the layer's space, as the box
 * found them. */

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

#include "core/log.hh"
#include "data/document.hh"
#include "data/layer.hh"
#include "data/pixel_transform.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"

namespace oanim {

static PixelTransformPtr live_transform(const Context &C)
{
  return C.document ? C.document->pixel_transform : nullptr;
}

/* Not while the box is being dragged (its Esc is the drag's). */
static bool transform_poll(Context &C)
{
  return live_transform(C) != nullptr && !viewport_pixel_gizmo_busy();
}

float2 raster_pixels_to_layer(const Document &doc, uint64_t layer, float2 pixels)
{
  const float mp = raster_mask_pixel_size(doc);
  return layer_world_transform(doc, layer).inverted().apply_vector({pixels.x * mp, -pixels.y * mp});
}

float layer_turn_sign(const Document &doc, uint64_t layer)
{
  const Transform2D m = layer_world_transform(doc, layer);
  return m.a * m.d - m.b * m.c < 0.0f ? -1.0f : 1.0f;
}

float layer_canvas_axis(const Document &doc, uint64_t layer, bool vertical)
{
  const float2 way = layer_world_transform(doc, layer)
                         .inverted()
                         .apply_vector(vertical ? float2(0.0f, 1.0f) : float2(1.0f, 0.0f));
  const float angle = vertical ? std::atan2(-way.x, way.y) : std::atan2(way.y, way.x);
  const float turned = std::remainder(angle, PI);
  /* (A layer that isn't turned, however it was made: exactly none.) */
  return std::fabs(turned) < 1e-5f ? 0.0f : turned;
}

bool layer_canvas_flip_leans(const Document &doc, uint64_t layer, bool vertical, Transform2D &r_map)
{
  Transform2D world = layer_world_transform(doc, layer);
  world.tx = world.ty = 0.0f;
  const Transform2D m = world.inverted() * Transform2D::scaling(vertical ? float2(1.0f, -1.0f) : float2(-1.0f, 1.0f)) * world;
  /* A plain flip keeps lengths and right angles (a layer squashed flat has no flip at all). */
  constexpr float EVEN = 1e-4f;
  const float across = m.a * m.a + m.b * m.b, up = m.c * m.c + m.d * m.d, between = m.a * m.c + m.b * m.d;
  if (!std::isfinite(across + up + between) || std::fabs(m.a * m.d - m.b * m.c + 1.0f) > 0.01f ||
      (std::fabs(across - 1.0f) < EVEN && std::fabs(up - 1.0f) < EVEN && std::fabs(between) < EVEN))
  {
    return false;
  }
  r_map = m;
  return true;
}

float2 raster_layer_to_pixels(const Document &doc, uint64_t layer, float2 v)
{
  const float mp = std::max(raster_mask_pixel_size(doc), 1e-9f);
  const float2 w = layer_world_transform(doc, layer).apply_vector(v);
  return {w.x / mp, -w.y / mp};
}

static OpStatus changed(Context &C, const std::function<bool(PixelTransform &)> &change);

/* raster.transform_move and the arrow keys' nudges (x=, y= with theirs when not given). */
static OpStatus moved(Context &C, float x, float y)
{
  return changed(C, [&](PixelTransform &t) {
    const float2 v = raster_pixels_to_layer(*C.document, t.layer, {op_arg_float(C, "x", x), op_arg_float(C, "y", y)});
    pixel_transform_affine(t, Transform2D::translate(v));
    return true;
  });
}

static float rad(float degrees)
{
  return degrees * PI / 180.0f;
}

static OperatorType transform_op(const char *idname, const char *name, const char *description,
                                 std::function<OpStatus(Context &)> exec)
{
  OperatorType ot;
  ot.idname = idname;
  ot.name = name;
  ot.description = description;
  ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  ot.poll = transform_poll;
  ot.exec = std::move(exec);
  return ot;
}

/* `change` made to a copy of the box, the layer's pixels and the selection then shown as it has them. */
static OpStatus changed(Context &C, const std::function<bool(PixelTransform &)> &change)
{
  Document &doc = *C.document;
  const PixelTransformPtr now = doc.pixel_transform;
  Layer *layer = layer_find(doc, now->layer);
  if (!layer || !raster_pixels_editable(C, *layer)) {
    return OpStatus::Cancelled;
  }
  auto next = std::make_shared<PixelTransform>(*now);
  if (!change(*next)) {
    return OpStatus::Cancelled;
  }
  /* Flung past what can be worked out (a number that isn't one, a scale to nothing): refused. */
  float2 lo, hi;
  pixel_transform_bounds(*next, next->box_angle, lo, hi);
  const float2 pivot = pixel_transform_pivot(*next);
  /* Every node read: a bounds' min and max pass over a NaN. */
  float sum = lo.x + lo.y + hi.x + hi.y + pivot.x + pivot.y + next->box_angle + next->axes;
  for (const PixelStep &step : next->steps) {
    for (const float2 &n : step.cage.nodes) {
      sum += n.x + n.y;
    }
  }
  /* The box's sides in pixels: past what the resampler makes (65536 across), the pixels would only vanish. */
  const float side_x = length(raster_layer_to_pixels(doc, next->layer, {hi.x - lo.x, 0.0f}));
  const float side_y = length(raster_layer_to_pixels(doc, next->layer, {0.0f, hi.y - lo.y}));
  if (!std::isfinite(sum) || !(side_x <= 65536.0f) || !(side_y <= 65536.0f)) {
    report(ReportType::Error, "That change can't be made: a number isn't one, or the pixels would go too far");
    return OpStatus::Cancelled;
  }
  pixel_transform_show(doc, *next);
  doc.pixel_transform = std::move(next);
  return OpStatus::Finished;
}

static float2 arg_place(Context &C, const char *x, const char *y, float2 fallback)
{
  return {op_arg_float(C, x, fallback.x), op_arg_float(C, y, fallback.y)};
}

/* The box's own axes (layer space, radians): a distorted box's as turned since it was bent. */
static float box_axes(const PixelTransform &t)
{
  return t.box_angle + (pixel_transform_bent(t) ? t.axes : 0.0f);
}

static Transform2D about(float2 o, float axes, const Transform2D &m)
{
  return Transform2D::translate(o) * Transform2D::rotate(axes) * m * Transform2D::rotate(-axes) *
         Transform2D::translate(-o);
}

/* The box as it stands ready to lean with what is done next (shown bent, as a Distort's): an upright one starts a step of
 * its own, so its corners are the box's. */
static void box_leans(PixelTransform &t)
{
  if (pixel_transform_bent(t) == nullptr) {
    PixelStep s;
    s.turn = t.box_angle;
    float2 lo, hi;
    pixel_transform_bounds(t, s.turn, lo, hi);
    s.cage.reset(lo, hi, 1);
    s.bent = true;
    t.steps.push_back(std::move(s));
    t.axes = 0.0f;
  }
}

static OpProperty pixels_property(const char *name, const char *label, const char *description)
{
  return op_float_property(name, label, description, "0", -100000.0f, 100000.0f, 1.0f);
}

/* The quad's corner nodes (0 bottom left, 1 bottom right, 2 top left, 3 top right) a Distort handle moves: corners
 * bottom left, top left, top right, bottom right, then the sides left, right, top, bottom. */
static const int DISTORT_NODES[8][2] = {{0, 0}, {2, 2}, {3, 3}, {1, 1}, {0, 2}, {1, 3}, {2, 3}, {0, 1}};

static void change_operators_register()
{
  {
    OperatorType ot = transform_op(
        "raster.transform_move", "Move", "Move the pixels in the box",
        [](Context &C) { return moved(C, 0.0f, 0.0f); });
    ot.props = {pixels_property("x", "Move X", "Pixels to the right"), pixels_property("y", "Y", "Pixels down")};
    operators().add(std::move(ot));
  }
  {
    OperatorType ot = transform_op(
        "raster.transform_rotate", "Rotate",
        "Turn the pixels in the box, as the canvas shows them",
        [](Context &C) {
          return changed(C, [&](PixelTransform &t) {
            const float a = rad(op_arg_float(C, "angle", 0.0f)) * layer_turn_sign(*C.document, t.layer);
            const float2 p = arg_place(C, "pivot_x", "pivot_y", pixel_transform_pivot(t));
            const bool bent = pixel_transform_bent(t) != nullptr;
            pixel_transform_affine(t, about(p, 0.0f, Transform2D::rotate(a)));
            /* The box turns with what it turns (a distorted one its own axes), so it stays round it. */
            if (bent) {
              t.axes = std::remainder(t.axes + a, 2.0f * PI);
            }
            else {
              t.box_angle = std::remainder(t.box_angle + a, 2.0f * PI);
            }
            return true;
          });
        });
    ot.props = {op_float_property("angle", "Angle", "Degrees, counter-clockwise", "0", -3600.0f, 3600.0f, 1.0f)};
    operators().add(std::move(ot));
  }
  {
    OperatorType ot = transform_op(
        "raster.transform_scale", "Scale",
        "Scale the pixels in the box",
        [](Context &C) {
          return changed(C, [&](PixelTransform &t) {
            const float2 s(op_arg_float(C, "x", 100.0f) / 100.0f, op_arg_float(C, "y", 100.0f) / 100.0f);
            const float2 o = arg_place(C, "origin_x", "origin_y", pixel_transform_pivot(t));
            const float axes = op_has_arg(C, "axes") ? rad(op_arg_float(C, "axes", 0.0f)) : box_axes(t);
            pixel_transform_affine(t, about(o, axes, Transform2D::scaling(s)));
            return true;
          });
        });
    ot.props = {op_float_property("x", "Scale X", "Percent", "100", -100000.0f, 100000.0f, 1.0f),
                op_float_property("y", "Y", "Percent", "100", -100000.0f, 100000.0f, 1.0f)};
    operators().add(std::move(ot));
  }
  {
    OperatorType ot = transform_op(
        "raster.transform_shear", "Shear",
        "Shear the pixels in the box",
        [](Context &C) {
          return changed(C, [&](PixelTransform &t) {
            const float k = std::tan(rad(std::clamp(op_arg_float(C, "amount", 0.0f), -85.0f, 85.0f)));
            const float2 o = arg_place(C, "anchor_x", "anchor_y", pixel_transform_pivot(t));
            const float axes = op_has_arg(C, "axes") ? rad(op_arg_float(C, "axes", 0.0f)) : box_axes(t);
            const bool along_x = op_arg(C, "along", "X") != "Y";
            const Transform2D shear = along_x ? Transform2D{1.0f, 0.0f, k, 1.0f, 0.0f, 0.0f}
                                              : Transform2D{1.0f, k, 0.0f, 1.0f, 0.0f, 0.0f};
            /* The box leans with what it shears and stays leaning. */
            box_leans(t);
            pixel_transform_affine(t, about(o, axes, shear));
            return true;
          });
        });
    ot.props = {op_float_property("amount", "Amount", "Degrees the sides lean", "0", -85.0f, 85.0f, 1.0f)};
    operators().add(std::move(ot));
  }
  {
    OperatorType ot = transform_op(
        "raster.transform_flip", "Flip", "Flip the pixels in the box about the pivot, as the canvas shows them",
        [](Context &C) {
          return changed(C, [&](PixelTransform &t) {
            const bool vertical = op_arg(C, "axis", "HORIZONTAL") == "VERTICAL";
            const float2 p = arg_place(C, "pivot_x", "pivot_y", pixel_transform_pivot(t));
            Transform2D leaning;
            if (layer_canvas_flip_leans(*C.document, t.layer, vertical, leaning)) {
              /* The box leans with it, its axes along the side that was its lower one. */
              const float axes = box_axes(t);
              box_leans(t);
              pixel_transform_affine(t, about(p, 0.0f, leaning));
              const float2 along = leaning.apply_vector({std::cos(axes), std::sin(axes)});
              t.axes = std::remainder(std::atan2(along.y, along.x) - t.box_angle, PI);
              return true;
            }
            const float axis = layer_canvas_axis(*C.document, t.layer, vertical), was = box_axes(t);
            pixel_transform_affine(t, about(p, axis, Transform2D::scaling(vertical ? float2(1, -1) : float2(-1, 1))));
            /* A turned box leans the other way with what it holds, so it stays round it. */
            const float now = std::remainder(2.0f * axis - was, PI);
            if (pixel_transform_bent(t)) {
              t.axes = std::remainder(now - t.box_angle, 2.0f * PI);
            }
            else {
              t.box_angle = now;
            }
            return true;
          });
        });
    OpProperty axis;
    axis.name = "axis";
    axis.label = "Axis";
    axis.description = "Which way it flips";
    axis.kind = OpProperty::Kind::Enum;
    axis.items = {{"HORIZONTAL", "Horizontal"}, {"VERTICAL", "Vertical"}};
    axis.fallback = "HORIZONTAL";
    axis.expand = true;
    ot.props = {axis};
    operators().add(std::move(ot));
  }
  {
    OperatorType ot = transform_op(
        "raster.transform_distort", "Distort",
        "Move a corner or side of the box on its own",
        [](Context &C) {
          return changed(C, [&](PixelTransform &t) {
            const int handle = std::clamp(op_arg_int(C, "handle", 0), 0, 7);
            bool kept = false;
            CageMap cage = pixel_transform_cage_start(t, 1, kept);
            const float2 d = Transform2D::rotate(-t.box_angle)
                                 .apply_vector(raster_pixels_to_layer(
                                     *C.document, t.layer, {op_arg_float(C, "x", 0.0f), op_arg_float(C, "y", 0.0f)}));
            const int *nodes = DISTORT_NODES[handle];
            cage.nodes[size_t(nodes[0])] = cage.nodes[size_t(nodes[0])] + d;
            if (nodes[1] != nodes[0]) {
              cage.nodes[size_t(nodes[1])] = cage.nodes[size_t(nodes[1])] + d;
            }
            if (!kept) {
              t.axes = 0.0f;
            }
            pixel_transform_cage_set(t, cage, kept, true);
            return true;
          });
        });
    ot.props = {pixels_property("x", "Move X", "Pixels to the right"), pixels_property("y", "Y", "Pixels down")};
    operators().add(std::move(ot));
  }
  {
    OperatorType ot = transform_op(
        "raster.transform_warp", "Warp",
        "Bend the pixels on the Warp grid",
        [](Context &C) {
          return changed(C, [&](PixelTransform &t) {
            const int cells = std::clamp(op_arg_int(C, "cells", C.wm->tool_settings.warp_cells), 1, 8);
            bool kept = false;
            const CageMap start = pixel_transform_cage_start(t, cells, kept);
            CageMap cage = start;
            const float2 d = Transform2D::rotate(-t.box_angle)
                                 .apply_vector(raster_pixels_to_layer(
                                     *C.document, t.layer, {op_arg_float(C, "x", 0.0f), op_arg_float(C, "y", 0.0f)}));
            const int node = op_arg_int(C, "node", -2);
            if (node >= 0 && node < int(cage.nodes.size())) {
              cage.nodes[size_t(node)] = start.nodes[size_t(node)] + d;
            }
            else {
              cage.drag_place(start, arg_place(C, "grab_x", "grab_y", (start.lo + start.hi) * 0.5f), d);
            }
            pixel_transform_cage_set(t, cage, kept, false);
            return true;
          });
        });
    ot.props = {pixels_property("x", "Move X", "Pixels to the right"), pixels_property("y", "Y", "Pixels down")};
    operators().add(std::move(ot));
  }
  {
    OperatorType ot = transform_op(
        "raster.transform_pivot", "Move Pivot",
        "Move the box's pivot",
        [](Context &C) {
          return changed(C, [&](PixelTransform &t) {
            t.pivot = pixel_transform_pivot(t) +
                      raster_pixels_to_layer(*C.document, t.layer,
                                             {op_arg_float(C, "x", 0.0f), op_arg_float(C, "y", 0.0f)});
            return true;
          });
        });
    ot.props = {pixels_property("x", "Move X", "Pixels to the right"), pixels_property("y", "Y", "Pixels down")};
    operators().add(std::move(ot));
  }
  {
    OperatorType ot = transform_op(
        "raster.transform_turn_box", "Turn Box",
        "Turn the box's own axes, fitting it again round the pixels",
        [](Context &C) {
          return changed(C, [&](PixelTransform &t) {
            /* The pivot stays where it is; a distorted box is squared, and a Warp grid let go of (the next starts on
             * the box as it now stands: a step of its own). */
            t.pivot = pixel_transform_pivot(t);
            if (!t.steps.empty() && t.steps.back().cage.cells != 1) {
              pixel_transform_affine(t, Transform2D());
            }
            t.box_angle = std::remainder(rad(op_arg_float(C, "angle", 0.0f)), 2.0f * PI);
            t.axes = 0.0f;
            if (!t.steps.empty()) {
              t.steps.back().bent = false;
            }
            return true;
          });
        });
    ot.props = {op_float_property("angle", "Box Angle", "Degrees from the layer's axes", "0", -360.0f, 360.0f, 1.0f)};
    operators().add(std::move(ot));
  }
  {
    OperatorType ot = transform_op(
        "raster.transform_interpolation", "Interpolation",
        "How moved pixels are read: Smooth or Nearest",
        [](Context &C) {
          return changed(C, [&](PixelTransform &t) {
            t.smooth = op_arg(C, "interpolation", "SMOOTH") != "NEAREST";
            return true;
          });
        });
    OpProperty p;
    p.name = "interpolation";
    p.label = "Interpolation";
    p.description = "How the pixels are read where they land";
    p.kind = OpProperty::Kind::Enum;
    p.items = {{"SMOOTH", "Smooth"}, {"NEAREST", "Nearest"}};
    p.fallback = "SMOOTH";
    p.expand = true;
    ot.props = {p};
    operators().add(std::move(ot));
  }
}

static void session_operators_register()
{
  {
    OperatorType ot;
    ot.idname = "raster.transform_start";
    ot.name = "Transform Pixels";
    ot.description = "Put a box round the selected pixels to move, turn, scale and bend them";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) {
      const Layer *layer = C.document ? document_active_layer(*C.document) : nullptr;
      return layer && layer->is_raster() && !C.document->pixel_transform;
    };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      Layer &layer = *document_active_layer(doc);
      if (!raster_pixels_editable(C, layer)) {
        return OpStatus::Cancelled;
      }
      PixelTransformPtr t = pixel_transform_begin(doc, layer);
      if (!t) {
        report_banner(ReportType::Warning, doc.raster_selection ? "Nothing to transform there"
                                                                : "Nothing to transform: the layer has no pixels");
        return OpStatus::Cancelled;
      }
      doc.pixel_transform = std::move(t);
      /* The box is the Select tool's. */
      ToolSettings &ts = C.wm->tool_settings;
      ts.tool = Tool::Select;
      ts.tool_temporary = false;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  operators().add(transform_op("raster.transform_apply", "Apply Transform",
                               "Lay the pixels down where the box has them",
                               [](Context &C) {
                                 C.document->pixel_transform = nullptr;
                                 return OpStatus::Finished;
                               }));
  operators().add(transform_op("raster.transform_cancel", "Cancel Transform",
                               "Put the pixels and the selection back as they were before the box", [](Context &C) {
                                 Document &doc = *C.document;
                                 const PixelTransformPtr t = doc.pixel_transform;
                                 if (Layer *layer = layer_find(doc, t->layer)) {
                                   layer->raster = t->original;
                                   layer_touch(*layer);
                                 }
                                 doc.raster_selection = t->selection;
                                 doc.pixel_transform = nullptr;
                                 return OpStatus::Finished;
                               }));
  {
    OperatorType ot = transform_op("raster.transform_warp_toggle", "Transform or Warp",
                                   "Switch the box between Transform and Warp", [](Context &C) {
                                     ToolSettings &ts = C.wm->tool_settings;
                                     ts.gizmo_mode = ts.gizmo_mode == 1 ? 0 : 1;
                                     return OpStatus::Finished;
                                   });
    ot.flag = 0;
    operators().add(std::move(ot));
  }
  /* The arrow keys: a pixel's move, ten with Shift, each a Move step of its own. */
  struct Nudge {
    const char *idname, *name;
    float x, y;
  };
  static const Nudge nudges[] = {
      {"raster.transform_nudge_left", "Nudge Left", -1, 0},
      {"raster.transform_nudge_right", "Nudge Right", 1, 0},
      {"raster.transform_nudge_up", "Nudge Up", 0, -1},
      {"raster.transform_nudge_down", "Nudge Down", 0, 1},
      {"raster.transform_nudge_left_far", "Nudge Left 10", -10, 0},
      {"raster.transform_nudge_right_far", "Nudge Right 10", 10, 0},
      {"raster.transform_nudge_up_far", "Nudge Up 10", 0, -10},
      {"raster.transform_nudge_down_far", "Nudge Down 10", 0, 10},
  };
  for (const Nudge &n : nudges) {
    char fx[16], fy[16];
    std::snprintf(fx, sizeof(fx), "%g", double(n.x));
    std::snprintf(fy, sizeof(fy), "%g", double(n.y));
    OperatorType ot = transform_op(n.idname, "Move", "Move the pixels in the box by whole pixels", [n](Context &C) {
      return moved(C, n.x, n.y);
    });
    ot.props = {op_float_property("x", "Move X", "Pixels to the right", fx, -100000.0f, 100000.0f, 1.0f),
                op_float_property("y", "Y", "Pixels down", fy, -100000.0f, 100000.0f, 1.0f)};
    operators().add(std::move(ot));
  }
}

void raster_transform_operators_register()
{
  change_operators_register();
  session_operators_register();
}

/* Transform Pixels is applied first by anything else that changes the document (its pixels are already in place, so
 * the box just goes), and by a save. */
void raster_transform_apply_before(Context &C, const OperatorType &ot)
{
  if (!C.document || !C.document->pixel_transform) {
    return;
  }
  const bool own = ot.idname.rfind("raster.transform_", 0) == 0;
  const bool save = ot.idname.rfind("wm.save", 0) == 0;
  if (!own && ((ot.flag & OPTYPE_UNDO) || save)) {
    C.document->pixel_transform = nullptr;
  }
}

}  // namespace oanim
