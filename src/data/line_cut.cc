#include "data/line_cut.hh"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>

namespace oanim {

namespace {

/* A place on a curve: its segment plus how far along that, so 2.5 is halfway along segment 2. */
struct LineSample {
  float2 pos;
  double at = 0.0;
  /* The line's half width here. */
  float half = 0.0f;
};

struct Stretch {
  double from = 0.0, to = 0.0;
};

/* Eraser Edge: a place on a curve whose point (one put in there, or the one already there) moves by `offset` and has
 * its width scaled by `scale`. */
struct Shaping {
  double at = 0.0;
  float2 offset;
  float scale = 1.0f;
};

/* A curve as drawn: its samples, and which of its segments show as a line. */
struct Line {
  int curve = 0;
  bool closed = false;
  int segments = 0;
  std::vector<bool> drawn;
  std::vector<LineSample> samples;
  float2 lo, hi;
  bool selected = false;
  bool any_drawn = false;
};

}  // namespace

static LineSample sample_at(const VectorDrawing &drawing, const Curve &curve, double at, float half)
{
  const int segment = std::min(int(at), curve.segment_count() - 1);
  const float t = float(at - segment);
  float2 ctrl[4];
  curve_segment_bezier(drawing, curve, segment, ctrl);
  /* The width as the line shows it there (by distance along the segment, not by its parameter). */
  const float radius = curve_segment_widths(drawing, curve, segment).at(bezier_length_share(ctrl, t));
  const float u = 1.0f - t;
  LineSample s;
  s.pos = ctrl[0] * (u * u * u) + ctrl[1] * (3.0f * u * u * t) + ctrl[2] * (3.0f * u * t * t) + ctrl[3] * (t * t * t);
  s.at = at;
  s.half = radius * half;
  return s;
}

/* The drawing's curves that show as lines anywhere. */
static std::vector<Line> drawing_lines(const VectorDrawing &drawing, float pixel)
{
  const std::vector<bool> selected = drawing_selected_shapes(drawing);
  std::vector<Line> lines(drawing.curves.size());
  std::vector<float> half(drawing.curves.size(), 0.0f);
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    lines[c].curve = int(c);
    lines[c].closed = drawing.curves[c].closed;
    lines[c].segments = drawing.curves[c].segment_count();
    lines[c].drawn.assign(size_t(lines[c].segments), false);
  }
  for (size_t i = 0; i < drawing.shapes.size(); i++) {
    const Shape &shape = drawing.shapes[i];
    if (shape.hidden || !shape.has_outline) {
      continue;
    }
    for (const ShapeEdge &edge : shape.edges) {
      Line &line = lines[edge.curve];
      if (!drawing.curves[edge.curve].points[edge.segment].edge_hidden) {
        line.drawn[edge.segment] = true;
        line.any_drawn = true;
        line.selected = line.selected || selected[i];
        half[edge.curve] = std::max(half[edge.curve], shape.style.line_width * 0.5f);
      }
    }
  }
  std::vector<Line> result;
  for (Line &line : lines) {
    if (!line.any_drawn) {
      continue;
    }
    const Curve &curve = drawing.curves[line.curve];
    line.lo = {1e30f, 1e30f};
    line.hi = {-1e30f, -1e30f};
    for (int s = 0; s < line.segments; s++) {
      float2 ctrl[4];
      curve_segment_bezier(drawing, curve, s, ctrl);
      const float rough = distance(ctrl[0], ctrl[1]) + distance(ctrl[1], ctrl[2]) + distance(ctrl[2], ctrl[3]);
      const int steps = std::clamp(int(rough / (pixel * 2.0f)), 6, 200);
      for (int k = s == 0 ? 0 : 1; k <= steps; k++) {
        const LineSample sample = sample_at(drawing, curve, s + double(k) / steps, half[line.curve]);
        line.samples.push_back(sample);
        line.lo = {std::min(line.lo.x, sample.pos.x), std::min(line.lo.y, sample.pos.y)};
        line.hi = {std::max(line.hi.x, sample.pos.x), std::max(line.hi.y, sample.pos.y)};
      }
    }
    result.push_back(std::move(line));
  }
  return result;
}

static bool sweep_covers(const InkSweep &sweep, float2 p, float extra)
{
  if (sweep.apart) {
    p = sweep.to_discs.apply(p);
    extra *= sweep.to_discs.scale();
  }
  if (sweep.centers.size() == 1) {
    return distance(p, sweep.centers[0]) <= sweep.radii[0] + extra;
  }
  for (size_t i = 0; i + 1 < sweep.centers.size(); i++) {
    float t = 0.0f;
    const float d = distance_to_segment(p, sweep.centers[i], sweep.centers[i + 1], &t);
    if (d <= sweep.radii[i] + (sweep.radii[i + 1] - sweep.radii[i]) * t + extra) {
      return true;
    }
  }
  return false;
}

