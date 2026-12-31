#include "io/vector_export.hh"

#include <algorithm>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstdio>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <tuple>

#pragma warning(push, 0)
#include <clipper2/clipper.h>
#pragma warning(pop)

#include "anim/animation.hh"
#include "anim/line_align.hh"
#include "anim/deform.hh"
#include "anim/draw_order.hh"
#include "anim/joint_patch.hh"
#include "anim/layer_pick.hh"
#include "assets/brushes.hh"
#include "core/profile.hh"
#include "data/bones.hh"
#include "data/camera.hh"
#include "data/document.hh"
#include "data/layer.hh"
#include "data/media_layer.hh"
#include "data/vector.hh"
#include "data/raster.hh"
#include "gpu/brush_dabs.hh"
#include "gpu/flat_end.hh"
#include "gpu/line_art.hh"
#include "gpu/raster_paint.hh"
#include "gpu/tessellate.hh"
#include "gpu/traced_line.hh"
#include "media/media.hh"

namespace oanim {

namespace c2 = Clipper2Lib;

namespace {

/* What of a mask layer's shapes a step takes (as the renderer's mask pass). */
struct Pass {
  /* Grown (or, negative, shrunk) by this many pixels. */
  float grow = 0.0f;
  /* Everything; the areas; the bands around them that shrinking clears; the lines. */
  enum Stage { All, Areas, Bands, Lines } stage = All;
  bool exclude_strokes = false;
  bool exclude_fills = false;
  bool filled = false;
  bool inside_stroke = false;
  int extend = 0;
  /* Clip to Below's base: its fills and lines as see-through as they are. */
  bool soft = false;
  bool operator==(const Pass &) const = default;
};

/* A mask card as it applies in renders: its steps with only the layers still there. */
struct Card {
  bool start_shown = true;
  MaskCuts cuts = MaskCuts::All;
  /* End Lines at Edge with Ends: Brush: the lines are ended at its edge, not cut by it. */
  bool brush_ends = false;
  std::vector<MaskStep> steps;
};

/* The masks applying to what is drawn, by what they cut (each a mask; all must show). */
struct Masks {
  std::vector<int> both, fills, lines;
  /* The cards that end lines (End Lines at Edge with Ends: Brush), each its layer's `index`th: they mask only what
   * isn't laid along a line that can be ended, a line Envelope Deform bent by its edges (Shape::line_edges). */
  struct Ended {
    const Layer *layer = nullptr;
    int index = 0;
  };
  std::vector<Ended> ended;
};

const Color WHITE = {1, 1, 1, 1}, BLACK = {0, 0, 0, 1};

/* Whether what a layer's Clip to Below goes by isn't in a vector file: its base shows nothing but gradients, which are
 * left out. Clipped to nothing it would be gone from the file, so it is drawn whole. (A raster layer isn't in the file
 * either, but clips by its pixels.) `guides`: guides show too. */
bool clip_left_out(const Document &doc, const Layer &layer, bool guides)
{
  const Layer *base = layer.clip_to_below && layer.clip_show ? layer_clip_base(doc, layer) : nullptr;
  if (!base) {
    return false;
  }
  bool in_file = false, left_out = false;
  const auto look = [&](auto &&self, const Layer &l) -> void {
    if (!l.shown_in_render() || !(l.render_visible || guides) || l.patch_shape || l.opacity <= 0.0f) {
      return;
    }
    if (l.is_group()) {
      for (const Layer &child : l.children) {
        self(self, child);
      }
    }
    else if (l.is_gradient()) {
      left_out = true;
    }
    else if (l.is_raster()) {
      in_file |= !l.raster.tiles.empty();
    }
    else {
      in_file |= l.is_media() ? !l.media.in_front && media_shown_at(doc, l, doc.frame_current).clip != nullptr :
                                !layer_drawing(doc, l).shapes.empty();
    }
  };
  look(look, *base);
  return left_out && !in_file;
}

}  // namespace

/* A layer's shapes as one call made them, and what it was made from (see cached). */
struct VectorSceneCache::Impl {
  struct Entry {
    bool coverage = false;
    float opacity = 1.0f;
    int fill_mask = -1, line_mask = -1;
    Pass pass;
    Transform2D to_px;
    int quality = 0;
    VectorDrawing drawing;
    std::vector<VectorNode> nodes;
    int fills = 0, lines = 0;
    bool used = false;
  };
  std::map<uint64_t, std::vector<Entry>> layers;
  /* Lines made one outline (Clipper's union of their triangles, most of a drawing's time), by what they were made
   * from: when one line of a drawing changes, the others are found here. Kept while their call (a layer's colour or
   * coverage, `owner`) is reused or uses them again. */
  struct Line {
    std::vector<float2> points;
    std::vector<float> half_widths;
    std::vector<StrokeJoin> joins;
    bool closed = false;
    Transform2D to_px;
    VectorPath path;
    uint64_t owner = 0;
    bool used = false;
  };
  std::map<uint64_t, std::vector<Line>> lines;
  std::set<uint64_t> worked_out;  // the owners worked out afresh in this scene
};

VectorSceneCache::VectorSceneCache() : impl(std::make_unique<Impl>()) {}
VectorSceneCache::~VectorSceneCache() = default;

namespace {

class SceneWalker {
 public:
  SceneWalker(const Document &doc, const VectorSceneOptions &options, VectorScene &scene)
      : doc_(doc), options_(options), scene_(scene), cache_(options.cache ? options.cache->impl.get() : nullptr)
  {
    const int width = scene.width, height = scene.height;
    /* As Render Frame: the camera's frame, 2 units tall, fills the picture; y runs down. */
    const float scale = float(height) * 0.5f;
    to_px_ = Transform2D{1, 0, 0, -1, 0, float(height)} *
             Transform2D{scale, 0, 0, scale, float(width) * 0.5f, float(height) * 0.5f} * camera_to_frame(doc);
    quality_ = std::clamp(doc.render_quality, 1, 64);
    /* (Brushes' paper lies on the frame.) */
    traced_paper_frame_set(float(doc.width) / float(std::max(doc.height, 1)), 2.0f / float(std::max(doc.height, 1)));
  }

  void walk()
  {
    if (!options_.transparent) {
      VectorNode background;
      background.kind = VectorNode::Path;
      background.path = rect_path(0.0f, 0.0f, float(scene_.width), float(scene_.height));
      background.color = doc_.background;
      background.color.a = 1.0f;
      scene_.nodes.push_back(std::move(background));
    }
    draw_layers(doc_.layers, 1.0f, Masks(), scene_.nodes);
    /* Media layers In Front: over everything, unmasked. */
    for (const Layer *l : document_layers_flat(doc_)) {
      if (l->is_media() && l->media.in_front && drawn_through_parents(*l)) {
        float opacity = 1.0f;
        for (const Layer *p = l; p; p = layer_parent(const_cast<Document &>(doc_), p->id)) {
          opacity *= p->opacity;
        }
        VectorNode group = layer_group(*l);
        picture(*l, opacity, -1, group.children);
        scene_.nodes.push_back(std::move(group));
      }
    }
  }

 private:
  const Document &doc_;
  const VectorSceneOptions &options_;
  VectorScene &scene_;
  VectorSceneCache::Impl *cache_ = nullptr;
  uint64_t owner_ = 0;  // the call now making lines (line_path): a layer id times 2, plus 1 for coverage
  Transform2D to_px_;
  int quality_ = 32;
  std::map<std::tuple<uint64_t, int, std::vector<uint64_t>>, int> card_ids_;
  std::map<std::vector<int>, int> combined_ids_;

  /* --- Layers drawn as last time ------------------------------------------------------------------ */

  using Entry = VectorSceneCache::Impl::Entry;

  /* A drawing as it is drawn: without its keys (which change as timelines are swapped in, the shapes not) and what
   * is picked; nor its point groups and grids. */
  static VectorDrawing drawn_part(const VectorDrawing &drawing)
  {
    VectorDrawing d;
    d.points = drawing.points;
    d.curves = drawing.curves;
    d.shapes = drawing.shapes;
    for (Shape &shape : d.shapes) {
      shape.fill_color_keys.clear();
      shape.line_color_keys.clear();
    }
    for (MeshPoint &p : d.points) {
      p.selected = false;
      p.pos_keys = Channel<float2>::traced_place();
      p.radius_keys = {};
    }
    for (Curve &curve : d.curves) {
      for (CurvePoint &cp : curve.points) {
        cp.select_in = cp.select_out = false;
        cp.curvature_keys = {};
        cp.handle_in_keys = {};
        cp.handle_out_keys = {};
      }
    }
    return d;
  }

  /* The shapes a call with these made last time, if its drawing (drawn_part) and where it went are as now; else
   * null. */
  Entry *cached(const Layer &layer, bool coverage, float opacity, int fill_mask, int line_mask, const Pass &pass,
                const Transform2D &to_px, const VectorDrawing &drawing) const
  {
    const auto it = cache_->layers.find(layer.id);
    if (it == cache_->layers.end()) {
      return nullptr;
    }
    for (Entry &e : it->second) {
      if (e.coverage == coverage && e.opacity == opacity && e.fill_mask == fill_mask && e.line_mask == line_mask &&
          e.pass == pass && e.to_px == to_px && e.quality == quality_ && e.drawing == drawing)
      {
        return &e;
      }
    }
    return nullptr;
  }

  /* A line's outline (stroke_path), found again if the cache has one made from the same. */
  VectorPath line_path(const std::vector<float2> &points, const std::vector<float> &half_widths, bool closed,
                       const std::vector<StrokeJoin> &joins, const Transform2D &to_px)
  {
    if (!cache_) {
      return stroke_path(points, half_widths, closed, joins, to_px);
    }
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&](const void *data, size_t size) {
      const auto *bytes = static_cast<const unsigned char *>(data);
      for (size_t i = 0; i < size; i++) {
        h = (h ^ bytes[i]) * 1099511628211ull;
      }
    };
    mix(points.data(), points.size() * sizeof(float2));
    mix(half_widths.data(), half_widths.size() * sizeof(float));
    mix(joins.data(), joins.size() * sizeof(StrokeJoin));
    mix(&closed, sizeof(closed));
    mix(&to_px, sizeof(to_px));
    std::vector<VectorSceneCache::Impl::Line> &list = cache_->lines[h];
    for (VectorSceneCache::Impl::Line &line : list) {
      if (line.closed == closed && line.to_px == to_px && line.points == points && line.half_widths == half_widths &&
          line.joins == joins)
      {
        line.used = true;
        line.owner = owner_;
        options_.cache->lines_reused++;
        return line.path;
      }
    }
    VectorSceneCache::Impl::Line line;
    line.points = points;
    line.half_widths = half_widths;
    line.joins = joins;
    line.closed = closed;
    line.to_px = to_px;
    line.path = stroke_path(points, half_widths, closed, joins, to_px);
    line.owner = owner_;
    line.used = true;
    list.push_back(line);
    options_.cache->lines_made++;
    return std::move(line.path);
  }

