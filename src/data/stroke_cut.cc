#include "data/stroke_cut.hh"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <map>
#include <optional>
#include <utility>

#include "anim/deform.hh"
#include "anim/edit_frame_zero.hh"
#include "data/document.hh"
#include "data/fill_area.hh"
#include "data/fill_paint.hh"
#include "data/ink_stroke.hh"
#include "data/layer_mirror.hh"
#include "data/line_cut.hh"
#include "data/vector.hh"

namespace oanim {

/* The pieces moved by `t`. */
static std::vector<FillPiece> pieces_moved(std::vector<FillPiece> pieces, const Transform2D &t)
{
  for (FillPiece &piece : pieces) {
    for (std::vector<float2> &ring : piece.rings) {
      for (float2 &p : ring) {
        p = t.apply(p);
      }
    }
  }
  return pieces;
}

bool stroke_cut_drawings(const InkStroke &ink, const EraseSettings &erase, bool selected_only,
                         const std::vector<CutDrawing> &drawings, const std::vector<CutCrossing> &crossing,
                         int frame)
{
  if (drawings.empty()) {
    return false;
  }
  const float pixel = ink.view().pixel;
  const Transform2D from = drawings.front().world;
  bool cut = false;
  const InkSweep sweep = ink_sweep(ink.points(), ink.settings(), ink.view());
  /* The sweep in `other`'s space, and its pixel there. */
  const auto sweep_in = [&](const CutDrawing &other, Transform2D &r_to_other, float &r_pixel) {
    r_to_other = other.world.inverted();
    const Transform2D to = r_to_other * from;
    InkSweep moved = sweep;
    r_pixel = pixel * to.scale();
    const float2 x = to.apply_vector({1.0f, 0.0f}), y = to.apply_vector({0.0f, 1.0f});
    const float size = to.scale() * to.scale();
    if (std::fabs(dot(x, x) - dot(y, y)) > size * 1e-3f || std::fabs(dot(x, y)) > size * 1e-3f) {
      moved.apart = true;
      moved.to_discs = to.inverted();
      return moved;
    }
    for (float2 &c : moved.centers) {
      c = to.apply(c);
    }
    for (float &r : moved.radii) {
      r *= to.scale();
    }
    return moved;
  };
  /* Lines' Touched Part or Whole Line. */
  const auto erase_lines = [&](bool whole, bool edge_ends) {
    for (const CutDrawing &other : drawings) {
      if (other.locked) {
        continue;
      }
      Transform2D to_other;
      float other_pixel = pixel;
      const InkSweep moved = sweep_in(other, to_other, other_pixel);
      cut |= drawing_lines_erase(*other.drawing, moved, other_pixel, selected_only, whole, edge_ends, frame);
    }
  };
  /* To Crossings: the lines it may stop at, as they were before any was cut. */
  const auto trim_lines = [&]() {
    for (const CutDrawing &other : drawings) {
      if (other.locked) {
        continue;
      }
      Transform2D to_other;
      float other_pixel = pixel;
      const InkSweep moved = sweep_in(other, to_other, other_pixel);
      std::vector<std::vector<float2>> others;
      for (const CutCrossing &c : crossing) {
        if (c.layer == other.layer) {
          continue;
        }
        for (std::vector<float2> path : c.paths) {
          for (float2 &q : path) {
            q = to_other.apply(q);
          }
          others.push_back(std::move(path));
        }
      }
      cut |= drawing_lines_trim(*other.drawing, moved, others, other_pixel, selected_only, frame);
    }
  };
  const auto cut_fills = [&]() {
    /* A little closer than a line's: a blob is fitted again each time it grows. */
    const float tolerance = ink_tolerance(ink.settings().fidelity) * 0.6f;
    const std::vector<FillPiece> area = ink_area(ink.points(), ink.settings(), ink.view());
    if (area.empty()) {
      return;
    }
    for (const CutDrawing &other : drawings) {
      if (other.locked) {
        continue;
      }
      const Transform2D to = other.world.inverted() * from;
      cut |= drawing_fill_erase(*other.drawing, &other == &drawings.front() ? area : pieces_moved(area, to),
                                pixel * to.scale(), tolerance, selected_only, frame);
    }
  };
  const bool edge_ends = erase.ends == EraseEnds::EraserEdge;
  if (!erase.lines()) {
    cut_fills();
  }
  else if (!erase.fills()) {
    if (erase.line == EraseLine::ToCrossings) {
      trim_lines();
    }
    else {
      erase_lines(erase.line == EraseLine::Whole, edge_ends);
    }
  }
  else if (erase.line == EraseLine::ToCrossings) {
    /* Both, To Crossings: trimmed to the crossings as they were, then the fills cut, and the outline the fills' cut
     * gave them where the eraser went taken too (as the Touched Part's are below). */
    trim_lines();
    cut_fills();
    erase_lines(false, false);
  }
  else {
    /* Both: the fills cut first, so the outline their cut gives them where the eraser went goes with the lines. */
    cut_fills();
    erase_lines(erase.line == EraseLine::Whole, edge_ends);
  }
  /* A line cut keeps no handle past its new end, here as well as after the PC's operator, so the iPad's engine
   * (which runs no operator) and the PC's preview of the cut show what the cut makes. */
  if (cut) {
    for (const CutDrawing &other : drawings) {
      if (!other.locked) {
        drawing_open_end_handles_clear(*other.drawing);
      }
    }
  }
  return cut;
}

bool stroke_cut_layers(Document &doc, const std::vector<uint64_t> &layers, const InkStroke &ink,
                       const EraseSettings &erase, bool selected_only, const std::vector<CutCrossing> &crossing,
                       const std::set<uint64_t> *only)
{
  const auto drawing_of = [&](uint64_t id) -> CutDrawing {
    Layer *l = layer_find(doc, id);
    if (!l) {
      return {};
    }
    return {&l->drawing, layer_world_transform(doc, id), id,
            (l->is_reference() && !l->reference.edit_points) || (only && !only->count(id))};
  };
  std::vector<CutDrawing> drawings;
  for (const uint64_t id : layers) {
    if (const CutDrawing d = drawing_of(id); d.drawing) {
      drawings.push_back(d);
    }
  }
  if (drawings.empty() || drawings.front().layer != layers.front()) {
    return false;
  }
  std::vector<Layer *> known;
  for (const uint64_t id : stroke_cut_reached(doc, layers)) {
    if (Layer *l = layer_find(doc, id)) {
      known.push_back(l);
    }
  }
  const RestKnown rest(doc, known);
  bool cut = stroke_cut_drawings(ink, erase, selected_only, drawings, crossing, doc.frame_current);
  /* The image is what the stroke covers turned over, not worked out again from its samples turned over, which cuts a hair
   * elsewhere (the two sides' points then weren't each other's images any more). */
  const CutDrawing own = drawings.front();
  for (const uint64_t id : layers) {
    const Layer *other = layer_find(doc, id);
    Transform2D image;
    if (!other || !layer_mirror_shown_line_to(doc, *other, image)) {
      continue;
    }
    const Transform2D here = own.world.inverted() * layer_world_transform(doc, id);
    const Layer *partner = layer_mirror_partner(doc, id);
    const uint64_t onto = partner ? partner->id : id;
    const std::vector<CutDrawing> images = {{own.drawing, own.world * (here * image * here.inverted()), own.layer, true},
                                            drawing_of(onto)};
    cut |= stroke_cut_drawings(ink, erase, selected_only, images, crossing, doc.frame_current);
    /* Both sides are cut: the pieces made aren't new artwork to mirror. */
    if (cut) {
      document_mirror_new_done(doc, id);
    }
  }
  return cut;
}

std::vector<uint64_t> stroke_cut_reached(Document &doc, const std::vector<uint64_t> &layers)
{
  std::vector<uint64_t> out = layers;
  for (const uint64_t id : layers) {
    const Layer *layer = layer_find(doc, id);
    Transform2D image;
    if (!layer || !layer_mirror_shown_line_to(doc, *layer, image)) {
      continue;
    }
    if (const Layer *partner = layer_mirror_partner(doc, id);
        partner && std::find(out.begin(), out.end(), partner->id) == out.end())
    {
      out.push_back(partner->id);
    }
  }
  return out;
}

/* `d` turned over by `by`; with `moves` its keys too. */
static void drawing_turn_over(VectorDrawing &d, const Transform2D &by, bool moves)
{
  /* (A handle is an offset.) */
  const Transform2D way{by.a, by.b, by.c, by.d, 0.0f, 0.0f};
  for (MeshPoint &p : d.points) {
    p.pos = by.apply(p.pos);
    if (moves) {
      p.setup_pos = by.apply(p.setup_pos);
      p.transform = by.apply_vector(p.transform);
      place_keys_carry(p.pos_keys, by);
    }
  }
  for (Curve &curve : d.curves) {
    for (CurvePoint &cp : curve.points) {
      if (moves) {
        handle_keys_carry(cp, true, way);
        handle_keys_carry(cp, false, way);
      }
      cp.handle_in = by.apply_vector(cp.handle_in);
      cp.handle_out = by.apply_vector(cp.handle_out);
    }
  }
}

/* The points of `was`'s shapes that aren't in `now` as they were: each with where it is on a curve (-1: on none). */
static std::map<size_t, std::pair<int, int>> shapes_changed_points(const VectorDrawing &was, const VectorDrawing &now)
{
  const auto ids = [](const VectorDrawing &d, const Shape &shape) {
    std::vector<uint64_t> out;
    for (const ShapeEdge &e : shape.edges) {
      int from = -1, to = -1;
      curve_segment_points(d.curves[size_t(e.curve)], e.segment, &from, &to);
      out.push_back(d.points[size_t(from)].id);
      out.push_back(d.points[size_t(to)].id);
    }
    return out;
  };
  std::map<size_t, std::pair<int, int>> points;
  for (const Shape &shape : was.shapes) {
    const auto same = std::find_if(now.shapes.begin(), now.shapes.end(), [&](const Shape &s) { return s.id == shape.id; });
    if (same != now.shapes.end() && ids(now, *same) == ids(was, shape)) {
      continue;
    }
    for (const ShapeEdge &e : shape.edges) {
      const Curve &curve = was.curves[size_t(e.curve)];
      for (size_t i = 0; i < curve.points.size(); i++) {
        points[size_t(curve.points[i].point)] = {e.curve, int(i)};
      }
    }
  }
  return points;
}

/* Paint on a keyed fill and its image (`to`: from the one side to the other), where what they were joined to on each side was the
 * other's image, moving as it did: the image's points move as the paint's own do. Worked out by themselves they needn't: where two
 * fills cross it is a toss-up which a corner goes on with, and the second is joined to what the first has changed. `side` is the
 * drawing painted on before and `painted` after it, its points from `made` on new; `other` the image's before, null where it is
 * the same one. */
static void fill_image_moves_alike(const VectorDrawing &side, VectorDrawing painted, const VectorDrawing *other, VectorDrawing &onto,
                                   const Transform2D &to, uint64_t made, uint64_t image_made, float pixel)
{
  constexpr float NEAR = 1e-4f;
  const auto alike = [&](const auto &a, const auto &b) {
    const auto keys_alike = [&](const std::vector<Key<float2>> &x, const std::vector<Key<float2>> &y) {
      return std::equal(x.begin(), x.end(), y.begin(), y.end(), [&](const Key<float2> &k, const Key<float2> &l) {
        return k.frame == l.frame && k.interp == l.interp && distance(k.value, l.value) < NEAR;
      });
    };
    if (!keys_alike(a.keys, b.keys) || a.actions.size() != b.actions.size()) {
      return false;
    }
    for (const auto &[name, keys] : a.actions) {
      const auto it = b.actions.find(name);
      if (it == b.actions.end() || !keys_alike(keys, it->second)) {
        return false;
      }
    }
    return true;
  };
  VectorDrawing over = side;
  drawing_turn_over(over, to, true);
  const auto theirs = shapes_changed_points(other ? *other : side, onto);
  const auto mine = other ? shapes_changed_points(side, painted) : theirs;
  for (const auto &[i, at] : theirs) {
    const MeshPoint &p = (other ? *other : side).points[i];
    const CurvePoint &cp = (other ? *other : side).curves[size_t(at.first)].points[size_t(at.second)];
    if (std::none_of(mine.begin(), mine.end(), [&](const auto &m) {
          const MeshPoint &q = over.points[m.first];
          const CurvePoint &cq = over.curves[size_t(m.second.first)].points[size_t(m.second.second)];
          return distance(p.pos, q.pos) < NEAR && alike(p.pos_keys, q.pos_keys) &&
                 ((alike(cp.handle_in_keys, cq.handle_in_keys) && alike(cp.handle_out_keys, cq.handle_out_keys)) ||
                  (alike(cp.handle_in_keys, cq.handle_out_keys) && alike(cp.handle_out_keys, cq.handle_in_keys)));
        }))
    {
      return;
    }
  }
  drawing_turn_over(painted, to, true);
  for (Curve &curve : onto.curves) {
    for (CurvePoint &cp : curve.points) {
      MeshPoint &p = onto.points[size_t(cp.point)];
      if (p.id < image_made) {
        continue;
      }
      /* (The same paint's: on the one place but for rounding.) */
      const CurvePoint *image = nullptr;
      float nearest = pixel * 0.1f;
      for (const Curve &c : painted.curves) {
        for (const CurvePoint &cq : c.points) {
          const MeshPoint &q = painted.points[size_t(cq.point)];
          if (const float d = q.id >= made ? distance(q.pos, p.pos) : FLT_MAX; d < nearest) {
            nearest = d;
            image = &cq;
          }
        }
      }
      if (!image) {
        continue;
      }
      const MeshPoint &q = painted.points[size_t(image->point)];
      /* (Its place alone: what weighs on it here is this side's.) */
      p.pos = q.pos;
      p.setup_pos = q.setup_pos;
      p.transform = q.transform;
      p.pos_keys = q.pos_keys;
      /* (Not one both sides' strokes cut the edge of, shorter than its image by that.) */
      const auto take = [&](bool in, bool of) {
        const float2 handle = of ? image->handle_in : image->handle_out;
        if (distance(in ? cp.handle_in : cp.handle_out, handle) > pixel * 0.1f) {
          return false;
        }
        (in ? cp.handle_in : cp.handle_out) = handle;
        (in ? cp.setup_in : cp.setup_out) = of ? image->setup_in : image->setup_out;
        (in ? cp.change_in : cp.change_out) = of ? image->change_in : image->change_out;
        (in ? cp.handle_in_keys : cp.handle_out_keys) = of ? image->handle_in_keys : image->handle_out_keys;
        return true;
      };
      for (const bool in : {true, false}) {
        if (!take(in, in)) {
          take(in, !in);
        }
      }
    }
  }
}

/* A drawing turned over for a mirrored stroke of the Fill Pen, and back: its keys with it, or what goes into a keyed fill
 * would take its motion from handles turning the wrong way round. */
class FillTurnedOver {
 public:
  FillTurnedOver(VectorDrawing &d, const Transform2D &by) : moves_(drawing_points_move(d))
  {
    if (moves_) {
      was_ = d;
    }
    turn(d, by);
    if (moves_) {
      over_ = d;
    }
  }