/* Whether a line's box comes near what was brushed. */
static bool sweep_nears(const InkSweep &sweep, const Line &line, float margin)
{
  float2 lo = line.lo, hi = line.hi;
  if (sweep.apart) {
    margin *= sweep.to_discs.scale();
    lo = {1e30f, 1e30f};
    hi = {-1e30f, -1e30f};
    for (const float2 corner : {line.lo, line.hi, float2(line.lo.x, line.hi.y), float2(line.hi.x, line.lo.y)}) {
      const float2 q = sweep.to_discs.apply(corner);
      lo = {std::min(lo.x, q.x), std::min(lo.y, q.y)};
      hi = {std::max(hi.x, q.x), std::max(hi.y, q.y)};
    }
  }
  for (size_t i = 0; i < sweep.centers.size(); i++) {
    const float r = sweep.radii[i] + margin;
    const float2 c = sweep.centers[i];
    if (c.x + r >= lo.x && c.x - r <= hi.x && c.y + r >= lo.y && c.y - r <= hi.y) {
      return true;
    }
  }
  return false;
}

/* The stretches of a line `sweep` covers, out to where its edge meets the line. */
static std::vector<Stretch> covered_stretches(const VectorDrawing &drawing, const Line &line, const InkSweep &sweep,
                                              float half)
{
  const Curve &curve = drawing.curves[line.curve];
  const auto covered = [&](const LineSample &s) {
    const int segment = std::min(int(s.at), line.segments - 1);
    return line.drawn[segment] && sweep_covers(sweep, s.pos, s.half);
  };
  /* Where between two samples the edge is. */
  const auto edge = [&](LineSample in, LineSample out) {
    for (int i = 0; i < 14; i++) {
      const LineSample middle = sample_at(drawing, curve, 0.5 * (in.at + out.at), half);
      (covered(middle) ? in : out) = middle;
    }
    return in.at;
  };
  std::vector<Stretch> stretches;
  const std::vector<LineSample> &samples = line.samples;
  bool inside = covered(samples.front());
  double start = samples.front().at;
  for (size_t i = 1; i < samples.size(); i++) {
    const bool now = covered(samples[i]);
    if (now && !inside) {
      start = edge(samples[i], samples[i - 1]);
    }
    else if (!now && inside) {
      stretches.push_back({start, edge(samples[i - 1], samples[i])});
    }
    inside = now;
  }
  if (inside) {
    stretches.push_back({start, samples.back().at});
  }
  return stretches;
}

/* A point's width times `by`, on every frame: the cut it is thinned at is there on all of them. (Its width alone would be its
 * setup's, and wide again on its next key.) */
static void point_width_scale(MeshPoint &p, float by)
{
  p.radius *= by;
  Channel<float> &ch = p.radius_keys;
  ch.last *= by;
  ch.from_action_bones *= by;
  ch.fix_between *= by;
  const auto scale = [by](std::vector<Key<float>> &keys) {
    for (Key<float> &k : keys) {
      k.value *= by;
      k.rest *= by;
    }
  };
  scale(ch.keys);
  if (!ch.actions.empty()) {
    for (auto &[name, keys] : ch.actions.writable()) {
      scale(keys);
    }
  }
}

/* Splits curve `curve` at the stretches' ends (and at `shapes`' places, whose points then move and thin), and gives
 * the segments between the stretches' ends: what to take away. The points put in go on moving as the line did there. */