  /* An entry's shapes put in again, as the call that made them did. */
  void reuse(Entry &e, std::vector<VectorNode> &to)
  {
    e.used = true;
    to.insert(to.end(), e.nodes.begin(), e.nodes.end());
    scene_.fills += e.fills;
    scene_.lines += e.lines;
    options_.cache->reused++;
  }

  /* What a call made (to's nodes from `first`), kept for the next scene. */
  void remember(const Layer &layer, bool coverage, float opacity, int fill_mask, int line_mask, const Pass &pass,
                const Transform2D &to_px, const VectorDrawing &drawing, const std::vector<VectorNode> &to,
                size_t first, int fills, int lines)
  {
    Entry e;
    e.coverage = coverage;
    e.opacity = opacity;
    e.fill_mask = fill_mask;
    e.line_mask = line_mask;
    e.pass = pass;
    e.to_px = to_px;
    e.quality = quality_;
    e.drawing = drawing;  // drawn_part's
    e.nodes.assign(to.begin() + std::ptrdiff_t(first), to.end());
    e.fills = fills;
    e.lines = lines;
    e.used = true;
    cache_->layers[layer.id].push_back(std::move(e));
    options_.cache->made++;
  }

  static bool brushed(const VectorDrawing &drawing)
  {
    return std::any_of(drawing.shapes.begin(), drawing.shapes.end(), [&](const Shape &s) {
      return !brush_draws_solid(s.style.brush) || (s.has_outline && points_fade(drawing, s));
    });
  }

  /* Whether a shape's points have an opacity of their own, which fades its line along it. */
  static bool points_fade(const VectorDrawing &drawing, const Shape &shape)
  {
    return std::any_of(shape.edges.begin(), shape.edges.end(), [&](const ShapeEdge &e) {
      const Curve &curve = drawing.curves[size_t(e.curve)];
      const CurvePoint &a = curve.points[size_t(e.segment)];
      const CurvePoint &b = curve.points[size_t(e.segment + 1) % curve.points.size()];
      return !a.edge_hidden &&
             (drawing.points[size_t(a.point)].opacity < 1.0f || drawing.points[size_t(b.point)].opacity < 1.0f);
    });
  }

  /* --- What shows --------------------------------------------------------------------------- */

  bool shown(const Layer &layer) const
  {
    return layer.shown_in_render() && (layer.render_visible || options_.guides) && !layer.patch_shape;
  }

  /* What is drawn: what shows, or with hidden layers everything. */
  /* A child a switch isn't showing on this frame isn't part of its picture, hidden layers or not. */
  bool drawn(const Layer &layer) const
  {
    return !layer.switched_out && !layer.patch_shape && (options_.hidden_layers || shown(layer));
  }

  bool drawn_through_parents(const Layer &layer) const
  {
    for (const Layer *l = &layer; l; l = layer_parent(const_cast<Document &>(doc_), l->id)) {
      if (!drawn(*l) || l->opacity <= 0.0f) {
        return false;
      }
    }
    return true;
  }

  VectorNode layer_group(const Layer &layer) const
  {
    VectorNode group;
    group.layer = layer.id;
    group.layer_shown = shown(layer);
    return group;
  }

  /* A layer's drawing as drawn this frame (its modifiers and bones), and where it goes. */
  const VectorDrawing &drawing_of(const Layer &layer, VectorDrawing &evaluated, Transform2D *r_transform,
                                  LineAlignCuts *r_cuts = nullptr) const
  {
    Transform2D rigid;
    const VectorDrawing *drawing = &layer_drawing(doc_, layer);
    if (layer_has_modifier_effect(doc_, layer, true)) {
      OANIM_PROFILE("vector_evaluate");
      evaluated = layer_evaluated_drawing(doc_, layer, true, &rigid);
      drawing = &evaluated;
    }
    /* Lines placed inside or outside their wireframe, where they are drawn. */
    if (drawing_has_aligned_lines(*drawing)) {
      if (drawing != &evaluated) {
        evaluated = *drawing;
        drawing = &evaluated;
      }
      /* A brushed line's setup line is moved with these too (drawing_colour): cut alike, its stamps carry over. */
      const bool brushed = r_cuts && std::any_of(evaluated.shapes.begin(), evaluated.shapes.end(), [](const Shape &s) {
        return !s.style.brush.name.empty() && !brush_round_plain(s.style.brush);
      });
      const LineAlignCuts cuts =
          brushed ? line_align_cuts_pair(evaluated, layer_setup_drawing(doc_, layer, true), line_align_tolerance(doc_)) :
                    line_align_cuts(evaluated, line_align_tolerance(doc_));
      drawing_lines_align(evaluated, line_align_tolerance(doc_), &cuts);
      if (r_cuts) {
        *r_cuts = cuts;
      }
    }
    *r_transform = layer_world_transform(doc_, layer.id) * rigid;
    return *drawing;
  }

  /* --- Geometry ------------------------------------------------------------------------------ */

  static VectorPath rect_path(float x0, float y0, float x1, float y1)
  {
    VectorPath p;
    p.ops = {VectorPath::Move, VectorPath::Line, VectorPath::Line, VectorPath::Line, VectorPath::Close};
    p.points = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    return p;
  }

  /* A connected run of a shape's edges as Beziers (pixels), closed. */
  static void bezier_path(const VectorDrawing &drawing, const Shape &run, const Transform2D &to_px, VectorPath &path)
  {
    std::vector<OrientedEdge> chain;
    bool closed = false;
    shape_chain(drawing, run, chain, &closed);
    bool first = true;
    for (const OrientedEdge &o : chain) {
      float2 ctrl[4];
      curve_segment_bezier(drawing, drawing.curves[size_t(o.edge.curve)], o.edge.segment, ctrl);
      if (o.reversed) {
        std::swap(ctrl[0], ctrl[3]);
        std::swap(ctrl[1], ctrl[2]);
      }
      if (first) {
        path.ops.push_back(VectorPath::Move);
        path.points.push_back(to_px.apply(ctrl[0]));
        first = false;
      }
      path.ops.push_back(VectorPath::Cubic);
      for (int k = 1; k < 4; k++) {
        path.points.push_back(to_px.apply(ctrl[k]));
      }
    }
    if (!first) {
      path.ops.push_back(VectorPath::Close);
    }
  }

  /* Points added to a line's samples (shape_outline's) where what cuts it (End Lines at Edge: `shows`, in the line's
   * space) comes and goes between two of them, `step` apart at most: a straight side has a sample at each end alone,
   * both of them clear of a narrow shape over its middle, and the line went on through it. A line nothing narrow
   * crosses keeps its samples. */
  template<typename Shows>
  static void line_samples_at_edges(std::vector<float2> &points, std::vector<float> &radii, std::vector<bool> &visible,
                                    std::vector<StrokeJoin> &joins, bool closed, float step, const Shows &shows)
  {
    const size_t n = points.size();
    if (n < 2 || !(step > 0.0f) || radii.size() != n || joins.size() != n) {
      return;
    }
    std::vector<float2> p;
    std::vector<float> r;
    std::vector<bool> v;
    std::vector<StrokeJoin> j;
    for (size_t i = 0; i < n; i++) {
      const size_t next = (i + 1) % n;
      const float2 a = points[i], b = points[next];
      const auto add = [&](float t, StrokeJoin join) {
        p.push_back(a + (b - a) * t);
        r.push_back(radii[i] + (radii[next] - radii[i]) * t);
        if (i < visible.size()) {
          v.push_back(visible[i]);
        }
        j.push_back(join);
      };
      add(0.0f, joins[i]);
      const int parts = int(std::min(std::ceil(distance(a, b) / step), 4096.0f));
      if ((!closed && next == 0) || parts < 2 || (i < visible.size() && !visible[i])) {
        continue;
      }
      std::vector<int> changes;
      bool was = shows(a);
      for (int k = 1; k <= parts; k++) {
        const bool now = shows(k == parts ? b : a + (b - a) * (float(k) / float(parts)));
        if (now != was) {
          changes.push_back(k);
        }
        was = now;
      }
      /* (Just one: found between the samples there are.) */
      if (changes.size() < 2) {
        continue;
      }
      int last = 0;
      for (const int k : changes) {
        for (const int at : {k - 1, k}) {
          if (at > last && at < parts) {
            add(float(at) / float(parts), StrokeJoin::Smooth);
            last = at;
          }
        }
      }
    }
    points = std::move(p);
    radii = std::move(r);
    visible = std::move(v);
    joins = std::move(j);
  }

  /* A line's samples (shape_outline's) no farther apart than `step`, those between two as far between their widths: a
   * straight side has just a few, all along a taper at a cut end. */
  static void line_samples_close(std::vector<float2> &points, std::vector<float> &radii, std::vector<bool> &visible,
                                 std::vector<StrokeJoin> &joins, bool closed, float step)
  {
    const size_t n = points.size();
    if (n < 2 || !(step > 0.0f) || radii.size() != n || joins.size() != n || visible.size() != n) {
      return;
    }
    std::vector<float2> p;
    std::vector<float> r;
    std::vector<bool> v;
    std::vector<StrokeJoin> j;
    for (size_t i = 0; i < n; i++) {
      const size_t next = (i + 1) % n;
      const int parts = !closed && next == 0 ?
                            1 :
                            std::max(int(std::min(std::ceil(distance(points[i], points[next]) / step), 1024.0f)), 1);
      for (int k = 0; k < parts; k++) {
        const float t = float(k) / float(parts);
        p.push_back(points[i] + (points[next] - points[i]) * t);
        r.push_back(radii[i] + (radii[next] - radii[i]) * t);
        v.push_back(visible[i]);
        j.push_back(k == 0 ? joins[i] : StrokeJoin::Smooth);
      }
    }
    points = std::move(p);
    radii = std::move(r);
    visible = std::move(v);
    joins = std::move(j);
  }

  /* Whether a line's width changes so fast along it that its edges can't be set off sideways from its points (they fold
   * over one another, ragged): one narrowed into a corner's tip. Not with sharp corners, which aren't round (an open
   * line's sharp ends are flat ones, cut after: flat_ends_cut). */
  static bool stroke_tapers_steeply(const std::vector<float2> &points, const std::vector<float> &half_widths,
                                    bool closed, const std::vector<StrokeJoin> &joins)
  {
    const size_t n = points.size();
    if (half_widths.size() != n) {
      return false;
    }
    for (size_t i = closed ? 0 : 1; i + (closed ? 0 : 1) < std::min(n, joins.size()); i++) {
      if (joins[i] == StrokeJoin::Sharp) {
        return false;
      }
    }
    for (size_t i = 0; i + (closed ? 0 : 1) < n; i++) {
      const size_t j = (i + 1) % n;
      const float d = distance(points[i], points[j]);
      if (d > 0.0f && std::abs(half_widths[i] - half_widths[j]) > 0.3f * d) {
        return true;
      }
    }
    return false;
  }

