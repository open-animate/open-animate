#include "anim/sculpt.hh"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <queue>
#include <tuple>
#include <unordered_map>

#include "anim/deform.hh"
#include "core/profile.hh"
#include "data/document.hh"
#include "data/layer_mirror.hh"
#include "data/vector.hh"

namespace oanim {

static constexpr const char *BRUSH_IDS[SCULPT_BRUSH_COUNT] = {"GRAB", "PUSH", "SMOOTH", "THICKNESS", "PINCH", "TWIST",
                                                                   "SURFACE_SMOOTH"};
static constexpr const char *BRUSH_NAMES[SCULPT_BRUSH_COUNT] = {"Grab", "Push", "Smooth", "Thickness", "Pinch", "Twist",
                                                                     "Surface Smooth"};
static constexpr const char *FALLOFF_IDS[3] = {"SMOOTH", "SPHERE", "CONSTANT"};

const char *sculpt_brush_id(SculptBrush brush)
{
  return BRUSH_IDS[std::clamp(int(brush), 0, SCULPT_BRUSH_COUNT - 1)];
}

const char *sculpt_brush_name(SculptBrush brush)
{
  return BRUSH_NAMES[std::clamp(int(brush), 0, SCULPT_BRUSH_COUNT - 1)];
}

bool SculptDab::mirrors(const Layer &layer) const
{
  return mirror_x < 0 ? layer.mirror_x : mirror_x != 0;
}

bool sculpt_brush_from_id(const std::string &id, SculptBrush *r_brush)
{
  for (int i = 0; i < SCULPT_BRUSH_COUNT; i++) {
    if (id == BRUSH_IDS[i]) {
      *r_brush = SculptBrush(i);
      return true;
    }
  }
  return false;
}

const char *sculpt_falloff_id(SculptFalloff falloff)
{
  return FALLOFF_IDS[std::clamp(int(falloff), 0, 2)];
}

bool sculpt_falloff_from_id(const std::string &id, SculptFalloff *r_falloff)
{
  for (int i = 0; i < 3; i++) {
    if (id == FALLOFF_IDS[i]) {
      *r_falloff = SculptFalloff(i);
      return true;
    }
  }
  return false;
}

float sculpt_falloff(SculptFalloff falloff, float t)
{
  if (t >= 1.0f) {
    return 0.0f;
  }
  t = std::max(t, 0.0f);
  switch (falloff) {
    case SculptFalloff::Smooth:
      /* 1 - smoothstep. */
      return 1.0f - t * t * (3.0f - 2.0f * t);
    case SculptFalloff::Sphere:
      return std::sqrt(1.0f - t * t);
    case SculptFalloff::Constant:
      return 1.0f;
  }
  return 0.0f;
}

namespace {

bool sculptable(const Layer &layer)
{
  return layer.has_drawing() && (!layer.is_reference() || layer.reference.edit_points);
}

float weight_at(const SculptDab &dab, float2 p)
{
  return sculpt_falloff(dab.falloff, distance(p, dab.center) / std::max(dab.radius, 1e-9f));
}

/* The curve's segments: segment s runs from point s to point s + 1 (the last of a closed curve back to
 * the first). */
int segment_count(const SculptStroke::Curve &c)
{
  const int n = int(c.points.size());
  return c.closed ? n : n - 1;
}

/* The samples of segment s, from its first point's sample to its last's (both in). */
std::vector<int> segment_samples(const SculptStroke::Curve &c, int s)
{
  const int n = int(c.points.size());
  const int first = c.anchor[size_t(s)];
  const int last = c.anchor[size_t((s + 1) % n)];
  const int total = int(c.pos.size());
  std::vector<int> out;
  for (int k = first;; k = (k + 1) % total) {
    out.push_back(k);
    if (k == last && out.size() > 1) {
      break;
    }
  }
  return out;
}

float2 normalized(float2 v)
{
  const float len = length(v);
  return len > 1e-12f ? v / len : float2();
}

}  // namespace

/* --- Surface Smooth's target: the line resampled evenly and noise-reduced ------------------------------------- */

/* The Whittaker-Eilers smoother of the third order (Whittaker 1923; Eilers, "A perfect smoother", 2003): the values z
 * nearest `y` (by the weights `w`) whose third differences are smallest, minimizing
 * sum w (z - y)^2 + lambda sum (third difference of z)^2, by solving (W + lambda D'D) z = W y, D the third-difference
 * matrix; a banded system (three either side of the diagonal), so a Cholesky factor in linear time. The third order
 * resists a change of bend, not the bend: an arc or a parabola goes through unchanged, wiggles shorter than its
 * cutoff are taken out. */
static void whittaker3(std::vector<double> &y, const std::vector<double> &w, double lambda)
{
  const int n = int(y.size());
  if (n < 5) {
    return;
  }
  constexpr int band = 3;
  /* u[i][k]: the upper factor's entry (i, i + k); first the matrix itself, its upper band. */
  std::vector<std::array<double, band + 1>> u(static_cast<size_t>(n));
  for (int i = 0; i < n; i++) {
    u[size_t(i)][0] = w[size_t(i)];
  }
  const double d3[4] = {-1.0, 3.0, -3.0, 1.0};
  for (int i = 0; i + 3 < n; i++) {
    for (int r = 0; r < 4; r++) {
      for (int c = r; c < 4; c++) {
        u[size_t(i + r)][size_t(c - r)] += lambda * d3[r] * d3[c];
      }
    }
  }
  const auto at = [&](int row, int col) -> double & { return u[size_t(row)][size_t(col - row)]; };
  for (int j = 0; j < n; j++) {
    double diag = at(j, j);
    for (int k = std::max(0, j - band); k < j; k++) {
      diag -= at(k, j) * at(k, j);
    }
    at(j, j) = std::sqrt(std::max(diag, 1e-300));
    for (int i = j + 1; i <= std::min(n - 1, j + band); i++) {
      double v = at(j, i);
      for (int k = std::max(0, i - band); k < j; k++) {
        v -= at(k, j) * at(k, i);
      }
      at(j, i) = v / at(j, j);
    }
  }
  /* U'U z = W y: forward through U', back through U. */
  std::vector<double> x(static_cast<size_t>(n));
  for (int i = 0; i < n; i++) {
    double v = w[size_t(i)] * y[size_t(i)];
    for (int k = std::max(0, i - band); k < i; k++) {
      v -= at(k, i) * x[size_t(k)];
    }
    x[size_t(i)] = v / at(i, i);
  }
  for (int i = n - 1; i >= 0; i--) {
    double v = x[size_t(i)];
    for (int k = i + 1; k <= std::min(n - 1, i + band); k++) {
      v -= at(i, k) * y[size_t(k)];
    }
    y[size_t(i)] = v / at(i, i);
  }
}

/* Smooths one span of a curve, its anchors `first`..`last` (indices into its points; `last` is `first + n` round a
 * loop), and writes the targets: the span resampled at even steps along its length, those samples smoothed (wiggles
 * shorter than about `length` along the line go), then each anchor put where its own place along the line went and
 * each segment's handles fitted to the smoothed line between its two anchors (their directions the smoothed line's
 * there, so the points stay smooth). An open span's ends stay (a curve's end, or a corner); a loop is smoothed all
 * round. */
static void smooth_span(const SculptStroke::Curve &c, int first, int last, bool loop, float lump,
                        std::vector<float2> &r_pos, std::vector<float2> &r_in, std::vector<float2> &r_out)
{
  const int n = int(c.points.size());
  const auto at = [&](int i) { return ((i % n) + n) % n; };
  const auto anchor = [&](int i) { return c.pos[size_t(c.anchor[size_t(at(i))])]; };
  /* The span as it is, finely: its segments' curves, and how far along it each anchor is. */
  std::vector<float2> fine;
  std::vector<double> fine_at;
  std::vector<double> anchor_at;
  const int per = 24;
  double along = 0.0;
  for (int i = first; i < last; i++) {
    const float2 seg[4] = {anchor(i), anchor(i) + c.handle_out[size_t(at(i))],
                           anchor(i + 1) + c.handle_in[size_t(at(i + 1))], anchor(i + 1)};
    anchor_at.push_back(along);
    for (int k = 0; k < per; k++) {
      const float2 q = bezier_eval(seg, float(k) / float(per));
      if (!fine.empty()) {
        along += double(distance(q, fine.back()));
      }
      fine.push_back(q);
      fine_at.push_back(along);
    }
  }
  along += double(distance(anchor(last), fine.back()));
  fine.push_back(anchor(last));
  fine_at.push_back(along);
  anchor_at.push_back(along);
  const double total = along;
  if (total < 1e-9) {
    return;
  }
  /* Even steps: a dozen to the shortest wiggle that goes (finer where the points are close, within reason). */
  const double spacing = total / double(last - first);
  double step = std::min(double(lump) / 12.0, spacing / 6.0);
  step = std::max({step, double(lump) / 64.0, total / 4000.0});
  const int steps = std::max(8, int(std::ceil(total / step)));
  step = total / double(steps);
  /* The place on the fine line `d` along it. */
  size_t seek = 0;
  const auto fine_point = [&](double d) {
    while (seek + 1 < fine_at.size() && fine_at[seek + 1] < d) {
      seek++;
    }
    while (seek > 0 && fine_at[seek] > d) {
      seek--;
    }
    const size_t b = std::min(seek + 1, fine.size() - 1);
    const double gap = fine_at[b] - fine_at[seek];
    const float u = gap > 1e-12 ? float((d - fine_at[seek]) / gap) : 0.0f;
    return fine[seek] + (fine[b] - fine[seek]) * u;
  };
  /* The samples: for a loop one round (the last would be the first again), else both ends. */
  const int count = loop ? steps : steps + 1;
  std::vector<double> xs, ys;
  for (int k = 0; k < count; k++) {
    const float2 q = fine_point(double(k) * step);
    xs.push_back(q.x);
    ys.push_back(q.y);
  }
  /* The cutoff: the smoother halves a wiggle whose wavelength is 2 pi lambda^(1/6) samples. */
  /* At most a trillion: a span far shorter than the lump (two points nearly on top of each other) is smoothed to its
   * limit long before, and past it the solve runs out of digits (1e17 gave NaN points). */
  const double lambda = std::min(std::pow(double(lump) / (2.0 * double(PI) * step), 6.0), 1e12);
  if (loop) {
    /* Round a loop: smoothed with copies of itself either side (far enough that its open ends don't reach), then
     * the middle round taken. */
    const int pad = std::min(count * 3, int(std::ceil(3.0 * double(lump) / step)) + 8);
    std::vector<double> px, py, pw(size_t(count + 2 * pad), 1.0);
    for (int k = -pad; k < count + pad; k++) {
      const int m = ((k % count) + count) % count;
      px.push_back(xs[size_t(m)]);
      py.push_back(ys[size_t(m)]);
    }
    whittaker3(px, pw, lambda);
    whittaker3(py, pw, lambda);
    for (int k = 0; k < count; k++) {
      xs[size_t(k)] = px[size_t(k + pad)];
      ys[size_t(k)] = py[size_t(k + pad)];
    }
  }
  else {
    /* Its ends stay: weighed far above everything else. */
    std::vector<double> w(size_t(count), 1.0);
    w.front() = w.back() = 1e9 * std::max(1.0, lambda);
    whittaker3(xs, w, lambda);
    whittaker3(ys, w, lambda);
  }
  /* The smoothed line `d` along it (Catmull-Rom through the samples, so it bends smoothly between them) and which
   * way it runs there. */
  const auto sample = [&](int k) {
    if (loop) {
      k = ((k % count) + count) % count;
    }
    else {
      k = std::clamp(k, 0, count - 1);
    }
    return float2{float(xs[size_t(k)]), float(ys[size_t(k)])};
  };
  const auto smooth_at = [&](double d, float2 *r_dir) {
    const double f = std::clamp(d / step, 0.0, double(loop ? count : count - 1));
    int k = int(std::floor(f));
    if (!loop && k >= count - 1) {
      k = count - 2;
    }
    const float t = float(f - double(k));
    const float2 p0 = sample(k - 1), p1 = sample(k), p2 = sample(k + 1), p3 = sample(k + 2);
    const float t2 = t * t, t3 = t2 * t;
    const float2 pos = (p1 * 2.0f + (p2 - p0) * t + (p0 * 2.0f - p1 * 5.0f + p2 * 4.0f - p3) * t2 +
                        (p1 * 3.0f - p0 - p2 * 3.0f + p3) * t3) * 0.5f;
    if (r_dir) {
      const float2 d1 = ((p2 - p0) + (p0 * 2.0f - p1 * 5.0f + p2 * 4.0f - p3) * (2.0f * t) +
                         (p1 * 3.0f - p0 - p2 * 3.0f + p3) * (3.0f * t2)) * 0.5f;
      *r_dir = normalized(d1);
    }
    return pos;
  };
  /* Each anchor where its place along the line went; a span's open ends stay exactly. */
  std::vector<float2> placed(anchor_at.size()), dir(anchor_at.size());
  for (size_t j = 0; j < anchor_at.size(); j++) {
    placed[j] = smooth_at(anchor_at[j], &dir[j]);
  }
  if (!loop) {
    placed.front() = anchor(first);
    placed.back() = anchor(last);
  }
  for (int i = first; i <= last; i++) {
    if (!(loop && i == last)) {
      r_pos[size_t(at(i))] = placed[size_t(i - first)];
    }
  }
  /* Each segment's handles: its directions the smoothed line's at its ends, its lengths fitted to the smoothed line
   * between them (Schneider's fit). */
  for (int i = first; i < last; i++) {
    const size_t j = size_t(i - first);
    std::vector<float2> trace;
    const int pieces = 12;
    for (int k = 0; k <= pieces; k++) {
      trace.push_back(smooth_at(anchor_at[j] + (anchor_at[j + 1] - anchor_at[j]) * double(k) / double(pieces), nullptr));
    }
    trace.front() = placed[j];
    trace.back() = placed[j + 1];
    const float2 d1 = dir[j], d2 = -dir[j + 1];
    float a1 = 0.0f, a2 = 0.0f;
    bezier_fit_handle_lengths(placed[j], placed[j + 1], d1, d2, trace, &a1, &a2);
    r_out[size_t(at(i))] = d1 * a1;
    r_in[size_t(at(i + 1))] = d2 * a2;
  }
}

void sculpt_surface_target(SculptStroke::Curve &c, float lump)
{
  const int n = int(c.points.size());
  c.target_pos.resize(size_t(n));
  c.target_in = c.handle_in;
  c.target_out = c.handle_out;
  for (int i = 0; i < n; i++) {
    c.target_pos[size_t(i)] = c.pos[size_t(c.anchor[size_t(i)])];
  }
  if (n < 2 || lump <= 0.0f) {
    return;
  }
  /* Corners stay corners (Curve::corner: points not set smooth that are peaked or bent): they break the line into
   * spans smoothed apart, each keeping its ends. */
  const auto corner = [&](int i) { return size_t(i) < c.corner.size() && c.corner[size_t(i)]; };
  std::vector<int> breaks;
  for (int i = 0; i < n; i++) {
    if ((!c.closed && (i == 0 || i == n - 1)) || corner(i)) {
      breaks.push_back(i);
    }
  }
  std::sort(breaks.begin(), breaks.end());
  breaks.erase(std::unique(breaks.begin(), breaks.end()), breaks.end());
  if (!c.closed) {
    for (size_t b = 0; b + 1 < breaks.size(); b++) {
      smooth_span(c, breaks[b], breaks[b + 1], false, lump, c.target_pos, c.target_in, c.target_out);
    }
    return;
  }
  if (!breaks.empty()) {
    for (size_t b = 0; b < breaks.size(); b++) {
      const int first = breaks[b];
      const int last = b + 1 < breaks.size() ? breaks[b + 1] : breaks[0] + n;
      smooth_span(c, first, last, false, lump, c.target_pos, c.target_in, c.target_out);
    }
    return;
  }
  if (n >= 3) {
    smooth_span(c, 0, n, true, lump, c.target_pos, c.target_in, c.target_out);
  }
}

SculptStroke sculpt_stroke_begin(const Document &doc, const std::vector<uint64_t> &layers, const SculptDab &dab,
                                 const SculptStroke *fitted, const SculptBox *fit_within)
{
  SculptStroke stroke;
  /* A few samples across the brush, so it works on the line at its own scale. */
  const float spacing = std::max(dab.radius / 6.0f, 1e-6f);
  for (const uint64_t id : layers) {
    const Layer *layer = layer_find(doc, id);
    if (!layer || !sculptable(*layer)) {
      continue;
    }
    const VectorDrawing &drawing = layer->drawing;
    SculptStroke::Layer s;
    s.id = id;
    s.dyntopo = dab.resolution > 0.0f && !dab.selected_edges && sculpt_dyntopo_blocked(doc, id, dab.mirrors(*layer)).empty();
    s.points_before = drawing.points.size();
    const Transform2D to_document = layer_world_transform(doc, id);
    /* Dyntopo: a Resolution step in the layer's own units, as long as it shows (its average scale): what Decimate
     * and Simplify keep the line to. The stroke itself adds points at its own samples' spacing, the brush's. */
    if (s.dyntopo) {
      float2 cx, cy;
      sculpt_dyntopo_cell(doc, id, dab.resolution, &cx, &cy);
      s.spacing = std::max(std::sqrt(std::fabs(cx.x * cy.y - cx.y * cy.x)), 1e-6f);
      s.tolerance = s.spacing * SCULPT_DYNTOPO_TOLERANCE;
      const bool adds = dab.brush == SculptBrush::Grab || dab.brush == SculptBrush::Push ||
                        dab.brush == SculptBrush::Pinch || dab.brush == SculptBrush::Twist ||
                        dab.brush == SculptBrush::Thickness;
      s.resample = adds && !dab.simplify;
    }
    /* Resampled: samples the brush's step apart, each one a point to be (none between points closer than that);
     * simplified: a Resolution step apart. */
    const bool stepped = s.dyntopo && (s.resample || dab.simplify);
    const float step = dab.simplify ? s.spacing : spacing;
    std::vector<Transform2D> skins = layer_point_skins(doc, *layer);
    skins.resize(drawing.points.size());
    s.to_shown.resize(skins.size());
    s.to_document = to_document;
    for (size_t i = 0; i < skins.size(); i++) {
      s.to_shown[i] = to_document * skins[i];
      s.skinned = s.skinned || !(skins[i] == Transform2D());
    }
    s.settle = doc.frame_current != 0 && layer_is_deformed(doc, *layer);
    if (s.settle) {
      for (const MeshPoint &p : drawing.points) {
        s.stored_start.push_back(p.pos);
      }
    }
    /* Its own axis as it shows: where its points are taken (as the head bone carries a face whole). */
    s.mirror_self = dab.mirrors(*layer) && !layer_mirror_partner(const_cast<Document &>(doc), id);
    if (s.mirror_self) {
      const Transform2D shown = s.to_shown.empty() ? to_document : s.to_shown[0];
      s.mirror = shown * Transform2D::scaling({-1.0f, 1.0f}) * shown.inverted();
    }
    SculptDab mirrored = dab;
    mirrored.center = s.mirror.apply(dab.center);
    /* The drawing where its points show (moved by the bones, as the viewport has it: stored handles turn
     * with their point, the others are worked out from where the points went). */
    VectorDrawing posed = drawing;
    for (size_t i = 0; i < posed.points.size(); i++) {
      posed.points[i].pos = skins[i].apply(posed.points[i].pos);
    }
    for (Curve &curve : posed.curves) {
      for (CurvePoint &cp : curve.points) {
        cp.handle_in = skins[size_t(cp.point)].apply_vector(cp.handle_in);
        cp.handle_out = skins[size_t(cp.point)].apply_vector(cp.handle_out);
      }
    }
    const VectorDrawing &edited = posed;
    for (int ci = 0; ci < int(edited.curves.size()) && ci < int(drawing.curves.size()); ci++) {
      const Curve &shown = edited.curves[size_t(ci)];
      const Curve &real = drawing.curves[size_t(ci)];
      SculptStroke::Curve c;
      c.curve = ci;
      c.closed = shown.closed;
      /* Each shown point's place on the real curve. */
      int from = 0;
      for (const CurvePoint &cp : shown.points) {
        int found = -1;
        for (int k = from; k < int(real.points.size()); k++) {
          if (real.points[size_t(k)].point == cp.point) {
            found = k;
            break;
          }
        }
        if (found < 0) {
          break;
        }
        c.points.push_back(found);
        from = found + 1;
      }
      const int n = int(c.points.size());
      if (n < 2 || n != int(shown.points.size())) {
        continue;
      }
      const auto selection = [&](int i) {
        const MeshPoint &p = drawing.points[size_t(shown.points[size_t(i)].point)];
        return !dab.selected_only || p.selected ? 1.0f : 0.0f;
      };
      const int segments = c.closed ? n : n - 1;
      if (dab.selected_edges) {
        for (int seg = 0; seg < segments; seg++) {
          c.edges.push_back(selection(seg) > 0.0f && selection((seg + 1) % n) > 0.0f &&
                            !shown.points[size_t(seg)].edge_deselected);
        }
      }
      c.anchor.resize(size_t(n));
      c.handle_in.resize(size_t(n));
      c.handle_out.resize(size_t(n));
      for (int seg = 0; seg < segments; seg++) {
        const int a = seg, b = (seg + 1) % n;
        const int pa = shown.points[size_t(a)].point, pb = shown.points[size_t(b)].point;
        float2 ctrl[4];
        curve_segment_bezier(edited, shown, seg, ctrl);
        float2 doc_ctrl[4];
        for (int k = 0; k < 4; k++) {
          doc_ctrl[k] = to_document.apply(ctrl[k]);
        }
        c.handle_out[size_t(a)] = doc_ctrl[1] - doc_ctrl[0];
        c.handle_in[size_t(b)] = doc_ctrl[2] - doc_ctrl[3];
        /* The line resampled at even steps along it (as a Grease Pencil stroke's points lie), each sample keeping
         * its place in the segment's own parameter, so the fitting below can give the segment back exactly. A
         * short segment still has a few. */
        const int table = 64;
        float lengths[table + 1];
        lengths[0] = 0.0f;
        float2 last = doc_ctrl[0];
        for (int k = 1; k <= table; k++) {
          const float2 q = bezier_eval(doc_ctrl, float(k) / float(table));
          lengths[k] = lengths[k - 1] + distance(q, last);
          last = q;
        }
        const float seg_length = lengths[table];
        const int count = stepped ? std::clamp(int(std::ceil(seg_length / step - 1e-3f)), 1, 4096) :
                                    std::clamp(int(std::ceil(seg_length / spacing)), 4, 256);
        c.anchor[size_t(a)] = int(c.pos.size());
        const float wa = drawing.points[size_t(pa)].radius, wb = drawing.points[size_t(pb)].radius;
        const float sa = selection(a), sb = selection(b);
        int at_table = 0;
        for (int k = 0; k < count; k++) {
          /* The parameter as far along as k / count of the segment's length. */
          const float want = seg_length * float(k) / float(count);
          while (at_table < table && lengths[at_table + 1] < want) {
            at_table++;
          }
          const float span = lengths[std::min(at_table + 1, table)] - lengths[at_table];
          const float t = seg_length > 1e-12f ?
                              (float(at_table) + (span > 1e-12f ? (want - lengths[at_table]) / span : 0.0f)) /
                                  float(table) :
                              float(k) / float(count);
          c.pos.push_back(bezier_eval(doc_ctrl, t));
          c.param.push_back(t);
          c.width.push_back(wa + (wb - wa) * t);
          if (c.edges.empty() || dab.brush == SculptBrush::Thickness) {
            c.select.push_back(sa + (sb - sa) * t);
          }
          else {
            /* The points stay: only the line between them gives, most in its middle, as much as a move of its handles
             * alone can follow exactly. */
            c.select.push_back(c.edges[size_t(seg)] ? 4.0f * t * (1.0f - t) : 0.0f);
          }
        }
        if (!c.closed && seg == segments - 1) {
          c.anchor[size_t(b)] = int(c.pos.size());
          c.pos.push_back(doc_ctrl[3]);
          c.param.push_back(0.0f);
          c.width.push_back(wb);
          c.select.push_back(c.edges.empty() || dab.brush == SculptBrush::Thickness ? sb : 0.0f);
        }
      }
      c.in_line.resize(size_t(n));
      for (int i = 0; i < n; i++) {
        const float2 hi = normalized(c.handle_in[size_t(i)]), ho = normalized(c.handle_out[size_t(i)]);
        c.in_line[size_t(i)] = length(hi) > 0.0f && length(ho) > 0.0f && dot(hi, ho) < -0.99999f;
      }
      /* Corners, which Surface Smooth keeps: a point not set smooth (aligned) that is peaked (no curvature)
       * or whose handles bend more than 25 degrees. A smooth point is never one, whatever its handles: one with a
       * handle of no length (just extruded, say) or a sharp kink is a lump to smooth, as the artist marked it. */
      c.corner.resize(size_t(n));
      for (int i = 0; i < n; i++) {
        const CurvePoint &sp = shown.points[size_t(i)];
        const float2 hi = normalized(c.handle_in[size_t(i)]), ho = normalized(c.handle_out[size_t(i)]);
        const bool bent = length(hi) > 0.0f && length(ho) > 0.0f && dot(-hi, ho) < std::cos(25.0f * PI / 180.0f);
        c.corner[size_t(i)] = !sp.aligned && (sp.curvature <= 0.0f || bent);
      }
      c.width_start = c.width;
      if (s.dyntopo) {
        c.touched.assign(size_t(n), false);
      }
      if (dab.brush == SculptBrush::SurfaceSmooth) {
        /* The fit `fitted` has for this curve when the curve is just as it was then (its points and handles
         * where they were: not changed since), else fitted now; so after a stroke only the curves it changed are
         * fitted again. */
        const SculptStroke::Curve *same = nullptr;
        const auto unchanged = [&](const SculptStroke::Curve &fc) {
          if (fc.curve != c.curve || fc.points != c.points || fc.target_pos.size() != c.points.size() ||
              fc.handle_in != c.handle_in || fc.handle_out != c.handle_out)
          {
            return false;
          }
          for (size_t i = 0; i < c.points.size(); i++) {
            if (!(fc.pos[size_t(fc.anchor[i])] == c.pos[size_t(c.anchor[i])])) {
              return false;
            }
          }
          return true;
        };
        if (fitted) {
          for (const SculptStroke::Layer &fl : fitted->layers) {
            if (fl.id != id) {
              continue;
            }
            for (const SculptStroke::Curve &fc : fl.curves) {
              if (unchanged(fc)) {
                same = &fc;
                break;
              }
            }
          }
        }
        /* Off the view (with `fit_within`): left for later. */
        bool off_view = false;
        if (!same && fit_within && !c.pos.empty()) {
          float2 lo = c.pos[0], hi = c.pos[0];
          for (const float2 &p : c.pos) {
            lo = float2{std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = float2{std::max(hi.x, p.x), std::max(hi.y, p.y)};
          }
          off_view = hi.x < fit_within->lo.x || lo.x > fit_within->hi.x || hi.y < fit_within->lo.y ||
                     lo.y > fit_within->hi.y;
        }
        if (same) {
          c.target_pos = same->target_pos;
          c.target_in = same->target_in;
          c.target_out = same->target_out;
        }
        else if (!off_view) {
          sculpt_surface_target(c, sculpt_surface_tolerance(dab));
        }
      }
      if (dab.brush == SculptBrush::Grab) {
        c.grab.resize(c.pos.size());
        for (size_t k = 0; k < c.pos.size(); k++) {
          c.grab[k] = weight_at(dab, c.pos[k]) * c.select[k];
        }
        if (s.mirror_self) {
          c.grab_mirror.resize(c.pos.size());
          for (size_t k = 0; k < c.pos.size(); k++) {
            c.grab_mirror[k] = weight_at(mirrored, c.pos[k]) * c.select[k];
          }
        }
      }
      s.curves.push_back(std::move(c));
    }
    if (!s.curves.empty()) {
      stroke.layers.push_back(std::move(s));
    }
  }
  return stroke;
}

/* X mirror within a layer: each point the dab changed and its image across the layer's axis, found where
 * the points rested before the dab (on the setup frame the dab moves the rest itself), whatever is
 * selected (sculpting doesn't go by the selection). A point the dab changed on both sides keeps its own. */
static std::vector<MirrorPair> sculpt_mirror_pairs(const std::vector<float2> &rest, const std::vector<int> &changed,
                                                   const std::vector<bool> &point_changed, float brush_side)
{
  std::vector<MirrorPair> pairs;
  for (const int a : changed) {
    const float2 here = rest[size_t(a)];
    const float eps = 1e-4f + 1e-4f * (std::fabs(here.x) + std::fabs(here.y));
    const float2 target{-here.x, here.y};
    if (distance(target, here) <= eps) {
      continue; /* On the axis: its own image. */
    }
    for (int b = 0; b < int(rest.size()); b++) {
      if (b == a || distance(rest[size_t(b)], target) > eps) {
        continue;
      }
      /* Brushed on one side only: that side leads. Both (the mirrored dab did the other): the side the
       * brush itself is on leads, once for the pair, so the two stay exact mirror images. */
      if (!point_changed[size_t(b)]) {
        pairs.push_back({a, b, true, false});
      }
      else if ((here.x >= 0.0f) == (brush_side >= 0.0f)) {
        pairs.push_back({a, b, true, false});
      }
      break;
    }
  }
  return pairs;
}

/* A 1D Gaussian blur (smooth ends and keep shape off): a binomial kernel, the discrete Gaussian, as `iterations`
 * rounds of averaging neighbours would give, each value then going `influence` of the way to its blurred one. An open
 * line's ends stay.
 * Ported from Blender's `source/blender/geometry/intern/smooth_curves.cc` (GPL-2.0-or-later), its gaussian_blur_1D. */
static void gaussian_blur_1d(std::vector<float2> &values, const std::vector<float> &influence, int iterations,
                             bool cyclic)
{
  const std::vector<float2> src = values;
  const long total = long(src.size());
  if (total < 2) {
    return;
  }
  const long last = total - 1;
  const auto fixed = [&](long index) { return !cyclic && (index == 0 || index == last); };
  const int n_half = (iterations * iterations) / 4 + 2 * iterations + 12;
  double w = 1.0;
  std::vector<double> total_weight(size_t(total), 0.0);
  std::vector<float2> dst(static_cast<size_t>(total));
  for (int step = 0; step < iterations; step++) {
    const long offset = iterations - step;
    for (long index = 0; index < total; index++) {
      if (fixed(index)) {
        continue;
      }
      double w_before = w, w_after = w;
      long before = index - offset, after = index + offset;
      if (cyclic) {
        before = (before % total + total) % total;
        after = after % total;
      }
      else {
        if (before < 0) {
          w_before *= double(-before) / double(index);
        }
        before = std::max(before, 0L);
        if (after > last) {
          w_after *= double(after - last) / double(last - index);
        }
        after = std::min(after, last);
      }
      const float2 cval = src[size_t(index)];
      dst[size_t(index)] += (src[size_t(before)] - cval) * float(w_before);
      dst[size_t(index)] += (src[size_t(after)] - cval) * float(w_after);
      total_weight[size_t(index)] += w_before + w_after;
    }
    w *= double(n_half + offset) / double(n_half + 1 - offset);
  }
  for (long index = 0; index < total; index++) {
    if (fixed(index)) {
      continue;
    }
    total_weight[size_t(index)] += w;
    values[size_t(index)] = src[size_t(index)] +
                            dst[size_t(index)] * float(double(influence[size_t(index)]) / total_weight[size_t(index)]);
  }
}

/* --- Dyntopo ------------------------------------------------------------------------------------------------- */

namespace {

/* Segment s as it shows (document space), from the stroke's points and handles. */
void stroke_segment(const SculptStroke::Curve &c, int s, float2 r_ctrl[4])
{
  const int n = int(c.points.size());
  const int a = s, b = (s + 1) % n;
  r_ctrl[0] = c.pos[size_t(c.anchor[size_t(a)])];
  r_ctrl[3] = c.pos[size_t(c.anchor[size_t(b)])];
  r_ctrl[1] = r_ctrl[0] + c.handle_out[size_t(a)];
  r_ctrl[2] = r_ctrl[3] + c.handle_in[size_t(b)];
}

/* Point i of the stroke's curve into the drawing: where its sample is and its handles, back where it is stored. */
void stroke_write_point(VectorDrawing &drawing, const SculptStroke::Layer &sl, const SculptStroke::Curve &c, int i)
{
  CurvePoint &cp = drawing.curves[size_t(c.curve)].points[size_t(c.points[size_t(i)])];
  const Transform2D back = sl.to_shown[size_t(cp.point)].inverted();
  cp.handle_in = back.apply_vector(c.handle_in[size_t(i)]);
  cp.handle_out = back.apply_vector(c.handle_out[size_t(i)]);
  cp.handles_set = true;
  drawing.points[size_t(cp.point)].pos = back.apply(c.pos[size_t(c.anchor[size_t(i)])]);
}

/* The Bezier's derivative at t (its direction and speed there). */
float2 bezier_derivative(const float2 ctrl[4], float t)
{
  const float u = 1.0f - t;
  return ((ctrl[1] - ctrl[0]) * (u * u) + (ctrl[2] - ctrl[1]) * (2.0f * u * t) + (ctrl[3] - ctrl[2]) * (t * t)) * 3.0f;
}

/* Plane vectors as complex numbers: a chord's turn and stretch, put onto a handle. */
float2 complex_mul(float2 a, float2 b)
{
  return {a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x};
}

/* a / b: how b turned and stretched to become a; none where either has no length. */
float2 complex_div(float2 a, float2 b)
{
  const float d = dot(b, b);
  if (d < 1e-24f || dot(a, a) < 1e-24f) {
    return {1.0f, 0.0f};
  }
  return float2{a.x * b.x + a.y * b.y, a.y * b.x - a.x * b.y} / d;
}

/* Segment s has a point at each of its samples (none between its two points). */
bool segment_resampled(const SculptStroke::Curve &c, int s)
{
  const int n = int(c.points.size());
  return c.anchor[size_t((s + 1) % n)] == (c.anchor[size_t(s)] + 1) % int(c.pos.size());
}

/* How many steps along the samples segment s runs, from its first point's sample to its last's (all round, for a loop
 * of one point). */
int segment_steps(const SculptStroke::Curve &c, int s)
{
  const int n = int(c.points.size());
  const int total = int(c.pos.size());
  const int steps = ((c.anchor[size_t((s + 1) % n)] - c.anchor[size_t(s)]) % total + total) % total;
  return steps == 0 ? total : steps;
}

/* Subdivide, first: every segment the dab is about to move (or thicken), and with `beside` the segments either side of
 * one, gets a point at each of its samples, the Bezier split there exactly so the line doesn't move. The samples stay as they are; they are now
 * the points. Each new point is weighted between its neighbours and shows by those weights (its bones' move worked out
 * from them), so it is stored where its own skin puts it on the line. The curve's segments are split in one pass, however
 * many points go in. Returns how many went in. */
int dyntopo_resample(const Document &doc, VectorDrawing &drawing, SculptStroke::Layer &sl, SculptStroke::Curve &c,
                     const std::vector<bool> &moved, std::vector<bool> &point_changed, bool beside = true)
{
  OANIM_PROFILE("sculpt_resample");
  const int segments = segment_count(c);
  const int n = int(c.points.size());
  const int total = int(c.pos.size());
  std::vector<bool> moving(size_t(segments), false);
  for (int s = 0; s < segments; s++) {
    const int first = c.anchor[size_t(s)], steps = segment_steps(c, s);
    for (int j = 0; j <= steps && !moving[size_t(s)]; j++) {
      moving[size_t(s)] = moved[size_t((first + j) % total)];
    }
  }
  /* Either side too: a smooth point's handles turn together, so the segment past it changes as well. */
  std::vector<bool> wanted(size_t(segments), false);
  for (int s = 0; s < segments; s++) {
    if (!moving[size_t(s)]) {
      continue;
    }
    for (int o = beside ? -1 : 0; o <= (beside ? 1 : 0); o++) {
      const int t = s + o;
      if (c.closed) {
        wanted[size_t((t + segments) % segments)] = true;
      }
      else if (t >= 0 && t < segments) {
        wanted[size_t(t)] = true;
      }
    }
  }
  /* Each segment to split: its samples' parameters, and its pieces' handles as they show (the piece from t0 to t1 of a
   * Bezier has handles a third of (t1 - t0) along the derivative at either end). */
  struct Split {
    int s = 0;
    std::vector<float> t;
    std::vector<float2> h_in, h_out;
  };
  std::vector<Split> splits;
  std::vector<SegmentSplits> cuts;
  for (int s = 0; s < segments; s++) {
    const int steps = segment_steps(c, s);
    if (!wanted[size_t(s)] || steps < 2) {
      continue;
    }
    Split sp;
    sp.s = s;
    const int first = c.anchor[size_t(s)];
    sp.t.resize(size_t(steps) + 1);
    for (int j = 0; j <= steps; j++) {
      sp.t[size_t(j)] = c.param[size_t((first + j) % total)];
    }
    sp.t.front() = 0.0f;
    sp.t.back() = 1.0f;
    float2 ctrl[4];
    stroke_segment(c, s, ctrl);
    sp.h_in.resize(sp.t.size());
    sp.h_out.resize(sp.t.size());
    for (size_t j = 0; j < sp.t.size(); j++) {
      const float2 d = bezier_derivative(ctrl, sp.t[j]);
      if (j > 0) {
        sp.h_in[j] = d * (-(sp.t[j] - sp.t[j - 1]) / 3.0f);
      }
      if (j + 1 < sp.t.size()) {
        sp.h_out[j] = d * ((sp.t[j + 1] - sp.t[j]) / 3.0f);
      }
    }
    cuts.push_back({c.points[size_t(s)], std::vector<float>(sp.t.begin() + 1, sp.t.end() - 1)});
    splits.push_back(std::move(sp));
  }
  if (splits.empty()) {
    return 0;
  }
  /* Each of the stroke's points' drawing point, before the split. */
  std::vector<int> point_of(static_cast<size_t>(n));
  {
    const Curve &real = drawing.curves[size_t(c.curve)];
    for (int i = 0; i < n; i++) {
      point_of[size_t(i)] = real.points[size_t(c.points[size_t(i)])].point;
    }
  }
  const std::vector<int> made = drawing_split_segments(drawing, c.curve, cuts);
  sl.to_shown.resize(drawing.points.size());
  point_changed.resize(drawing.points.size(), false);
  if (sl.settle) {
    sl.stored_start.resize(drawing.points.size());
  }
  /* The stroke's curve gets them after each split segment's first point (its points are the curve's own, in order),
   * and each new point its weights, selection and skin. */
  std::vector<int> anchor, new_of_old(static_cast<size_t>(n));
  std::vector<float2> h_in, h_out;
  std::vector<bool> in_line, corner, touched, write;
  std::vector<std::pair<int, float2>> ends_in;
  size_t next_split = 0, next_made = 0;
  for (int i = 0; i < n; i++) {
    new_of_old[size_t(i)] = int(anchor.size());
    anchor.push_back(c.anchor[size_t(i)]);
    h_in.push_back(c.handle_in[size_t(i)]);
    h_out.push_back(c.handle_out[size_t(i)]);
    in_line.push_back(c.in_line[size_t(i)]);
    corner.push_back(c.corner[size_t(i)]);
    touched.push_back(c.touched[size_t(i)]);
    write.push_back(false);
    if (next_split >= splits.size() || splits[next_split].s != i) {
      continue;
    }
    const Split &sp = splits[next_split++];
    const int b = (i + 1) % n;
    const int pa = point_of[size_t(i)], pb = point_of[size_t(b)];
    h_out.back() = sp.h_out.front();
    write.back() = true;
    ends_in.push_back({b, sp.h_in.back()});
    const size_t count = sp.t.size();
    const int first = c.anchor[size_t(i)];
    for (size_t j = 1; j + 1 < count; j++) {
      const int point = made[next_made++];
      anchor.push_back((first + int(j)) % total);
      h_in.push_back(sp.h_in[j]);
      h_out.push_back(sp.h_out[j]);
      in_line.push_back(true);
      corner.push_back(false);
      touched.push_back(true);
      write.push_back(true);
      MeshPoint &p = drawing.points[size_t(point)];
      const float u = float(j) / float(count - 1);
      /* Its bones' weights between its neighbours' (as any point added between two). */
      std::vector<BoneWeight> weights;
      const auto add = [&](const std::vector<BoneWeight> &from, float share) {
        for (const BoneWeight &w : from) {
          auto it = std::find_if(weights.begin(), weights.end(), [&](const BoneWeight &x) { return x.bone == w.bone; });
          if (it == weights.end()) {
            weights.push_back({w.bone, 0.0f});
            it = weights.end() - 1;
          }
          it->weight += w.weight * share;
        }
      };
      add(drawing.points[size_t(pa)].weights, 1.0f - u);
      add(drawing.points[size_t(pb)].weights, u);
      p.weights = std::move(weights);
      p.selected = drawing.points[size_t(pa)].selected && drawing.points[size_t(pb)].selected;
      /* Its skin between its neighbours' (the same as theirs where only the layer's place moves them; where bones do,
       * worked out below from its own weights; where a deform bends it, settled on after the dab). */
      const Transform2D &ta = sl.to_shown[size_t(pa)], &tb = sl.to_shown[size_t(pb)];
      const auto mix = [&](float x, float y) { return x + (y - x) * u; };
      sl.to_shown[size_t(point)] = {mix(ta.a, tb.a), mix(ta.b, tb.b),   mix(ta.c, tb.c),
                                    mix(ta.d, tb.d), mix(ta.tx, tb.tx), mix(ta.ty, tb.ty)};
      if (sl.settle) {
        sl.stored_start[size_t(point)] = sl.stored_start[size_t(pa)] +
                                         (sl.stored_start[size_t(pb)] - sl.stored_start[size_t(pa)]) * u;
      }
    }
  }
  for (const auto &[b, h] : ends_in) {
    h_in[size_t(new_of_old[size_t(b)])] = h;
    write[size_t(new_of_old[size_t(b)])] = true;
  }
  /* Moved by bones: a new point shows by its own (blended) weights, not by either neighbour's skin, so it is stored where
   * its own skin puts it on the line; stored by a neighbour's skin, the line would move once posed. */
  if (sl.skinned && !sl.settle) {
    if (const Layer *layer = layer_find(doc, sl.id)) {
      const std::vector<Transform2D> skins = layer_point_skins_bones_some(doc, *layer, made);
      for (size_t k = 0; k < made.size(); k++) {
        sl.to_shown[size_t(made[k])] = sl.to_document * skins[k];
      }
    }
  }
  c.anchor = std::move(anchor);
  c.handle_in = std::move(h_in);
  c.handle_out = std::move(h_out);
  c.in_line = std::move(in_line);
  c.corner = std::move(corner);
  c.touched = std::move(touched);
  c.points.resize(c.anchor.size());
  for (size_t i = 0; i < c.points.size(); i++) {
    c.points[i] = int(i);
  }
  const Curve &real = drawing.curves[size_t(c.curve)];
  for (int i = 0; i < int(c.points.size()); i++) {
    if (write[size_t(i)]) {
      stroke_write_point(drawing, sl, c, i);
      point_changed[size_t(real.points[size_t(i)].point)] = true;
    }
  }
  return int(made.size());
}

/* Then the dab on the resampled line: every point goes where its sample went, and its handles turn and stretch as the
 * chords to the points either side did (a smooth point's two by the same turn, so they stay in line). Nothing is
 * fitted, so nothing jumps. A point Selected Only holds keeps its handles. */
void dyntopo_follow(VectorDrawing &drawing, SculptStroke::Layer &sl, SculptStroke::Curve &c,
                    const std::vector<float2> &moved_to, const std::vector<bool> &moved, const SculptDab &dab,
                    std::vector<bool> &point_changed)
{
  OANIM_PROFILE("sculpt_follow");
  const Curve &real = drawing.curves[size_t(c.curve)];
  const int n = int(c.points.size());
  const std::vector<float2> was = c.pos;
  c.pos = moved_to;
  const auto sample = [&](int i) { return size_t(c.anchor[size_t(i)]); };
  for (int i = 0; i < n; i++) {
    const int prev = (c.closed || i > 0) ? (i - 1 + n) % n : -1;
    const int next = (c.closed || i < n - 1) ? (i + 1) % n : -1;
    const bool affected = moved[sample(i)] || (prev >= 0 && moved[sample(prev)]) ||
                          (next >= 0 && moved[sample(next)]);
    const int point = real.points[size_t(c.points[size_t(i)])].point;
    const MeshPoint &p = drawing.points[size_t(point)];
    if (!affected || (dab.selected_only && !p.selected && size_t(point) < sl.points_before)) {
      continue;
    }
    /* How the chord to a neighbour turned and stretched (not at all across a segment not resampled). */
    const auto turn = [&](int j, int s) {
      if (j < 0 || !segment_resampled(c, s)) {
        return float2{1.0f, 0.0f};
      }
      return complex_div(c.pos[sample(j)] - c.pos[sample(i)], was[sample(j)] - was[sample(i)]);
    };
    const float2 r_in = turn(prev, prev), r_out = turn(next, i);
    float2 &in = c.handle_in[size_t(i)], &out = c.handle_out[size_t(i)];
    const float2 along = normalized(normalized(r_in) + normalized(r_out));
    if (c.in_line[size_t(i)] && prev >= 0 && next >= 0 && length(along) > 0.0f) {
      in = complex_mul(along * length(r_in), in);
      out = complex_mul(along * length(r_out), out);
    }
    else {
      in = complex_mul(r_in, in);
      out = complex_mul(r_out, out);
    }
    stroke_write_point(drawing, sl, c, i);
    point_changed[size_t(point)] = true;
    c.touched[size_t(i)] = true;
  }
}

/* Thickness between two points: how much each end's width must change for the line between them to be as thick as the
 * brush asks. A width is kept only at points and runs evenly from one to the next, so a brush in the middle of a long
 * stretch widens the whole of it. `ask` holds the change asked at even steps along the segment, its ends' own first and
 * last; `r_a` and `r_b` come back as the changes the ends take. They are the least ones (together, by their squares)
 * the line reaches every asked width with, so they follow the brush smoothly as it goes along the segment. Where an end
 * is itself asked for about as much as anywhere between, its own change is enough and the other end is left alone. */
void thickness_ends(const std::vector<float> &ask, float *r_a, float *r_b)
{
  const int steps = int(ask.size()) - 1;
  *r_a = ask.front();
  *r_b = ask.back();
  float most = 0.0f;
  for (const float v : ask) {
    if (std::fabs(v) > std::fabs(most)) {
      most = v;
    }
  }
  if (steps < 2 || most == 0.0f) {
    return;
  }
  const double sign = most < 0.0f ? -1.0 : 1.0, peak = std::fabs(double(most));
  const double ea = std::max(sign * double(ask.front()), 0.0), eb = std::max(sign * double(ask.back()), 0.0);
  const double share = std::min((peak - std::max(ea, eb)) / (0.25 * peak), 1.0);
  if (share <= 0.0 || share * peak <= std::min(ea, eb)) {
    return;
  }
  /* The other end's change, given end a's: what every place between still lacks. */
  const auto b_for = [&](double a) {
    double b = 0.0;
    for (int j = 1; j <= steps; j++) {
      const double t = double(j) / double(steps);
      b = std::max(b, (share * sign * double(ask[size_t(j)]) - (1.0 - t) * a) / t);
    }
    return b;
  };
  /* Convex in a (the largest of straight lines, squared), so the least is closed in on from both sides. */
  double lo = share * ea, hi = std::sqrt(2.0) * peak;
  for (int i = 0; i < 48; i++) {
    const double p = lo + (hi - lo) / 3.0, q = hi - (hi - lo) / 3.0;
    const double bp = b_for(p), bq = b_for(q);
    if (p * p + bp * bp < q * q + bq * bq) {
      hi = q;
    }
    else {
      lo = p;
    }
  }
  const double a = 0.5 * (lo + hi), b = b_for(a);
  if (a > ea) {
    *r_a = float(sign * a);
  }
  if (b > eb) {
    *r_b = float(sign * b);
  }
}

/* A stroke's curve as it shows, once: each segment's samples, and a resampled one's curve between its two points; where
 * each point starts on it, and how far along it each place is. */
struct ShownLine {
  std::vector<float2> line;
  std::vector<int> start;
  std::vector<double> along;
  double whole = 0.0;
  bool closed = false;
  /* How far along the line from point a to point b (round a loop). */
  double between(int a, int b) const
  {
    double d = along[size_t(start[size_t(b)])] - along[size_t(start[size_t(a)])];
    if (d <= 0.0 && closed) {
      d += whole;
    }
    return d;
  }
};
ShownLine shown_line(const SculptStroke::Curve &c)
{
  ShownLine out;
  const int n = int(c.points.size());
  const int total = int(c.pos.size());
  const int segments = segment_count(c);
  out.closed = c.closed;
  out.start.assign(size_t(n), 0);
  for (int s = 0; s < segments; s++) {
    out.start[size_t(s)] = int(out.line.size());
    const int first = c.anchor[size_t(s)], steps = segment_steps(c, s);
    for (int j = 0; j < steps; j++) {
      out.line.push_back(c.pos[size_t((first + j) % total)]);
    }
    if (steps == 1) {
      float2 ctrl[4];
      stroke_segment(c, s, ctrl);
      for (int q = 1; q < 4; q++) {
        out.line.push_back(bezier_eval(ctrl, float(q) / 4.0f));
      }
    }
  }
  if (!c.closed) {
    out.start[size_t(n - 1)] = int(out.line.size());
    out.line.push_back(c.pos[size_t(c.anchor[size_t(n - 1)])]);
  }
  out.along.assign(out.line.size(), 0.0);
  for (size_t k = 1; k < out.line.size(); k++) {
    out.along[k] = out.along[k - 1] + double(distance(out.line[k], out.line[k - 1]));
  }
  out.whole = out.along.back() + (c.closed ? double(distance(out.line.back(), out.line.front())) : 0.0);
  return out;
}

/* Decimate Curve's stretches: each run of points along a curve that may go with the segments either side of it, from one
 * that stays (or an open curve's end) to the next. Those two never go, so a stretch is as long however many of its own
 * points do, and decimating it again to the same density finds nothing over. */
struct DecimateStretch {
  int segments = 0;
  double length = 0.0;
  /* How many points it has over `density` segments a unit. Only once past half a point by a margin: the line left is a
   * hair longer or shorter than it was, which must not round the other way next time. */
  int over(float density) const
  {
    const double most = double(density) * length;
    return double(segments) - most > 0.6 ? segments - std::max(int(std::lround(most)), 1) : 0;
  }
};
/* `in`: which of the curve's points shown may be in one; `r_stretch`: which each of them is in, or -1. */
std::vector<DecimateStretch> decimate_stretches(const SculptStroke::Curve &c, const ShownLine &shown,
                                                const std::vector<bool> &in, std::vector<int> *r_stretch)
{
  std::vector<DecimateStretch> out;
  const int n = int(c.points.size());
  r_stretch->assign(size_t(n), -1);
  const auto picked = [&](int i) { return bool(in[size_t(i)]); };
  int first = 0;
  if (c.closed) {
    while (first < n && picked(first)) {
      first++;
    }
    if (first == n) {
      r_stretch->assign(size_t(n), 0);
      out.push_back({n, shown.whole});
      return out;
    }
  }
  /* (Round a loop from a point that stays.) */
  for (int k = 0; k < n; k++) {
    if (!picked((first + k) % n)) {
      continue;
    }
    int last = k;
    while (last + 1 < n && picked((first + last + 1) % n)) {
      last++;
    }
    for (int j = k; j <= last; j++) {
      (*r_stretch)[size_t((first + j) % n)] = int(out.size());
    }
    const int a = c.closed ? k - 1 : std::max(k - 1, 0);
    const int b = c.closed ? last + 1 : std::min(last + 1, n - 1);
    out.push_back({b - a, a == b ? 0.0 : shown.between((first + a) % n, (first + b) % n)});
    k = last;
  }
  return out;
}

/* A span Collapse leaves as one segment: from kept point `from` to kept point `to` (the drawing's points, by id) over
 * the ones that go, and its handles as fitted, stored (offsets in the layer's own space). */
struct CollapseSpan {
  uint64_t from = 0, to = 0;
  float2 out, in;
};
struct Collapsed {
  std::vector<int> gone;
  std::vector<CollapseSpan> spans;
};

/* How many times the drawing's curves go through each of its points. */
std::vector<int> point_uses(const VectorDrawing &drawing)
{
  std::vector<int> uses(drawing.points.size(), 0);
  for (const Curve &curve : drawing.curves) {
    for (const CurvePoint &cp : curve.points) {
      uses[size_t(cp.point)]++;
    }
  }
  return uses;
}

/* Why Collapse never takes out point `i` of a stroke's curve, whatever the line does there (Free: it may). */
enum class Held { Free, End, Corner, Joined, Grouped };
Held collapse_held(const VectorDrawing &drawing, const SculptStroke::Layer &sl, const SculptStroke::Curve &c, int i,
                   const std::vector<int> &uses)
{
  if (!c.closed && (i == 0 || i == int(c.points.size()) - 1)) {
    return Held::End;
  }
  const int point = drawing.curves[size_t(c.curve)].points[size_t(c.points[size_t(i)])].point;
  const float2 hi = normalized(c.handle_in[size_t(i)]), ho = normalized(c.handle_out[size_t(i)]);
  if (uses[size_t(point)] > 1) {
    return Held::Joined;
  }
  if (c.corner[size_t(i)] || !(length(hi) > 0.0f && length(ho) > 0.0f && dot(hi, ho) < -0.995f)) {
    return Held::Corner;
  }
  if (size_t(point) < sl.points_before) {
    for (const PointGroup &g : drawing.groups) {
      if (g.weights.count(drawing.points[size_t(point)].id) > 0) {
        return Held::Grouped;
      }
    }
  }
  return Held::Free;
}

/* How much each bone moves each of a curve's points shown, their shares as the bones' blend takes them (summing to 1):
 * one row for each bone whose share isn't the same all along. A point no bone moves has a share of its own for that, and
 * so has one not weighted yet. */
std::vector<std::vector<float>> curve_bone_shares(const VectorDrawing &drawing, const SculptStroke::Curve &c)
{
  const Curve &real = drawing.curves[size_t(c.curve)];
  const size_t n = c.points.size();
  constexpr uint64_t still = ~uint64_t(0), unset = still - 1;
  std::map<uint64_t, std::vector<float>> shares;
  for (size_t i = 0; i < n; i++) {
    const MeshPoint &p = drawing.points[size_t(real.points[size_t(c.points[i])].point)];
    float total = 0.0f;
    for (const BoneWeight &w : p.weights) {
      total += std::max(w.weight, 0.0f);
    }
    const auto add = [&](uint64_t bone, float share) {
      std::vector<float> &row = shares[bone];
      row.resize(n, 0.0f);
      row[i] += share;
    };
    if (!(total > 0.0f)) {
      add(p.weights.empty() ? unset : still, 1.0f);
      continue;
    }
    for (const BoneWeight &w : p.weights) {
      if (w.weight > 0.0f) {
        add(w.bone, w.weight / total);
      }
    }
  }
  std::vector<std::vector<float>> out;
  for (auto &[bone, row] : shares) {
    const auto [lo, hi] = std::minmax_element(row.begin(), row.end());
    if (*hi - *lo > 1e-5f) {
      out.push_back(std::move(row));
    }
  }
  return out;
}

/* Collapse on one of the stroke's curves: the points it touched that the line keeps its shape without, to within the
 * Detail Size (the samples the stroke sculpted), its width too, cheapest first; each span left from a kept point to the
 * next is one segment, its handles keeping their directions and taking the lengths fitted here, where the line shows (a
 * fit where it is stored would differ on a layer squashed or turned, and stray). Never an end, a corner, a point another
 * curve shares, or one in a point group. How much each bone moves it is part of its shape as its width is, so a point the
 * line bends at stays, and one its neighbours' weights already give may go.
 *
 * Each try costs as much as the span it fits, so trying the points in order along the line (as ties of a straight line
 * would) costs the square of its length: points about as cheap are tried in a scrambled order instead, so spans grow
 * from many places at once and each point is in a few tries' spans, not thousands. */
Collapsed dyntopo_collapse(const VectorDrawing &drawing, const SculptStroke::Layer &sl, const SculptStroke::Curve &c,
                           const SculptDab &dab, const std::vector<int> &uses)
{
  OANIM_PROFILE("sculpt_collapse");
  Collapsed out;
  const float tolerance = sl.tolerance;
  const Curve &real = drawing.curves[size_t(c.curve)];
  const int n = int(c.points.size());
  const int segments = segment_count(c);
  const auto point_of = [&](int i) { return real.points[size_t(c.points[size_t(i)])].point; };
  std::vector<int> candidates;
  for (int i = 0; i < n; i++) {
    const CurvePoint &cp = real.points[size_t(c.points[size_t(i)])];
    const bool own = size_t(cp.point) < sl.points_before;
    const bool picked = drawing.points[size_t(cp.point)].selected ||
                        (dab.density >= 0.0f && curve_point_selected(drawing, cp));
    if (c.touched[size_t(i)] && (!own || !dab.selected_only || picked) &&
        collapse_held(drawing, sl, c, i, uses) == Held::Free)
    {
      candidates.push_back(i);
    }
  }
  if (candidates.empty() || segments < 1) {
    return out;
  }
  const ShownLine shown = shown_line(c);
  const std::vector<float2> &line = shown.line;
  const std::vector<int> &start = shown.start;
  const int places = int(line.size());
  const double loop_length = shown.whole;
  const auto between = [&](int a, int b) { return shown.between(a, b); };
  std::vector<float> width(static_cast<size_t>(n)), opacity(static_cast<size_t>(n));
  for (int i = 0; i < n; i++) {
    /* A Traced line's width is its points' own size too (Thickness edits that), so a bump made there is kept. */
    const MeshPoint &p = drawing.points[size_t(point_of(i))];
    width[size_t(i)] = p.radius * p.size_scale;
    opacity[size_t(i)] = drawing.points[size_t(point_of(i))].opacity;
  }
  const std::vector<std::vector<float>> bone_shares = curve_bone_shares(drawing, c);
  std::vector<float2> d;
  /* Past this a span is known to stray too far and is looked at no further: Decimate Curve takes points out down to its
   * density however far the line strays, so it needs every span's whole measure (and its handles fitted). */
  const float cap = dab.density >= 0.0f ? std::numeric_limits<float>::infinity() : 1.0f;
  /* How far the line strays with one segment from kept point a to kept point b, as a share of what Collapse allows (1:
   * just allowed): its place (to within the tolerance), and its width, which runs evenly along the segment from one
   * end's to the other's (to within a share of the width there), and so do its opacity and each bone's share of it. The handles' lengths fitted, in `r_a1`, `r_a2`. */
  const auto span_error = [&](int a, int b, float *r_a1, float *r_a2) {
    /* The width first (cheap): at every point between, against the width running evenly along the span. */
    const double length_ab = between(a, b);
    float worst = 0.0f;
    for (int k = (a + 1) % n; k != b; k = (k + 1) % n) {
      const float u = length_ab > 1e-12 ? float(between(a, k) / length_ab) : 0.5f;
      const float fit = width[size_t(a)] + (width[size_t(b)] - width[size_t(a)]) * std::clamp(u, 0.0f, 1.0f);
      const float allowed = SCULPT_DYNTOPO_WIDTH_TOLERANCE * std::max(width[size_t(k)], fit) + 1e-5f;
      worst = std::max(worst, std::fabs(width[size_t(k)] - fit) / allowed);
      /* Its opacity the same way (a faded line's solid stretch needs its point as much as a bump in width does). */
      const float opacity_fit = opacity[size_t(a)] + (opacity[size_t(b)] - opacity[size_t(a)]) * std::clamp(u, 0.0f, 1.0f);
      worst = std::max(worst, std::fabs(opacity[size_t(k)] - opacity_fit) / SCULPT_DYNTOPO_OPACITY_TOLERANCE);
      for (const std::vector<float> &share : bone_shares) {
        const float share_fit = share[size_t(a)] + (share[size_t(b)] - share[size_t(a)]) * std::clamp(u, 0.0f, 1.0f);
        worst = std::max(worst, std::fabs(share[size_t(k)] - share_fit) / SCULPT_DYNTOPO_WEIGHT_TOLERANCE);
      }
      if (worst > cap) {
        return worst;
      }
    }
    d.clear();
    for (int k = start[size_t(a)];; k = (k + 1) % places) {
      d.push_back(line[size_t(k)]);
        if (k == start[size_t(b)] && d.size() > 1) {
        break;
      }
    }
    const float2 p0 = d.front(), p3 = d.back();
    float2 t1 = normalized(c.handle_out[size_t(a)]), t2 = normalized(c.handle_in[size_t(b)]);
    if (length(t1) == 0.0f) {
      t1 = normalized(p3 - p0);
    }
    if (length(t2) == 0.0f) {
      t2 = normalized(p0 - p3);
    }
    float a1 = 0.0f, a2 = 0.0f;
    bezier_fit_handle_lengths(p0, p3, t1, t2, d, &a1, &a2);
    *r_a1 = a1;
    *r_a2 = a2;
    const float2 ctrl[4] = {p0, p0 + t1 * a1, p3 + t2 * a2, p3};
    const float limit = std::max(tolerance, 1e-12f);
    /* Each sample's distance to the segment: its nearest place found by Newton steps, from its share of the way along
     * the samples and from where the sample before it was nearest (they run along it in order, close together), the
     * nearer kept. From the share alone, steps settled short where the segment's pace along its length is uneven (a
     * long handle hurries its start), so a span that fits well measured as straying. One that still settles short only
     * overstates the distance, so a span is never let through that strays. */
    const auto settled = [&](const float2 q, float t) {
      for (int step = 0; step < 4; step++) {
        const float s = 1.0f - t;
        const float2 off = bezier_eval(ctrl, t) - q;
        const float2 q1 = (ctrl[1] - ctrl[0]) * (3 * s * s) + (ctrl[2] - ctrl[1]) * (6 * s * t) +
                          (ctrl[3] - ctrl[2]) * (3 * t * t);
        const float2 q2 = (ctrl[2] - ctrl[1] * 2.0f + ctrl[0]) * (6 * s) + (ctrl[3] - ctrl[2] * 2.0f + ctrl[1]) * (6 * t);
        const float den = dot(q1, q1) + dot(off, q2);
        if (!(std::fabs(den) > 1e-20f)) {
          break;
        }
        t = std::clamp(t - dot(off, q1) / den, 0.0f, 1.0f);
      }
      return t;
    };
    double run = 0.0, span_length = 0.0;
    for (size_t k = 1; k < d.size(); k++) {
      span_length += double(distance(d[k], d[k - 1]));
    }
    float last = 0.0f;
    for (size_t k = 0; k < d.size(); k++) {
      if (k > 0) {
        run += double(distance(d[k], d[k - 1]));
      }
      const float2 q = d[k];
      const float by_share = settled(q, span_length > 1e-12 ? float(run / span_length) : 0.0f);
      const float by_last = settled(q, last);
      const float near_share = distance(bezier_eval(ctrl, by_share), q);
      const float near_last = distance(bezier_eval(ctrl, by_last), q);
      last = near_last <= near_share ? by_last : by_share;
      worst = std::max(worst, std::min(near_share, near_last) / limit);
      if (worst > cap) {
        return worst;
      }
    }
    /* And the other way: the segment nowhere bulging off the line between the samples. Its places go along the samples
     * in order, so each looks on from where the last was nearest (a few pieces past a closer one, for a wiggle); one
     * stopped short again only overstates. */
    constexpr int steps = 32;
    size_t from = 1;
    const auto piece = [&](const float2 &q, size_t k) {
      const float2 ab = d[k] - d[k - 1];
      const float t = std::clamp(dot(q - d[k - 1], ab) / std::max(dot(ab, ab), 1e-20f), 0.0f, 1.0f);
      return distance(q, d[k - 1] + ab * t);
    };
    for (int i = 1; i < steps && worst <= cap && d.size() > 1; i++) {
      const float2 q = bezier_eval(ctrl, float(i) / float(steps));
      float nearest = piece(q, from);
      size_t best = from;
      for (size_t k = from + 1, ahead = 0; k < d.size() && ahead < 8; k++) {
        const float here = piece(q, k);
        if (here <= nearest) {
          nearest = here;
          best = k;
          ahead = 0;
        }
        else {
          ahead++;
        }
      }
      from = best;
      if (dab.density >= 0.0f) {
        /* The samples' chords fall short of the line they were taken from, by a quarter of how far a sample is off the
         * chord past it: not the segment's doing, and more than what the fit leaves on a smooth arc, where it would
         * stand in for every span's measure and leave their order to chance. */
        float short_by = 0.0f;
        for (const size_t k : {best - 1, best}) {
          if (k > 0 && k + 1 < d.size()) {
            const float2 ab = d[k + 1] - d[k - 1];
            const float2 ac = d[k] - d[k - 1];
            short_by = std::max(short_by, std::fabs(ab.x * ac.y - ab.y * ac.x) / std::max(length(ab), 1e-20f) * 0.25f);
          }
        }
        nearest = std::max(nearest - short_by * 1.25f, 0.0f);
      }
      worst = std::max(worst, nearest / limit);
    }
    if (dab.density >= 0.0f) {
      /* Below what the numbers hold, spans cost the same: nothing. */
      const float most = std::max({std::fabs(p0.x), std::fabs(p0.y), std::fabs(p3.x), std::fabs(p3.y)});
      if (worst * limit <= most * 4.0f * std::numeric_limits<float>::epsilon()) {
        worst = 0.0f;
      }
    }
    return worst;
  };
  /* The points still kept, as a list either way round. */
  std::vector<int> prev(static_cast<size_t>(n)), next(static_cast<size_t>(n));
  for (int i = 0; i < n; i++) {
    prev[size_t(i)] = (i - 1 + n) % n;
    next[size_t(i)] = (i + 1) % n;
  }
  std::vector<bool> kept(size_t(n), true);
  int left = n;
  const int least = c.closed ? 3 : 2;
  float a1 = 0.0f, a2 = 0.0f;
  const auto take_out = [&](int i) {
    const int a = prev[size_t(i)], b = next[size_t(i)];
    kept[size_t(i)] = false;
    next[size_t(a)] = b;
    prev[size_t(b)] = a;
    left--;
    out.gone.push_back(point_of(i));
  };
  if (dab.density >= 0.0f) {
    /* Decimate Curve: the point the line changes least without goes, then the next as the line is then (each one going
     * makes its neighbours' spans longer, so theirs are measured again), until no stretch between points that stay has
     * more than its `density`: each by its own length, so points crowded where lines join, which never go, don't use up
     * the ones the rest of the line should keep. Measured exactly, not to a share of the tolerance as Collapse's order is: on a smooth arc every point costs
     * far less than that, and only the exact measure thins it evenly. Ties (a straight run, or an arc's points that cost
     * nothing that shows) go the shortest span first, so they thin evenly too; those as long, in a scrambled order. */
    std::vector<int> stretch_of, over;
    int most = 0;
    std::vector<bool> may_go(size_t(n), false);
    for (const int i : candidates) {
      may_go[size_t(i)] = true;
    }
    for (const DecimateStretch &s : decimate_stretches(c, shown, may_go, &stretch_of)) {
      over.push_back(s.over(dab.density));
      most += over.back();
    }
    std::vector<bool> candidate(size_t(n), false);
    std::vector<int> version(size_t(n), 0);
    struct Item {
      float key;
      int length;
      uint32_t mixed;
      int i, version;
    };
    const auto later = [](const Item &x, const Item &y) {
      return std::tie(x.key, x.length, x.mixed, x.i) > std::tie(y.key, y.length, y.mixed, y.i);
    };
    std::priority_queue<Item, std::vector<Item>, decltype(later)> heap(later);
    const auto measure = [&](int i) {
      const int a = prev[size_t(i)], b = next[size_t(i)];
      const float cost = span_error(a, b, &a1, &a2);
      const int span = int(std::lround(between(a, b) / std::max(loop_length, 1e-12) * 10000.0));
      heap.push({cost, span, uint32_t(i) * 2654435761u, i, version[size_t(i)]});
    };
    for (const int i : candidates) {
      if (stretch_of[size_t(i)] >= 0 && over[size_t(stretch_of[size_t(i)])] > 0) {
        candidate[size_t(i)] = true;
        measure(i);
      }
    }
    while (most > 0 && left > least && !heap.empty()) {
      const Item top = heap.top();
      heap.pop();
      if (!kept[size_t(top.i)] || top.version != version[size_t(top.i)]) {
        continue;
      }
      int &mine = over[size_t(stretch_of[size_t(top.i)])];
      if (mine <= 0) {
        continue;
      }
      const int a = prev[size_t(top.i)], b = next[size_t(top.i)];
      take_out(top.i);
      mine--;
      most--;
      for (const int k : {a, b}) {
        if (candidate[size_t(k)] && kept[size_t(k)]) {
          version[size_t(k)]++;
          measure(k);
        }
      }
    }
  }
  else {
    /* Cheapest first: each alone, as the line is now; ties (to within a 32nd of what is allowed) scrambled. */
    struct Try {
      int bucket;
      uint32_t mixed;
      int i;
      float alone;
    };
    std::vector<Try> order;
    for (const int i : candidates) {
      const float alone = span_error(prev[size_t(i)], next[size_t(i)], &a1, &a2);
      if (alone <= 1.0f) {
        order.push_back({int(alone * 32.0f), uint32_t(i) * 2654435761u, i, alone});
      }
    }
    std::sort(order.begin(), order.end(), [](const Try &x, const Try &y) {
      return std::tie(x.bucket, x.mixed, x.i) < std::tie(y.bucket, y.mixed, y.i);
    });
    for (const Try &t : order) {
      if (left <= least) {
        break;
      }
      if (span_error(prev[size_t(t.i)], next[size_t(t.i)], &a1, &a2) <= 1.0f) {
        take_out(t.i);
      }
    }
  }
  if (out.gone.empty()) {
    return out;
  }
  /* Each span left, fitted once more as it is now, its handles back where they are stored. */
  for (int a = 0; a < n; a++) {
    const int b = next[size_t(a)];
    if (!kept[size_t(a)] || b == (a + 1) % n || (!c.closed && b < a)) {
      continue;
    }
    span_error(a, b, &a1, &a2);
    float2 t1 = normalized(c.handle_out[size_t(a)]), t2 = normalized(c.handle_in[size_t(b)]);
    const float2 p0 = c.pos[size_t(c.anchor[size_t(a)])], p3 = c.pos[size_t(c.anchor[size_t(b)])];
    if (length(t1) == 0.0f) {
      t1 = normalized(p3 - p0);
    }
    if (length(t2) == 0.0f) {
      t2 = normalized(p0 - p3);
    }
    const int pa = point_of(a), pb = point_of(b);
    CollapseSpan span;
    span.from = drawing.points[size_t(pa)].id;
    span.to = drawing.points[size_t(pb)].id;
    span.out = sl.to_shown[size_t(pa)].inverted().apply_vector(t1 * a1);
    span.in = sl.to_shown[size_t(pb)].inverted().apply_vector(t2 * a2);
    out.spans.push_back(span);
  }
  return out;
}

/* Whether the drawing's points or handles are keyed anywhere (the main timeline, or any action), and which. */
const char *drawing_keyed(const VectorDrawing &drawing)
{
  const auto keyed = [](const auto &ch) {
    if (!ch.keys.empty()) {
      return true;
    }
    for (const auto &entry : ch.actions) {
      if (!entry.second.empty()) {
        return true;
      }
    }
    return false;
  };
  for (const MeshPoint &p : drawing.points) {
    if (keyed(p.pos_keys) || keyed(p.radius_keys)) {
      return "its points are keyed";
    }
  }
  for (const Curve &curve : drawing.curves) {
    for (const CurvePoint &cp : curve.points) {
      if (keyed(cp.curvature_keys) || keyed(cp.handle_in_keys) || keyed(cp.handle_out_keys)) {
        return "its handles are keyed";
      }
    }
  }
  return nullptr;
}

}  // namespace

std::string sculpt_dyntopo_blocked(const Document &doc, uint64_t id, bool mirror_x)
{
  const Layer *layer = layer_find(doc, id);
  if (!layer || !layer->has_drawing()) {
    return "it isn't a drawing";
  }
  if (layer->is_reference()) {
    return "it is a reference";
  }
  for (const Layer *other : document_layers_flat(doc)) {
    if (other->reference_source == id) {
      return other->name + " is a reference of it";
    }
  }
  if (mirror_x) {
    return "X Mirror is on";
  }
  if (const char *why = drawing_keyed(layer->drawing)) {
    return why;
  }
  return "";
}

int sculpt_stroke_end(Document &doc, SculptStroke &stroke, const SculptDab &dab)
{
  int removed = 0;
  for (SculptStroke::Layer &sl : stroke.layers) {
    Layer *layer = layer_find(doc, sl.id);
    if (!sl.dyntopo || !layer || !layer->has_drawing()) {
      continue;
    }
    VectorDrawing &drawing = layer->drawing;
    if (dab.decimate && sl.tolerance > 0.0f) {
      drawing_ensure_ids(drawing);
      const std::vector<int> uses = point_uses(drawing);
      std::vector<int> gone;
      std::vector<std::pair<int, CollapseSpan>> spans;
      for (const SculptStroke::Curve &c : sl.curves) {
        if (c.curve < int(drawing.curves.size()) && c.touched.size() == c.points.size()) {
          Collapsed some = dyntopo_collapse(drawing, sl, c, dab, uses);
          gone.insert(gone.end(), some.gone.begin(), some.gone.end());
          for (const CollapseSpan &span : some.spans) {
            spans.push_back({c.curve, span});
          }
        }
      }
      if (!gone.empty()) {
        OANIM_PROFILE("sculpt_dissolve");
        drawing_dissolve_points(drawing, gone);
        removed += int(gone.size());
        /* Each span left takes the handles Collapse checked, fitted where the line shows (the dissolve's own fit is
         * where it is stored, which a squashed or turned layer would bend off the line). Collapse never takes a curve
         * below two points, so the curves keep their numbers. */
        std::unordered_map<uint64_t, int> index_of;
        for (int i = 0; i < int(drawing.points.size()); i++) {
          index_of[drawing.points[size_t(i)].id] = i;
        }
        std::map<int, std::unordered_map<int, int>> place;
        for (const auto &[ci, span] : spans) {
          if (ci >= int(drawing.curves.size())) {
            continue;
          }
          std::unordered_map<int, int> &at = place[ci];
          Curve &curve = drawing.curves[size_t(ci)];
          if (at.empty()) {
            for (int k = 0; k < int(curve.points.size()); k++) {
              at.emplace(curve.points[size_t(k)].point, k);
            }
          }
          const auto from = index_of.find(span.from), to = index_of.find(span.to);
          if (from == index_of.end() || to == index_of.end()) {
            continue;
          }
          const auto i = at.find(from->second);
          if (i == at.end()) {
            continue;
          }
          const int n = int(curve.points.size());
          const int j = (i->second + 1) % n;
          if (curve.points[size_t(j)].point != to->second || (!curve.closed && j == 0)) {
            continue;
          }
          curve_point_move_handle(drawing, curve, i->second, false, drawing.points[size_t(from->second)].pos + span.out,
                                  true);
          curve_point_move_handle(drawing, curve, j, true, drawing.points[size_t(to->second)].pos + span.in, true);
        }
      }
    }
    /* Its new shape is its setup pose, on whatever frame: it has no keys, and the stroke makes none. */
    drawing_take_setup(drawing);
    for (MeshPoint &p : drawing.points) {
      p.pos_keys.last = p.transform;
      p.pos_keys.has_last = true;
      p.radius_keys.last = p.radius;
      p.radius_keys.has_last = true;
    }
    for (Curve &curve : drawing.curves) {
      for (CurvePoint &cp : curve.points) {
        cp.curvature_keys.last = cp.curvature;
        cp.curvature_keys.has_last = true;
        cp.handle_in_keys.last = cp.change_in;
        cp.handle_in_keys.has_last = true;
        cp.handle_out_keys.last = cp.change_out;
        cp.handle_out_keys.has_last = true;
      }
    }
  }
  return removed;
}

void sculpt_dyntopo_cell(const Document &doc, uint64_t id, float resolution, float2 *r_x, float2 *r_y)
{
  const Transform2D to_document = layer_world_transform(doc, id);
  const float step = 1.0f / std::max(resolution, 1e-6f);
  *r_x = to_document.apply_vector({step, 0.0f});
  *r_y = to_document.apply_vector({0.0f, step});
}

/* Collapse over the whole of each layer's curves, as if a stroke had touched every point: Simplify and Decimate Curve. */
static void collapse_whole_dab(SculptDab &dab)
{
  dab.brush = SculptBrush::Smooth;
  dab.radius = 1.0f;
  dab.decimate = true;
  dab.simplify = true;
}
static int collapse_whole(Document &doc, const std::vector<uint64_t> &layers, SculptDab dab)
{
  collapse_whole_dab(dab);
  SculptStroke stroke = sculpt_stroke_begin(doc, layers, dab);
  for (SculptStroke::Layer &sl : stroke.layers) {
    for (SculptStroke::Curve &c : sl.curves) {
      c.touched.assign(c.points.size(), true);
    }
  }
  return sculpt_stroke_end(doc, stroke, dab);
}

int sculpt_simplify(Document &doc, const std::vector<uint64_t> &layers, float resolution)
{
  SculptDab dab;
  dab.resolution = std::max(resolution, 1e-6f);
  return collapse_whole(doc, layers, dab);
}

static SculptDab decimate_dab(float density)
{
  SculptDab dab;
  /* Collapse never takes out an unselected point of the drawing's own. */
  dab.selected_only = true;
  dab.density = std::max(density, 0.0f);
  dab.resolution = SCULPT_DECIMATE_RESOLUTION;
  return dab;
}

SculptDensity sculpt_curve_density(const Document &doc, const std::vector<uint64_t> &layers, float density)
{
  SculptDensity out;
  SculptDab dab = decimate_dab(density);
  collapse_whole_dab(dab);
  const SculptStroke stroke = sculpt_stroke_begin(doc, layers, dab);
  std::vector<int> stretch_of;
  for (const SculptStroke::Layer &sl : stroke.layers) {
    const Layer *layer = layer_find(doc, sl.id);
    if (!sl.dyntopo || !layer) {
      continue;
    }
    const std::vector<int> uses = point_uses(layer->drawing);
    std::vector<bool> counted(layer->drawing.points.size(), false);
    for (const SculptStroke::Curve &c : sl.curves) {
      if (c.points.size() < 2 || segment_count(c) < 1) {
        continue;
      }
      std::vector<bool> picked(c.points.size(), false);
      for (size_t i = 0; i < picked.size(); i++) {
        picked[i] = curve_point_selected(layer->drawing,
                                         layer->drawing.curves[size_t(c.curve)].points[size_t(c.points[i])]);
      }
      for (const DecimateStretch &s : decimate_stretches(c, shown_line(c), picked, &stretch_of)) {
        out.segments += s.segments;
        out.length += s.length;
        out.over += s.over(dab.density);
      }
      for (int i = 0; i < int(c.points.size()); i++) {
        const size_t point = size_t(layer->drawing.curves[size_t(c.curve)].points[size_t(c.points[size_t(i)])].point);
        if (stretch_of[size_t(i)] < 0 || counted[point]) {
          continue;
        }
        counted[point] = true;
        const Held held = collapse_held(layer->drawing, sl, c, i, uses);
        out.free += held == Held::Free ? 1 : 0;
        out.ends += held == Held::End ? 1 : 0;
        out.corners += held == Held::Corner ? 1 : 0;
        out.joined += held == Held::Joined ? 1 : 0;
        out.grouped += held == Held::Grouped ? 1 : 0;
      }
    }
  }
  return out;
}

int sculpt_decimate_curve(Document &doc, const std::vector<uint64_t> &layers, float density)
{
  return collapse_whole(doc, layers, decimate_dab(density));
}

/* SculptDab::selected_edges: whether the edge before a curve's point (along it), or after it, is selected. */
static bool edge_after(const SculptStroke::Curve &c, int i)
{
  return i < int(c.edges.size()) && c.edges[size_t(i)];
}
static bool edge_before(const SculptStroke::Curve &c, int i)
{
  return i > 0 ? edge_after(c, i - 1) : c.closed && !c.edges.empty() && c.edges.back();
}

int sculpt_stroke_dab(Document &doc, SculptStroke &stroke, const SculptDab &dab)
{
  OANIM_PROFILE("sculpt_dab");
  /* No top to it (typed past 1): Grab and Push go further than the mouse; the brushes that work on
   * while held do more per step, never past where a full step would take a point (Pinch to the centre, Smooth
   * all the way to the smoothed line). */
  const float strength = std::max(dab.strength, 0.0f);
  /* Brushes that work on while held: a full step (amount 1) goes this far. */
  const float step = strength * std::clamp(dab.amount, 0.0f, 1.0f);
  const float sign = dab.invert ? -1.0f : 1.0f;
  int count = 0;
  /* X mirror: a layer named for a side (Ear_L) mirrors into its partner (Ear_R), as moves do. */
  std::vector<uint64_t> ids;
  for (const SculptStroke::Layer &sl : stroke.layers) {
    ids.push_back(sl.id);
  }
  const PartnerMirror partners = layer_mirror_partners_begin(doc, ids, dab.mirror_x);
  /* Thickness: the points whose width changed, by layer, for their mirror images. */
  std::vector<std::pair<uint64_t, std::vector<int>>> widened;
  for (SculptStroke::Layer &sl : stroke.layers) {
    Layer *layer = layer_find(doc, sl.id);
    if (!layer || !sculptable(*layer)) {
      continue;
    }
    VectorDrawing &drawing = layer->drawing;
    std::vector<bool> point_changed(drawing.points.size(), false);
    /* Where the points rest before this dab, for the X mirror's pairs. */
    const bool mirror_self = dab.mirrors(*layer) && !layer_mirror_partner(doc, sl.id);
    std::vector<float2> rest;
    /* The drawing as it was before this dab: what mirrors is the change, so a pose that isn't symmetric (a
     * turned head) stays as it is, only changed alike on both sides. */
    VectorDrawing before_dab;
    /* Thickness on the setup frame: a Traced line's width is its points' own size (MeshPoint::size_scale, what its
     * stamps are sized by), so the edit goes there, its radius kept. */
    std::vector<char> traced;
    if (dab.brush == SculptBrush::Thickness && doc.frame_current == 0) {
      traced = drawing_traced_points(drawing);
    }
    if (mirror_self) {
      for (const MeshPoint &p : drawing.points) {
        rest.push_back(point_setup_pos(p));
      }
      before_dab = drawing;
    }
    for (SculptStroke::Curve &c : sl.curves) {
      if (c.curve >= int(drawing.curves.size())) {
        continue;
      }
      Curve &real = drawing.curves[size_t(c.curve)];
      const size_t total = c.pos.size();
      int n = int(c.points.size());
      if (n < 2 || c.points.back() >= int(real.points.size())) {
        continue;
      }
      std::vector<float2> moved_to = c.pos;
      std::vector<bool> width_changed(total, false);
      /* The brush as dabbed and, mirrored within the layer, again (its turn the other way): each works on
       * the line as the one before left it, weighed where the line was. */
      /* Surface Smooth works on the points and handles themselves, as each side leaves them. */
      std::vector<float2> fair_in = c.handle_in, fair_out = c.handle_out;
      for (int side = 0; side < (sl.mirror_self ? 2 : 1); side++) {
        SculptDab brush = dab;
        float turn_sign = sign;
        const std::vector<float> *grab = &c.grab;
        if (side == 1) {
          brush.center = sl.mirror.apply(dab.center);
          brush.move = sl.mirror.apply_vector(dab.move);
          turn_sign = -sign;
          grab = &c.grab_mirror;
        }
        std::vector<float> w(total, 0.0f);
        if (brush.brush != SculptBrush::Grab) {
          for (size_t k = 0; k < total; k++) {
            w[k] = weight_at(brush, c.pos[k]) * c.select[k];
          }
        }
        switch (brush.brush) {
          case SculptBrush::Grab:
            for (size_t k = 0; k < total && k < grab->size(); k++) {
              moved_to[k] = moved_to[k] + brush.move * ((*grab)[k] * strength);
            }
            break;
          case SculptBrush::Push:
            for (size_t k = 0; k < total; k++) {
              moved_to[k] = moved_to[k] + brush.move * (w[k] * strength);
            }
            break;
          /* Only under the brush: turned by nothing about a far centre, a sample would still land a rounding off
           * where it was, and count as moved (Dyntopo would resample the whole line). */
          case SculptBrush::Pinch:
            for (size_t k = 0; k < total; k++) {
              if (w[k] > 0.0f) {
                moved_to[k] = moved_to[k] + (brush.center - moved_to[k]) * std::min(w[k] * step * 0.5f * sign, 1.0f);
              }
            }
            break;
          case SculptBrush::Twist:
            for (size_t k = 0; k < total; k++) {
              /* Turned by nothing (strength 0) it would still land a rounding off, and be keyed there. */
              const float turn = w[k] * step * 0.5f * turn_sign;
              if (turn != 0.0f) {
                moved_to[k] = brush.center + rotate(moved_to[k] - brush.center, turn);
              }
            }
            break;
          case SculptBrush::Smooth: {
            /* Smooth on the resampled line: each dab blurs the samples twice over
             * (gaussian_blur_1D, two iterations, ends kept, no keep shape), each moving strength x falloff of the way
             * to its blurred place. It works on while the brush is held, moving or not: each frame is its share of a
             * dab (a tenth of a second a whole one). */
            std::vector<float> influence(total);
            for (size_t k = 0; k < total; k++) {
              influence[k] = std::min(w[k] * step, 1.0f);
            }
            gaussian_blur_1d(moved_to, influence, 2, c.closed);
            break;
          }
          case SculptBrush::SurfaceSmooth: {
            /* Toward the line fitted at the stroke's start (sculpt_surface_target): each point under the brush
             * and its handles go strength x falloff x the frame's share of the way, so the effect builds up while
             * held and stops at the fit, never past it. Neighbours' handles toward it move with their own point.
             * The samples then follow the new curve, which the fitting below gives back exactly. */
            if (c.target_pos.size() != size_t(n)) {
              break;
            }
            std::vector<bool> changed(size_t(n), false);
            std::vector<float2> P(static_cast<size_t>(n));
            for (int i = 0; i < n; i++) {
              P[size_t(i)] = moved_to[size_t(c.anchor[size_t(i)])];
            }
            const auto mix = [](float2 x, float2 y, float u) { return x + (y - x) * u; };
            for (int i = 0; i < n; i++) {
              /* Of the selected edges only the handles go, as far as the brush reaches their point, which stays. */
              const bool stays = !c.edges.empty();
              const float reach = stays ? weight_at(brush, P[size_t(i)]) : w[size_t(c.anchor[size_t(i)])];
              const float f = std::min(reach * step, 1.0f);
              if (f <= 0.0f) {
                continue;
              }
              if (!stays) {
                P[size_t(i)] = mix(P[size_t(i)], c.target_pos[size_t(i)], f);
              }
              fair_in[size_t(i)] = mix(fair_in[size_t(i)], c.target_in[size_t(i)], f);
              fair_out[size_t(i)] = mix(fair_out[size_t(i)], c.target_out[size_t(i)], f);
              changed[size_t(i)] = true;
            }
            /* The samples of every segment that changed follow the new curve, at their own parameters. */
            for (int s = 0; s < segment_count(c); s++) {
              const int a = s, b = (s + 1) % n;
              if ((!changed[size_t(a)] && !changed[size_t(b)]) || (!c.edges.empty() && !c.edges[size_t(s)])) {
                continue;
              }
              const float2 ctrl[4] = {P[size_t(a)], P[size_t(a)] + fair_out[size_t(a)],
                                      P[size_t(b)] + fair_in[size_t(b)], P[size_t(b)]};
              const std::vector<int> idx = segment_samples(c, s);
              for (size_t k = 0; k < idx.size(); k++) {
                moved_to[size_t(idx[k])] = bezier_eval(ctrl, k + 1 == idx.size() ? 1.0f : c.param[size_t(idx[k])]);
              }
            }
            break;
          }
          case SculptBrush::Thickness:
            for (size_t k = 0; k < total; k++) {
              if (w[k] > 0.0f) {
                const float was = c.width[k];
                c.width[k] = std::clamp(was + w[k] * step * 0.25f * sign, 0.0f, 20.0f);
                width_changed[k] = width_changed[k] || c.width[k] != was;
              }
            }
            break;
        }
      }
      std::vector<bool> moved(total, false);
      for (size_t k = 0; k < total; k++) {
        moved[k] = !(moved_to[k] == c.pos[k]);
      }
      /* Dyntopo: the line is resampled where the dab moves it, then the dab moves its points. */
      const bool shaping = dab.brush == SculptBrush::Grab || dab.brush == SculptBrush::Push ||
                           dab.brush == SculptBrush::Pinch || dab.brush == SculptBrush::Twist;
      if (sl.resample && shaping) {
        dyntopo_resample(doc, drawing, sl, c, moved, point_changed);
        dyntopo_follow(drawing, sl, c, moved_to, moved, dab, point_changed);
        continue;
      }
      /* Thickness: points where its width changes, each then taking its own sample's. A new one starts at the width
       * the line showed there. */
      if (sl.resample && dab.brush == SculptBrush::Thickness) {
        const std::vector<int> anchors = c.anchor;
        if (dyntopo_resample(doc, drawing, sl, c, width_changed, point_changed, false) > 0) {
          n = int(c.points.size());
          for (int i = 0, old = 0; i < n; i++) {
            const int k = c.anchor[size_t(i)];
            if (old < int(anchors.size()) && anchors[size_t(old)] == k) {
              old++;
              continue;
            }
            const float shown = drawing.points[size_t(real.points[size_t(c.points[size_t(i)])].point)].radius;
            c.width[size_t(k)] += shown - c.width_start[size_t(k)];
            c.width_start[size_t(k)] = shown;
          }
          if (!traced.empty()) {
            traced = drawing_traced_points(drawing);
          }
        }
      }
      c.pos = moved_to;

      /* The segments the dab touched are fitted again; the others stay exactly as they are. */
      const int segments = segment_count(c);
      std::vector<std::vector<int>> samples(static_cast<size_t>(segments));
      std::vector<bool> refit(size_t(segments), false);
      for (int s = 0; s < segments; s++) {
        samples[size_t(s)] = segment_samples(c, s);
        for (const int k : samples[size_t(s)]) {
          refit[size_t(s)] = refit[size_t(s)] || moved[size_t(k)];
        }
      }
      const auto real_cp = [&](int i) -> CurvePoint & { return real.points[size_t(c.points[size_t(i)])]; };
      const auto point_of = [&](int i) { return real_cp(i).point; };
      const auto held = [&](int i) {
        return dab.selected_only && (c.edges.empty() ? !drawing.points[size_t(point_of(i))].selected :
                                                       !edge_before(c, i) && !edge_after(c, i));
      };
      /* Each touched segment's handles are fitted to its samples, every point going where its sample went;
       * a held point (Selected Only) keeps its place and handles. Document space until written. */
      std::vector<float2> new_out(static_cast<size_t>(n)), new_in(static_cast<size_t>(n));
      std::vector<bool> has_out(size_t(n), false), has_in(size_t(n), false);
      const auto stored_handle = [&](int i, bool pre) {
        return pre ? c.handle_in[size_t(i)] : c.handle_out[size_t(i)];
      };
      for (int s = 0; s < segments; s++) {
        if (!refit[size_t(s)]) {
          continue;
        }
        const int a = s, b = (s + 1) % n;
        std::vector<float2> pts;
        std::vector<float> params;
        for (const int k : samples[size_t(s)]) {
          pts.push_back(c.pos[size_t(k)]);
          params.push_back(c.param[size_t(k)]);
        }
        params.back() = 1.0f; /* The next point's sample: the segment's end. */
        const float2 kept1 = stored_handle(a, false), kept2 = stored_handle(b, true);
        float2 h1, h2;
        bezier_fit_handles(pts, params, pts.front(), pts.back(), held(a) ? &kept1 : nullptr, held(b) ? &kept2 : nullptr,
                    std::max(length(kept1), length(kept2)), &h1, &h2);
        /* Selected Only in Edges mode, a smooth point at the selected edges' end: the handle facing away stays, so this
         * one only lengthens or shortens, in line with it. The best such fit, each handle in turn given the other. */
        if (!c.edges.empty()) {
          const auto along = [&](int i, bool pre, float2 *r_along) {
            const bool end = !c.closed && (i == 0 || i == n - 1);
            if (end || !real_cp(i).aligned || !c.in_line[size_t(i)] || (pre ? edge_after(c, i) : edge_before(c, i))) {
              return false;
            }
            *r_along = -normalized(stored_handle(i, !pre));
            return length(*r_along) > 0.0f;
          };
          float2 along1, along2;
          const bool line1 = along(a, false, &along1), line2 = along(b, true, &along2);
          const auto on_line = [](float2 h, float2 dir, float was) {
            return dir * std::max(dot(h, dir), was * 0.05f);
          };
          for (int pass = 0; pass < 16 && (line1 || line2); pass++) {
            const float most = std::max(length(kept1), length(kept2));
            float2 unused;
            h1 = line1 ? on_line(h1, along1, length(kept1)) : h1;
            bezier_fit_handles(pts, params, pts.front(), pts.back(), &h1, nullptr, most, &unused, &h2);
            h2 = line2 ? on_line(h2, along2, length(kept2)) : h2;
            bezier_fit_handles(pts, params, pts.front(), pts.back(), nullptr, &h2, most, &h1, &unused);
          }
          h1 = line1 ? on_line(h1, along1, length(kept1)) : h1;
        }
        new_out[size_t(a)] = h1;
        has_out[size_t(a)] = true;
        new_in[size_t(b)] = h2;
        has_in[size_t(b)] = true;
      }
      /* A smooth (aligned) point whose handles were in line keeps them so: opposite the handle on a side left as it was,
       * else along the average of the two fitted ones. */
      for (int i = 0; i < n; i++) {
        if (held(i) || !real_cp(i).aligned || !c.in_line[size_t(i)] || !(has_out[size_t(i)] || has_in[size_t(i)])) {
          continue;
        }
        const bool both_sides = c.closed || (i > 0 && i < n - 1);
        if (!both_sides) {
          continue;
        }
        float2 &out = new_out[size_t(i)], &in = new_in[size_t(i)];
        if (has_out[size_t(i)] && has_in[size_t(i)]) {
          const float2 along = normalized(normalized(out) - normalized(in));
          if (length(along) > 0.0f) {
            out = along * length(out);
            in = -along * length(in);
          }
        }
        else if (has_out[size_t(i)]) {
          const float2 opposite = -normalized(stored_handle(i, true));
          if (length(opposite) > 0.0f) {
            out = opposite * std::max(dot(out, opposite), length(out) * 0.25f);
          }
        }
        else {
          const float2 opposite = -normalized(stored_handle(i, false));
          if (length(opposite) > 0.0f) {
            in = opposite * std::max(dot(in, opposite), length(in) * 0.25f);
          }
        }
      }
      for (int i = 0; i < n; i++) {
        if (held(i) || !(has_out[size_t(i)] || has_in[size_t(i)])) {
          continue;
        }
        CurvePoint &cp = real_cp(i);
        const Transform2D back = sl.to_shown[size_t(cp.point)].inverted();
        if (has_out[size_t(i)]) {
          c.handle_out[size_t(i)] = new_out[size_t(i)];
        }
        if (has_in[size_t(i)]) {
          c.handle_in[size_t(i)] = new_in[size_t(i)];
        }
        /* Both stored, the side not fitted as it shows (a handle the curve worked out becomes a stored one). */
        cp.handle_in = back.apply_vector(c.handle_in[size_t(i)]);
        cp.handle_out = back.apply_vector(c.handle_out[size_t(i)]);
        cp.handles_set = true;
        if (c.edges.empty()) {
          drawing.points[size_t(cp.point)].pos = back.apply(c.pos[size_t(c.anchor[size_t(i)])]);
        }
        point_changed[size_t(cp.point)] = true;
        if (sl.dyntopo) {
          c.touched[size_t(i)] = true;
        }
      }

      /* Thickness: each point's width changes as the line's does there, and by as much more as the line beside it needs
       * to be as thick as the brush asks between two points far apart (thickness_ends). */
      if (dab.brush == SculptBrush::Thickness) {
        std::vector<float> change(size_t(n), 0.0f);
        std::vector<bool> under(size_t(n), false);
        const auto take = [&](int i, float by) {
          if (std::fabs(by) > std::fabs(change[size_t(i)])) {
            change[size_t(i)] = by;
          }
        };
        std::vector<float> ask;
        for (int s = 0; s < segments; s++) {
          const std::vector<int> &idx = samples[size_t(s)];
          const int a = s, b = (s + 1) % n;
          ask.clear();
          for (const int k : idx) {
            ask.push_back(c.width[size_t(k)] - c.width_start[size_t(k)]);
            if (width_changed[size_t(k)]) {
              under[size_t(a)] = under[size_t(b)] = true;
            }
          }
          float by_a = 0.0f, by_b = 0.0f;
          thickness_ends(ask, &by_a, &by_b);
          take(a, by_a);
          take(b, by_b);
        }
        for (int i = 0; i < n; i++) {
          const int point = point_of(i);
          /* A point the stroke made is its own to widen, whatever is selected. */
          if (!under[size_t(i)] || (held(i) && size_t(point) < sl.points_before)) {
            continue;
          }
          MeshPoint &p = drawing.points[size_t(point)];
          const float w0 = c.width_start[size_t(c.anchor[size_t(i)])];
          const float w = std::clamp(w0 + change[size_t(i)], 0.0f, 20.0f);
          const bool own_size = size_t(point) < traced.size() && traced[size_t(point)];
          float &stored = own_size ? p.size_scale : p.radius;
          float to = w;
          if (own_size) {
            /* Its size as the stroke began, times how its width would have grown. */
            const float start = sl.size_start.try_emplace(point, p.size_scale).first->second;
            to = std::clamp(w0 > 1e-4f ? start * w / w0 : start + (w - w0), 0.0f, 20.0f);
          }
          if (stored != to) {
            stored = to;
            point_changed[size_t(point)] = true;
            if (sl.dyntopo) {
              c.touched[size_t(i)] = true;
            }
          }
        }
      }
    }
    /* Bent by a deform: each point's skin, fixed when the stroke started, is right only around where it was then, so a
     * point sent far by it alone lands off the brush. Settled on as a move's are, until each shows where the brush put
     * it (layer_points_settle). */
    if (sl.settle && !dab.selected_edges) {
      const Transform2D to_layer = sl.to_document.inverted();
      std::vector<PointTarget> targets;
      std::vector<bool> taken(drawing.points.size(), false);
      for (const SculptStroke::Curve &c : sl.curves) {
        if (c.curve >= int(drawing.curves.size())) {
          continue;
        }
        const Curve &real = drawing.curves[size_t(c.curve)];
        for (int i = 0; i < int(c.points.size()) && c.points[size_t(i)] < int(real.points.size()); i++) {
          const int point = real.points[size_t(c.points[size_t(i)])].point;
          if (size_t(point) >= point_changed.size() || !point_changed[size_t(point)] || taken[size_t(point)] ||
              size_t(point) >= sl.to_shown.size() || size_t(point) >= sl.stored_start.size())
          {
            continue;
          }
          taken[size_t(point)] = true;
          const Transform2D skin = to_layer * sl.to_shown[size_t(point)];
          targets.push_back({point, to_layer.apply(c.pos[size_t(c.anchor[size_t(i)])]), skin.inverted(),
                             length(drawing.points[size_t(point)].pos - sl.stored_start[size_t(point)]),
                             sl.stored_start[size_t(point)], true});
        }
      }
      layer_points_settle(doc, *layer, targets);
    }
    std::vector<int> changed;
    for (size_t i = 0; i < point_changed.size(); i++) {
      if (point_changed[i]) {
        changed.push_back(int(i));
      }
    }
    count += int(changed.size());
    if (changed.empty()) {
      continue;
    }
    if (mirror_self && before_dab.curves.size() == drawing.curves.size() && before_dab.points.size() == drawing.points.size()) {
      const auto reflect = [](float2 v) { return float2{-v.x, v.y}; };
      /* A point on the axis (its own image) moves only along it, its handles changing as each other's
       * mirror image (the one the dab changed more leads). */
      for (int ci = 0; ci < int(drawing.curves.size()); ci++) {
        for (int k = 0; k < int(drawing.curves[size_t(ci)].points.size()); k++) {
          CurvePoint &cp = drawing.curves[size_t(ci)].points[size_t(k)];
          const float2 at = rest[size_t(cp.point)];
          if (!point_changed[size_t(cp.point)] || std::fabs(at.x) > 1e-4f + 1e-4f * std::fabs(at.y)) {
            continue;
          }
          const CurvePoint &old = before_dab.curves[size_t(ci)].points[size_t(k)];
          drawing.points[size_t(cp.point)].pos.x = before_dab.points[size_t(cp.point)].pos.x;
          const float2 d_in = cp.handle_in - old.handle_in, d_out = cp.handle_out - old.handle_out;
          if (length(d_in) >= length(d_out)) {
            cp.handle_out = old.handle_out + reflect(d_in);
          }
          else {
            cp.handle_in = old.handle_in + reflect(d_out);
          }
          /* A smooth one stays smooth: only one side fitted (Selected Only), its turn mirrored would bend the point. */
          const float2 was_in = normalized(old.handle_in), was_out = normalized(old.handle_out);
          if (cp.aligned && dot(was_in, was_out) < -0.9999f) {
            const float2 along = normalized(normalized(cp.handle_out) - normalized(cp.handle_in));
            if (length(along) > 0.0f) {
              cp.handle_out = along * length(cp.handle_out);
              cp.handle_in = -along * length(cp.handle_in);
            }
          }
        }
      }
      /* Each pair: the side under the brush leads, its change mirrored onto the other. */
      const float brush_side = (sl.to_shown.empty() ? Transform2D() : sl.to_shown[0]).inverted().apply(dab.center).x;
      const std::vector<MirrorPair> pairs = sculpt_mirror_pairs(rest, changed, point_changed, brush_side);
      if (!pairs.empty()) {
        /* What a mirror image of the leading side would be, before and now: the image takes the difference. */
        VectorDrawing image_was = before_dab, image_now = drawing;
        drawing_apply_mirror(image_was, pairs);
        drawing_apply_mirror(image_now, pairs);
        std::vector<bool> is_image(drawing.points.size(), false);
        for (const MirrorPair &m : pairs) {
          is_image[size_t(m.dst)] = true;
          MeshPoint &dst = drawing.points[size_t(m.dst)];
          dst.pos = before_dab.points[size_t(m.dst)].pos + (image_now.points[size_t(m.dst)].pos - image_was.points[size_t(m.dst)].pos);
          if (dab.brush == SculptBrush::Thickness) {
            dst.radius = std::clamp(before_dab.points[size_t(m.dst)].radius +
                                        (drawing.points[size_t(m.src)].radius - before_dab.points[size_t(m.src)].radius),
                                    0.0f, 20.0f);
            dst.size_scale = std::clamp(before_dab.points[size_t(m.dst)].size_scale +
                                            (drawing.points[size_t(m.src)].size_scale -
                                             before_dab.points[size_t(m.src)].size_scale),
                                        0.0f, 20.0f);
          }
          point_changed[size_t(m.dst)] = true;
        }
        for (int ci = 0; ci < int(drawing.curves.size()); ci++) {
          for (int k = 0; k < int(drawing.curves[size_t(ci)].points.size()); k++) {
            CurvePoint &cp = drawing.curves[size_t(ci)].points[size_t(k)];
            if (!is_image[size_t(cp.point)]) {
              continue;
            }
            const CurvePoint &old = before_dab.curves[size_t(ci)].points[size_t(k)];
            const CurvePoint &a = image_was.curves[size_t(ci)].points[size_t(k)];
            const CurvePoint &b = image_now.curves[size_t(ci)].points[size_t(k)];
            cp.handle_in = old.handle_in + (b.handle_in - a.handle_in);
            cp.handle_out = old.handle_out + (b.handle_out - a.handle_out);
            cp.handles_set = cp.handles_set || b.handles_set;
          }
        }
      }
    }
    if (dab.brush == SculptBrush::Thickness) {
      widened.push_back({sl.id, changed});
    }
  }
  count += layer_mirror_partners_end(doc, partners);
  /* Widths aren't part of a move: the partner's images take them here. */
  if (dab.mirror_x != 0) {
    for (const auto &[id, points] : widened) {
      Layer *layer = layer_find(doc, id);
      Layer *partner = layer && dab.mirrors(*layer) ? layer_mirror_partner(doc, id) : nullptr;
      if (!partner || partner->locked || !partner->has_drawing() || partner->is_reference()) {
        continue;
      }
      const std::vector<int> images = layer_mirror_images(doc, *layer, *partner, points);
      for (size_t k = 0; k < points.size() && k < images.size(); k++) {
        if (images[k] >= 0 && images[k] < int(partner->drawing.points.size())) {
          MeshPoint &image = partner->drawing.points[size_t(images[k])];
          const MeshPoint &from = layer->drawing.points[size_t(points[k])];
          image.radius = from.radius;
          image.size_scale = from.size_scale;
          count++;
        }
      }
    }
  }
  return count;
}

}  // namespace oanim