static void cut_stretches(VectorDrawing &drawing, const Line &line, std::vector<Stretch> stretches,
                          std::vector<ShapeEdge> &r_edges, int frame, std::vector<Shaping> shapes = {})
{
  const int segments = line.segments;
  const auto snap = [&](double at) {
    const double whole = std::round(at);
    return std::abs(at - whole) < 1e-4 ? whole : at;
  };
  /* Where no line is drawn there is none to cut: no point goes in there, and a stretch all of it is left alone. */
  const auto drawn_at = [&](int segment) { return bool(line.drawn[size_t(std::clamp(segment, 0, segments - 1))]); };
  std::vector<double> cuts;
  for (Stretch &s : stretches) {
    s.from = snap(s.from);
    s.to = snap(s.to);
    while (s.from < s.to && !drawn_at(int(std::floor(s.from)))) {
      s.from = std::floor(s.from) + 1.0;
    }
    while (s.from < s.to && !drawn_at(int(std::ceil(s.to)) - 1)) {
      s.to = std::ceil(s.to) - 1.0;
    }
    if (s.from >= s.to) {
      s.from = s.to = std::floor(s.to);
    }
    for (const double at : {s.from, s.to}) {
      if (at != std::floor(at)) {
        cuts.push_back(at);
      }
    }
  }
  for (Shaping &shape : shapes) {
    shape.at = snap(shape.at);
    if (shape.at != std::floor(shape.at)) {
      cuts.push_back(shape.at);
    }
  }
  std::sort(cuts.begin(), cuts.end());
  cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
  std::map<double, int> made;
  /* From the last back, so the segments before stay as they are; a second cut in a segment already cut is that
   * much further along what is left of it. Each cut's end takes the width the line showed there before any cut (a
   * split works widths out from the curve as the cuts after it left it). */
  const VectorDrawing shown = drawing;
  const Curve &shown_curve = shown.curves[size_t(line.curve)];
  double done = -1.0;
  for (size_t i = cuts.size(); i-- > 0;) {
    const double at = cuts[i];
    const int segment = int(at);
    const double t = (at - segment) / (int(done) == segment && done > 0.0 ? done - segment : 1.0);
    const int point = drawing_split_segment(drawing, {line.curve, segment}, float(t));
    float2 ctrl[4];
    curve_segment_bezier(shown, shown_curve, segment, ctrl);
    drawing.points[size_t(point)].radius =
        curve_segment_widths(shown, shown_curve, segment).at(bezier_length_share(ctrl, float(at - segment)));
    made[at] = point;
    done = at;
  }
  /* Eraser Edge's: each place's point (put in above, or already there) moved and thinned, once. */
  std::vector<int> shaped;
  struct Moved {
    int point;
    double at;
    float2 by;
  };
  std::vector<Moved> moved;
  for (const Shaping &shape : shapes) {
    int point = -1;
    if (shape.at == std::floor(shape.at)) {
      point = shown_curve.points[size_t(int(shape.at) % int(shown_curve.points.size()))].point;
    }
    else if (const auto it = made.find(shape.at); it != made.end()) {
      point = it->second;
    }
    if (point < 0 || std::find(shaped.begin(), shaped.end(), point) != shaped.end()) {
      continue;
    }
    shaped.push_back(point);
    drawing.points[size_t(point)].pos += shape.offset;
    if (length(shape.offset) > 1e-7f) {
      moved.push_back({point, shape.at, shape.offset});
    }
    point_width_scale(drawing.points[size_t(point)], shape.scale);
  }
  if (!made.empty() && drawing_points_move(shown)) {
    for (CurvePoint &cp : drawing.curves[size_t(line.curve)].points) {
      const auto cut = std::find_if(made.begin(), made.end(), [&](const auto &m) { return m.second == cp.point; });
      if (cut == made.end()) {
        continue;
      }
      const int segment = int(cut->first);
      const auto along = [&](auto next, bool any) {
        return any && int(next->first) == segment ? float(next->first - segment) : -1.0f;
      };
      const float t = float(cut->first - segment);
      const float before = cut == made.begin() ? -1.0f : along(std::prev(cut), true);
      const float after = along(std::next(cut), std::next(cut) != made.end());
      const ShapeEdge edge{line.curve, segment};
      drawing_place_follow(shown, edge, t, drawing.points[size_t(cp.point)], frame);
      drawing_place_handle_follow(shown, edge, t, std::max(before, 0.0f), cp, true, frame);
      drawing_place_handle_follow(shown, edge, t, after < 0.0f ? 1.0f : after, cp, false, frame);
    }
  }
  if (!moved.empty() && drawing_points_move(shown)) {
    for (const Moved &m : moved) {
      const int segment = std::min(int(m.at), segments - 1);
      drawing_place_offset_follow(shown, {line.curve, segment}, float(m.at - segment), m.by, drawing.points[size_t(m.point)]);
    }
  }
  /* The curve's places now: every old point and every cut. */
  std::vector<double> places;
  for (int i = 0; i <= segments; i++) {
    places.push_back(double(i));
  }
  places.insert(places.end(), cuts.begin(), cuts.end());
  std::sort(places.begin(), places.end());
  for (size_t i = 0; i + 1 < places.size(); i++) {
    const double middle = 0.5 * (places[i] + places[i + 1]);
    const bool drawn = line.drawn[std::min(int(middle), segments - 1)];
    for (const Stretch &s : stretches) {
      if (drawn && middle > s.from && middle < s.to) {
        r_edges.push_back({line.curve, int(i)});
        break;
      }
    }
  }
}

/* Takes the segments away: gone, or hidden where a fill runs along them, and it needs them for its edge. */
static void edges_take(VectorDrawing &drawing, const std::vector<ShapeEdge> &edges)
{
  /* By segment, not by curve: a line's tail past where a fill turns off it goes, as a line no fill uses does. */
  std::vector<std::vector<bool>> filled(drawing.curves.size());
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    filled[c].assign(size_t(std::max(drawing.curves[c].segment_count(), 0)), false);
  }
  for (const Shape &shape : drawing.shapes) {
    if (shape.has_fill) {
      for (const ShapeEdge &edge : shape.edges) {
        if (edge.curve >= 0 && edge.curve < int(filled.size()) && edge.segment >= 0 &&
            edge.segment < int(filled[size_t(edge.curve)].size()))
        {
          filled[size_t(edge.curve)][size_t(edge.segment)] = true;
        }
      }
    }
  }
  std::vector<ShapeEdge> hide, remove;
  for (const ShapeEdge &edge : edges) {
    const bool on_fill = edge.curve >= 0 && edge.curve < int(filled.size()) && edge.segment >= 0 &&
                         edge.segment < int(filled[size_t(edge.curve)].size()) &&
                         filled[size_t(edge.curve)][size_t(edge.segment)];
    (on_fill ? hide : remove).push_back(edge);
  }
  drawing_set_edges_hidden(drawing, hide, true);
  drawing_delete_edges(drawing, remove);
}

static std::vector<Stretch> whole_line(const Line &line)
{
  return {{0.0, double(line.segments)}};
}

/* The line's half width at its widest (a sample's half came from it, at a radius). */
static float line_half(const VectorDrawing &drawing, const Line &line)
{
  float half = 0.0f;
  for (const Shape &shape : drawing.shapes) {
    if (shape.has_outline && !shape.hidden) {
      for (const ShapeEdge &edge : shape.edges) {
        if (edge.curve == line.curve) {
          half = std::max(half, shape.style.line_width * 0.5f);
        }
      }
    }
  }
  return half;
}

