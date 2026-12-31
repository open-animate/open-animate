#include "data/line_connect.hh"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <set>

namespace oanim {

/* Ends this near each other (or half as near as their lines are wide) touch: two pixels on a 1080 high frame. */
static constexpr float TOUCH_LEAST = 0.004f;
/* A line's own ends join only over a gap this share of its length at most: a short straight stroke isn't a loop. */
static constexpr float CLOSE_SHARE = 1.0f / 3.0f;
/* The most of a line an overshoot's tail can be. */
static constexpr float TAIL_SHARE = 0.4f;

namespace {

/* A place along a line near one of its ends: the segment plus how far along that. */
struct TailPlace {
  float2 pos;
  double at = 0.0;
  /* How far from the end along the line, as shown. */
  float along = 0.0f;
};

struct LooseEnd {
  int curve = 0;
  bool at_end = false;
  uint64_t point = 0;
  uint64_t parent = 0;
  float2 pos;
  float width = 0.0f;
  /* The line's length, as shown. */
  float length = 0.0f;
  /* From the end inward, as far as an overshoot's tail can reach. */
  std::vector<TailPlace> tail;
};

struct Pair {
  int a = 0, b = 0;
  float cost = 0.0f;
  bool touch = false;
  bool crosses = false;
  /* Where on each line they cross. */
  double at_a = 0.0, at_b = 0.0;
};

}  // namespace

/* How long `v` shows. */
static float length_shown(const LineConnect &how, float2 v)
{
  const float here = length(how.shown.apply_vector(v));
  return how.either_side ? std::min(here, length(how.shown.apply_vector({-v.x, v.y}))) : here;
}

/* Where the tails of two ends cross, the crossing nearest the ends of all; false when they don't. */
static bool tails_cross(const VectorDrawing &drawing, const LooseEnd &a, const LooseEnd &b, Pair &r_pair)
{
  float best = 1e30f;
  for (size_t i = 0; i + 1 < a.tail.size(); i++) {
    const TailPlace &a0 = a.tail[i], &a1 = a.tail[i + 1];
    for (size_t j = 0; j + 1 < b.tail.size(); j++) {
      const TailPlace &b0 = b.tail[j], &b1 = b.tail[j + 1];
      if (std::max(b0.pos.x, b1.pos.x) < std::min(a0.pos.x, a1.pos.x) ||
          std::min(b0.pos.x, b1.pos.x) > std::max(a0.pos.x, a1.pos.x) ||
          std::max(b0.pos.y, b1.pos.y) < std::min(a0.pos.y, a1.pos.y) ||
          std::min(b0.pos.y, b1.pos.y) > std::max(a0.pos.y, a1.pos.y))
      {
        continue;
      }
      const float2 d = a1.pos - a0.pos, e = b1.pos - b0.pos, f = b0.pos - a0.pos;
      const float den = cross(d, e);
      if (std::abs(den) < 1e-14f) {
        continue;
      }
      const float t = cross(f, e) / den, u = cross(f, d) / den;
      if (t < 0.0f || t > 1.0f || u < 0.0f || u > 1.0f) {
        continue;
      }
      const float tail = std::max(a0.along + (a1.along - a0.along) * t, b0.along + (b1.along - b0.along) * u);
      if (tail < best) {
        best = tail;
        r_pair.at_a = a0.at + (a1.at - a0.at) * t;
        r_pair.at_b = b0.at + (b1.at - b0.at) * u;
      }
    }
  }
  if (best > 1e29f) {
    return false;
  }
  r_pair.cost = best;
  /* The samples' crossing is near the curves' own: Newton's method takes both places onto it. */
  const auto place = [&](const LooseEnd &end, double at, float2 &r_pos, float2 &r_way) {
    const Curve &curve = drawing.curves[size_t(end.curve)];
    const int segment = std::clamp(int(at), 0, curve.segment_count() - 1);
    float2 c[4];
    curve_segment_bezier(drawing, curve, segment, c);
    const float t = float(at - segment), u = 1.0f - t;
    r_pos = bezier_eval(c, t);
    r_way = ((c[1] - c[0]) * (u * u) + (c[2] - c[1]) * (2.0f * u * t) + (c[3] - c[2]) * (t * t)) * 3.0f;
  };
  for (int step = 0; step < 4; step++) {
    float2 pa, da, pb, db;
    place(a, r_pair.at_a, pa, da);
    place(b, r_pair.at_b, pb, db);
    const float den = cross(da, db);
    if (std::abs(den) < 1e-12f) {
      break;
    }
    const double next_a = r_pair.at_a + double(cross(pb - pa, db) / den);
    const double next_b = r_pair.at_b + double(cross(pb - pa, da) / den);
    if (int(next_a) != int(r_pair.at_a) || int(next_b) != int(r_pair.at_b) || next_a < 0.0 || next_b < 0.0) {
      break;
    }
    r_pair.at_a = next_a;
    r_pair.at_b = next_b;
  }
  return true;
}

/* The loose ends of `shapes`' open lines. */
static std::vector<LooseEnd> loose_ends(const VectorDrawing &drawing, const std::set<uint64_t> &shapes,
                                        const LineConnect &how)
{
  std::vector<int> uses(drawing.points.size(), 0);
  for (const Curve &curve : drawing.curves) {
    for (const CurvePoint &cp : curve.points) {
      uses[size_t(cp.point)]++;
    }
  }
  struct On {
    bool any = false;
    uint64_t parent = 0;
    float width = 0.0f;
  };
  std::map<std::pair<int, int>, On> on;
  for (const Shape &shape : drawing.shapes) {
    if (!shapes.contains(shape.id)) {
      continue;
    }
    for (const ShapeEdge &e : shape.edges) {
      On &o = on[{e.curve, e.segment}];
      o.any = true;
      o.parent = shape.parent;
      o.width = std::max(o.width, shape.has_outline ? shape.style.line_width : 0.0f);
    }
  }
  const float scale = std::sqrt(std::abs(cross(how.shown.apply_vector({1.0f, 0.0f}), how.shown.apply_vector({0.0f, 1.0f}))));
  std::vector<LooseEnd> ends;
  for (int c = 0; c < int(drawing.curves.size()); c++) {
    const Curve &curve = drawing.curves[size_t(c)];
    const int segments = curve.segment_count();
    if (curve.closed || segments < 1) {
      continue;
    }
    const auto first = on.find({c, 0}), last = on.find({c, segments - 1});
    const bool loose[2] = {first != on.end() && uses[size_t(curve.points.front().point)] == 1,
                           last != on.end() && uses[size_t(curve.points.back().point)] == 1};
    if (!loose[0] && !loose[1]) {
      continue;
    }
    std::vector<TailPlace> places;
    for (int s = 0; s < segments; s++) {
      float2 ctrl[4];
      curve_segment_bezier(drawing, curve, s, ctrl);
      constexpr int STEPS = 24;
      for (int k = s == 0 ? 0 : 1; k <= STEPS; k++) {
        TailPlace p;
        p.pos = bezier_eval(ctrl, float(k) / STEPS);
        p.at = s + double(k) / STEPS;
        p.along = places.empty() ? 0.0f : places.back().along + length_shown(how, p.pos - places.back().pos);
        places.push_back(p);
      }
    }
    const float total = places.back().along;
    for (const bool at_end : {false, true}) {
      if (!loose[at_end ? 1 : 0]) {
        continue;
      }
      const MeshPoint &point = drawing.points[size_t(at_end ? curve.points.back().point : curve.points.front().point)];
      const On &o = at_end ? last->second : first->second;
      LooseEnd end;
      end.curve = c;
      end.at_end = at_end;
      end.point = point.id;
      end.parent = o.parent;
      end.pos = point.pos;
      end.width = o.width * scale;
      end.length = total;
      if (how.trim) {
        const float reach = std::min(how.max_gap, total * TAIL_SHARE);
        for (size_t i = 0; i < places.size(); i++) {
          TailPlace p = places[at_end ? places.size() - 1 - i : i];
          p.along = at_end ? total - p.along : p.along;
          if (p.along > reach) {
            break;
          }
          end.tail.push_back(p);
        }
      }
      ends.push_back(std::move(end));
    }
  }
  return ends;
}

/* The way out of a line at one of its ends (a length of 1; nothing for a line with no length). */
static float2 end_way(const VectorDrawing &drawing, int c, bool at_end)
{
  const Curve &curve = drawing.curves[size_t(c)];
  float2 ctrl[4];
  curve_segment_bezier(drawing, curve, at_end ? curve.segment_count() - 1 : 0, ctrl);
  if (!at_end) {
    std::swap(ctrl[0], ctrl[3]);
    std::swap(ctrl[1], ctrl[2]);
  }
  for (int k = 2; k >= 0; k--) {
    const float2 way = ctrl[3] - ctrl[k];
    if (length(way) > 1e-6f) {
      return way / length(way);
    }
  }
  return {};
}

/* Each end's mirror image among them (itself, on a line along the axis), -1 for one that has none. */
static std::vector<int> end_images(const VectorDrawing &drawing, const std::vector<LooseEnd> &ends)
{
  /* Where an end is, and the point its line comes from (setup pose). */
  const auto places = [&](const LooseEnd &end) {
    const std::vector<CurvePoint> &on = drawing.curves[size_t(end.curve)].points;
    const size_t last = on.size() - 1;
    return std::pair(point_setup_pos(drawing.points[size_t(on[end.at_end ? last : 0].point)]),
                     point_setup_pos(drawing.points[size_t(on[end.at_end ? last - 1 : 1].point)]));
  };
  std::vector<int> image(ends.size(), -1);
  for (size_t i = 0; i < ends.size(); i++) {
    const Curve &curve = drawing.curves[size_t(ends[i].curve)];
    const int other = drawing_find_mirror_point(
        drawing, ends[i].at_end ? curve.points.back().point : curve.points.front().point, true, false);
    if (other >= 0) {
      const auto there = std::find_if(ends.begin(), ends.end(), [&](const LooseEnd &end) {
        return end.point == drawing.points[size_t(other)].id;
      });
      image[i] = there != ends.end() ? int(there - ends.begin()) : -1;
      continue;
    }
    /* On the axis: the end there whose line comes from the other side (a line along the axis: its own). */
    constexpr float NEAR = 3e-4f;
    const auto [at, from] = places(ends[i]);
    for (size_t k = 0; k < ends.size() && image[i] < 0; k++) {
      const size_t j = (i + k) % ends.size();
      const auto [its, came] = places(ends[j]);
      if (distance(its, {-at.x, at.y}) <= NEAR && distance(came, {-from.x, from.y}) <= NEAR) {
        image[i] = int(j);
      }
    }
  }
  std::vector<int> both = image;
  for (size_t i = 0; i < ends.size(); i++) {
    if (image[i] >= 0 && image[size_t(image[i])] != int(i)) {
      both[i] = -1;
    }
  }
  return both;
}

static void channel_scale(Channel<float> &ch, float k)
{
  ch.last *= k;
  ch.from_action_bones *= k;
  ch.fix_between *= k;
  const auto scale = [&](std::vector<Key<float>> &keys) {
    for (Key<float> &key : keys) {
      key.value *= k;
      key.rest *= k;
    }
  };
  scale(ch.keys);
  if (!ch.actions.empty()) {
    for (auto &[name, keys] : ch.actions.writable()) {
      scale(keys);
    }
  }
  if (!ch.action_setup.empty()) {
    for (auto &[name, key] : ch.action_setup.writable()) {
      key.value *= k;
      key.rest *= k;
    }
  }
}

static int point_index(const VectorDrawing &drawing, uint64_t id)
{
  for (size_t i = 0; i < drawing.points.size(); i++) {
    if (drawing.points[i].id == id) {
      return int(i);
    }
  }
  return -1;
}

LineConnected drawing_lines_connect(VectorDrawing &drawing, const std::vector<uint64_t> &shapes, const LineConnect &how)
{
  LineConnected result;
  VectorDrawing work = drawing;
  drawing_ensure_ids(work);
  /* Handles still worked out from their neighbours would change with the new ones: they keep how they show. */
  drawing_init_handles(work);
  const std::set<uint64_t> picked(shapes.begin(), shapes.end());
  const std::vector<LooseEnd> ends = loose_ends(work, picked, how);
  {
    std::set<int> lines;
    for (const LooseEnd &end : ends) {
      lines.insert(end.curve);
      result.ends.push_back(end.point);
    }
    result.lines = int(lines.size());
    result.loose = int(ends.size());
  }

  std::vector<Pair> pairs;
  for (int i = 0; i < int(ends.size()); i++) {
    for (int j = i + 1; j < int(ends.size()); j++) {
      const LooseEnd &a = ends[size_t(i)], &b = ends[size_t(j)];
      if (a.parent != b.parent) {
        continue;
      }
      const float gap = length_shown(how, b.pos - a.pos);
      const bool own = a.curve == b.curve;
      if (gap > how.max_gap && (!own || gap <= CLOSE_SHARE * a.length)) {
        result.nearest = result.nearest < 0.0f ? gap : std::min(result.nearest, gap);
      }
      Pair pair;
      pair.a = i;
      pair.b = j;
      pair.touch = gap <= std::min(how.max_gap, std::max(TOUCH_LEAST, 0.25f * (a.width + b.width)));
      if (!pair.touch && how.trim && gap <= 2.0f * how.max_gap && tails_cross(work, a, b, pair)) {
        pair.crosses = true;
        pair.cost = std::min(pair.cost, gap);
        pairs.push_back(pair);
        continue;
      }
      if (gap <= how.max_gap) {
        pair.cost = gap;
        pairs.push_back(pair);
      }
    }
  }
  std::stable_sort(pairs.begin(), pairs.end(), [](const Pair &a, const Pair &b) { return a.cost < b.cost; });
  /* Mirrored: each pair's image, joined with it (-1: it has none of its own). */
  std::vector<int> image_of(pairs.size(), -1);
  if (how.mirrored) {
    const std::vector<int> images = end_images(work, ends);
    const auto image = [&](const Pair &pair) {
      const int a = images[size_t(pair.a)], b = images[size_t(pair.b)];
      return a < 0 || b < 0 ? std::pair(-1, -1) : std::pair(std::min(a, b), std::max(a, b));
    };
    /* One end the same and the other not: only one of the two could be. */
    std::erase_if(pairs, [&](const Pair &pair) {
      const auto [a, b] = image(pair);
      return a >= 0 && (a == pair.a || a == pair.b) != (b == pair.a || b == pair.b);
    });
    std::map<std::pair<int, int>, int> at;
    for (int k = 0; k < int(pairs.size()); k++) {
      at[{pairs[size_t(k)].a, pairs[size_t(k)].b}] = k;
    }
    for (int k = 0; k < int(pairs.size()); k++) {
      const auto found = at.find(image(pairs[size_t(k)]));
      image_of[size_t(k)] = found != at.end() && found->second != k ? found->second : -1;
    }
  }

  /* Which lines are joined so far (union-find by curve), and how long each run of them is. */
  std::vector<int> up(work.curves.size());
  std::iota(up.begin(), up.end(), 0);
  std::vector<float> long_as(work.curves.size(), 0.0f);
  for (const LooseEnd &end : ends) {
    long_as[size_t(end.curve)] = end.length;
  }
  const auto find = [&](int c) {
    while (up[size_t(c)] != c) {
      c = up[size_t(c)];
    }
    return c;
  };
  std::vector<bool> used(ends.size(), false);
  std::vector<Pair> chosen;
  std::set<int> closing;
  const auto choose = [&](const Pair &pair) {
    used[size_t(pair.a)] = used[size_t(pair.b)] = true;
    chosen.push_back(pair);
  };
  const auto free = [&](const Pair &pair) { return !used[size_t(pair.a)] && !used[size_t(pair.b)]; };
  const auto run_ends = [&](const Pair &pair) {
    const int a = find(ends[size_t(pair.a)].curve), b = find(ends[size_t(pair.b)].curve);
    return std::pair(std::min(a, b), std::max(a, b));
  };
  std::vector<int> all_pairs(pairs.size()), own_ends;
  std::iota(all_pairs.begin(), all_pairs.end(), 0);
  for (int pass = 0; pass < 2; pass++) {
    for (const int k : pass == 0 ? all_pairs : own_ends) {
      const Pair &pair = pairs[size_t(k)];
      if (!free(pair)) {
        continue;
      }
      const int a = find(ends[size_t(pair.a)].curve), b = find(ends[size_t(pair.b)].curve);
      const float gap = length_shown(how, ends[size_t(pair.b)].pos - ends[size_t(pair.a)].pos);
      if (a != b) {
        const Pair *image = image_of[size_t(k)] >= 0 && free(pairs[size_t(image_of[size_t(k)])]) ?
                                &pairs[size_t(image_of[size_t(k)])] :
                                nullptr;
        /* Its image joins the same two lines at their other ends: both or neither. */
        const bool round = image && run_ends(*image) == run_ends(pair);
        const float all_long = long_as[size_t(a)] + long_as[size_t(b)] + gap;
        if (round && gap > CLOSE_SHARE * all_long) {
          continue;
        }
        up[size_t(b)] = a;
        long_as[size_t(a)] = all_long;
        choose(pair);
        if (round) {
          closing.insert(a);
          choose(*image);
          result.closed++;
        }
        else if (image) {
          const auto [c, d] = run_ends(*image);
          if (c != d) {
            up[size_t(d)] = c;
            long_as[size_t(c)] += long_as[size_t(d)] + length_shown(how, ends[size_t(image->b)].pos - ends[size_t(image->a)].pos);
            choose(*image);
          }
        }
        /* (Lines that run on into others now: a pair put off as one line's own ends stays that.) */
        continue;
      }
      if (gap > CLOSE_SHARE * long_as[size_t(a)]) {
        continue;
      }
      if (pass == 0 && !pair.touch) {
        own_ends.push_back(k);
        continue;
      }
      closing.insert(a);
      choose(pair);
      result.closed++;
    }
  }
  if (chosen.empty()) {
    return result;
  }

  /* The look, and each line's width beside it: the joined line is as wide as the widest, each point its own share. A
   * material's width is every shape's that has it, so it stays. */
  std::set<uint64_t> joining;
  {
    std::set<int> curves;
    for (const Pair &pair : chosen) {
      curves.insert(ends[size_t(pair.a)].curve);
      curves.insert(ends[size_t(pair.b)].curve);
    }
    result.joined = int(curves.size());
    /* Lines that cross at a point they share already are joined there, with whatever else runs through it. */
    std::set<int> crossed;
    for (const Pair &pair : chosen) {
      for (const auto &[end, at] : {std::pair(pair.a, pair.at_a), std::pair(pair.b, pair.at_b)}) {
        if (pair.crosses && std::abs(at - std::round(at)) < 1e-3) {
          crossed.insert(work.curves[size_t(ends[size_t(end)].curve)].points[size_t(std::round(at))].point);
        }
      }
    }
    for (const Shape &shape : work.shapes) {
      if (std::any_of(shape.edges.begin(), shape.edges.end(), [&](const ShapeEdge &e) {
            int a, b;
            curve_segment_points(work.curves[size_t(e.curve)], e.segment, &a, &b);
            return (picked.contains(shape.id) && curves.contains(e.curve)) || crossed.contains(a) || crossed.contains(b);
          }))
      {
        joining.insert(shape.id);
      }
    }
  }
  /* The shapes that become one: those of each run of lines, and of runs a shape has lines in both of. */
  std::map<int, std::vector<int>> runs;
  {
    std::vector<int> run_of(work.curves.size());
    for (size_t c = 0; c < run_of.size(); c++) {
      run_of[c] = find(int(c));
    }
    const auto each = [&](const auto &f) {
      for (int s = 0; s < int(work.shapes.size()); s++) {
        if (joining.contains(work.shapes[size_t(s)].id)) {
          f(s, work.shapes[size_t(s)]);
        }
      }
    };
    each([&](int, const Shape &shape) {
      const int into = run_of[size_t(shape.edges.front().curve)];
      for (const ShapeEdge &e : shape.edges) {
        std::replace(run_of.begin(), run_of.end(), int(run_of[size_t(e.curve)]), into);
      }
    });
    /* And of runs that have points of one another's already: all on them become one shape (drawing_shapes_join). */
    const std::map<uint64_t, int> parts = drawing_point_parts(work);
    std::map<std::pair<uint64_t, int>, int> on_part;
    each([&](int, const Shape &shape) {
      for (const ShapeEdge &e : shape.edges) {
        int a, b;
        curve_segment_points(work.curves[size_t(e.curve)], e.segment, &a, &b);
        const auto part = parts.find(work.points[size_t(a)].id);
        if (part != parts.end()) {
          const int first = on_part.try_emplace({shape.parent, part->second}, e.curve).first->second;
          std::replace(run_of.begin(), run_of.end(), int(run_of[size_t(e.curve)]), int(run_of[size_t(first)]));
        }
      }
    });
    each([&](int s, const Shape &shape) { runs[run_of[size_t(shape.edges.front().curve)]].push_back(s); });
  }
  /* The shape whose look a run's takes: the one asked for, or its image on the other side. */
  const auto look_in = [&](const std::vector<int> &members) {
    const bool has = std::any_of(members.begin(), members.end(),
                                 [&](int s) { return work.shapes[size_t(s)].id == how.look; });
    return has || how.look_image == 0 ? how.look : how.look_image;
  };
  std::map<uint64_t, bool> had_fill;
  std::map<uint64_t, float> width_of;
  std::set<uint64_t> scaled, by_image;
  for (const auto &[root, members] : runs) {
    const uint64_t wanted = look_in(members);
    const Shape *look = nullptr;
    float widest = 0.0f;
    bool filled = false;
    for (const int s : members) {
      const Shape &shape = work.shapes[size_t(s)];
      if (shape.has_outline && (!look || shape.id == wanted)) {
        look = &shape;
      }
      widest = std::max(widest, shape.has_outline ? shape.style.line_width : 0.0f);
      filled |= shape.has_fill;
    }
    const float width = look && look->material != 0 ? look->style.line_width : widest;
    if (wanted == how.look_image && wanted != 0) {
      for (const int s : members) {
        by_image.insert(work.shapes[size_t(s)].id);
      }
    }
    for (const int s : members) {
      const Shape &shape = work.shapes[size_t(s)];
      had_fill[shape.id] = filled;
      width_of[shape.id] = width;
      if (!shape.has_outline || !(width > 0.0f) || shape.style.line_width == width) {
        continue;
      }
      const float share = shape.style.line_width / width;
      for (const ShapeEdge &e : shape.edges) {
        int ab[2];
        curve_segment_points(work.curves[size_t(e.curve)], e.segment, &ab[0], &ab[1]);
        for (const int p : ab) {
          MeshPoint &point = work.points[size_t(p)];
          if (scaled.insert(point.id).second) {
            point.radius *= share;
            channel_scale(point.radius_keys, share);
          }
        }
      }
    }
  }

  /* The overshoots' tails: each line split at its crossings at once (its places are the line's as it was), then the
   * segments past them taken. An end's point is then the crossing's. */
  std::vector<uint64_t> end_point(ends.size());
  for (size_t i = 0; i < ends.size(); i++) {
    end_point[i] = ends[i].point;
  }
  std::map<int, std::vector<std::pair<double, int>>> cuts;
  for (const Pair &pair : chosen) {
    if (pair.crosses) {
      cuts[ends[size_t(pair.a)].curve].push_back({pair.at_a, pair.a});
      cuts[ends[size_t(pair.b)].curve].push_back({pair.at_b, pair.b});
    }
  }
  std::vector<ShapeEdge> tails;
  for (auto &[c, places] : cuts) {
    std::sort(places.begin(), places.end());
    std::vector<SegmentSplits> splits;
    std::vector<int> new_for;
    for (auto &[at, end] : places) {
      const double whole = std::round(at);
      if (std::abs(at - whole) < 1e-3) {
        end_point[size_t(end)] = work.points[size_t(work.curves[size_t(c)].points[size_t(whole)].point)].id;
        continue;
      }
      if (splits.empty() || splits.back().segment != int(at)) {
        splits.push_back({int(at), {}});
      }
      splits.back().t.push_back(float(at - int(at)));
      new_for.push_back(end);
    }
    const std::vector<int> made = drawing_split_segments(work, c, splits);
    drawing_ensure_ids(work);
    for (size_t i = 0; i < made.size() && i < new_for.size(); i++) {
      end_point[size_t(new_for[i])] = work.points[size_t(made[i])].id;
    }
    const Curve &curve = work.curves[size_t(c)];
    /* (By how far along the line each cut is: a line that crosses itself at a point of its own is on that point twice.) */
    int before = 0;
    for (const auto &[at, end] : places) {
      const bool there = std::abs(at - std::round(at)) < 1e-3;
      const int k = (there ? int(std::round(at)) : int(at) + 1) + before;
      before += there ? 0 : 1;
      const bool at_end = ends[size_t(end)].at_end;
      for (int s = at_end ? k : 0; s < (at_end ? curve.segment_count() : k); s++) {
        tails.push_back({c, s});
      }
    }
  }
  if (!tails.empty()) {
    drawing_delete_edges(work, tails);
  }

  /* A loop needs points enough to go round: a line of one or two segments gets some along it, where it already runs. */
  const auto curve_at = [&](uint64_t point, bool &r_at_end) {
    const CurveEnd end = drawing_curve_end_at(work, point_index(work, point));
    r_at_end = end.at_end;
    return end.curve;
  };
  for (size_t i = 0; i < ends.size(); i++) {
    if (!used[i] || !closing.contains(find(ends[i].curve))) {
      continue;
    }
    bool at_end;
    const int c = curve_at(end_point[i], at_end);
    if (c < 0) {
      continue;
    }
    const int count = int(work.curves[size_t(c)].points.size());
    if (count == 2) {
      drawing_split_segments(work, c, {{0, {1.0f / 3.0f, 2.0f / 3.0f}}});
    }
    else if (count == 3 && how.mirrored) {
      /* (One would be on one side only.) */
      drawing_split_segments(work, c, {{0, {0.5f}}, {1, {0.5f}}});
    }
    else if (count == 3) {
      drawing_split_segments(work, c, {{0, {0.5f}}});
    }
  }
  drawing_ensure_ids(work);

  /* The joins: a gap's segment is a line of its own first, its ends on the lines' ends and in the shape of the first, so
   * that every join is ends merged into one point. */
  std::vector<std::vector<int>> groups;
  std::set<uint64_t> joints;
  for (const Pair &pair : chosen) {
    const int a = point_index(work, end_point[size_t(pair.a)]), b = point_index(work, end_point[size_t(pair.b)]);
    joints.insert({end_point[size_t(pair.a)], end_point[size_t(pair.b)]});
    if (pair.touch || pair.crosses) {
      groups.push_back({a, b});
      continue;
    }
    bool a_at_end, b_at_end;
    const int ca = curve_at(end_point[size_t(pair.a)], a_at_end), cb = curve_at(end_point[size_t(pair.b)], b_at_end);
    const float2 pa = work.points[size_t(a)].pos, pb = work.points[size_t(b)].pos, across = pb - pa;
    const float far = length(across);
    /* A third of the gap long, as a smooth curve's handles are; shorter where the line was going away from the other, so
     * it turns without swinging out. */
    const auto handle = [&](int c, bool at_end, float2 toward) {
      const float2 way = end_way(work, c, at_end);
      const float along = length(way) > 0.0f ? dot(way, toward / far) : 1.0f;
      return length(way) > 0.0f ? way * (far / 3.0f * (0.4f + 0.6f * std::max(along, 0.0f))) : toward / 3.0f;
    };
    Curve bridge;
    bridge.points.resize(2);
    bridge.points[0].aligned = bridge.points[1].aligned = true;
    curve_point_set_handles(bridge.points[0], {}, handle(ca, a_at_end, across));
    curve_point_set_handles(bridge.points[1], handle(cb, b_at_end, -across), {});
    const int end_segment = a_at_end ? work.curves[size_t(ca)].segment_count() - 1 : 0;
    bridge.points[0].point = drawing_add_point(work, pa);
    bridge.points[1].point = drawing_add_point(work, pb);
    groups.push_back({a, bridge.points[0].point});
    groups.push_back({b, bridge.points[1].point});
    const int made = int(work.curves.size());
    for (Shape &shape : work.shapes) {
      if (picked.contains(shape.id) && std::find(shape.edges.begin(), shape.edges.end(), ShapeEdge{ca, end_segment}) !=
                                           shape.edges.end())
      {
        shape.edges.push_back({made, 0});
      }
    }
    work.curves.push_back(std::move(bridge));
  }
  drawing_ensure_ids(work);
  drawing_merge_points(work, groups);
  result.joins = int(chosen.size());

  /* The shapes on the points joined, and only those, become one. */
  std::set<uint64_t> image_joints;
  for (const Shape &shape : work.shapes) {
    for (const ShapeEdge &e : by_image.contains(shape.id) ? shape.edges : std::vector<ShapeEdge>()) {
      int a, b;
      curve_segment_points(work.curves[size_t(e.curve)], e.segment, &a, &b);
      image_joints.insert({work.points[size_t(a)].id, work.points[size_t(b)].id});
    }
  }
  for (const bool image : {false, true}) {
    if (image && image_joints.empty()) {
      continue;
    }
    for (MeshPoint &p : work.points) {
      p.selected = joints.contains(p.id) && image_joints.contains(p.id) == image;
    }
    drawing_shapes_join(work, image ? how.look_image : how.look, true);
  }
  for (Shape &shape : work.shapes) {
    if (!joining.contains(shape.id)) {
      continue;
    }
    result.shapes.push_back(shape.id);
    if (shape.has_outline && shape.material == 0 && width_of[shape.id] > 0.0f) {
      shape.style.line_width = width_of[shape.id];
    }
    const std::vector<Shape> parts = shape_runs(work, shape);
    const bool round = !parts.empty() && std::all_of(parts.begin(), parts.end(), [&](const Shape &run) {
      std::vector<OrientedEdge> chain;
      bool closed = false;
      return shape_chain(work, run, chain, &closed) && closed;
    });
    shape.has_fill = had_fill[shape.id] || (how.fill && round);
  }
  result.ends.clear();
  for (size_t i = 0; i < ends.size(); i++) {
    if (!used[i]) {
      result.ends.push_back(ends[i].point);
    }
  }
  result.loose = int(result.ends.size());
  drawing = std::move(work);
  return result;
}

}  // namespace oanim
