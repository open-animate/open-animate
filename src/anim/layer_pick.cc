#include "anim/line_align.hh"
#include "anim/layer_pick.hh"

#include <algorithm>
#include <set>

#include "anim/deform.hh"
#include "anim/draw_order.hh"
#include "anim/joint_patch.hh"
#include "data/document.hh"
#include "data/fill_area.hh"
#include "data/line_end_clear.hh"
#include "data/raster.hh"
#include "data/vector.hh"

namespace oanim {

/* Even-odd: whether `p` is inside the closed polygon. */
static bool inside_polygon(const std::vector<float2> &poly, float2 p)
{
  bool in = false;
  for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
    const float2 a = poly[i], b = poly[j];
    if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) {
      in = !in;
    }
  }
  return in;
}

/* Whether a drawing covers `p` (in its layer's space): a fill containing it, or a line within its
 * half width plus `extra`. `fills_only` leaves lines out, `strokes_only` fills, `filled` fills every
 * shape (a mask's Shape and Fill Every Shape). Each connected run of a shape's edges counts, as
 * drawn. */
static bool drawing_covers(const VectorDrawing &drawing, float2 p, float extra, bool fills_only, bool filled,
                           bool strokes_only = false, bool inside_stroke = false)
{
  std::vector<float2> outline;
  for (const Shape &whole : drawing.shapes) {
    /* (One whose fill or line others show instead, cut away by a sub shape or worked into one, shows none of it.) */
    if (whole.hidden || (whole.merged_fill && whole.merged_line)) {
      continue;
    }
    /* With a fill rule its loops fill together: inside means inside that fill, not in a hole. */
    const std::vector<Shape> runs = shape_runs(drawing, whole);
    const bool together = whole.fill_rule != FillRule::Loops && runs.size() > 1;
    const std::vector<std::vector<float2>> loops = together ? shape_fill_loops(drawing, whole, 12)
                                                           : std::vector<std::vector<float2>>();
    for (const Shape &shape : runs) {
      bool closed = false;
      shape_outline(drawing, shape, 12, outline, nullptr, &closed);
      if (outline.size() < 2) {
        continue;
      }
      if (!strokes_only && !whole.merged_fill && ((shape.has_fill && closed) || filled) && outline.size() >= 3 &&
          (together ? fill_contains(loops, whole.fill_rule, p) : inside_polygon(outline, p))) {
        /* Inside the Stroke: not within the line's inner half. */
        bool in_line = false;
        if (inside_stroke && shape.has_outline && !whole.merged_line) {
          const float r = shape.style.line_width * 0.5f;
          const size_t n = outline.size();
          for (size_t i = 0; i < n && !in_line; i++) {
            in_line = distance_to_segment(p, outline[i], outline[(i + 1) % n]) < r;
          }
        }
        if (!in_line) {
          return true;
        }
      }
      if (fills_only || !shape.has_outline || whole.merged_line) {
        continue;
      }
      const float reach = shape.style.line_width * 0.5f + extra;
      if (reach <= 0.0f) {
        continue;
      }
      const size_t n = outline.size();
      for (size_t i = 0; i + 1 < n + (closed ? 1 : 0); i++) {
        if (distance_to_segment(p, outline[i], outline[(i + 1) % n]) <= reach) {
          return true;
        }
      }
    }
  }
  return false;
}

/* Whether a layer (a drawing, or anything in a group) covers `at`, in document space. `shown_only`:
 * hidden layers don't count (a clip base); otherwise they do (a mask layer is often hidden). */
static bool layer_covers(const Document &doc, const Layer &layer, float2 at, float extra, bool fills_only,
                         bool filled, bool shown_only, bool strokes_only = false, bool inside_stroke = false)
{
  if (shown_only && !layer.shown()) {
    return false;
  }
  if (layer.is_group()) {
    for (const Layer &child : layer.children) {
      if (layer_covers(doc, child, at, extra, fills_only, filled, shown_only, strokes_only, inside_stroke)) {
        return true;
      }
    }
    return false;
  }
  if (!layer.has_shapes()) {
    return false;
  }
  VectorDrawing drawing = layer_has_modifier_effect(doc, layer, false) ? layer_evaluated_drawing(doc, layer, false)
                                                                       : layer_drawing(doc, layer);
  /* Its lines where they are drawn (placed inside or outside their wireframe). */
  drawing_lines_align(drawing, line_align_tolerance(doc));
  const Transform2D to_document = layer_world_transform(doc, layer.id);
  const float scale = std::max(length(to_document.apply_vector({1.0f, 0.0f})), 1e-9f);
  return drawing_covers(drawing, to_document.inverted().apply(at), extra / scale, fills_only, filled, strokes_only,
                        inside_stroke);
}

static bool rows_show_at(const Document &doc, const Layer &owner, const std::vector<LayerMask> &rows, float2 at,
                         int depth);

/* Whether there is a way to ask if `source`, an Alpha Mask's, shows at a place: a gradient, media and the like cover what
 * their colours say, which isn't worked out here. */
static bool alpha_source_asked(const Layer &source, const std::vector<uint64_t> &left_out)
{
  if (source.edit_out || std::find(left_out.begin(), left_out.end(), source.id) != left_out.end()) {
    return true;
  }
  if (source.is_group()) {
    return std::all_of(source.children.begin(), source.children.end(),
                       [&](const Layer &child) { return alpha_source_asked(child, left_out); });
  }
  return source.is_raster() || (source.has_shapes() && !source.is_gradient());
}