/* What of `line` goes and how the places where it narrows are shaped, where a stamp in the middle of it at `q` may be only
 * as wide as gap(q). False: it fits everywhere. */
static bool edge_plan(const VectorDrawing &drawing, const Line &line, const std::function<float(float2)> &gap, float half,
                      std::vector<Stretch> &r_gone, std::vector<Shaping> &r_shapes)
{
  const Curve &curve = drawing.curves[size_t(line.curve)];
  struct Fit {
    float2 pos, normal;
    float half = 0.0f, offset = 0.0f, radius = 0.0f;
    bool drawn = false;
  };
  /* The widest stamp inside the line's width at `at` and outside the sweep: how far off the line its middle is (along
   * the normal) and its radius. */
  const auto fit_at = [&](double at) {
    Fit fit;
    const int segment = std::min(int(at), line.segments - 1);
    fit.drawn = line.drawn[size_t(segment)];
    const LineSample sample = sample_at(drawing, curve, at, half);
    fit.pos = sample.pos;
    fit.half = sample.half;
    fit.radius = sample.half;
    float2 ctrl[4];
    curve_segment_bezier(drawing, curve, segment, ctrl);
    const float t = float(at - segment), u = 1.0f - t;
    float2 tangent = (ctrl[1] - ctrl[0]) * (u * u) + (ctrl[2] - ctrl[1]) * (2.0f * u * t) + (ctrl[3] - ctrl[2]) * (t * t);
    if (length(tangent) < 1e-12f) {
      tangent = ctrl[3] - ctrl[0];
    }
    const float l = std::max(length(tangent), 1e-12f);
    fit.normal = {-tangent.y / l, tangent.x / l};
    if (!fit.drawn || fit.half <= 0.0f || gap(fit.pos) >= fit.half) {
      return fit;
    }
    const auto radius_at = [&](float y) { return std::min(fit.half - std::abs(y), gap(fit.pos + fit.normal * y)); };
    float best = radius_at(0.0f), best_y = 0.0f;
    constexpr int STEPS = 40;
    const float step = 2.0f * fit.half / STEPS;
    for (int k = 0; k <= STEPS; k++) {
      const float y = -fit.half + step * float(k), r = radius_at(y);
      if (r > best + 1e-9f) {
        best = r;
        best_y = y;
      }
    }
    /* Closer between the steps either side. */
    const float from = best_y - step;
    for (int k = 0; k <= 20; k++) {
      const float y = std::clamp(from + step * 2.0f * float(k) / 20.0f, -fit.half, fit.half), r = radius_at(y);
      if (r > best + 1e-9f) {
        best = r;
        best_y = y;
      }
    }
    fit.offset = best_y;
    fit.radius = best;
    return fit;
  };
  const auto full = [&](const Fit &f) { return !f.drawn || f.half <= 0.0f || f.radius >= f.half * 0.995f; };
  const auto gone = [&](const Fit &f) { return f.drawn && f.half > 0.0f && f.radius < f.half * ERASER_EDGE_TIP; };
  /* The stretches where `test` holds, their ends found between the samples. */
  const std::vector<LineSample> &samples = line.samples;
  const auto stretches_where = [&](const auto &test) {
    std::vector<Stretch> out;
    const auto edge = [&](double in, double out_at) {
      for (int i = 0; i < 16; i++) {
        const double middle = 0.5 * (in + out_at);
        (test(fit_at(middle)) ? in : out_at) = middle;
      }
      return in;
    };
    bool inside = test(fit_at(samples.front().at));
    double start = samples.front().at;
    for (size_t i = 1; i < samples.size(); i++) {
      const bool now = test(fit_at(samples[i].at));
      if (now && !inside) {
        start = edge(samples[i].at, samples[i - 1].at);
      }
      else if (!now && inside) {
        out.push_back({start, edge(samples[i - 1].at, samples[i].at)});
      }
      inside = now;
    }
    if (inside) {
      out.push_back({start, samples.back().at});
    }
    return out;
  };
  const std::vector<Stretch> narrowed = stretches_where([&](const Fit &f) { return !full(f); });
  if (narrowed.empty()) {
    return false;
  }
  r_gone = stretches_where(gone);
  const double end = line.segments;
  const auto shape_at = [&](double at, bool anchor) {
    if (anchor) {
      r_shapes.push_back({at, {}, 1.0f});
      return;
    }
    const Fit f = fit_at(std::min(at, end));
    r_shapes.push_back({at, f.normal * f.offset, f.half > 0.0f ? std::clamp(f.radius / f.half, 0.0f, 1.0f) : 1.0f});
  };
  for (const Stretch &n : narrowed) {
    /* The narrowed stretch less what goes: the pieces that stay, each shaped from end to end. */
    std::vector<Stretch> kept;
    double from = n.from;
    for (const Stretch &g : r_gone) {
      if (g.to <= n.from || g.from >= n.to) {
        continue;
      }
      if (g.from > from) {
        kept.push_back({from, g.from});
      }
      from = std::max(from, g.to);
    }
    if (from < n.to) {
      kept.push_back({from, n.to});
    }
    for (const Stretch &k : kept) {
      /* An end where the line is full width again holds the width (and place) beyond it as it was; an end the eraser
       * made, or the line's own, is shaped. */
      const bool from_line_end = k.from <= 0.0 && !line.closed, to_line_end = k.to >= end && !line.closed;
      const bool from_full = k.from == n.from && !from_line_end && !(line.closed && k.from <= 0.0);
      const bool to_full = k.to == n.to && !to_line_end && !(line.closed && k.to >= end);
      shape_at(k.from, from_full);
      shape_at(k.to, to_full);
      float length_of = 0.0f;
      for (size_t i = 0; i + 1 < samples.size(); i++) {
        if (samples[i].at >= k.from && samples[i + 1].at <= k.to) {
          length_of += distance(samples[i].pos, samples[i + 1].pos);
        }
      }
      const int between = length_of < half * 0.5f ? 0 : std::clamp(int(length_of / (half * 1.5f)), 1, 4);
      for (int i = 1; i <= between; i++) {
        shape_at(k.from + (k.to - k.from) * double(i) / double(between + 1), false);
      }
      /* The line's own points inside move and thin with it. */
      for (int p = int(std::floor(k.from)) + 1; double(p) < k.to; p++) {
        shape_at(double(p), false);
      }
    }
  }
  return true;
}