  /* The outline round a circle at `a` and one at `b` (`scale`: pixels a unit, for how finely it is cut). */
  static void round_segment(float2 a, float ra, float2 b, float rb, float scale, std::vector<float2> &r_hull)
  {
    r_hull.clear();
    constexpr float TURN = 6.28318531f;
    const float d = distance(a, b);
    const auto arc = [&](float2 at, float r, float from, float to) {
      const int steps = std::clamp(int(std::ceil(std::sqrt(r * scale) * 4.0f * (to - from) / TURN)), 2, 96);
      for (int i = 0; i <= steps; i++) {
        const float angle = from + (to - from) * float(i) / float(steps);
        r_hull.push_back(at + float2(std::cos(angle), std::sin(angle)) * r);
      }
    };
    if (d <= std::abs(ra - rb)) {
      arc(ra > rb ? a : b, std::max(ra, rb), 0.0f, TURN);
      return;
    }
    const float way = std::atan2(b.y - a.y, b.x - a.x), touch = std::acos(std::clamp((ra - rb) / d, -1.0f, 1.0f));
    arc(a, ra, way + touch, way + TURN - touch);
    arc(b, rb, way - touch, way + touch);
  }

  /* Whether an open line turns within its width of a flat end: what is round there reaches past the end, and is to be
   * cut off with it (flat_ends_cut). */
  static bool turns_at_flat_end(const std::vector<float2> &points, const std::vector<float> &half_widths,
                                const std::vector<StrokeJoin> &joins)
  {
    const size_t n = points.size();
    if (n < 3 || joins.size() != n || half_widths.size() != n) {
      return false;
    }
    const float widest = *std::max_element(half_widths.begin(), half_widths.end());
    for (const bool last : {false, true}) {
      const auto nth = [&](size_t k) { return last ? n - 1 - k : k; };
      if (joins[nth(0)] != StrokeJoin::Sharp) {
        continue;
      }
      float2 way(0.0f, 0.0f);
      float walked = 0.0f;
      for (size_t k = 0; k + 1 < n && walked <= half_widths[nth(k)] * 2.0f; k++) {
        const float2 step = points[nth(k + 1)] - points[nth(k)];
        const float l = length(step);
        if (l <= widest * 1e-3f) {
          continue;
        }
        if (length(way) == 0.0f) {
          way = step / l;
        }
        /* (A few degrees: a wide line's edge goes round even those, stroke_turns_round.) */
        if (dot(step, way) < 0.998f * l) {
          return true;
        }
        walked += l;
      }
    }
    return false;
  }

  /* An open line's samples within its width of a flat end an eighth of its half width apart at most, as its stamps are
   * near enough: a straight side has just a few, and each piece is cut one way (flat_ends_cut). */
  static void flat_ends_close(std::vector<float2> &points, std::vector<float> &half_widths,
                              std::vector<StrokeJoin> &joins)
  {
    const size_t n = points.size();
    std::vector<int> parts(n, 1);
    for (const bool last : {false, true}) {
      const auto nth = [&](size_t k) { return last ? n - 1 - k : k; };
      if (joins[nth(0)] != StrokeJoin::Sharp) {
        continue;
      }
      float walked = 0.0f;
      for (size_t k = 0; k + 1 < n; k++) {
        const float half = std::max(half_widths[nth(k)], half_widths[nth(k + 1)]);
        const float l = distance(points[nth(k)], points[nth(k + 1)]);
        if (walked > half * 2.0f) {
          break;
        }
        if (half > 0.0f) {
          int &p = parts[last ? n - 2 - k : k];
          p = std::max(p, int(std::min(std::ceil(l / (half * 0.125f)), 1024.0f)));
        }
        walked += l;
      }
    }
    std::vector<float2> p;
    std::vector<float> r;
    std::vector<StrokeJoin> j;
    for (size_t i = 0; i < n; i++) {
      for (int k = 0; k < parts[i]; k++) {
        const float t = float(k) / float(parts[i]);
        const size_t next = std::min(i + 1, n - 1);
        p.push_back(points[i] + (points[next] - points[i]) * t);
        r.push_back(half_widths[i] + (half_widths[next] - half_widths[i]) * t);
        j.push_back(k == 0 ? joins[i] : StrokeJoin::Smooth);
      }
    }
    points = std::move(p);
    half_widths = std::move(r);
    joins = std::move(j);
  }

  /* An open line's flat ends (Sharp joins there, where another look's line goes on) cut off the round pieces it is made
   * of, `hulls` (round_segment's, one from each point to the next): what lies past the end of those from it on back
   * until one doesn't reach it, or a width of the line, so a line coming round past its end again stays whole. Before a
   * turn just there, across the way the line runs itself (FlatEnd), as its stamps are. */
  static void flat_ends_cut(const std::vector<float2> &points, const std::vector<float> &half_widths,
                            const std::vector<StrokeJoin> &joins, std::vector<std::vector<float2>> &hulls)
  {
    const size_t n = points.size();
    if (n < 2 || joins.size() != n || hulls.size() != n - 1) {
      return;
    }
    const float widest = *std::max_element(half_widths.begin(), half_widths.end());
    for (const bool last : {false, true}) {
      const auto nth = [&](size_t k) { return last ? n - 1 - k : k; };
      if (joins[nth(0)] != StrokeJoin::Sharp) {
        continue;
      }
      /* The way the line goes on past its end (points all but on it passed over, as tessellate_stroke does). */
      const float2 end = points[nth(0)];
      size_t from = 1;
      while (from + 1 < n && distance(points[nth(from)], end) <= widest * 1e-3f) {
        from++;
      }
      const float2 past = normalize(end - points[nth(from)]);
      float walked = 0.0f;
      std::vector<FlatEndPlace> places;
      for (size_t k = 0; k + 1 < n; k++) {
        const std::vector<float2> &hull = hulls[last ? n - 2 - k : k];
        const float half = std::max(half_widths[nth(k)], half_widths[nth(k + 1)]);
        float reach = 0.0f;
        for (const float2 &p : hull) {
          reach = std::max(reach, dot(p - end, past));
        }
        if (walked > half * 2.0f || (k > 0 && reach <= half * 0.01f)) {
          break;
        }
        const float2 at = points[nth(k)], before = points[nth(k + 1)];
        /* (The end's own; two samples on one another go as those after them.) */
        const float2 way = k + 1 <= from               ? past :
                           distance(at, before) > 0.0f ? normalize(at - before) :
                                                         places.back().way;
        places.push_back({at, half, way});
        walked += distance(at, before);
      }
      const FlatEnd flat(end, past, places);
      std::vector<float2> kept;
      for (size_t k = 0; k < places.size(); k++) {
        std::vector<float2> &hull = hulls[last ? n - 2 - k : k];
        float2 on, way;
        flat.cut_at(places[k], on, way);
        kept.clear();
        for (size_t i = 0; i < hull.size(); i++) {
          const float2 a = hull[i], b = hull[(i + 1) % hull.size()];
          const float da = dot(a - on, way), db = dot(b - on, way);
          if (da <= 0.0f) {
            kept.push_back(a);
          }
          if ((da < 0.0f && db > 0.0f) || (da > 0.0f && db < 0.0f)) {
            kept.push_back(a + (b - a) * (da / (da - db)));
          }
        }
        hull = kept;
      }
    }
  }

  /* Where a curve turns so much from one sample to the next that the edge of a line this wide shows it (the samples are as
   * close as the curve itself needs, and a wide line's edge goes round it farther out), the turn made round: its join
   * Round, and `add` given the circle there, as finely cut as `round_segment`'s. */
  template<typename Add>
  static void stroke_turns_round(const std::vector<float2> &points, const std::vector<float> &half_widths, bool closed,
                                 const Transform2D &to_px, std::vector<StrokeJoin> &joins, const Add &add)
  {
    const size_t n = points.size();
    if (n < 3 || half_widths.size() != n || joins.size() != n) {
      return;
    }
    /* How far off round, in pixels, isn't seen. */
    constexpr float FLAT_MOST = 0.1f;
    const float scale = to_px.scale();
    std::vector<float2> circle;
    for (size_t i = closed ? 0 : 1; i + (closed ? 0 : 1) < n; i++) {
      if (joins[i] != StrokeJoin::Smooth) {
        continue;
      }
      const float2 in = points[i] - points[(i + n - 1) % n], out = points[(i + 1) % n] - points[i];
      const float turn = std::abs(std::atan2(cross(in, out), dot(in, out)));
      if (half_widths[i] * scale * turn * turn * 0.125f > FLAT_MOST) {
        joins[i] = StrokeJoin::Round;
        round_segment(points[i], half_widths[i], points[i], half_widths[i], scale, circle);
        add(circle.data(), circle.size());
      }
    }
  }

  /* Pieces of one line made one outline. Many at once took Clipper ages where they lie over one another (a wide line's
   * whose points are close together: each edge against every other's there, their number's cube), so past a few hundred
   * they are made one some neighbours at a time, then those outlines two by two: few edges are left of each. */
  static c2::Paths64 pieces_united(const c2::Paths64 &pieces)
  {
    constexpr size_t FEW = 512, AT_ONCE = 64;
    if (pieces.size() <= FEW) {
      return c2::Union(pieces, c2::FillRule::NonZero);
    }
    std::vector<c2::Paths64> parts;
    for (size_t i = 0; i < pieces.size(); i += AT_ONCE) {
      /* (The next ones' first pieces too: outlines that only touch, their corners rounded, could leave a hair open.) */
      const size_t end = std::min(i + AT_ONCE + 2, pieces.size());
      parts.push_back(c2::Union(c2::Paths64(pieces.begin() + std::ptrdiff_t(i), pieces.begin() + std::ptrdiff_t(end)),
                                c2::FillRule::NonZero));
    }
    while (parts.size() > 1) {
      size_t made = 0;
      for (size_t i = 0; i < parts.size(); i += 2) {
        if (i + 1 < parts.size()) {
          parts[i].insert(parts[i].end(), parts[i + 1].begin(), parts[i + 1].end());
          parts[made++] = c2::Union(parts[i], c2::FillRule::NonZero);
        }
        else {
          parts[made++] = std::move(parts[i]);
        }
      }
      parts.resize(made);
    }
    return std::move(parts.front());
  }