static bool alpha_steps_asked(const Document &doc, const std::vector<MaskStep> &steps)
{
  return std::all_of(steps.begin(), steps.end(), [&](const MaskStep &step) {
    return alpha_steps_asked(doc, step.children) &&
           std::all_of(step.layers.begin(), step.layers.end(), [&](uint64_t id) {
             const Layer *source = layer_find(doc, id);
             return !source || alpha_source_asked(*source, step.left_out);
           });
  });
}

/* A layer's cards (and Clip to Below's) that are on in the viewport, without steps naming nothing
 * (nor cards that mask only lines: a layer's fills, which picking and clip bases go by, ignore them); and its Alpha Masks,
 * those that can be asked. */
static std::vector<LayerMask> live_rows(const Document &doc, const Layer &layer)
{
  std::vector<LayerMask> cards = layer_alpha_cards(doc, layer, false);
  std::erase_if(cards, [&](const LayerMask &m) { return !alpha_steps_asked(doc, m.steps); });
  for (LayerMask m : layer_mask_cards(doc, layer)) {
    if (!m.enabled || (m.cuts == MaskCuts::Lines && !m.clip)) {
      continue;
    }
    const auto live = [&](MaskStep &step) {
      std::erase_if(step.layers, [&](uint64_t id) { return id == layer.id || !layer_find(doc, id); });
    };
    for (MaskStep &step : m.steps) {
      live(step);
      for (MaskStep &child : step.children) {
        live(child);
      }
      std::erase_if(step.children, mask_step_empty);
    }
    std::erase_if(m.steps, mask_step_empty);
    if (!m.steps.empty()) {
      cards.push_back(std::move(m));
    }
  }
  return cards;
}

/* Clip to Below's base at `at`, as it shows: its shown layers, each where its own masks let it. */
static bool clip_base_shows(const Document &doc, const Layer &base, float2 at, bool fills_only, int depth)
{
  if (!base.shown()) {
    return false;
  }
  if (base.is_group()) {
    if (depth < 2 && !rows_show_at(doc, base, live_rows(doc, base), at, depth + 1)) {
      return false;
    }
    for (const Layer &child : base.children) {
      if (clip_base_shows(doc, child, at, fills_only, depth)) {
        return true;
      }
    }
    return false;
  }
  /* (Pixels and gradients have no shapes to ask: taken as everywhere.) */
  return (!base.has_shapes() || base.is_gradient() || layer_covers(doc, base, at, 0.0f, fills_only, false, true)) &&
         (depth >= 2 || rows_show_at(doc, base, live_rows(doc, base), at, depth + 1));
}

/* An Alpha Mask's masking layer at `at`, as its picture has it (the renderer's draw_alpha_source): its layers shown or hidden,
 * but for those left out, each under its own masks, the masking layer itself not under its own Clip to Below. */
static bool alpha_source_shows(const Document &doc, const Layer &source, float2 at, const MaskStep &step,
                               int depth, bool top = true)
{
  if (source.edit_out || source.opacity <= 0.0f || std::find(step.left_out.begin(), step.left_out.end(), source.id) != step.left_out.end()) {
    return false;
  }
  if (depth < 2) {
    std::vector<LayerMask> rows = live_rows(doc, source);
    if (top) {
      std::erase_if(rows, [](const LayerMask &m) { return m.clip; });
    }
    if (!rows_show_at(doc, source, rows, at, depth + 1)) {
      return false;
    }
  }
  if (source.is_group()) {
    return std::any_of(source.children.begin(), source.children.end(), [&](const Layer &child) {
      return alpha_source_shows(doc, child, at, step, depth, false);
    });
  }
  if (source.is_raster()) {
    return raster_pixel(source.raster, layer_world_transform(doc, source.id).inverted().apply(at)).a > 0.01f;
  }
  /* (Its fills end at their lines' inner edge.) */
  return layer_covers(doc, source, at, 0.0f, step.fills_only, step.filled, false, step.strokes_only, step.fills_only);
}

/* Steps painted on `start`, top to bottom: whether `at` ends up white. (`alpha`: an Alpha Mask's.) */
static bool steps_paint_at(const Document &doc, const std::vector<MaskStep> &steps, bool start, float2 at, int depth,
                           bool alpha);

/* Whether `at` is in a step's shape, before Invert. */
static bool step_covers_at(const Document &doc, const MaskStep &step, float2 at, int depth, bool alpha)
{
  if (step.group) {
    return steps_paint_at(doc, step.children, false, at, depth, alpha);
  }
  /* Its layers combined: any of them, the first and none of the others, or all of them. */
  bool inside = false;
  bool first = true;
  for (const uint64_t id : step.layers) {
    const Layer *source = layer_find(doc, id);
    if (!source) {
      continue;
    }
    bool here = false;
    if (step.clip) {
      here = clip_base_shows(doc, *source, at, step.fills_only, depth);
    }
    else if (alpha) {
      here = alpha_source_shows(doc, *source, at, step, depth);
    }
    else {
      here = layer_covers(doc, *source, at, 0.0f, step.fills_only, step.filled, false, step.strokes_only,
                          step.fills_only && step.inside_stroke);
    }
    const MaskCombine combine = step.clip || first ? MaskCombine::Union : step.combine;
    first = false;
    if (combine == MaskCombine::Union) {
      inside = inside || here;
      if (inside && step.combine == MaskCombine::Union) {
        break;
      }
    }
    else if (combine == MaskCombine::Difference) {
      inside = inside && !here;
    }
    else {
      inside = inside && here;
    }
    if (!inside && step.combine != MaskCombine::Union) {
      break;
    }
  }
  return inside;
}