/* Eraser Edge: what of `line` goes (where no stamp of ERASER_EDGE_TIP of its width fits beside the sweep) and how the
 * places where it narrows are shaped (Shaping, with the line as it is now). False: the sweep doesn't reach it. */
static bool edge_plan(const VectorDrawing &drawing, const Line &line, const InkSweep &sweep, float half,
                      std::vector<Stretch> &r_gone, std::vector<Shaping> &r_shapes)
{
  /* The sweep's pieces that come near the line: a stamp is measured against those only. */
  struct Piece {
    float2 a, b;
    float ra, rb;
  };
  std::vector<Piece> pieces;
  const size_t count = sweep.centers.size();
  for (size_t i = 0; i < count; i++) {
    const size_t j = std::min(i + 1, count - 1);
    if (j == i && count > 1) {
      break;
    }
    const Piece piece{sweep.centers[i], sweep.centers[j], sweep.radii[i], sweep.radii[j]};
    const float reach = std::max(piece.ra, piece.rb) + half;
    if (sweep.apart) {
      pieces.push_back(piece);
    }
    else if (std::min(piece.a.x, piece.b.x) - reach <= line.hi.x && std::max(piece.a.x, piece.b.x) + reach >= line.lo.x &&
        std::min(piece.a.y, piece.b.y) - reach <= line.hi.y && std::max(piece.a.y, piece.b.y) + reach >= line.lo.y)
    {
      pieces.push_back(piece);
    }
  }
  if (pieces.empty()) {
    return false;
  }
  /* How far `q` is outside what was swept (negative inside). */
  const float unit = sweep.apart ? sweep.to_discs.scale() : 1.0f;
  const auto gap = [&](float2 q) {
    q = sweep.apart ? sweep.to_discs.apply(q) : q;
    float g = 1e30f;
    for (const Piece &piece : pieces) {
      float t = 0.0f;
      const float d = distance_to_segment(q, piece.a, piece.b, &t);
      g = std::min(g, d - (piece.ra + (piece.rb - piece.ra) * t));
    }
    return g / unit;
  };
  return edge_plan(drawing, line, gap, half, r_gone, r_shapes);
}

/* Whether shaping a line did anything to its points: one put in, moved or thinned (a place can be left as it is). */
static bool points_shaped(const std::vector<MeshPoint> &was, const std::vector<MeshPoint> &now)
{
  return !std::equal(was.begin(), was.end(), now.begin(), now.end(), [](const MeshPoint &a, const MeshPoint &b) {
    return a.pos.x == b.pos.x && a.pos.y == b.pos.y && a.radius == b.radius;
  });
}

bool drawing_lines_erase(VectorDrawing &drawing, const InkSweep &sweep, float pixel, bool selected_only, bool whole,
                         bool edge_ends, int frame)
{
  std::vector<ShapeEdge> edges;
  std::vector<Line> lines = drawing_lines(drawing, pixel);
  bool shaped = false;
  /* Each line's own work from the drawing as it is: its curve's places stay put by the others' cuts, which split and
   * take only their own curves' segments. */
  for (const Line &line : lines) {
    const float half = line_half(drawing, line);
    if ((selected_only && !line.selected) || !sweep_nears(sweep, line, half)) {
      continue;
    }
    if (edge_ends && !whole) {
      std::vector<Stretch> gone;
      std::vector<Shaping> shapes;
      if (edge_plan(drawing, line, sweep, half, gone, shapes)) {
        const std::vector<MeshPoint> was = drawing.points;
        cut_stretches(drawing, line, gone, edges, frame, shapes);
        shaped |= points_shaped(was, drawing.points);
      }
      continue;
    }
    const std::vector<Stretch> covered = covered_stretches(drawing, line, sweep, half);
    if (!covered.empty()) {
      cut_stretches(drawing, line, whole ? whole_line(line) : covered, edges, frame);
    }
  }
  edges_take(drawing, edges);
  return !edges.empty() || shaped;
}