  void back(VectorDrawing &d, const Transform2D &by) const
  {
    if (!moves_) {
      turn(d, by);
      return;
    }
    /* What the paint left alone is just as it was: turned twice, its keys would be off in their last digits. */
    std::map<uint64_t, size_t> point_of;
    for (size_t i = 0; i < over_.points.size(); i++) {
      point_of[over_.points[i].id] = i;
    }
    std::map<uint64_t, std::vector<std::pair<const CurvePoint *, const CurvePoint *>>> handles_of;
    for (size_t c = 0; c < over_.curves.size(); c++) {
      for (size_t i = 0; i < over_.curves[c].points.size(); i++) {
        const CurvePoint &cp = over_.curves[c].points[i];
        handles_of[over_.points[size_t(cp.point)].id].push_back({&cp, &was_.curves[c].points[i]});
      }
    }
    const VectorDrawing painted = d;
    turn(d, by);
    for (size_t i = 0; i < d.points.size(); i++) {
      const MeshPoint &now = painted.points[i];
      const auto at = point_of.find(now.id);
      if (now.id == 0 || at == point_of.end()) {
        continue;
      }
      const MeshPoint &over = over_.points[at->second], &was = was_.points[at->second];
      if (now.pos == over.pos && now.setup_pos == over.setup_pos && now.transform == over.transform &&
          now.pos_keys == over.pos_keys)
      {
        MeshPoint &p = d.points[i];
        p.pos = was.pos;
        p.setup_pos = was.setup_pos;
        p.transform = was.transform;
        p.pos_keys = was.pos_keys;
      }
    }
    for (size_t c = 0; c < d.curves.size(); c++) {
      for (size_t i = 0; i < d.curves[c].points.size(); i++) {
        const CurvePoint &now = painted.curves[c].points[i];
        const auto at = handles_of.find(painted.points[size_t(now.point)].id);
        if (at == handles_of.end() || at->first == 0) {
          continue;
        }
        CurvePoint &cp = d.curves[c].points[i];
        for (const auto &[over, was] : at->second) {
          if (now.handle_in == over->handle_in && now.setup_in == over->setup_in && now.change_in == over->change_in &&
              now.handle_in_keys == over->handle_in_keys)
          {
            cp.handle_in = was->handle_in;
            cp.setup_in = was->setup_in;
            cp.change_in = was->change_in;
            cp.handle_in_keys = was->handle_in_keys;
          }
          if (now.handle_out == over->handle_out && now.setup_out == over->setup_out &&
              now.change_out == over->change_out && now.handle_out_keys == over->handle_out_keys)
          {
            cp.handle_out = was->handle_out;
            cp.setup_out = was->setup_out;
            cp.change_out = was->change_out;
            cp.handle_out_keys = was->handle_out_keys;
          }
        }
      }
    }
  }