static bool steps_paint_at(const Document &doc, const std::vector<MaskStep> &steps, bool start, float2 at, int depth,
                           bool alpha)
{
  bool shows = start;
  for (const MaskStep &step : steps) {
    if (step.whole || step_covers_at(doc, step, at, depth, alpha) != step.invert) {
      shows = step.mode == MaskMode::Add;
    }
  }
  return shows;
}

/* Cards, each its steps painted on its start, all of which must show, as the renderer evaluates them
 * (data/layer.hh). A step's mask layers lend their shapes as drawn, before their own masks, as the
 * renderer does; Clip to Below's base and an Alpha Mask's layers count as they show. */
static bool rows_show_at(const Document &doc, const Layer & /*owner*/, const std::vector<LayerMask> &cards, float2 at,
                         int depth)
{
  for (const LayerMask &card : cards) {
    if (!steps_paint_at(doc, card.steps, card.start_shown, at, depth, card.kind == MaskKind::Alpha)) {
      return false;
    }
  }
  return true;
}

LineCutter line_cutter(const Document &doc, const Layer &layer, bool render, uint64_t over, const std::set<uint64_t> *only)
{
  LineCutter cutter;
  bool any_brush = false;
  /* A layer drawn in pieces (Follow Draw Order) has its lines cut once, by the whole mask. */
  const MaskPiecesScope whole({}, true);
  for (const Layer *l = &layer; l; l = layer_parent(const_cast<Document &>(doc), l->id)) {
    /* Each card that ends lines is a level of its own: the lines show where every one of them shows.
     * (As layer_mask_cards gives them: two layers merged into one outline don't cut each other.) */
    for (const LayerMask &card : layer_mask_cards(doc, *l)) {
      bool flat = false;
      if (!(render ? card.render : card.enabled) || !mask_card_ends_lines(card, &flat)) {
        continue;
      }
      std::vector<LineCutter::Row> rows;
      const auto make_row = [&](auto &&make, const MaskStep &m) -> LineCutter::Row {
        LineCutter::Row row;
        row.mode = int(m.mode);
        row.invert = m.invert;
        row.fills_only = m.fills_only;
        row.strokes_only = m.strokes_only;
        row.inside_stroke = m.fills_only && m.inside_stroke;
        row.combine = m.combine;
        row.group = m.group;
        row.whole = m.whole;
        for (const MaskStep &child : m.children) {
          row.kids.push_back(make(make, child));
        }
        const auto add = [&](auto &&self, const Layer &source) -> void {
          if (source.is_group()) {
            for (const Layer &child : source.children) {
              self(self, child);
            }
            return;
          }
          if (!source.has_shapes()) {
            return;
          }
          VectorDrawing drawing = layer_has_modifier_effect(doc, source, render)
                                      ? layer_evaluated_drawing(doc, source, render)
                                      : layer_drawing(doc, source);
          drawing_lines_align(drawing, line_align_tolerance(doc));
          const Transform2D to_document = layer_world_transform(doc, source.id);
          const float scale = length(to_document.apply_vector({1.0f, 0.0f}));
          for (const Shape &whole : drawing.shapes) {
            if (whole.hidden || (whole.merged_fill && whole.merged_line)) {
              continue;
            }
            const std::vector<Shape> runs = shape_runs(drawing, whole);
            std::vector<std::vector<float2>> loops;
            if (whole.fill_rule != FillRule::Loops && runs.size() > 1) {
              loops = shape_fill_loops(drawing, whole, 12);
              for (std::vector<float2> &loop : loops) {
                for (float2 &q : loop) {
                  q = to_document.apply(q);
                }
              }
            }
            for (const Shape &shape : runs) {
              LineCutter::Piece piece;
              piece.fill_loops = loops;
              piece.fill_rule = whole.fill_rule;
              shape_outline(drawing, shape, 12, piece.outline, nullptr, &piece.closed);
              if (piece.outline.size() < 2) {
                continue;
              }
              for (float2 &p : piece.outline) {
                p = to_document.apply(p);
              }
              piece.area = !whole.merged_fill && ((shape.has_fill && piece.closed) || m.filled) &&
                           piece.outline.size() >= 3;
              piece.line = !whole.merged_line && shape.has_outline && shape.style.line_width > 0.0f;
              piece.half = shape.style.line_width * 0.5f * scale;
              piece.source = row.sources;
              row.pieces.push_back(std::move(piece));
            }
          }
        };
        for (const uint64_t id : m.layers) {
          if (const Layer *source = layer_find(const_cast<Document &>(doc), id); source && id != l->id) {
            add(add, *source);
            row.sources++;
          }
        }
        return row;
      };
      for (const MaskStep &m : card.steps) {
        rows.push_back(make_row(make_row, m));
      }
      if (rows.empty()) {
        continue;
      }
      if (!any_brush && !flat) {
        cutter.reach = card.line_reach;
      }
      any_brush = any_brush || !flat;
      rows.front().start_shown = card.start_shown;
      cutter.levels.push_back(std::move(rows));
    }
  }
  cutter.flat = !cutter.levels.empty() && !any_brush;
  if (!doc.joint_patches.empty()) {
    cutter.joint = joint_line_cuts(doc, layer, render, only);
    if (over != 0) {
      cutter.only_in = joint_lines_over_in(doc, layer, over, render);
    }
    /* Lines that only patches cut end with their middles on the other piece's edge, where its own line goes on. */
    if (cutter.levels.empty() && cutter.joint.on) {
      cutter.reach = 0.5f;
    }
  }
  return cutter;
}