/* Where a line `keep` stops is cut: what goes, as stretches of it. */
static std::vector<Stretch> outside_stretches(const VectorDrawing &drawing, const Line &line, const LineKeep &keep,
                                              float half)
{
  const Curve &curve = drawing.curves[size_t(line.curve)];
  const std::vector<LineSample> &samples = line.samples;
  const double end = line.segments;
  const auto within = [&](double at) { return keep.within(sample_at(drawing, curve, at, half).pos); };
  struct Part {
    Stretch s;
    /* How far in, or out, it gets. */
    float most = 0.0f;
    bool in = false;
  };
  std::vector<Part> parts;
  for (size_t i = 0; i < samples.size(); i++) {
    const float d = keep.within(samples[i].pos);
    const bool in = d >= 0.0f;
    if (parts.empty()) {
      parts.push_back({{samples[i].at, samples[i].at}, std::abs(d), in});
      continue;
    }
    if (in != parts.back().in) {
      double a = samples[i - 1].at, b = samples[i].at;
      for (int k = 0; k < 16; k++) {
        const double middle = 0.5 * (a + b);
        ((within(middle) >= 0.0f) == parts.back().in ? a : b) = middle;
      }
      parts.back().s.to = 0.5 * (a + b);
      parts.push_back({{parts.back().s.to, samples[i].at}, 0.0f, in});
    }
    parts.back().s.to = samples[i].at;
    parts.back().most = std::max(parts.back().most, std::abs(d));
  }
  /* A line running along the edge isn't cut to bits: a step out no further than the slack is none, and nor is a bit in. */
  std::vector<Stretch> kept;
  for (const Part &part : parts) {
    if (part.in || part.most <= keep.slack) {
      if (!kept.empty() && kept.back().to == part.s.from) {
        kept.back().to = part.s.to;
      }
      else {
        kept.push_back(part.s);
      }
    }
  }
  std::erase_if(kept, [&](const Stretch &k) {
    return std::none_of(parts.begin(), parts.end(), [&](const Part &p) {
      return p.in && p.most > keep.slack && p.s.from >= k.from && p.s.to <= k.to;
    });
  });
  if (kept.empty() || (kept.size() == 1 && kept[0].from <= 0.0 && kept[0].to >= end)) {
    return {};
  }
  /* Each end made here back along the line to where its cap is covered; where none is within a few widths (a wide line
   * going along the edge), where it comes nearest to it. */
  const auto drawn_back = [&](double from, double to) {
    const LineSample first = sample_at(drawing, curve, from, half);
    const double way = to > from ? 1.0 : -1.0;
    double best = from;
    float best_over = first.half - keep.cover(first.pos), gone = 0.0f;
    if (best_over <= keep.slack * 0.5f) {
      return from;
    }
    LineSample last = first;
    size_t i = 0;
    std::vector<double> places;
    for (const LineSample &s : samples) {
      if ((s.at - from) * way > 0.0 && (to - s.at) * way > 0.0) {
        places.push_back(s.at);
      }
    }
    if (way < 0.0) {
      std::reverse(places.begin(), places.end());
    }
    places.push_back(to);
    for (; i < places.size(); i++) {
      const LineSample s = sample_at(drawing, curve, places[i], half);
      gone += distance(last.pos, s.pos);
      const float over = s.half - keep.cover(s.pos);
      if (over <= keep.slack * 0.5f) {
        double a = last.at, b = s.at;
        for (int k = 0; k < 14; k++) {
          const LineSample middle = sample_at(drawing, curve, 0.5 * (a + b), half);
          (middle.half - keep.cover(middle.pos) <= keep.slack * 0.5f ? b : a) = middle.at;
        }
        return b;
      }
      if (over < best_over) {
        best_over = over;
        best = s.at;
      }
      if (gone > 3.0f * first.half) {
        break;
      }
      last = s;
    }
    return best;
  };
  std::vector<Stretch> ends;
  for (const Stretch &k : kept) {
    const double middle = 0.5 * (k.from + k.to);
    Stretch e = k;
    if (k.from > 0.0) {
      e.from = drawn_back(k.from, middle);
    }
    if (k.to < end) {
      e.to = drawn_back(k.to, middle);
    }
    if (e.to - e.from > 1e-3) {
      ends.push_back(e);
    }
  }
  if (ends.empty()) {
    ends = kept;
  }
  std::vector<Stretch> out;
  double from = 0.0;
  for (const Stretch &k : ends) {
    if (k.from > from) {
      out.push_back({from, k.from});
    }
    from = k.to;
  }
  if (from < end) {
    out.push_back({from, end});
  }
  return out;
}