  /* A line as the renderer strokes it (the triangles it draws, without soft edges), made one outline. */
  static VectorPath stroke_path(const std::vector<float2> &line, const std::vector<float> &line_half_widths, bool closed,
                                const std::vector<StrokeJoin> &line_joins, const Transform2D &to_px)
  {
    /* Clipper works in whole numbers: thousandths of a pixel. */
    constexpr double UNITS = 1000.0;
    c2::Paths64 triangles;
    const auto piece_add = [&](const float2 *corners, size_t count) {
      c2::Path64 t;
      t.reserve(count);
      for (size_t k = 0; k < count; k++) {
        const float2 p = to_px.apply(corners[k]);
        t.emplace_back(int64_t(std::llround(double(p.x) * UNITS)), int64_t(std::llround(double(p.y) * UNITS)));
      }
      const double area = c2::Area(t);
      if (area == 0.0) {
        return;
      }
      if (area < 0.0) {
        std::reverse(t.begin(), t.end());
      }
      triangles.push_back(std::move(t));
    };
    const bool turned = !closed && turns_at_flat_end(line, line_half_widths, line_joins);
    if (turned || stroke_tapers_steeply(line, line_half_widths, closed, line_joins)) {
      /* Round by round: what a circle covers going from each point to the next, its size changing as it goes. */
      std::vector<float2> points = line;
      std::vector<float> half_widths = line_half_widths;
      std::vector<StrokeJoin> joins = line_joins;
      if (turned) {
        flat_ends_close(points, half_widths, joins);
      }
      const size_t n = points.size();
      std::vector<std::vector<float2>> hulls(closed ? n : n - 1);
      for (size_t i = 0; i < hulls.size(); i++) {
        const size_t j = (i + 1) % n;
        round_segment(points[i], half_widths[i], points[j], half_widths[j], to_px.scale(), hulls[i]);
      }
      if (!closed) {
        flat_ends_cut(points, half_widths, joins, hulls);
      }
      for (const std::vector<float2> &hull : hulls) {
        piece_add(hull.data(), hull.size());
      }
    }
    else {
      std::vector<StrokeJoin> joins = line_joins;
      stroke_turns_round(line, line_half_widths, closed, to_px, joins, piece_add);
      std::vector<Vertex> vertices;
      tessellate_stroke(line, line_half_widths, closed, Color{1, 1, 1, 1}, 0.0f, vertices, &joins);
      triangles.reserve(vertices.size() / 3);
      for (size_t i = 0; i + 2 < vertices.size(); i += 3) {
        const float2 corners[3] = {{vertices[i].x, vertices[i].y},
                                   {vertices[i + 1].x, vertices[i + 1].y},
                                   {vertices[i + 2].x, vertices[i + 2].y}};
        piece_add(corners, 3);
      }
    }
    VectorPath path;
    for (const c2::Path64 &ring : pieces_united(triangles)) {
      if (ring.size() < 3) {
        continue;
      }
      for (size_t i = 0; i < ring.size(); i++) {
        path.ops.push_back(i == 0 ? VectorPath::Move : VectorPath::Line);
        path.points.emplace_back(float(double(ring[i].x) / UNITS), float(double(ring[i].y) / UNITS));
      }
      path.ops.push_back(VectorPath::Close);
    }
    return path;
  }

  static void polygon_path(const std::vector<float2> &polygon, const Transform2D &to_px, VectorPath &path)
  {
    for (size_t i = 0; i < polygon.size(); i++) {
      path.ops.push_back(i == 0 ? VectorPath::Move : VectorPath::Line);
      path.points.push_back(to_px.apply(polygon[i]));
    }
    if (!polygon.empty()) {
      path.ops.push_back(VectorPath::Close);
    }
  }

  static void element(std::vector<VectorNode> &to, VectorPath path, const Color &color, float alpha,
                      bool even_odd = false, int mask = -1)
  {
    if (path.empty()) {
      return;
    }
    VectorNode n;
    n.kind = VectorNode::Path;
    n.path = std::move(path);
    n.color = color;
    n.alpha = alpha;
    n.even_odd = even_odd;
    n.mask = mask;
    to.push_back(std::move(n));
  }

  /* One of the pieces a line is cut into, `first` where the line's nodes begin: of a see-through line, put in the path
   * of those before it, so where they cross is painted once, as a render paints the line (filled Nonzero, each piece
   * an outline of its own). */
  static void line_piece(std::vector<VectorNode> &to, size_t first, VectorPath path, const Color &color, float alpha,
                         int mask = -1)
  {
    if (color.a * alpha < 1.0f && to.size() > first) {
      VectorPath &line = to.back().path;
      line.ops.insert(line.ops.end(), path.ops.begin(), path.ops.end());
      line.points.insert(line.points.end(), path.points.begin(), path.points.end());
      return;
    }
    element(to, std::move(path), color, alpha, false, mask);
  }

  /* The edges of a line that Envelope Deform bent by them (Shape::line_edges), to be filled where they wind round. */
  static VectorPath edges_path(const Shape &whole, const Transform2D &to_px)
  {
    VectorPath path;
    for (const std::vector<float2> &ring : whole.line_edges) {
      polygon_path(ring, to_px, path);
    }
    return path;
  }

  /* A shape's fill: its run, or (filling together) every closed run of it with its fill rule. */
  static VectorPath fill_path(const VectorDrawing &drawing, const Shape &whole, const Shape &run,
                              const std::vector<Shape> &runs, bool together, const Transform2D &to_px)
  {
    VectorPath path;
    if (!together) {
      bezier_path(drawing, run, to_px, path);
      return path;
    }
    for (const Shape &r : runs) {
      std::vector<OrientedEdge> chain;
      bool loop = false;
      shape_chain(drawing, r, chain, &loop);
      if (loop) {
        bezier_path(drawing, r, to_px, path);
      }
    }
    (void)whole;
    return path;
  }

  /* --- Drawing layers in colour ----------------------------------------------------------------- */

  /* The steps of `scope`, hidden layers' too where they are written: those shown go as with the hidden ones left out, as a
   * render has them (one placed behind a hidden layer stays in its own place), each hidden one after what it follows. */
  std::vector<DrawStep> steps_of(const std::vector<Layer> &scope) const
  {
    std::vector<DrawStep> all = draw_order_steps(doc_, scope, [this](const Layer &l) { return drawn(l); }, DrawPieces::Render);
    const auto shows = [&](const DrawStep &step) {
      for (const Layer *l = step.layer; l; l = layer_parent(const_cast<Document &>(doc_), l->id)) {
        if (!shown(*l)) {
          return false;
        }
        if (std::any_of(scope.begin(), scope.end(), [&](const Layer &top) { return top.id == l->id; })) {
          break;
        }
      }
      return true;
    };
    if (!options_.hidden_layers || std::all_of(all.begin(), all.end(), shows)) {
      return all;
    }
    std::vector<DrawStep> out =
        draw_order_steps(doc_, scope, [this](const Layer &l) { return drawn(l) && shown(l); }, DrawPieces::Render);
    size_t at = 0;
    for (DrawStep &step : all) {
      if (shows(step)) {
        const auto same = std::find_if(out.begin(), out.end(),
                                       [&](const DrawStep &s) { return draw_step_id(s) == draw_step_id(step); });
        at = same != out.end() ? size_t(same - out.begin()) + 1 : at;
        continue;
      }
      out.insert(out.begin() + std::ptrdiff_t(at++), std::move(step));
    }
    return out;
  }

  void draw_layers(const std::vector<Layer> &scope, float opacity, const Masks &outer, std::vector<VectorNode> &to)
  {
    /* Bottom first, in Draw Order, each with the masks of it and the groups holding it. */
    for (const DrawStep &step : steps_of(scope)) {
      const MaskPiecesScope pieces(step.pieces);
      Masks masks = outer;
      for (const Layer *l : step.masked) {
        int index = -1;
        for (const Card &card : cards_of(*l)) {
          index++;
          const bool fills = card.cuts != MaskCuts::Lines;
          const bool lines = card.cuts != MaskCuts::Fills && !card.brush_ends;
          if (card.cuts != MaskCuts::Fills && card.brush_ends) {
            masks.ended.push_back({l, index});
          }
          if (!fills && !lines) {
            continue;
          }
          const int id = card_mask(*l, card, index);
          (fills && lines ? masks.both : fills ? masks.fills : masks.lines).push_back(id);
        }
      }
      draw_layer(*step.layer, opacity * step.opacity, masks, to);
    }
  }

  /* Only lines are written: a patched piece's again (draw_layer). */
  bool lines_again_ = false;
  /* The layer they are written over, only inside their patch's shape (0: all of them). */
  uint64_t lines_over_ = 0;

  void draw_layer(const Layer &layer, float opacity, const Masks &masks, std::vector<VectorNode> &to)
  {
    if (!drawn(layer) || layer.opacity <= 0.0f) {
      return;
    }
    const float layer_opacity = opacity * layer.opacity;
    VectorNode group = layer_group(layer);
    group.mask = combined(masks.both);
    if (layer.is_media()) {
      if (!layer.media.in_front) {
        picture(layer, layer_opacity, combined(masks.fills), group.children);
      }
    }
    else if (!layer.is_group()) {
      /* A see-through layer fades as a whole (GPU Geometry), so its lines don't show its fills through them, those
       * masked apart too (each is under its masks in the group); Classic fades each shape. */
      const bool whole = doc_.shading.gpu_geometry && layer_opacity < 1.0f;
      if (whole) {
        group.opacity = layer_opacity;
      }
      drawing_colour(layer, whole ? 1.0f : layer_opacity, combined(masks.fills), combined(masks.lines), masks,
                     group.children);
      /* The lines of the pieces it is patched over again, over its fill (not one with masks of its own). */
      for (const JointPair &p : joint_pairs(doc_, layer)) {
        const Layer *other = p.other;
        if (!p.patch->render || !drawn(*other) || joint_patch_refused(layer, *other) ||
            joint_front(doc_, layer.id, other->id) != layer.id || joint_masked_apart(doc_, layer, *other))
        {
          continue;
        }
        lines_again_ = true;
        lines_over_ = joint_patch_shaped(doc_, layer, *other) ? layer.id : 0;
        std::vector<int> fills = masks.fills;
        if (const int over = line_over_mask(layer, *other); over >= 0) {
          fills.push_back(over);
        }
        drawing_colour(*other, whole ? 1.0f : layer_opacity, -1, combined(fills), masks, group.children);
        lines_again_ = false;
        lines_over_ = 0;
        owner_ = layer.id * 2;
      }
    }
    else {
      /* A faded group as a whole, so its overlapping layers don't show through each other. */
      Masks inner;
      inner.fills = masks.fills;
      inner.lines = masks.lines;
      inner.ended = masks.ended;
      const bool faded = layer.opacity < 1.0f;
      if (faded) {
        group.opacity = layer_opacity;
      }
      draw_layers(layer.children, faded ? 1.0f : layer_opacity, inner, group.children);
    }
    if (!group.children.empty()) {
      to.push_back(std::move(group));
    }
  }