 private:
  bool moves_ = false;
  VectorDrawing was_, over_;

  void turn(VectorDrawing &d, const Transform2D &by) const { drawing_turn_over(d, by, moves_); }
};

/* What the image of a Fill Pen's paint joins, where the paint itself joined `joined`: the images of those (`images`, by id), in
 * the same drawing or (not `same`) the partner's. Nothing: one of them has no image. */
static std::optional<FillJoin> fill_join_mirrored(const FillJoin &joined, const std::map<uint64_t, uint64_t> &images, bool same)
{
  FillJoin as;
  if (same) {
    as.near = joined.near;
  }
  if (joined.into == 0) {
    return as;
  }
  std::vector<uint64_t> sides = {joined.into};
  sides.insert(sides.end(), joined.others.begin(), joined.others.end());
  const std::vector<uint64_t> first = sides;
  bool one = false;
  for (uint64_t &id : sides) {
    const auto found = images.find(id);
    if (found == images.end()) {
      return std::nullopt;
    }
    id = found->second;
    one = one || (same && std::find(first.begin(), first.end(), id) != first.end());
  }
  if (one) {
    /* Something of both sides' (a body across the axis) is in the first side's shape by now: the rest goes there. */
    as.into = joined.into;
    std::erase_if(sides, [&](uint64_t id) { return std::find(first.begin(), first.end(), id) != first.end(); });
    as.others = sides;
  }
  else {
    as.into = sides.front();
    as.others.assign(sides.begin() + 1, sides.end());
    if (same) {
      as.near.push_back(joined.into);
    }
  }
  return as;
}

bool stroke_fill_paint(Document &doc, Layer &layer, const std::vector<FillPiece> &area, const Style &style, float pixel,
                       float fidelity, float2 start, bool join)
{
  if (area.empty()) {
    return false;
  }
  /* A little closer than a line's: a blob is fitted again each time it grows. */
  const float tolerance = ink_tolerance(fidelity) * 0.6f;
  /* Join Same Colour off: a shape of its own (the two halves of a mirrored stroke still one where they meet). */
  const int before = int(layer.drawing.shapes.size());
  std::vector<Layer *> layers = {&layer};
  if (Layer *partner = layer_mirror_partner(doc, layer.id)) {
    layers.push_back(partner);
  }
  const RestKnown rest(doc, layers);
  drawing_ensure_ids(layer.drawing);
  const uint64_t own_from = layer.drawing.next_id;
  std::vector<int> images;
  /* Each shape's image by id (its own, where it lies across the axis), found before the paint changes any. */
  std::map<uint64_t, uint64_t> image_ids;
  Transform2D image;
  if (layer_mirror_x_self(doc, layer.id) || layer_mirror_shown_line_to(doc, layer, image)) {
    Layer *partner = layer_mirror_partner(doc, layer.id);
    if (partner) {
      drawing_ensure_ids(partner->drawing);
    }
    for (int s = 0; s < before; s++) {
      Layer *in = nullptr;
      int at = -1;
      const bool found = layer_mirror_shape(doc, layer, s, &in, &at);
      const Shape &shape = layer.drawing.shapes[size_t(s)];
      if (found) {
        image_ids[shape.id] = in->drawing.shapes[size_t(at)].id;
      }
      else if (const std::vector<int> points = shape_points(layer.drawing, shape);
               !partner && !points.empty() && std::all_of(points.begin(), points.end(), [&](int p) {
                 const int q = drawing_find_mirror_point(layer.drawing, p, true, false);
                 return std::find(points.begin(), points.end(), q) != points.end();
               }))
      {
        image_ids[shape.id] = shape.id;
      }
      if (layer_mirror_x_self(doc, layer.id)) {
        images.push_back(found ? at : -1);
      }
    }
  }
  const bool mirrored = layer_mirror_shown_line_to(doc, layer, image) && drawing_points_move(layer.drawing);
  const VectorDrawing side = mirrored ? layer.drawing : VectorDrawing();
  FillJoin joined;
  drawing_fill_paint(layer.drawing, area, style, pixel, tolerance, start, join ? 0 : before, UINT64_MAX,
                     images, nullptr, &joined);
  /* Mirror X: its image too, worked into what is on that side as this one is here: the same paint on that side's drawing
   * turned over, and turned back, so the two sides' points stay each other's exact images. */
  if (layer_mirror_shown_line_to(doc, layer, image)) {
    Layer *partner = layer_mirror_partner(doc, layer.id);
    Layer &onto = partner ? *partner : layer;
    const Transform2D to = layer_world_transform(doc, onto.id).inverted() * layer_world_transform(doc, layer.id) * image;
    const VectorDrawing painted = mirrored ? layer.drawing : VectorDrawing();
    const VectorDrawing other = mirrored && partner ? partner->drawing : VectorDrawing();
    const uint64_t image_made = onto.drawing.next_id;
    const std::optional<FillJoin> as = fill_join_mirrored(joined, image_ids, partner == nullptr);
    const FillTurnedOver turned(onto.drawing, to.inverted());
    drawing_fill_paint(onto.drawing, area, style, pixel, tolerance, start,
                       join ? 0 : partner ? int(onto.drawing.shapes.size()) : before,
                       partner ? UINT64_MAX : own_from, {}, as ? &*as : nullptr);
    turned.back(onto.drawing, to);
    if (mirrored) {
      fill_image_moves_alike(side, painted, partner ? &other : nullptr, onto.drawing, to, own_from, image_made, pixel);
    }
    document_mirror_new_done(doc, layer.id);
  }
  return true;
}

}  // namespace oanim