bool drawing_lines_keep(VectorDrawing &drawing, const std::vector<int> &curves, const LineKeepFind &find, float pixel,
                        bool thin, bool open_fills, int frame, bool bent)
{
  std::vector<ShapeEdge> edges;
  bool shaped = false;
  for (const Line &line : drawing_lines(drawing, pixel)) {
    if (curves.empty() ? !line.selected : std::find(curves.begin(), curves.end(), line.curve) == curves.end()) {
      continue;
    }
    const float half = line_half(drawing, line);
    std::vector<float2> path;
    float widest = 0.0f;
    for (const LineSample &s : line.samples) {
      path.push_back(s.pos);
      widest = std::max(widest, s.half);
    }
    const std::optional<LineKeep> keep = find(path, widest);
    if (!keep) {
      continue;
    }
    std::vector<Stretch> gone;
    std::vector<Shaping> shapes;
    if (thin) {
      const float slack = keep->slack * 0.5f;
      if (!edge_plan(drawing, line, [&](float2 q) { return keep->cover(q) + slack; }, half, gone, shapes)) {
        continue;
      }
      /* What fits only in some other line, never in where the line may be, goes too. */
      const double end = line.segments;
      std::vector<Stretch> all;
      double from = 0.0;
      const auto kept = [&](double to) {
        const bool in = std::any_of(line.samples.begin(), line.samples.end(), [&](const LineSample &s) {
          return s.at >= from && s.at <= to && keep->within(s.pos) > keep->slack;
        });
        if (to > from && !in) {
          all.push_back({from, to});
        }
      };
      for (const Stretch &g : gone) {
        kept(g.from);
        all.push_back(g);
        from = g.to;
      }
      kept(end);
      gone.clear();
      for (const Stretch &g : all) {
        if (!gone.empty() && gone.back().to >= g.from) {
          gone.back().to = g.to;
        }
        else {
          gone.push_back(g);
        }
      }
      /* Nothing of it fits: it stays as it is. */
      if (gone.size() == 1 && gone[0].from <= 0.0 && gone[0].to >= double(line.segments)) {
        continue;
      }
    }
    else {
      gone = outside_stretches(drawing, line, *keep, half);
      if (gone.empty()) {
        continue;
      }
    }
    if (open_fills && !gone.empty()) {
      for (Shape &shape : drawing.shapes) {
        if (std::any_of(shape.edges.begin(), shape.edges.end(), [&](const ShapeEdge &e) { return e.curve == line.curve; })) {
          shape.has_fill = false;
        }
      }
    }
    const std::vector<MeshPoint> was = thin ? drawing.points : std::vector<MeshPoint>();
    cut_stretches(drawing, line, gone, edges, frame, shapes);
    shaped |= thin && points_shaped(was, drawing.points);
  }
  if (edges.empty()) {
    return shaped;
  }
  /* With the points the cuts made: a part may begin at one. */
  drawing_ensure_ids(drawing);
  const std::map<uint64_t, int> parts = drawing_point_parts(drawing);
  edges_take(drawing, edges);
  drawing_open_end_handles_clear(drawing);
  drawing_shapes_split(drawing, parts, bent);
  return true;
}

std::vector<std::vector<float2>> drawing_line_paths(const VectorDrawing &drawing, float pixel)
{
  std::vector<std::vector<float2>> paths;
  for (const Line &line : drawing_lines(drawing, pixel)) {
    std::vector<float2> path;
    for (const LineSample &s : line.samples) {
      path.push_back(s.pos);
    }
    paths.push_back(std::move(path));
  }
  return paths;
}

/* Where two pieces of line cross: how far along `a0`-`a1`. */
static bool pieces_cross(float2 a0, float2 a1, float2 b0, float2 b1, float *r_t)
{
  const float2 d = a1 - a0, e = b1 - b0;
  const float den = cross(d, e);
  if (std::abs(den) < 1e-14f) {
    return false;
  }
  const float2 f = b0 - a0;
  const float t = cross(f, e) / den, u = cross(f, d) / den;
  *r_t = t;
  return t >= 0.0f && t <= 1.0f && u >= 0.0f && u <= 1.0f;
}