  /* A drawing layer's shapes in their colours, each shape's fill then its line, as the renderer draws them. */
  void drawing_colour(const Layer &layer, float opacity, int fill_mask, int line_mask, const Masks &masks,
                      std::vector<VectorNode> &to)
  {
    VectorDrawing evaluated;
    Transform2D transform;
    LineAlignCuts placed_cuts;
    const VectorDrawing &drawing = drawing_of(layer, evaluated, &transform, &placed_cuts);
    if (drawing.shapes.empty()) {
      return;
    }
    OANIM_PROFILE("vector_colour");
    const Transform2D to_px = to_px_ * transform;
    const float pixel = 1.0f / std::max(to_px.scale(), 1e-6f);
    const LineCutter cutter = line_cutter(doc_, layer, true, lines_over_);
    /* Brushed lines' stamps and lines cut by other layers depend on more than the drawing: always worked out. */
    const bool keep = cache_ && cutter.empty() && !brushed(drawing);
    const VectorDrawing drawn = keep ? drawn_part(drawing) : VectorDrawing();
    if (keep) {
      if (Entry *e = cached(layer, false, opacity, fill_mask, line_mask, Pass(), to_px, drawn)) {
        reuse(*e, to);
        return;
      }
    }
    const size_t first = to.size();
    const int fills_before = scene_.fills, lines_before = scene_.lines;
    owner_ = layer.id * 2;
    if (cache_) {
      cache_->worked_out.insert(owner_);
    }
    SetupLines setup;
    std::vector<float2> outline;
    std::vector<float> radii;
    std::vector<bool> visible;
    std::vector<StrokeJoin> joins;
    for (int shape_index = 0; shape_index < int(drawing.shapes.size()); shape_index++) {
      const Shape &whole = drawing.shapes[size_t(shape_index)];
      const std::vector<Shape> runs = shape_runs(drawing, whole);
      const bool fills_together = whole.fill_rule != FillRule::Loops && runs.size() > 1;
      bool filled_together = false;
      for (size_t run_index = 0; run_index < runs.size(); run_index++) {
        const Shape &run = runs[run_index];
        if (run.hidden || (run.merged_fill && run.merged_line)) {
          continue;
        }
        const bool has_fill = run.has_fill && !run.merged_fill && !lines_again_;
        const bool has_outline = run.has_outline && !run.merged_line;
        bool closed = false;
        shape_outline(drawing, run, quality_, outline, &radii, &closed, &visible, &joins,
                      pixel * 3.0f / float(quality_));
        if (outline.size() < 2) {
          continue;
        }
        if (has_fill && closed && (!fills_together || !filled_together)) {
          filled_together = fills_together;
          element(to, fill_path(drawing, whole, run, runs, fills_together, to_px), run.style.fill, opacity, fills_together && whole.fill_rule == FillRule::EvenOdd, fill_mask);
          scene_.fills++;
        }
        if (!has_outline || run.style.line_width <= 0.0f) {
          continue;
        }
        /* A line Envelope Deform bent by its edges (Shape::line_edges): those filled, once for the whole shape, and cut
         * by the masks that would end its line. */
        if (!whole.line_edges.empty()) {
          if (run_index == 0) {
            element(to, edges_path(whole, to_px), run.style.line, opacity, false, edges_mask(masks));
            scene_.lines++;
          }
          continue;
        }
        /* A plain Round line: its outline as wide as its stamps are seen (its points fading it, a picture: a path is one
         * opacity all along). */
        const bool as_outline = brush_round_plain(run.style.brush) && !points_fade(drawing, run);
        /* A brushed line, if its brush is in the library and has images: a picture of its stamps. */
        const Brush *brush = run.style.brush.name.empty() || as_outline
                                 ? nullptr
                                 : brush_find(run.style.brush.name);
        const std::vector<BrushImage> *images = brush ? &brush_tip_images(*brush, run.style.brush) : nullptr;
        if (images && !images->empty()) {
          const Shape *rest = setup_run(layer, drawing, placed_cuts, run, shape_index, run_index, setup);
          brushed_line(layer, drawing, run, shape_index, rest ? &setup.drawing : nullptr, rest, cutter, transform, opacity,
                       line_mask, to);
          continue;
        }
        BrushCut cut;
        cut.shows = [&](float2 p) { return line_cutter_shows(cutter, transform.apply(p)); };
        cut.reach = cutter.reach;
        joint_cut_set(cut, cutter, transform);
        if (!cutter.empty()) {
          line_samples_at_edges(outline, radii, visible, joins, closed, 2.0f * pixel, cut.shows);
        }
        /* A plain Round line: as wide as its stamps, the ends that End Lines at Edge makes with Ends: Brush tapering as
         * the brush's do (what is left there of its width in `tapers`). */
        std::vector<float> tapers;
        if (!run.style.brush.name.empty() && as_outline) {
          const bool ends = !cutter.empty() && !cutter.flat;
          if (ends) {
            line_samples_close(outline, radii, visible, joins, closed, std::max(run.style.line_width * 0.25f, 2.0f * pixel));
          }
          const Shape *rest = setup_run(layer, drawing, placed_cuts, run, shape_index, run_index, setup);
          traced_outline_widths(drawing, run, outline, 2.0f / std::max(float(doc_.height), 1.0f), radii,
                                ends ? &cut : nullptr, ends ? &tapers : nullptr, rest ? &setup.drawing : nullptr, rest);
        }
        bool any_width = false;
        for (float &r : radii) {
          r = std::max(r * run.style.line_width * 0.5f, 0.0f);
          any_width |= r > 0.0f;
        }
        if (!any_width) {
          continue;
        }
        /* (Its ends go where they would at the line's whole width, as its stamps' do, then taper: `tapers` cut into runs
         * with it.) */
        if (tapers.empty()) {
          line_joint_widths(cutter, transform, outline, radii, visible, joins, closed);
        }
        const size_t line_first = to.size();
        line_runs(outline, radii, visible, joins, closed, cutter.empty() ? nullptr : &cutter, transform,
                  [&](const std::vector<float2> &pts, const std::vector<float> &half, bool is_closed,
                      const std::vector<StrokeJoin> &stroke_joins, const std::vector<float> &kept) {
                    std::vector<float> left = half;
                    for (size_t k = 0; k < kept.size() && k < left.size(); k++) {
                      left[k] *= kept[k];
                    }
                    line_piece(to, line_first, line_path(pts, left, is_closed, stroke_joins, to_px), run.style.line,
                               opacity, line_mask);
                    scene_.lines++;
                  },
                  tapers.empty() ? nullptr : &tapers);
      }
    }
    if (keep) {
      remember(layer, false, opacity, fill_mask, line_mask, Pass(), to_px, drawn, to, first,
               scene_.fills - fills_before, scene_.lines - lines_before);
    }
  }

  /* What masks a line drawn by its edges: the masks that cut lines, and those that end them. */
  int edges_mask(const Masks &masks)
  {
    std::vector<int> ids = masks.lines;
    for (const Masks::Ended &e : masks.ended) {
      const std::vector<Card> cards = cards_of(*e.layer);
      ids.push_back(card_mask(*e.layer, cards[size_t(e.index)], e.index));
    }
    return combined(ids);
  }

  /* A layer's drawing as on the setup frame, which brushed lines lay their stamps out on (made when one needs it), and
   * the runs of the shape last asked for. */
  struct SetupLines {
    VectorDrawing drawing;
    bool made = false;
    int shape = -1;
    std::vector<Shape> runs;
  };

  /* A run of a shape as the setup frame has it, or null. */
  const Shape *setup_run(const Layer &layer, const VectorDrawing &drawing, const LineAlignCuts &placed_cuts,
                         const Shape &run, int shape_index, size_t run_index, SetupLines &setup) const
  {
    if (!setup.made) {
      setup.drawing = layer_setup_drawing(doc_, layer, true);
      /* Its placed lines moved as the drawing's are (cut alike), so stamps carry over. */
      drawing_lines_align(setup.drawing, line_align_tolerance(doc_), &placed_cuts, true);
      setup.made = true;
    }
    if (setup.shape != shape_index) {
      setup.shape = shape_index;
      setup.runs.clear();
      if (!run.merge_made && shape_index < int(setup.drawing.shapes.size()) &&
          setup.drawing.shapes.size() == drawing.shapes.size())
      {
        setup.runs = shape_runs(setup.drawing, setup.drawing.shapes[size_t(shape_index)]);
      }
    }
    return run_index < setup.runs.size() ? &setup.runs[run_index] : nullptr;
  }

  /* The pixel (layer units) a brushed line is painted in to be seen at this size. */
  float line_pixel(const VectorDrawing &drawing, const Shape &run, const Transform2D &to_px) const
  {
    const float doc_pixel = 2.0f / std::max(float(doc_.height), 1.0f);
    /* Zoomed in, as finely as it is seen, but a line far longer than the frame no finer than so many pixels in all:
     * it is painted whole. */
    constexpr float MOST = 8192.0f;
    float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
    for (const ShapeEdge &e : run.edges) {
      for (const CurvePoint &cp : drawing.curves[size_t(e.curve)].points) {
        const float2 q = drawing.points[size_t(cp.point)].pos;
        lo = float2(std::min(lo.x, q.x), std::min(lo.y, q.y));
        hi = float2(std::max(hi.x, q.x), std::max(hi.y, q.y));
      }
    }
    const float seen = traced_line_pixel(doc_pixel, 1.0f / std::max(to_px.scale(), 1e-6f));
    return std::min(std::max(seen, std::max(hi.x - lo.x, hi.y - lo.y) / MOST), doc_pixel);
  }

  /* Boil's step for a brush now (-1: none). */
  int boil_of(const Layer &layer, const BrushSettings &brush) const
  {
    /* Read only: the layer's keys and those around it. */
    return brush.boil_mode == int(BrushBoil::Off) ?
               -1 :
               brush_boil_step(const_cast<Document &>(doc_), layer, brush, doc_.frame_current);
  }

  /* A brushed line as a picture, painted as the app paints one on the CPU (traced_line_paint), as the renderer's
   * stamps look: its flow building up, its paper, its water edge, its points' own opacity. In the pixels the renderer
   * stamps it in at this size, cropped to the frame. */
  void brushed_line(const Layer &layer, const VectorDrawing &drawing, const Shape &run, int shape_index,
                    const VectorDrawing *setup, const Shape *rest, const LineCutter &cutter, const Transform2D &transform,
                    float opacity, int line_mask, std::vector<VectorNode> &to, const Color *flat = nullptr)
  {
    const BrushSettings &brush = run.style.brush;
    const Transform2D to_px = to_px_ * transform;
    BrushCut cut;
    cut.shows = [&](float2 p) { return line_cutter_shows(cutter, transform.apply(p)); };
    cut.taper = !cutter.flat;
    cut.reach = cutter.reach;
    joint_cut_set(cut, cutter, transform);
    const float doc_pixel = 2.0f / std::max(float(doc_.height), 1.0f);
    float ps = doc_pixel;
    if (!traced_line_paints(brush) && brush_paint_cells(brush, run.style.line_width, doc_pixel) == 1) {
      ps = line_pixel(drawing, run, to_px);
    }
    const std::shared_ptr<const LineArtWalls> walls =
        brush.stay_inside_line_art ? line_art_walls(doc_, layer, RasterImage(), ps) : nullptr;
    const int boil = boil_of(layer, brush);
    RasterImage under, line;
    under.pixel_size = ps;
    traced_line_paint(drawing, run, setup, rest, brush, run.style.line, run.style.sub, ps,
                      traced_line_seed(drawing.shapes[size_t(shape_index)], layer.id, shape_index), false, under, line,
                      walls, cutter.empty() ? nullptr : &cut, nullptr, nullptr, true, boil);
    painted_picture(line, ps, to_px, flat, opacity, line_mask, to);
  }