/* Whether the pieces of the row's layer `source` (or of all its layers, -1) cover `p`. */
static bool cutter_pieces_cover(const LineCutter::Row &row, float2 p, int source)
{
  for (const LineCutter::Piece &piece : row.pieces) {
    if (source >= 0 && piece.source != source) {
      continue;
    }
    const size_t n = piece.outline.size();
    const auto near_line = [&](float reach) {
      for (size_t i = 0; i + 1 < n + (piece.closed ? 1 : 0); i++) {
        if (distance_to_segment(p, piece.outline[i], piece.outline[(i + 1) % n]) <= reach) {
          return true;
        }
      }
      return false;
    };
    if (!row.strokes_only && piece.area &&
        (piece.fill_loops.empty() ? inside_polygon(piece.outline, p)
                                  : fill_contains(piece.fill_loops, piece.fill_rule, p)) &&
        !(row.inside_stroke && piece.line && near_line(piece.half)))
    {
      return true;
    }
    if (!row.fills_only && piece.line && piece.half > 0.0f && near_line(piece.half)) {
      return true;
    }
  }
  return false;
}

static bool cutter_row_covers(const LineCutter::Row &row, float2 p)
{
  if (row.group) {
    bool shows = false;
    for (const LineCutter::Row &kid : row.kids) {
      if (kid.whole || cutter_row_covers(kid, p) != kid.invert) {
        shows = MaskMode(kid.mode) == MaskMode::Add;
      }
    }
    return shows;
  }
  if (row.combine == MaskCombine::Union || row.sources < 2) {
    return cutter_pieces_cover(row, p, -1);
  }
  /* The first layer's shape, the others cut out of it or kept only where they all are. */
  if (!cutter_pieces_cover(row, p, 0)) {
    return false;
  }
  for (int k = 1; k < row.sources; k++) {
    if (cutter_pieces_cover(row, p, k) == (row.combine == MaskCombine::Difference)) {
      return false;
    }
  }
  return true;
}

bool line_piece_fills(const LineCutter::Piece &piece, float2 at)
{
  return piece.area && (piece.fill_loops.empty() ? inside_polygon(piece.outline, at)
                                                 : fill_contains(piece.fill_loops, piece.fill_rule, at));
}

bool line_joint_covers(const LineCutter::Joint::Cover &cover, float2 at)
{
  const auto fills = [&](const LineCutter::Piece &piece) { return line_piece_fills(piece, at); };
  return (!cover.zoned || std::any_of(cover.zone.begin(), cover.zone.end(), fills)) &&
         std::any_of(cover.pieces.begin(), cover.pieces.end(), fills);
}

float line_joint_width(const LineCutter::Joint &joint, float2 at)
{
  float most = -1.0f;
  for (const LineCutter::Joint::Crease &crease : joint.creases) {
    for (size_t i = 0; i + 1 < crease.points.size(); i++) {
      const float2 a = crease.points[i], go = crease.points[i + 1] - a;
      const float along = dot(at - a, go) / std::max(dot(go, go), 1e-20f), t = std::clamp(along, 0.0f, 1.0f);
      /* (Not on past its end.) */
      if (distance(at, a + go * t) <= crease.within && !(crease.ends && i + 2 == crease.points.size() && along > 1.0f)) {
        most = std::max(most, crease.widths[i] + (crease.widths[i + 1] - crease.widths[i]) * t);
      }
    }
  }
  if (most < 0.0f) {
    most = std::any_of(joint.covers.begin(), joint.covers.end(),
                       [&](const LineCutter::Joint::Cover &cover) { return line_joint_covers(cover, at); }) ?
               0.0f :
               1.0f;
  }
  for (const LineCutter::Joint::Corner &corner : joint.corners) {
    if (most <= 0.0f || distance(at, corner.at) > corner.half * 2.0f) {
      continue;
    }
    float least = 1e30f, wide = 0.0f;
    for (size_t i = 0; i + 1 < corner.points.size(); i++) {
      const float2 a = corner.points[i], go = corner.points[i + 1] - a;
      const float t = std::clamp(dot(at - a, go) / std::max(dot(go, go), 1e-20f), 0.0f, 1.0f);
      if (const float d = distance(at, a + go * t); d < least) {
        least = d;
        wide = corner.widths[i] + (corner.widths[i + 1] - corner.widths[i]) * t;
      }
    }
    most = std::min(most, (least + wide) / corner.half);
  }
  return most;
}

float line_cutter_width(const LineCutter &cutter, float2 at)
{
  return cutter.joint.on ? line_joint_width(cutter.joint, at) : 1.0f;
}

bool line_cutter_shows(const LineCutter &cutter, float2 at)
{
  return line_cutter_levels_show(cutter, at) && line_cutter_width(cutter, at) > 0.0f &&
         (cutter.only_in.empty() || std::any_of(cutter.only_in.begin(), cutter.only_in.end(), [&](const LineCutter::Piece &p) {
            return line_piece_fills(p, at);
          }));
}