/* Where `line` crosses another line, or itself, or where another's end meets it, in order along it. */
static std::vector<double> line_crossings(const Line &line, const std::vector<Line> &lines,
                                          const std::vector<std::vector<float2>> &others, float pixel)
{
  std::vector<double> at;
  const std::vector<LineSample> &a = line.samples;
  const auto against = [&](const std::function<float2(size_t)> &point, size_t count, bool self, float2 lo, float2 hi) {
    if (lo.x > line.hi.x || hi.x < line.lo.x || lo.y > line.hi.y || hi.y < line.lo.y) {
      return;
    }
    for (size_t i = 0; i + 1 < a.size(); i++) {
      const float2 p = a[i].pos, q = a[i + 1].pos;
      const float2 box_lo(std::min(p.x, q.x), std::min(p.y, q.y)), box_hi(std::max(p.x, q.x), std::max(p.y, q.y));
      for (size_t j = 0; j + 1 < count; j++) {
        /* A line doesn't cross itself where it runs on, nor round its own join. */
        if (self && (j + 2 > i && j < i + 2)) {
          continue;
        }
        if (self && line.closed && ((i == 0 && j + 2 == count) || (j == 0 && i + 2 == a.size()))) {
          continue;
        }
        const float2 b0 = point(j), b1 = point(j + 1);
        if (std::max(b0.x, b1.x) < box_lo.x || std::min(b0.x, b1.x) > box_hi.x || std::max(b0.y, b1.y) < box_lo.y ||
            std::min(b0.y, b1.y) > box_hi.y)
        {
          continue;
        }
        float t = 0.0f;
        if (pieces_cross(p, q, b0, b1, &t)) {
          at.push_back(a[i].at + (a[i + 1].at - a[i].at) * t);
        }
      }
    }
  };
  /* An end stopping on this line, as a T: it reaches only so far, and needn't cross to meet it. */
  const auto end_meets = [&](float2 end) {
    float best = 1e30f;
    double place = 0.0;
    for (size_t i = 0; i + 1 < a.size(); i++) {
      float t = 0.0f;
      const float d = distance_to_segment(end, a[i].pos, a[i + 1].pos, &t);
      if (d < best) {
        best = d;
        place = a[i].at + (a[i + 1].at - a[i].at) * t;
      }
    }
    float half = 0.0f;
    for (const LineSample &s : a) {
      half = std::max(half, s.half);
    }
    if (best <= half + pixel * 1.5f) {
      at.push_back(place);
    }
  };
  for (const Line &other : lines) {
    const bool self = other.curve == line.curve;
    against([&](size_t i) { return other.samples[i].pos; }, other.samples.size(), self, other.lo, other.hi);
    if (!self && !other.closed) {
      end_meets(other.samples.front().pos);
      end_meets(other.samples.back().pos);
    }
  }
  for (const std::vector<float2> &path : others) {
    float2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
    for (const float2 &p : path) {
      lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
      hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
    against([&](size_t i) { return path[i]; }, path.size(), false, lo, hi);
  }
  std::sort(at.begin(), at.end());
  at.erase(std::unique(at.begin(), at.end(), [](double x, double y) { return std::abs(x - y) < 1e-3; }), at.end());
  return at;
}

bool drawing_lines_trim(VectorDrawing &drawing, const InkSweep &sweep, const std::vector<std::vector<float2>> &others,
                        float pixel, bool selected_only, int frame)
{
  const std::vector<Line> lines = drawing_lines(drawing, pixel);
  /* All worked out first: a cut changes the line it is on, which the others' crossings go by. */
  std::vector<std::pair<const Line *, std::vector<Stretch>>> cuts;
  for (const Line &line : lines) {
    const float half = line_half(drawing, line);
    if ((selected_only && !line.selected) || !sweep_nears(sweep, line, half)) {
      continue;
    }
    const std::vector<Stretch> touched = covered_stretches(drawing, line, sweep, half);
    if (touched.empty()) {
      continue;
    }
    const std::vector<double> crossings = line_crossings(line, lines, others, pixel);
    const double end = line.segments;
    std::vector<Stretch> pieces;
    if (crossings.empty()) {
      pieces = line.closed ? whole_line(line) : std::vector<Stretch>{{0.0, end}};
    }
    for (const Stretch &s : touched) {
      if (crossings.empty()) {
        break;
      }
      /* Out to the crossings either side of what was touched. */
      const auto after = std::lower_bound(crossings.begin(), crossings.end(), s.to);
      auto before = std::upper_bound(crossings.begin(), crossings.end(), s.from);
      const bool has_after = after != crossings.end(), has_before = before != crossings.begin();
      const double from = has_before ? *--before : 0.0, to = has_after ? *after : end;
      pieces.push_back({from, to});
      /* Round a closed line's join, to the crossing the other side of it. */
      if (line.closed && !has_before) {
        pieces.push_back({crossings.back(), end});
      }
      if (line.closed && !has_after) {
        pieces.push_back({0.0, crossings.front()});
      }
    }
    cuts.push_back({&line, std::move(pieces)});
  }
  std::vector<ShapeEdge> edges;
  for (auto &[line, pieces] : cuts) {
    cut_stretches(drawing, *line, std::move(pieces), edges, frame);
  }
  edges_take(drawing, edges);
  return !edges.empty();
}

void drawing_trim_overshoots(VectorDrawing &drawing, int curve, float reach, float pixel)
{
  const std::vector<Line> lines = drawing_lines(drawing, pixel);
  const auto line = std::find_if(lines.begin(), lines.end(), [&](const Line &l) { return l.curve == curve; });
  if (line == lines.end() || line->closed) {
    return;
  }
  const std::vector<double> crossings = line_crossings(*line, lines, {}, pixel);
  if (crossings.empty()) {
    return;
  }
  /* How long a line it is from one place on it to another. */
  const auto length_between = [&](double from, double to) {
    float total = 0.0f;
    for (size_t i = 0; i + 1 < line->samples.size(); i++) {
      if (line->samples[i].at >= from && line->samples[i + 1].at <= to) {
        total += distance(line->samples[i].pos, line->samples[i + 1].pos);
      }
    }
    return total;
  };
  const double end = line->segments;
  const float head = length_between(0.0, crossings.front()), tail = length_between(crossings.back(), end);
  std::vector<Stretch> pieces;
  /* With one crossing, the line is what is on the longer side of it. */
  const bool one = crossings.size() == 1;
  if (head <= reach && (!one || head <= tail)) {
    pieces.push_back({0.0, crossings.front()});
  }
  if (tail <= reach && (!one || tail < head)) {
    pieces.push_back({crossings.back(), end});
  }
  std::vector<ShapeEdge> edges;
  cut_stretches(drawing, *line, std::move(pieces), edges, 0);
  edges_take(drawing, edges);
}

}  // namespace oanim