  /* A line painted in pixels of `ps` layer units put in as a picture (`flat`: all of it in that colour). `masking`: only for
   * a mask to go by. */
  void painted_picture(RasterImage &line, float ps, const Transform2D &to_px, const Color *flat, float opacity, int mask,
                       std::vector<VectorNode> &to, bool masking = false)
  {
    /* What of it is painted, tiles all outside the frame (a little past it) left out. */
    constexpr int T = RASTER_TILE;
    constexpr float MARGIN = 8.0f;
    int x0 = INT_MAX, y0 = INT_MAX, x1 = INT_MIN, y1 = INT_MIN;
    std::erase_if(line.tiles, [&](const auto &item) {
      const float side = ps * float(T);
      const float left = float(raster_tile_x(item.first)) * side, bottom = float(raster_tile_y(item.first)) * side;
      float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
      for (const float2 corner : {float2(0, 0), float2(side, 0), float2(0, side), float2(side, side)}) {
        const float2 q = to_px.apply(float2(left, bottom) + corner);
        lo = float2(std::min(lo.x, q.x), std::min(lo.y, q.y));
        hi = float2(std::max(hi.x, q.x), std::max(hi.y, q.y));
      }
      return hi.x < -MARGIN || hi.y < -MARGIN || lo.x > float(scene_.width) + MARGIN ||
             lo.y > float(scene_.height) + MARGIN;
    });
    for (const auto &[key, tile] : line.tiles) {
      for (int y = 0; y < T; y++) {
        for (int x = 0; x < T; x++) {
          if (raster_float(tile->rgba[(size_t(y) * T + size_t(x)) * 4 + 3]) > 0.5f / 255.0f) {
            const int px = raster_tile_x(key) * T + x, py = raster_tile_y(key) * T + y;
            x0 = std::min(x0, px);
            y0 = std::min(y0, py);
            x1 = std::max(x1, px + 1);
            y1 = std::max(y1, py + 1);
          }
        }
      }
    }
    if (x1 <= x0 || y1 <= y0) {
      return;
    }
    /* Straight colours, bytes, the top row first. */
    VectorPicture picture;
    picture.width = x1 - x0;
    picture.height = y1 - y0;
    picture.rgba.assign(size_t(picture.width) * size_t(picture.height) * 4, 0);
    for (const auto &[key, tile] : line.tiles) {
      const int left = raster_tile_x(key) * T, bottom = raster_tile_y(key) * T;
      for (int y = std::max(y0 - bottom, 0); y < std::min(y1 - bottom, T); y++) {
        for (int x = std::max(x0 - left, 0); x < std::min(x1 - left, T); x++) {
          const uint16_t *from = &tile->rgba[(size_t(y) * T + size_t(x)) * 4];
          const float a = std::clamp(raster_float(from[3]), 0.0f, 1.0f);
          if (a <= 0.0f) {
            continue;
          }
          uint8_t *into =
              &picture.rgba[(size_t(y1 - 1 - bottom - y) * size_t(picture.width) + size_t(left + x - x0)) * 4];
          for (int k = 0; k < 3; k++) {
            into[k] = uint8_t(std::clamp(flat ? (&flat->r)[k] : raster_float(from[k]) / a, 0.0f, 1.0f) * 255.0f + 0.5f);
          }
          into[3] = uint8_t(a * 255.0f + 0.5f);
        }
      }
    }
    VectorNode n;
    n.kind = VectorNode::Picture;
    n.picture = int(scene_.pictures.size());
    n.place = to_px * Transform2D{float(picture.width) * ps, 0, 0, -float(picture.height) * ps, float(x0) * ps,
                                  float(y1) * ps};
    n.alpha = opacity;
    n.mask = mask;
    scene_.pictures.push_back(std::move(picture));
    to.push_back(std::move(n));
    (masking ? scene_.masking : scene_.brushed)++;
  }

  /* A media layer's picture now, where it shows. `covers`: where it is and how see-through, in white (for a mask). */
  void picture(const Layer &layer, float opacity, int mask, std::vector<VectorNode> &to, bool covers = false)
  {
    const MediaShown now = media_shown_at(doc_, layer, doc_.frame_current);
    if (!now.clip || opacity <= 0.0f) {
      return;
    }
    const MediaFramePtr frame = media_frame(media_clip_file(*now.clip), now.clip->sequence, now.seconds, true);
    if (!frame || frame->rgba.empty() || frame->width <= 0 || frame->height <= 0) {
      return;
    }
    const MediaInfo info = media_clip_info(*now.clip);
    float2 q[4];
    media_quad(doc_, layer, info.source_width > 0 ? info.source_width : frame->width,
               info.source_height > 0 ? info.source_height : frame->height, q);
    const Transform2D to_px = to_px_ * layer_world_transform(doc_, layer.id);
    for (float2 &p : q) {
      p = to_px.apply(p);
    }
    if (covers) {
      /* (One solid all over needs no picture.) */
      bool solid = true;
      for (size_t i = 3; i < frame->rgba.size() && solid; i += 4) {
        solid = frame->rgba[i] == 255;
      }
      if (solid) {
        VectorPath path;
        polygon_path({q[0], q[1], q[2], q[3]}, Transform2D(), path);
        element(to, std::move(path), WHITE, opacity, false, mask);
        return;
      }
    }
    /* Straight colours, greyed and tinted as the renderer's media shader does. */
    VectorPicture picture;
    picture.width = frame->width;
    picture.height = frame->height;
    picture.rgba = frame->rgba;
    const float grey = layer.media.greyscale ? 1.0f : 0.0f;
    const Color &tint = layer.media.tint;
    const float tint_amount = layer.media.tint_amount;
    for (size_t i = 0; i + 3 < picture.rgba.size(); i += 4) {
      if (covers) {
        std::fill_n(picture.rgba.begin() + std::ptrdiff_t(i), 3, uint8_t(255));
        continue;
      }
      const float a = float(picture.rgba[i + 3]) / 255.0f;
      float c[3];
      for (int k = 0; k < 3; k++) {
        c[k] = a > 0.0f ? std::min(float(picture.rgba[i + size_t(k)]) / 255.0f / a, 1.0f) : 0.0f;
      }
      const float l = c[0] * 0.299f + c[1] * 0.587f + c[2] * 0.114f;
      const float t[3] = {tint.r, tint.g, tint.b};
      for (int k = 0; k < 3; k++) {
        c[k] = c[k] + (l - c[k]) * grey;
        c[k] = c[k] + (t[k] + (1.0f - t[k]) * l - c[k]) * tint_amount;
        picture.rgba[i + size_t(k)] = uint8_t(std::clamp(c[k], 0.0f, 1.0f) * 255.0f + 0.5f);
      }
    }
    /* The unit square onto the picture's corners (its top left at 0, 0; the rows run down from the top). */
    const float2 o = q[3], x = q[2] - q[3], y = q[0] - q[3];
    VectorNode n;
    n.kind = VectorNode::Picture;
    n.picture = int(scene_.pictures.size());
    n.place = Transform2D{x.x, x.y, y.x, y.y, o.x, o.y};
    n.alpha = opacity;
    n.mask = mask;
    scene_.pictures.push_back(std::move(picture));
    scene_.masking += covers;
    to.push_back(std::move(n));
  }

  /* --- Masks ------------------------------------------------------------------------------------ */

  /* A layer's cards on in renders, Clip to Below's among them, each with the layers its steps still name. */
  std::vector<Card> cards_of(const Layer &layer) const
  {
    std::vector<Card> cards;
    for (const LayerMask &m : layer_mask_cards(doc_, layer)) {
      if (!m.render || (m.clip && clip_left_out(doc_, layer, options_.guides))) {
        continue;
      }
      Card card;
      card.start_shown = m.start_shown;
      card.cuts = m.clip ? MaskCuts::All : m.cuts;
      bool flat = false;
      card.brush_ends = mask_card_ends_lines(m, &flat) && !flat;
      const auto live = [&](MaskStep &s) {
        std::erase_if(s.layers, [&](uint64_t id) { return id == 0 || id == layer.id || !layer_find(doc_, id); });
      };
      for (MaskStep s : m.steps) {
        live(s);
        for (MaskStep &child : s.children) {
          live(child);
        }
        std::erase_if(s.children, mask_step_empty);
        if (!mask_step_empty(s)) {
          card.steps.push_back(std::move(s));
        }
      }
      if (!card.steps.empty()) {
        cards.push_back(std::move(card));
      }
    }
    return cards;
  }

  int add_mask(std::vector<VectorNode> content)
  {
    scene_.masks.push_back(VectorMask{std::move(content)});
    return int(scene_.masks.size()) - 1;
  }

  /* Well past the picture all round, white or black, shown where `mask` is. */
  VectorNode rect(bool white, int mask = -1) const
  {
    VectorNode n;
    n.kind = VectorNode::Path;
    n.path = rect_path(-float(scene_.width), -float(scene_.height), 2.0f * float(scene_.width),
                       2.0f * float(scene_.height));
    n.color = white ? WHITE : BLACK;
    n.mask = mask;
    return n;
  }

  /* Where all of `ids` show (one mask), or -1 for none. */
  int combined(const std::vector<int> &ids)
  {
    if (ids.empty()) {
      return -1;
    }
    if (ids.size() == 1) {
      return ids.front();
    }
    auto it = combined_ids_.find(ids);
    if (it != combined_ids_.end()) {
      return it->second;
    }
    const int id = add_mask({nested(ids)});
    combined_ids_.emplace(ids, id);
    return id;
  }

  /* White where every one of `ids` shows: a white rect in the first, in groups masked by the others. */
  VectorNode nested(const std::vector<int> &ids) const
  {
    VectorNode node = rect(true, ids.front());
    for (size_t i = 1; i < ids.size(); i++) {
      VectorNode g;
      g.mask = ids[i];
      g.children.push_back(std::move(node));
      node = std::move(g);
    }
    return node;
  }

  /* Where `other`'s line, drawn again over `layer` it is patched to, shows: -1 for anywhere, as most do (what is beside
   * `layer` is on itself). Not on what lies between the two but where `layer` does, and a see-through one, darker twice,
   * only on `layer`'s fills. */
  int line_over_mask(const Layer &layer, const Layer &other)
  {
    MaskStep on, off;
    on.layers = {layer.id};
    off.layers = joint_layers_between(doc_, layer, other, true);
    if (!off.layers.empty()) {
      off.mode = MaskMode::Subtract;
      return steps_mask({off, on}, true);
    }
    on.fills_only = true;
    return layer_lines_see_through(doc_, other) ? steps_mask({on}, false) : -1;
  }

  /* A card painted as its steps paint it: from its Start With, each step's shape (or, inverted, everything but
   * it) painted white (Add) or black (Subtract). */
  int card_mask(const Layer &owner, const Card &card, int index)
  {
    /* (One piece of it, with Follow Draw Order, has a mask of its own.) */
    const MaskPiece *piece = mask_piece_now(owner.id);
    const auto key = std::make_tuple(owner.id, index, piece ? piece->onto : std::vector<uint64_t>());
    auto it = card_ids_.find(key);
    if (it != card_ids_.end()) {
      return it->second;
    }
    const int id = steps_mask(card.steps, card.start_shown);
    card_ids_.emplace(key, id);
    return id;
  }