void line_joint_widths(const LineCutter &cutter, const Transform2D &to_document, std::vector<float2> &outline,
                       std::vector<float> &radii, std::vector<bool> &visible, std::vector<StrokeJoin> &joins, bool closed,
                       std::vector<float> *opacity)
{
  if (!cutter.joint.on || outline.size() < 2) {
    return;
  }
  /* The creases' points where they narrow, each on the line's piece it is nearest. */
  std::vector<std::pair<size_t, float>> more;
  const Transform2D back = to_document.inverted();
  const size_t n = outline.size(), pieces = closed ? n : n - 1;
  for (const LineCutter::Joint::Corner &corner : cutter.joint.corners) {
    /* Places as close as its narrowing needs, either side of the corner. */
    constexpr int EACH = 6;
    for (size_t i = 0; i < pieces; i++) {
      const float2 a = to_document.apply(outline[i]), go = to_document.apply(outline[(i + 1) % n]) - a;
      const float size = length(go);
      if (size <= 1e-7f) {
        continue;
      }
      const float near = dot(corner.at - a, go) / (size * size);
      if (distance(corner.at, a + go * std::clamp(near, 0.0f, 1.0f)) > corner.half) {
        continue;
      }
      for (int k = -EACH; k <= EACH; k++) {
        const float t = near + float(k) / float(EACH) * corner.half / size;
        if (t > 1e-3f && t < 1.0f - 1e-3f) {
          more.push_back({i, t});
        }
      }
    }
  }
  for (const LineCutter::Joint::Crease &crease : cutter.joint.creases) {
    for (size_t k = 0; k < crease.points.size(); k++) {
      const float w = crease.widths[k];
      if (w >= 1.0f && (k == 0 || crease.widths[k - 1] >= 1.0f) &&
          (k + 1 >= crease.widths.size() || crease.widths[k + 1] >= 1.0f))
      {
        continue;
      }
      const float2 p = back.apply(crease.points[k]);
      float least = 1e30f, at = 0.0f;
      size_t on = 0;
      for (size_t i = 0; i < pieces; i++) {
        const float2 a = outline[i], go = outline[(i + 1) % n] - a;
        const float t = std::clamp(dot(p - a, go) / std::max(dot(go, go), 1e-20f), 0.0f, 1.0f);
        const float d = distance(p, a + go * t);
        if (d < least) {
          least = d;
          at = t;
          on = i;
        }
      }
      if (at > 1e-3f && at < 1.0f - 1e-3f) {
        more.push_back({on, at});
      }
    }
  }
  std::sort(more.begin(), more.end());
  std::vector<float2> points;
  std::vector<float> half, faint;
  std::vector<bool> shown;
  std::vector<StrokeJoin> kinds;
  size_t next = 0;
  for (size_t i = 0; i < n; i++) {
    const size_t j = (i + 1) % n;
    points.push_back(outline[i]);
    half.push_back(radii[i]);
    kinds.push_back(i < joins.size() ? joins[i] : StrokeJoin::Round);
    shown.push_back(i >= visible.size() || visible[i]);
    if (opacity && !opacity->empty()) {
      faint.push_back((*opacity)[i]);
    }
    for (; next < more.size() && more[next].first == i; next++) {
      const float t = more[next].second;
      points.push_back(outline[i] + (outline[j] - outline[i]) * t);
      half.push_back(radii[i] + (radii[j] - radii[i]) * t);
      kinds.push_back(StrokeJoin::Round);
      shown.push_back(shown.back());
      if (opacity && !opacity->empty()) {
        faint.push_back((*opacity)[i] + ((*opacity)[j] - (*opacity)[i]) * t);
      }
    }
  }
  for (size_t i = 0; i < points.size(); i++) {
    /* (A covered place keeps its width: line_runs leaves it out, its middle on the edge where the line stops.) */
    const float w = line_cutter_width(cutter, to_document.apply(points[i]));
    half[i] *= w > 0.0f ? w : 1.0f;
  }
  /* The very end is nothing across. */
  for (const LineTip &tip : cutter.joint.tips) {
    for (size_t i = 0; !tip.flat && i < points.size(); i++) {
      if (distance(to_document.apply(points[i]), tip.at) <= 1e-5f) {
        half[i] = 0.0f;
      }
    }
  }
  outline = std::move(points);
  radii = std::move(half);
  visible = std::move(shown);
  joins = std::move(kinds);
  if (opacity && !opacity->empty()) {
    *opacity = std::move(faint);
  }
}

bool line_cutter_levels_show(const LineCutter &cutter, float2 at)
{
  for (const std::vector<LineCutter::Row> &rows : cutter.levels) {
    bool shows = rows.front().start_shown;
    for (const LineCutter::Row &row : rows) {
      bool inside = row.whole || cutter_row_covers(row, at);
      if (row.invert && !row.whole) {
        inside = !inside;
      }
      if (inside) {
        shows = MaskMode(row.mode) == MaskMode::Add;
      }
    }
    if (!shows) {
      return false;
    }
  }
  return true;
}

bool layer_masks_show_at(const Document &doc, const Layer &layer, float2 at)
{
  for (const Layer *l = &layer; l; l = layer_parent(const_cast<Document &>(doc), l->id)) {
    if (!rows_show_at(doc, *l, live_rows(doc, *l), at, 0)) {
      return false;
    }
  }
  return true;
}

bool layer_selectable(const Document &doc, uint64_t id)
{
  const Layer *layer = layer_find(doc, id);
  if (!layer || !layer->selectable) {
    return false;
  }
  for (const Layer *p = layer_parent(const_cast<Document &>(doc), id); p; p = layer_parent(const_cast<Document &>(doc), p->id)) {
    if (!p->selectable) {
      return false;
    }
  }
  return true;
}