  /* Steps painted on white or black, as a mask. */
  int steps_mask(const std::vector<MaskStep> &steps, bool start)
  {
    std::vector<VectorNode> content;
    content.push_back(rect(start));
    for (const MaskStep &step : steps) {
      if (step.whole) {
        content.push_back(rect(step.mode == MaskMode::Add));
        continue;
      }
      int shape = step_shape(step);
      if (step.invert) {
        shape = add_mask({rect(true), rect(false, shape)});
      }
      content.push_back(rect(step.mode == MaskMode::Add, shape));
    }
    return add_mask(std::move(content));
  }

  /* A step's shape as a mask (white inside): its layers together, or the first less the others, or where they all
   * are; grown, shrunk or stretched as the step says. */
  int step_shape(const MaskStep &step)
  {
    if (step.group) {
      return steps_mask(step.children, false);
    }
    const bool inside_stroke = step.fills_only && step.inside_stroke;
    const bool shrink = step.grow < 0.0f || inside_stroke;
    Pass pass;
    pass.grow = step.grow;
    pass.exclude_strokes = step.fills_only;
    pass.exclude_fills = step.strokes_only;
    pass.filled = step.filled;
    pass.inside_stroke = inside_stroke;
    pass.extend = int(step.extend);
    /* Shrinking draws the areas, then clears a band around each area's edge, then draws the lines (thinner). */
    const std::vector<Pass::Stage> stages = shrink ? std::vector<Pass::Stage>{Pass::Areas, Pass::Bands, Pass::Lines}
                                                   : std::vector<Pass::Stage>{Pass::All};
    const auto layer_shape = [&](const Layer &source) {
      std::vector<VectorNode> shape;
      for (const Pass::Stage stage : stages) {
        Pass p = pass;
        p.stage = stage;
        coverage(source, p, shape);
      }
      return add_mask(std::move(shape));
    };
    std::vector<VectorNode> content;
    if (step.clip) {
      /* Clip to Below: what the base shows, not every shape in it. */
      for (const uint64_t id : step.layers) {
        if (const Layer *base = layer_find(doc_, id)) {
          clip_base(*base, step.fills_only, content);
        }
      }
    }
    else if (step.combine != MaskCombine::Union && step.layers.size() > 1) {
      std::vector<int> operands;
      for (const uint64_t id : step.layers) {
        if (const Layer *source = layer_find(doc_, id)) {
          operands.push_back(layer_shape(*source));
        }
      }
      if (step.combine == MaskCombine::Difference) {
        content.push_back(rect(true, operands.front()));
        for (size_t i = 1; i < operands.size(); i++) {
          content.push_back(rect(false, operands[i]));
        }
      }
      else {
        content.push_back(nested(operands));
      }
    }
    else if (inside_stroke) {
      /* Each layer's lines trim only its own fills: a layer at a time, then together. */
      std::function<void(const Layer &)> each = [&](const Layer &l) {
        if (l.is_group()) {
          for (const Layer &child : l.children) {
            each(child);
          }
          return;
        }
        content.push_back(rect(true, layer_shape(l)));
      };
      for (const uint64_t id : step.layers) {
        if (const Layer *source = layer_find(doc_, id)) {
          each(*source);
        }
      }
    }
    else {
      for (const Pass::Stage stage : stages) {
        for (const uint64_t id : step.layers) {
          if (const Layer *source = layer_find(doc_, id)) {
            Pass p = pass;
            p.stage = stage;
            coverage(*source, p, content);
          }
        }
      }
    }
    return add_mask(std::move(content));
  }

  /* Clip to Below's base: where it shows, as its fills do (its cards and its groups' that mask only lines left
   * out). Hidden layers don't show, so they don't clip. */
  void clip_base(const Layer &layer, bool fills_only, std::vector<VectorNode> &to)
  {
    if (!shown(layer) || layer.opacity <= 0.0f) {
      return;
    }
    std::vector<int> ids;
    int index = -1;
    for (const Card &card : cards_of(layer)) {
      index++;
      if (card.cuts != MaskCuts::Lines) {
        ids.push_back(card_mask(layer, card, index));
      }
    }
    /* (A group's layers fade together, as one picture: where two of them overlap it is no less see-through.) */
    VectorNode group;
    group.mask = combined(ids);
    group.opacity = layer.opacity;
    if (layer.is_group()) {
      for (const Layer &child : layer.children) {
        clip_base(child, fills_only, group.children);
      }
      if (group.mask < 0 && group.opacity >= 1.0f) {
        std::move(group.children.begin(), group.children.end(), std::back_inserter(to));
        return;
      }
    }
    else if (layer.is_raster()) {
      /* (Its pixels, though the layer itself isn't in the file.) */
      RasterImage pixels = layer.raster;
      painted_picture(pixels, pixels.pixel_size, to_px_ * layer_world_transform(doc_, layer.id), &WHITE, 1.0f, -1,
                      group.children, true);
    }
    else if (!layer.is_media()) {
      Pass pass;
      pass.exclude_strokes = fills_only;
      pass.soft = true;
      coverage(layer, pass, group.children);
    }
    else if (!layer.media.in_front) {
      /* (In Front, it isn't in its place among the layers.) */
      picture(layer, 1.0f, -1, group.children, true);
    }
    to.push_back(std::move(group));
  }

  /* A mask layer's shapes as drawn (before any masks of its own), white; a group's layers, hidden ones too. The
   * renderer's mask pass, shape by shape. */
  void coverage(const Layer &layer, const Pass &pass, std::vector<VectorNode> &to)
  {
    if (layer.is_group()) {
      for (const Layer &child : layer.children) {
        coverage(child, pass, to);
      }
      return;
    }
    if (layer.is_media()) {
      return;
    }
    VectorDrawing evaluated;
    Transform2D transform;
    LineAlignCuts placed_cuts;
    const VectorDrawing &drawing = drawing_of(layer, evaluated, &transform, &placed_cuts);
    OANIM_PROFILE("vector_coverage");
    const Transform2D to_px = to_px_ * transform;
    /* (A painted line's picture is one scene's, and its stamps go by more than the drawing.) */
    const bool keep = cache_ && std::none_of(drawing.shapes.begin(), drawing.shapes.end(), [&](const Shape &s) {
      return s.has_outline && masks_painted(drawing, s, pass);
    });
    const VectorDrawing drawn = keep ? drawn_part(drawing) : VectorDrawing();
    if (keep) {
      if (Entry *e = cached(layer, true, 1.0f, -1, -1, pass, to_px, drawn)) {
        reuse(*e, to);
        return;
      }
    }
    const size_t first = to.size();
    owner_ = layer.id * 2 + 1;
    if (cache_) {
      cache_->worked_out.insert(owner_);
    }
    covered(layer, drawing, placed_cuts, pass, to_px, transform, to);
    if (keep) {
      remember(layer, true, 1.0f, -1, -1, pass, to_px, drawn, to, first, 0, 0);
    }
  }

  /* Whether a shape's line masks by its stamps, painted: one that isn't a plain Round line's solid outline, or for Clip
   * to Below, which goes by how see-through its base is, one its points fade. */
  static bool masks_painted(const VectorDrawing &drawing, const Shape &s, const Pass &pass)
  {
    if (s.style.brush.name.empty() || (brush_round_plain(s.style.brush) && !(pass.soft && points_fade(drawing, s)))) {
      return false;
    }
    const Brush *brush = brush_find(s.style.brush.name);
    return brush && !brush_tip_images(*brush, s.style.brush).empty();
  }

  void covered(const Layer &layer, const VectorDrawing &drawing, const LineAlignCuts &placed_cuts, const Pass &pass,
               const Transform2D &to_px, const Transform2D &transform, std::vector<VectorNode> &to)
  {
    const float doc_pixel = 2.0f / std::max(float(doc_.height), 1.0f);
    SetupLines setup;
    const float pixel = 1.0f / std::max(to_px.scale(), 1e-6f);
    /* The bands that shrinking clears are painted black. */
    const Color paint = pass.stage == Pass::Bands ? BLACK : WHITE;
    const float grow = pass.grow * pixel;
    std::vector<float2> outline;
    std::vector<float> radii, opacity;
    std::vector<bool> visible;
    std::vector<StrokeJoin> joins;
    for (int shape_index = 0; shape_index < int(drawing.shapes.size()); shape_index++) {
      const Shape &whole = drawing.shapes[size_t(shape_index)];
      const std::vector<Shape> runs = shape_runs(drawing, whole);
      const bool fills_together = whole.fill_rule != FillRule::Loops && runs.size() > 1;
      bool filled_together = false;
      for (const Shape &run : runs) {
        if (run.hidden || (run.merged_fill && run.merged_line)) {
          continue;
        }
        const bool has_fill = run.has_fill && !run.merged_fill;
        const bool has_outline = run.has_outline && !run.merged_line;
        bool closed = false;
        shape_outline(drawing, run, quality_, outline, &radii, &closed, &visible, &joins,
                      pixel * 3.0f / float(quality_), &opacity);
        if (outline.size() < 2) {
          continue;
        }
        const bool is_area = !pass.exclude_fills && ((has_fill && closed) || pass.filled);
        /* Inside the Stroke: the area ends at its line's inner edge. */
        const bool inside_stroke = pass.inside_stroke && has_outline && run.style.line_width > 0.0f;
        bool line_as_drawn = false;
        if (pass.stage == Pass::Bands) {
          if (is_area) {
            std::vector<float> band(outline.size(), std::max(-grow, 0.0f));
            if (inside_stroke) {
              for (size_t k = 0; k < band.size(); k++) {
                const float r = (k < radii.size() ? radii[k] : 1.0f) * run.style.line_width * 0.5f;
                band[k] = std::max(r - grow, 0.0f);
              }
            }
            else if (has_outline && !pass.exclude_strokes) {
              /* What masks ends at its line's outer edge: the shrink takes the line first, the area by the rest. */
              for (size_t k = 0; k < band.size(); k++) {
                if ((k < visible.size() && visible[k]) || (k > 0 && k - 1 < visible.size() && visible[k - 1])) {
                  const float r = (k < radii.size() ? radii[k] : 1.0f) * run.style.line_width * 0.5f;
                  band[k] = std::max(-grow - r, 0.0f);
                }
              }
            }
            element(to, line_path(outline, band, true, std::vector<StrokeJoin>(outline.size()), to_px), paint, 1.0f);
          }
          if (!(is_area && inside_stroke)) {
            continue;
          }
          line_as_drawn = true;
        }
        if (pass.extend != 0 && pass.stage != Pass::Lines && !line_as_drawn) {
          /* Extend: the edges swept to far off in the layer's own direction. */
          static const float2 DIRS[] = {{0, 0}, {0, 1}, {0, -1}, {-1, 0}, {1, 0}};
          const float2 reach = DIRS[std::clamp(pass.extend, 0, 4)] * (pixel * 100000.0f);
          const bool area = !pass.exclude_fills && ((has_fill && closed) || pass.filled);
          const bool strokes = has_outline && !pass.exclude_strokes;
          const size_t n = outline.size();
          VectorPath sweep;
          for (size_t i = 0; i + 1 < n + (closed ? 1 : 0); i++) {
            if (!area && !(strokes && i < visible.size() && visible[i])) {
              continue;
            }
            const float2 a = outline[i], b = outline[(i + 1) % n];
            /* Each quad wound the same way, so together they fill as one. */
            std::vector<float2> quad = {a, b, b + reach, a + reach};
            const float2 e = b - a;
            if (e.x * reach.y - e.y * reach.x < 0.0f) {
              std::reverse(quad.begin(), quad.end());
            }
            polygon_path(quad, to_px, sweep);
          }
          element(to, std::move(sweep), paint, 1.0f);
        }
        if (is_area && pass.stage != Pass::Lines && !line_as_drawn) {
          if (!fills_together || !filled_together) {
            filled_together = fills_together;
            element(to, fill_path(drawing, whole, run, runs, fills_together, to_px), paint,
                    pass.soft ? run.style.fill.a : 1.0f,
                    fills_together && whole.fill_rule == FillRule::EvenOdd);
          }
          if (grow > 0.0f && !inside_stroke) {
            /* Grow: a rim that wide around the area. */
            element(to,
                    line_path(outline, std::vector<float>(outline.size(), grow), true,
                                std::vector<StrokeJoin>(outline.size()), to_px),
                    paint, 1.0f);
          }
        }
        if (has_outline && run.style.line_width > 0.0f && (line_as_drawn || !pass.exclude_strokes) &&
            pass.stage != Pass::Areas)
        {
          const float line_grow = line_as_drawn ? 0.0f : grow;
          if (!whole.line_edges.empty()) {
            /* As the renderer has them: filled, with a rim as wide as the grow. */
            if (&run == &runs.front()) {
              if (line_grow > -0.5f * run.style.line_width) {
                element(to, edges_path(whole, to_px), paint, 1.0f);
              }
              for (const std::vector<float2> &ring : whole.line_edges) {
                if (line_grow > 0.0f) {
                  element(to,
                          line_path(ring, std::vector<float>(ring.size(), line_grow), true,
                                    std::vector<StrokeJoin>(ring.size()), to_px),
                          paint, 1.0f);
                }
              }
            }
            continue;
          }
          if (masks_painted(drawing, run, pass)) {
            const Shape *rest = setup_run(layer, drawing, placed_cuts, run, shape_index, size_t(&run - runs.data()), setup);
            if (pass.soft) {
              brushed_line(layer, drawing, run, shape_index, rest ? &setup.drawing : nullptr, rest, LineCutter(), transform,
                           1.0f, -1, to, &paint);
              continue;
            }
            /* As the renderer has it: where a stamp is at least half there, or, cleared Inside the Stroke, there at all (a
             * Round tip's where it is all but solid). */
            const float least = !line_as_drawn ? 0.5f :
                                traced_tip_round(run.style.brush.name) && run.style.brush.anti_alias > 0.0f ? 0.75f : 0.02f;
            const float ps = line_pixel(drawing, run, to_px);
            RasterImage stamps;
            traced_line_mask(drawing, run, rest ? &setup.drawing : nullptr, rest, run.style.brush, ps,
                             traced_line_seed(whole, layer.id, shape_index), line_grow, least,
                             boil_of(layer, run.style.brush), stamps);
            painted_picture(stamps, ps, to_px, &paint, 1.0f, -1, to);
            continue;
          }
          /* A mask keeps hairlines a pixel wide; a line shrunk away is gone. A plain Round line is as wide as its stamps,
           * and masks nothing where they are fainter than half (under a pixel, make_stamp), but Clip to Below by what
           * little there is. */
          const bool round_plain = !run.style.brush.name.empty() && brush_round_plain(run.style.brush);
          const Shape *rest = round_plain ? setup_run(layer, drawing, placed_cuts, run, shape_index,
                                                      size_t(&run - runs.data()), setup) :
                                            nullptr;
          const bool stamped = round_plain && traced_outline_widths(drawing, run, outline, doc_pixel, radii, nullptr, nullptr,
                                                                    rest ? &setup.drawing : nullptr, rest);
          bool any_width = false;
          for (float &r : radii) {
            r = r * run.style.line_width * 0.5f;
            if (stamped && r < 0.5f * doc_pixel) {
              r = pass.soft ? r : 0.0f;
              any_width |= r > 0.0f;
              continue;
            }
            r += line_grow;
            r = line_grow < 0.0f ? std::max(r, 0.0f) : std::max(r, pixel * 0.5f);
            any_width |= r > 0.0f;
          }
          if (!any_width) {
            continue;
          }
          /* A stretch at no opacity (its points') has no stamps, so nothing of it masks; at any more it all does. */
          if (stamped && opacity.size() == outline.size()) {
            for (size_t k = 0; k < visible.size(); k++) {
              visible[k] = visible[k] && (opacity[k] > 0.0f || opacity[(k + 1) % opacity.size()] > 0.0f);
            }
          }
          const size_t line_first = to.size();
          line_runs(outline, radii, visible, joins, closed, nullptr, transform,
                    [&](const std::vector<float2> &pts, const std::vector<float> &half, bool is_closed,
                        const std::vector<StrokeJoin> &stroke_joins, const std::vector<float> &) {
                      line_piece(to, line_first, line_path(pts, half, is_closed, stroke_joins, to_px), paint,
                                 pass.soft ? run.style.line.a : 1.0f);
                    });
        }
      }
    }
  }
};

}  // namespace

void vector_number_append(std::string &out, float v)
{
  /* As "%.2f" (to_chars rounds the same), without printf's cost: a canvas writes tens of thousands. */
  char text[64];
  const std::to_chars_result r = std::to_chars(text, text + sizeof(text), double(v), std::chars_format::fixed, 2);
  if (r.ec != std::errc()) {
    out += '0';
    return;
  }
  char *end = r.ptr;
  if (std::find(text, end, '.') != end) {
    while (end[-1] == '0') {
      end--;
    }
    if (end[-1] == '.') {
      end--;
    }
  }
  if (end - text == 2 && text[0] == '-' && text[1] == '0') {
    out += '0';
    return;
  }
  out.append(text, end);
}

std::string vector_number(float v)
{
  std::string s;
  vector_number_append(s, v);
  return s;
}

VectorScene vector_scene(const Document &doc, const VectorSceneOptions &options)
{
  /* Every layer a rig moves asks for its pose, and every layer its parents and masks: worked out once. */
  const ArmaturePoseCacheScope pose_cache;
  const LayerIndexScope layer_index(doc);
  VectorScene scene;
  scene.width = options.width > 0 ? options.width : std::max(doc.width, 1);
  scene.height = options.height > 0 ? options.height : std::max(doc.height, 1);
  OANIM_PROFILE("vector_scene");
  if (options.cache) {
    options.cache->reused = options.cache->made = 0;
    options.cache->lines_reused = options.cache->lines_made = 0;
    for (auto &[id, list] : options.cache->impl->layers) {
      for (VectorSceneCache::Impl::Entry &e : list) {
        e.used = false;
      }
    }
    for (auto &[key, list] : options.cache->impl->lines) {
      for (VectorSceneCache::Impl::Line &line : list) {
        line.used = false;
      }
    }
    options.cache->impl->worked_out.clear();
  }
  SceneWalker(doc, options, scene).walk();
  /* What this scene didn't use goes (a layer deleted, a drawing changed). */
  if (options.cache) {
    auto &layers = options.cache->impl->layers;
    for (auto it = layers.begin(); it != layers.end();) {
      std::erase_if(it->second, [](const VectorSceneCache::Impl::Entry &e) { return !e.used; });
      it = it->second.empty() ? layers.erase(it) : std::next(it);
    }
    /* A line goes when its call was worked out again without it, or its layer went. */
    const VectorSceneCache::Impl &impl = *options.cache->impl;
    auto &lines = options.cache->impl->lines;
    for (auto it = lines.begin(); it != lines.end();) {
      std::erase_if(it->second, [&](const VectorSceneCache::Impl::Line &line) {
        return !line.used && (impl.worked_out.count(line.owner) || !layers.count(line.owner / 2));
      });
      it = it->second.empty() ? lines.erase(it) : std::next(it);
    }
  }
  return scene;
}

void vector_left_out_add(const Document &doc, VectorLeftOut &out)
{
  const auto walk = [&](auto &&self, const std::vector<Layer> &layers) -> void {
    for (const Layer &layer : layers) {
      if (!layer.shown_in_render() || layer.patch_shape) {
        continue;
      }
      if (layer.is_raster()) {
        out.rasters.insert(layer.id);
      }
      if (layer.is_gradient()) {
        out.gradients.insert(layer.id);
      }
      /* (A line's own blend mode too.) */
      const VectorDrawing *drawing = layer.type == LayerType::Vector ? &layer_drawing(doc, layer) : nullptr;
      if (layer.blend_mode != 0 ||
          (drawing && std::any_of(drawing->shapes.begin(), drawing->shapes.end(), [](const Shape &s) {
             return s.has_outline && s.shown && !s.hidden && s.style.line_width > 0.0f &&
                    s.style.brush.blend != int(BrushBlend::Normal);
           })))
      {
        out.blends.insert(layer.id);
      }
      if (!layer.is_raster() && !layer.is_gradient() && !layer_alpha_cards(doc, layer, true).empty()) {
        out.masked.insert(layer.id);
      }
      if (!layer.is_raster() && !layer.is_gradient() && clip_left_out(doc, layer, false)) {
        out.clipped.insert(layer.id);
      }
      if (const Layer *base = !layer.is_raster() && !layer.is_gradient() && layer.clip_to_below && layer.clip_show ?
                                  layer_clip_base(doc, layer) :
                                  nullptr)
      {
        /* A raster layer that isn't in the file still clips what is, without its Alpha Masks. */
        const auto look = [&](auto &&look_in, const Layer &l) -> void {
          if (l.shown_in_render() && l.is_raster() && !layer_alpha_cards(doc, l, true).empty()) {
            out.masked.insert(l.id);
          }
          for (const Layer &child : l.children) {
            look_in(look_in, child);
          }
        };
        look(look, *base);
      }
      /* (A hidden masking layer has no line to lay: Under is Middle.) */
      const std::vector<uint64_t> under = layer_under_lines(doc, layer, true);
      if (std::any_of(under.begin(), under.end(), [&](uint64_t id) {
            for (const Layer *l = layer_find(doc, id); l; l = layer_parent(const_cast<Document &>(doc), l->id)) {
              if (!l->shown_in_render()) {
                return false;
              }
            }
            return true;
          }))
      {
        out.under.insert(layer.id);
      }
      self(self, layer.children);
    }
  };
  walk(walk, doc.layers);
}

}  // namespace oanim