std::vector<uint64_t> layers_at(const Document &doc, float2 at, const LayerPickOptions &options)
{
  /* Local View's layers with what's inside them and the groups holding them. */
  std::set<uint64_t> local;
  for (const uint64_t id : options.local_view) {
    const Layer *layer = layer_find(doc, id);
    if (!layer) {
      continue;
    }
    const auto inside = [&](auto &&self, const Layer &l) -> void {
      local.insert(l.id);
      for (const Layer &child : l.children) {
        self(self, child);
      }
    };
    inside(inside, *layer);
    for (const Layer *p = layer_parent(const_cast<Document &>(doc), id); p; p = layer_parent(const_cast<Document &>(doc), p->id)) {
      local.insert(p->id);
    }
  }
  const std::vector<DrawStep> order = draw_order_drawings(doc, [&](const Layer &l) {
    return l.visible && !l.patch_shape && (l.render_visible || options.show_guides) && (local.empty() || local.contains(l.id));
  });
  std::vector<uint64_t> hits;
  for (auto it = order.rbegin(); it != order.rend(); ++it) {
    const Layer &layer = *it->layer;
    if (!layer.has_shapes() || (options.selectable_only && !layer_selectable(doc, layer.id)) ||
        std::find(hits.begin(), hits.end(), layer.id) != hits.end())
    {
      continue;
    }
    /* (A piece shows where the layer it lies on does.) */
    const MaskPiecesScope pieces(it->pieces);
    const bool on = std::all_of(it->pieces.begin(), it->pieces.end(), [&](const MaskPiece &p) {
      const Layer *onto = p.rest ? nullptr : layer_find(doc, p.onto.front());
      return !onto || layer_masks_show_at(doc, *onto, at);
    });
    if (on && layer_covers(doc, layer, at, options.tolerance, false, false, true) && layer_masks_show_at(doc, layer, at)) {
      hits.push_back(layer.id);
    }
  }
  return hits;
}

uint64_t layer_pick_group(const Document &doc, uint64_t id)
{
  uint64_t top = id;
  for (const Layer *p = layer_parent(const_cast<Document &>(doc), id); p; p = layer_parent(const_cast<Document &>(doc), p->id)) {
    top = p->id;
  }
  return top;
}

void layer_pick_keep(Document &doc, uint64_t id)
{
  Layer *layer = layer_find(doc, id), *previous = layer_find(doc, doc.active_layer);
  if (!layer || (layer == previous && doc.active_unpicked != id)) {
    return;
  }
  if (!layer->selected) {
    layer_pick_apply(doc, id, LayerPickMode::Set);
    return;
  }
  if (previous && doc.active_unpicked != previous->id) {
    previous->selected = true;
  }
  doc.active_layer = id;
  doc.active_unpicked = 0;
}

bool layer_pick_apply(Document &doc, uint64_t id, LayerPickMode mode)
{
  Layer *layer = layer_find(doc, id);
  if (!layer || id == SIMULATION_LAYER_ID || id == CAMERA_LAYER_ID) {
    return false;
  }
  const auto picked = [&](const Layer &l) { return l.selected || l.id == doc.active_layer; };
  const uint64_t selection_before = document_selection_hash(doc);
  const bool was_picked = picked(*layer);
  if (mode == LayerPickMode::Set) {
    for (const Layer *l : document_layers_flat(doc)) {
      layer_find(doc, l->id)->selected = false;
    }
    doc.camera.selected = false;
    doc.active_layer = id;
    doc.active_unpicked = 0;
  }
  else if (mode == LayerPickMode::Toggle && !was_picked) {
    /* Added: the layer that was active stays picked, and the new one is active. */
    if (Layer *previous = layer_find(doc, doc.active_layer); previous && previous->id != id) {
      previous->selected = true;
    }
    layer->selected = false;
    doc.active_layer = id;
    doc.active_unpicked = 0;
  }
  else if (was_picked) {
    /* Taken out: another picked layer becomes active (the only one picked stays, as some layer is
     * always active). */
    layer->selected = false;
    if (doc.active_layer == id) {
      for (const Layer *l : document_layers_flat(doc)) {
        if (l->selected && l->id != id) {
          doc.active_layer = l->id;
          layer_find(doc, l->id)->selected = false;
          break;
        }
      }
    }
  }
  return document_selection_hash(doc) != selection_before;
}

void line_runs(const std::vector<float2> &outline, const std::vector<float> &radii, const std::vector<bool> &visible,
               const std::vector<StrokeJoin> &joins, bool closed, const LineCutter *cutter,
               const Transform2D &to_document, const LineRunStroke &stroke, const std::vector<float> *opacity)
{
  const auto shows_at = [&](float2 p) { return line_cutter_shows(*cutter, to_document.apply(p)); };
  /* Whether an end sits right (line_end_clear): off the masks' edges by its Reach, a Joint Patch's by its middle. */
  const auto ends_clear = [&](float2 p, float clear) {
    if (!cutter->joint.on) {
      return line_end_clear(shows_at, p, clear);
    }
    return shows_at(p) && line_end_clear([&](float2 q) { return line_cutter_levels_show(*cutter, to_document.apply(q)); },
                                         p, clear);
  };
  std::vector<float2> run;
  std::vector<float> run_radii, run_opacity;
  std::vector<StrokeJoin> run_joins;
  if (opacity && opacity->size() != outline.size()) {
    opacity = nullptr;
  }
  static const std::vector<float> no_opacity;
  /* The opacity at sample `i`, or between `i` and `j` at `t`. */
  const auto opacity_at = [&](int i, int j, float t) {
    return (*opacity)[size_t(i)] + ((*opacity)[size_t(j)] - (*opacity)[size_t(i)]) * t;
  };
  const int n = int(outline.size());
  const int pieces = closed ? n : n - 1;
  /* End Lines at Edge: whether each point shows (all of them without it). */
  std::vector<char> shows(size_t(n), 1);
  bool cut_any = false;
  if (cutter) {
    for (int i = 0; i < n; i++) {
      shows[size_t(i)] = shows_at(outline[size_t(i)]);
      cut_any = cut_any || !shows[size_t(i)];
    }
  }
  int hidden_at = -1;
  for (int i = 0; i < pieces && hidden_at < 0; i++) {
    hidden_at = visible[i] ? -1 : i;
  }
  if (hidden_at < 0 && !cut_any) {
    stroke(outline, radii, closed, joins, opacity ? *opacity : no_opacity);
  }
  else {
    /* Hidden edges (and End Lines at Edge) break the outline into open runs. A closed
     * outline starts just after a hidden piece, or at a point cut away, so no run wraps
     * around its start. */
    int start = 0;
    if (closed) {
      start = hidden_at >= 0 ? hidden_at + 1 : 0;
      if (hidden_at < 0) {
        /* (One the ends don't grow to past the edge, Reach's: opened beside the edge, an end had nowhere to go.) */
        const float share = cutter->flat ? 0.0f : 1.0f - 2.0f * cutter->reach;
        bool out_of_reach = false;
        for (int i = 0; i < n && !out_of_reach; i++) {
          if (!shows[size_t(i)]) {
            start = i;
            out_of_reach = share >= 0.0f || !ends_clear(outline[size_t(i)], radii[size_t(i)] * share);
          }
        }
      }
    }
    run.clear();
    run_radii.clear();
    run_joins.clear();
    run_opacity.clear();
    const auto flush_run = [&] {
      if (run.size() >= 2) {
        stroke(run, run_radii, false, run_joins, run_opacity);
      }
      run.clear();
      run_radii.clear();
      run_joins.clear();
      run_opacity.clear();
    };
    const auto add = [&](float2 p, float r, StrokeJoin join, int i, int j, float t) {
      run.push_back(p);
      run_radii.push_back(r);
      run_joins.push_back(join);
      if (opacity) {
        run_opacity.push_back(opacity_at(i, j, t));
      }
    };
    /* Where the line crosses the edge between points i and j, found by halving. An end made
     * there is round (Ends: Brush) or flat (Flat). */
    const StrokeJoin cut_join = cutter && cutter->flat ? StrokeJoin::Sharp : StrokeJoin::Smooth;
    const auto crossing = [&](int i, int j) {
      const bool from = shows[size_t(i)] != 0;
      float lo = 0.0f, hi = 1.0f;
      for (int step = 0; step < 12; step++) {
        const float mid = (lo + hi) * 0.5f;
        const bool here = shows_at(outline[size_t(i)] + (outline[size_t(j)] - outline[size_t(i)]) * mid);
        (here == from ? lo : hi) = mid;
      }
      return (lo + hi) * 0.5f;
    };
    /* Places along the outline from `start`: u in [0, pieces] is piece floor(u)'s point at its fraction. */
    const auto point_index = [&](int m) { return (start + m) % n; };
    const auto piece_of = [&](float u, int *r_i, int *r_j, float *r_t) {
      const int m = std::clamp(int(std::floor(u)), 0, pieces - 1);
      *r_i = point_index(m);
      *r_j = point_index(m + 1);
      *r_t = std::clamp(u - float(m), 0.0f, 1.0f);
    };
    const auto point_at = [&](float u, float *r_radius) {
      int i, j;
      float t;
      piece_of(u, &i, &j, &t);
      *r_radius = radii[size_t(i)] + (radii[size_t(j)] - radii[size_t(i)]) * t;
      return outline[size_t(i)] + (outline[size_t(j)] - outline[size_t(i)]) * t;
    };
    /* The runs that show, each from u0 to u1; an end made by the edge is cut. */
    struct Run {
      float u0 = 0.0f, u1 = 0.0f;
      bool cut0 = false, cut1 = false;
    };
    std::vector<Run> runs;
    bool in_run = false;
    Run now;
    for (int k = 0; k < pieces; k++) {
      const int i = point_index(k), j = point_index(k + 1);
      const bool a = shows[size_t(i)] != 0, b = shows[size_t(j)] != 0;
      if (!visible[i] || (!a && !b)) {
        if (in_run) {
          now.u1 = float(k);
          now.cut1 = false;
          runs.push_back(now);
          in_run = false;
        }
        continue;
      }
      if (a && !in_run) {
        now = Run{float(k), 0.0f, false, false};
        in_run = true;
      }
      if (a && b) {
        continue;
      }
      const float t = crossing(i, j);
      if (a) {
        /* Leaving: the run ends at the edge. */
        now.u1 = float(k) + t;
        now.cut1 = true;
        runs.push_back(now);
        in_run = false;
      }
      else {
        /* Coming back: a run starts at the edge. */
        now = Run{float(k) + t, 0.0f, true, false};
        in_run = true;
      }
    }
    if (in_run) {
      now.u1 = float(pieces);
      runs.push_back(now);
    }
    if (cutter && !cutter->flat) {
      /* Ends: Brush. Each cut end's middle goes where its round end just clears the edge all round (Reach 0), or
       * reaches Reach's share past it, measured straight out from the edge: met at a slant, that is further along
       * the line than its radius, so the end is walked along it (as far as it takes) rather than backed off a
       * radius. */
      const float share = 1.0f - 2.0f * cutter->reach;
      const auto sits = [&](float u) {
        float r = 0.0f;
        const float2 p = point_at(u, &r);
        return ends_clear(p, r * share);
      };
      /* From `from` toward `to` (step -1 or 1: whole places, then `to`), the first place where whether the end sits
       * is `want`, found by halving; of the two places either side of it, the one where it sits. `to` if there is none
       * (`*r_found` false). */
      const auto walk = [&](float from, float to, float step, bool want, bool *r_found) {
        float last = from;
        float u = step > 0.0f ? std::floor(from) + 1.0f : std::ceil(from) - 1.0f;
        for (;; u += step) {
          if (step > 0.0f ? u >= to : u <= to) {
            u = to;
          }
          if (sits(u) == want) {
            float lo = last, hi = u;  // hi as wanted, lo not
            for (int s = 0; s < 12; s++) {
              const float mid = (lo + hi) * 0.5f;
              (sits(mid) == want ? hi : lo) = mid;
            }
            *r_found = true;
            return want ? hi : lo;
          }
          if (u == to) {
            *r_found = false;
            return to;
          }
          last = u;
        }
      };
      /* How far a run may grow from u before a hidden piece or the outline's end. */
      const auto visible_to = [&](float u, float step) {
        if (step > 0.0f) {
          int k = std::clamp(int(std::floor(u)), 0, pieces - 1);
          while (k < pieces && visible[size_t(point_index(k))]) {
            k++;
          }
          return float(k);
        }
        int k = std::clamp(int(std::ceil(u)) - 1, 0, pieces - 1);
        while (k >= 0 && visible[size_t(point_index(k))]) {
          k--;
        }
        return float(k + 1);
      };
      for (Run &span : runs) {
        if (share >= 0.0f) {
          /* Back along the line until the whole end clears the edge; a run with nowhere it does is gone. */
          bool found = true;
          if (span.cut1 && !sits(span.u1)) {
            span.u1 = walk(span.u1, span.u0, -1.0f, true, &found);
          }
          if (found && span.cut0 && !sits(span.u0)) {
            span.u0 = walk(span.u0, span.u1, 1.0f, true, &found);
          }
          if (!found) {
            span.u1 = span.u0;
          }
        }
        else {
          /* On past the edge while the end's middle is within its reach of what shows. */
          bool found = false;
          if (span.cut1) {
            span.u1 = walk(span.u1, visible_to(span.u1, 1.0f), 1.0f, false, &found);
          }
          if (span.cut0) {
            span.u0 = walk(span.u0, visible_to(span.u0, -1.0f), -1.0f, false, &found);
          }
        }
      }
      /* Runs grown into each other are one. */
      std::vector<Run> joined;
      for (const Run &span : runs) {
        if (span.u1 - span.u0 <= 1e-6f) {
          continue;
        }
        if (!joined.empty() && span.u0 <= joined.back().u1) {
          joined.back().u1 = std::max(joined.back().u1, span.u1);
          joined.back().cut1 = span.cut1;
          continue;
        }
        joined.push_back(span);
      }
      runs = std::move(joined);
    }
    /* Whether a run cut at `u` stops at a crease's end that is cut straight. */
    const float to_doc_scale = length(to_document.apply_vector({1.0f, 0.0f}));
    const auto cut_straight = [&](float u, bool cut) {
      if (!cut || !cutter || cutter->joint.tips.empty()) {
        return false;
      }
      float r = 0.0f;
      const float2 p = to_document.apply(point_at(u, &r));
      return std::any_of(cutter->joint.tips.begin(), cutter->joint.tips.end(), [&](const LineTip &t) {
        return t.flat && distance(p, t.at) <= r * to_doc_scale * 0.25f;
      });
    };
    /* Each run stroked: its ends (at the edge, or a point), and the points between. */
    const auto add_place = [&](float u, bool cut, bool flat_end) {
      int i, j;
      float t;
      piece_of(u, &i, &j, &t);
      if (!cut && t >= 1.0f) {
        add(outline[size_t(j)], radii[size_t(j)], joins[size_t(j)], j, j, 0.0f);
        return;
      }
      if (!cut && t <= 0.0f) {
        add(outline[size_t(i)], radii[size_t(i)], joins[size_t(i)], i, i, 0.0f);
        return;
      }
      float r = 0.0f;
      const float2 p = point_at(u, &r);
      add(p, r, flat_end ? StrokeJoin::Sharp : cut ? cut_join : joins[size_t(i)], i, j, t);
    };
    for (const Run &span : runs) {
      if (span.u1 - span.u0 <= 1e-6f) {
        continue;
      }
      add_place(span.u0, span.cut0, cut_straight(span.u0, span.cut0));
      for (int m = int(std::floor(span.u0)) + 1; float(m) < span.u1; m++) {
        const int i = point_index(m);
        add(outline[size_t(i)], radii[size_t(i)], joins[size_t(i)], i, i, 0.0f);
      }
      add_place(span.u1, span.cut1, cut_straight(span.u1, span.cut1));
      flush_run();
    }
  }
}

}  // namespace oanim
