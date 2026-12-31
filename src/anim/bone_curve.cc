#include "anim/bone_curve.hh"

#include <algorithm>
#include <cmath>

#include "anim/controller.hh"
#include "data/bones.hh"

namespace oanim {

static float wrap_angle(float a)
{
  return std::atan2(std::sin(a), std::cos(a));
}

/* Halfway between two directions, the short way round. */
static float halfway(float a1, float a2)
{
  return a1 + wrap_angle(a2 - a1) * 0.5f;
}

/* A handle turned past this from its bone would fold the curve back on itself. */
static float turn_clamp(float a)
{
  return std::clamp(a, -1.4f, 1.4f);
}

/* How long a handle is that makes a bone of `length`, turned `turn` at both ends the same way, a circular arc. */
static float arc_reach(float length, float turn)
{
  const float c = std::cos(turn * 0.5f);
  return length / (3.0f * c * c);
}

static float angle_of(float2 v)
{
  return std::atan2(v.y, v.x);
}

static float clamp01(float v)
{
  return std::clamp(v, 0.0f, 1.0f);
}

float bone_curve_channel_default(std::string_view name)
{
  return name == "curve_lined" || name == "curve_tail_lined" || name.ends_with("_reach") ? 1.0f : 0.0f;
}

bool bone_curve_channel_is_angle(std::string_view name)
{
  return name == "curve_turn" || name == "curve_head_angle" || name == "curve_parent_angle" ||
         name == "curve_tail_turn" || name == "curve_tail_angle";
}

void bone_curve_values_reset(Bone &bone)
{
  bone_curve_channels(bone, [](std::string_view name, float &value, Channel<float> &) {
    value = bone_curve_channel_default(name);
  });
}

/* A bone that can bend (a regular one), Bendy Bones on or not. */
static bool bone_curve_able(const Bone &bone)
{
  return !bone_is_pin(bone) && !bone_is_controller(bone);
}

bool bone_curve_has(const Bone &bone)
{
  return bone.bendy && bone_curve_able(bone);
}

static int bone_index(const Layer &armature, uint64_t id)
{
  for (size_t i = 0; i < armature.bones.size(); i++) {
    if (armature.bones[i].id == id) {
      return int(i);
    }
  }
  return -1;
}

int bone_curve_parent(const Layer &armature, size_t i)
{
  const Bone &bone = armature.bones[i];
  if (!bone.connected || bone.parent == 0 || bone.outer_bone != 0 || !bone_curve_has(bone)) {
    return -1;
  }
  const int p = bone_index(armature, bone.parent);
  return p >= 0 && bone_curve_has(armature.bones[size_t(p)]) ? p : -1;
}

/* The connected parent a chain runs up to (its index; -1: none): bone_curve_parent, Bendy Bones on or not, so a
 * drawing's chain runs on through a straight bone. */
static int chain_parent(const Layer &armature, size_t i)
{
  const Bone &bone = armature.bones[i];
  if (!bone.connected || bone.parent == 0 || bone.outer_bone != 0 || !bone_curve_able(bone)) {
    return -1;
  }
  const int p = bone_index(armature, bone.parent);
  return p >= 0 && bone_curve_able(armature.bones[size_t(p)]) ? p : -1;
}

int bone_curve_kid(const Layer &armature, size_t i)
{
  const Bone &bone = armature.bones[i];
  if (!bone_curve_has(bone)) {
    return -1;
  }
  int kid = -1;
  for (size_t j = 0; j < armature.bones.size(); j++) {
    const Bone &b = armature.bones[j];
    if (b.parent == bone.id && b.connected && b.outer_bone == 0 && bone_curve_has(b)) {
      if (kid >= 0) {
        return -1;
      }
      kid = int(j);
    }
  }
  return kid;
}

namespace {
/* A bone's curve channels, as now or as they rest. */
struct CurveValues {
  float turn = 0.0f, lined = 1.0f, head_angle = 0.0f, parent_angle = 0.0f, head_reach = 1.0f, parent_reach = 1.0f;
  float tail_turn = 0.0f, tail_lined = 1.0f, tail_angle = 0.0f, tail_reach = 1.0f;
};
}  // namespace

/* As bones.cc's setup values: frame 0's key when animated; unkeyed, the value from before an edit not yet recorded, less
 * what action bone actions add now. On the setup frame the value itself. */
static float value_at(const Channel<float> &ch, float value, bool rest, bool setup_frame)
{
  if (!rest || setup_frame) {
    return value;
  }
  if (ch.animated()) {
    return ch.evaluate(0);
  }
  return (ch.has_last ? ch.last : value) - ch.from_action_bones;
}

static CurveValues curve_values(const Bone &b, bool rest, bool setup_frame)
{
  CurveValues v;
  v.turn = value_at(b.curve_turn_keys, b.curve_turn, rest, setup_frame);
  v.lined = clamp01(value_at(b.curve_lined_keys, b.curve_lined, rest, setup_frame));
  v.head_angle = value_at(b.curve_head_angle_keys, b.curve_head_angle, rest, setup_frame);
  v.parent_angle = value_at(b.curve_parent_angle_keys, b.curve_parent_angle, rest, setup_frame);
  v.head_reach = std::max(0.0f, value_at(b.curve_head_reach_keys, b.curve_head_reach, rest, setup_frame));
  v.parent_reach = std::max(0.0f, value_at(b.curve_parent_reach_keys, b.curve_parent_reach, rest, setup_frame));
  v.tail_turn = value_at(b.curve_tail_turn_keys, b.curve_tail_turn, rest, setup_frame);
  v.tail_lined = clamp01(value_at(b.curve_tail_lined_keys, b.curve_tail_lined, rest, setup_frame));
  v.tail_angle = value_at(b.curve_tail_angle_keys, b.curve_tail_angle, rest, setup_frame);
  v.tail_reach = std::max(0.0f, value_at(b.curve_tail_reach_keys, b.curve_tail_reach, rest, setup_frame));
  return v;
}

static float2 head_of(const std::vector<BonePose> &poses, size_t i, bool rest)
{
  return rest ? poses[i].setup_head : poses[i].head;
}

static float2 tail_of(const std::vector<BonePose> &poses, size_t i, bool rest)
{
  return rest ? poses[i].setup_tail : poses[i].tail;
}

static float2 way_of(const std::vector<BonePose> &poses, size_t i, bool rest)
{
  return tail_of(poses, i, rest) - head_of(poses, i, rest);
}

/* 1, or -1 where a pose flips the bone against its rest. */
static float side_of(const BonePose &pose, bool rest)
{
  const auto det = [](const Transform2D &t) { return t.a * t.d - t.b * t.c; };
  return !rest && det(pose.pose) * det(pose.setup) < 0.0f ? -1.0f : 1.0f;
}

BoneCurveShape bone_curve_shape(const Layer &armature, const std::vector<BonePose> &poses, size_t i, bool rest,
                                bool setup_frame)
{
  BoneCurveShape s;
  if (i >= poses.size() || i >= armature.bones.size()) {
    return s;
  }
  const float2 v = way_of(poses, i, rest);
  s.angle = angle_of(v);
  s.length = length(v);
  s.side = side_of(poses[i], rest);
  const Bone &bone = armature.bones[i];
  if (!bone_curve_has(bone) || s.length < 1e-9f) {
    return s;
  }
  s.parent = bone_curve_parent(armature, i);
  s.kid = bone_curve_kid(armature, i);
  if (s.parent >= 0 && size_t(s.parent) >= poses.size()) {
    s.parent = -1;
  }
  if (s.kid >= 0 && size_t(s.kid) >= poses.size()) {
    s.kid = -1;
  }
  const CurveValues me = curve_values(bone, rest, setup_frame);
  const CurveValues kid = s.kid >= 0 ? curve_values(armature.bones[size_t(s.kid)], rest, setup_frame) : CurveValues();
  const float a = s.angle;
  /* At a joint between connected bones: lined up, both handles turned the same from halfway between the bones (so the
   * curve runs on smoothly through it); broken, each at its own angle to its own bone; blended between. Flipped, the
   * angles turn the other way, so the curve is the mirror image of what it was; both handles of a joint lined up go by
   * the parent's side, so it stays smooth with only one of the bones flipped, and the parent keeps its curve. */
  if (s.parent >= 0) {
    const float mid = halfway(angle_of(way_of(poses, size_t(s.parent), rest)), a);
    s.head_turn = turn_clamp(me.lined * wrap_angle(mid + side_of(poses[size_t(s.parent)], rest) * me.turn - a) +
                             (1.0f - me.lined) * s.side * me.head_angle);
  }
  if (s.kid >= 0) {
    const float mid = halfway(a, angle_of(way_of(poses, size_t(s.kid), rest)));
    s.tail_turn = turn_clamp(kid.lined * wrap_angle(mid + s.side * kid.turn - a) +
                             (1.0f - kid.lined) * s.side * kid.parent_angle);
  }
  /* A free end mirrors the other: the bone one arc (turned by its own offset), not an S. */
  s.head_mirror = s.kid >= 0 ? -s.tail_turn : 0.0f;
  if (s.parent < 0) {
    s.head_turn = turn_clamp(me.lined * (s.head_mirror + s.side * me.turn) +
                             (1.0f - me.lined) * s.side * me.head_angle);
  }
  s.tail_mirror = s.parent >= 0 ? -s.head_turn : 0.0f;
  if (s.kid < 0) {
    s.tail_turn = turn_clamp(me.tail_lined * (s.tail_mirror + s.side * me.tail_turn) +
                             (1.0f - me.tail_lined) * s.side * me.tail_angle);
  }
  s.head_reach = me.head_reach;
  s.tail_reach = s.kid >= 0 ? kid.parent_reach : me.tail_reach;
  return s;
}

std::array<float2, 4> bone_curve_controls(const Layer &armature, const std::vector<BonePose> &poses, size_t i,
                                          bool rest, bool setup_frame)
{
  if (i >= poses.size()) {
    return {};
  }
  const float2 h = head_of(poses, i, rest), t = tail_of(poses, i, rest);
  const BoneCurveShape s = bone_curve_shape(armature, poses, i, rest, setup_frame);
  if (s.length < 1e-9f) {
    return {h, h, t, t};
  }
  const float2 u = (t - h) / s.length;
  return {h, h + rotate(u, s.head_turn) * (s.head_reach * arc_reach(s.length, s.head_turn)),
          t - rotate(u, s.tail_turn) * (s.tail_reach * arc_reach(s.length, s.tail_turn)), t};
}

bool bone_curve_bent(const Layer &armature, const std::vector<BonePose> &poses, size_t i)
{
  const BoneCurveShape s = bone_curve_shape(armature, poses, i, false);
  return std::abs(s.head_turn) > 1e-6f || std::abs(s.tail_turn) > 1e-6f;
}

static float2 bezier(const std::array<float2, 4> &p, float t)
{
  const float a = 1.0f - t;
  return p[0] * (a * a * a) + p[1] * (3.0f * a * a * t) + p[2] * (3.0f * a * t * t) + p[3] * (t * t * t);
}

/* The curve's direction at t; where a handle lies on its end (no length) the next control point gives it. */
static float2 bezier_tangent(const std::array<float2, 4> &p, float t)
{
  const float a = 1.0f - t;
  const float2 d = (p[1] - p[0]) * (a * a) + (p[2] - p[1]) * (2.0f * a * t) + (p[3] - p[2]) * (t * t);
  if (length(d) > 1e-9f) {
    return normalize(d);
  }
  const float2 f = t < 0.5f ? p[2] - p[0] : p[3] - p[1];
  return length(f) > 1e-12f ? normalize(f) : float2(1.0f, 0.0f);
}

/* Steps along each bone's curve. */
static constexpr int LINE_STEPS = 16;

/* How wide a pose makes the bone against its rest. */
static float width_of(const BonePose &pose)
{
  const float was = distance(pose.setup_head, pose.setup_tail), is = distance(pose.head, pose.tail);
  if (was < 1e-9f || is < 1e-9f) {
    return 1.0f;
  }
  return std::abs(pose.skin.a * pose.skin.d - pose.skin.b * pose.skin.c) * was / is;
}

static float stretch_of(const BonePose &pose)
{
  const float was = distance(pose.setup_head, pose.setup_tail);
  return was < 1e-9f ? 1.0f : distance(pose.head, pose.tail) / was;
}

BoneCurveLine bone_curve_line(const Layer &armature, const std::vector<BonePose> &poses,
                              const std::vector<size_t> &chain, bool rest, bool setup_frame)
{
  BoneCurveLine line;
  for (size_t j = 0; j < chain.size(); j++) {
    const std::array<float2, 4> p = bone_curve_controls(armature, poses, chain[j], rest, setup_frame);
    line.bone_starts.push_back(float(line.points.empty() ? 0 : line.points.size() - 1));
    line.sides.push_back(chain[j] < poses.size() ? side_of(poses[chain[j]], rest) : 1.0f);
    line.widths.push_back(chain[j] < poses.size() && !rest ? width_of(poses[chain[j]]) : 1.0f);
    line.stretches.push_back(chain[j] < poses.size() && !rest ? stretch_of(poses[chain[j]]) : 1.0f);
    for (int k = 0; k <= LINE_STEPS; k++) {
      const float t = float(k) / LINE_STEPS;
      const float2 tangent = bezier_tangent(p, t);
      if (j > 0 && k == 0) {
        /* The joint: one point, its direction between the two bones' there. */
        const float2 both = line.tangents.back() + tangent;
        line.tangents.back() = length(both) > 1e-9f ? normalize(both) : tangent;
        continue;
      }
      line.points.push_back(bezier(p, t));
      line.tangents.push_back(tangent);
    }
  }
  line.along.assign(line.points.size(), 0.0f);
  for (size_t k = 1; k < line.points.size(); k++) {
    line.along[k] = line.along[k - 1] + distance(line.points[k], line.points[k - 1]);
  }
  /* Point indices to how far along. */
  for (float &start : line.bone_starts) {
    start = line.along.empty() ? 0.0f : line.along[size_t(start)];
  }
  line.bone_starts.push_back(line.along.empty() ? 0.0f : line.along.back());
  return line;
}

namespace {
struct LinePlace {
  float2 at, tangent;
};
}  // namespace

/* The place `s` along the line, past either end carried on straight. */
static LinePlace line_place(const BoneCurveLine &line, float s)
{
  const size_t n = line.points.size();
  const float total = line.along.back();
  if (s <= 0.0f) {
    return {line.points.front() + line.tangents.front() * s, line.tangents.front()};
  }
  if (s >= total) {
    return {line.points.back() + line.tangents.back() * (s - total), line.tangents.back()};
  }
  const size_t i = std::min(size_t(std::upper_bound(line.along.begin(), line.along.end(), s) - line.along.begin()),
                            n - 1) -
                   1;
  const float span = line.along[i + 1] - line.along[i];
  const float u = span > 0.0f ? (s - line.along[i]) / span : 0.0f;
  const float2 t = lerp(line.tangents[i], line.tangents[i + 1], u);
  return {lerp(line.points[i], line.points[i + 1], u), length(t) > 1e-9f ? normalize(t) : line.tangents[i]};
}

/* The side of the bone `s` along the line (past either end, the end bone's). */
static float line_side(const BoneCurveLine &line, float s)
{
  /* (A place at a joint is the bone's that starts there, a rounding step before it too.) */
  const float hair = line.along.empty() ? 0.0f : 1e-5f * line.along.back();
  size_t j = 0;
  while (j + 1 < line.sides.size() && line.bone_starts[j + 1] <= s + hair) {
    j++;
  }
  return j < line.sides.size() ? line.sides[j] : 1.0f;
}

/* --- The bones' stretch along a drawing (Head and Tail) ------------------------------------------------------ */

/* Pieces along each bone the stretch is worked out in. */
static constexpr int FIT_CELLS = 64;
/* The body's blend into an end kept its size, as part of the body. */
static constexpr float FIT_BLEND = 0.25f;
/* The least of its own length the body is squashed to before the ends shrink with it. */
static constexpr float FIT_LEAST = 0.15f;

static float mix(float a, float b, float t)
{
  return a + (b - a) * t;
}

static float smooth_step(float t)
{
  t = clamp01(t);
  return t * t * (3.0f - 2.0f * t);
}

/* Makes pieces first..last (each `density` as long as at rest, 1 / FIT_CELLS of its bone's `lengths`) `want` times as
 * long all together, the pieces of the body (`weight` 1) taking what they can of it. */
static void fit_stretch(std::vector<float> &density, const std::vector<float> &weight, const std::vector<float> &lengths,
                        size_t first, size_t last, float want)
{
  float total = 0.0f, body = 0.0f;
  for (size_t i = first; i < last; i++) {
    total += density[i] * lengths[i];
    body += density[i] * lengths[i] * weight[i];
  }
  const float part = total > 0.0f ? body / total : 0.0f;
  if (part < 1e-6f || want == 1.0f) {
    return;
  }
  /* Shorter than the ends leave room for: these shrink too. */
  const float least = 1.0f - part * (1.0f - FIT_LEAST);
  const float all = want < least ? want / least : 1.0f;
  const float more = want < least ? FIT_LEAST - 1.0f : (want - 1.0f) / part;
  for (size_t i = first; i < last; i++) {
    density[i] *= all * (1.0f + weight[i] * more);
  }
}

float bone_end_amount_beside(float amount, float was)
{
  return amount > 0.0f ? std::min(was, std::max(0.0f, 0.9f - amount)) : was;
}

BoneCurveFit bone_curve_fit(const BoneCurveLine &rest, const BoneCurveLine &now, float head, float tail)
{
  BoneCurveFit fit;
  const size_t bones = rest.sides.size();
  if (rest.empty() || now.empty() || now.sides.size() != bones || rest.bone_starts.size() != bones + 1 ||
      now.bone_starts.size() != bones + 1)
  {
    return fit;
  }
  const float total = rest.along.back();
  if (total < 1e-9f) {
    return fit;
  }
  head = clamp01(head);
  tail = std::min(clamp01(tail), 1.0f - head);
  const float middle = 1.0f - head - tail;
  /* (The blend grows in with the amount, so the first percent of one changes the drawing by no more than the next.) */
  const float blend = middle * FIT_BLEND;
  const float head_blend = blend * clamp01(head / 0.1f), tail_blend = blend * clamp01(tail / 0.1f);
  const auto weight_at = [&](float u) {
    if (middle < 1e-6f) {
      return 0.0f;
    }
    const float a = head <= 0.0f ? 1.0f : head_blend > 0.0f ? smooth_step((u - head) / head_blend) : 1.0f;
    const float b = tail <= 0.0f ? 1.0f : tail_blend > 0.0f ? smooth_step((1.0f - tail - u) / tail_blend) : 1.0f;
    return a * b;
  };
  const size_t n = bones * FIT_CELLS;
  std::vector<float> weight(n), lengths(n);
  fit.at.resize(n + 1);
  fit.density.assign(n, 1.0f);
  for (size_t j = 0; j < bones; j++) {
    const float from = rest.bone_starts[j], cell = (rest.bone_starts[j + 1] - from) / FIT_CELLS;
    for (size_t k = 0; k < FIT_CELLS; k++) {
      const size_t i = j * FIT_CELLS + k;
      fit.at[i] = from + cell * float(k);
      lengths[i] = cell;
      /* (Its middle over the piece: a body thinner than one still counts for what it is.) */
      for (int part = 0; part < 16; part++) {
        weight[i] += weight_at((from + cell * (float(k) + (float(part) + 0.5f) / 16.0f)) / total) / 16.0f;
      }
    }
  }
  fit.at[n] = total;
  float part = 0.0f;
  for (size_t i = 0; i < n; i++) {
    part += weight[i] * lengths[i] / total;
  }
  /* One end near all of the bone lets go of the other: at 1 nothing stretches. */
  const float reach = head > 0.0f && tail > 0.0f ? 1.0f : clamp01(part / 0.08f);
  const auto curve_stretch = [&](size_t j) {
    const float was = rest.bone_starts[j + 1] - rest.bone_starts[j];
    return was > 1e-9f ? (now.bone_starts[j + 1] - now.bone_starts[j]) / was : 1.0f;
  };
  /* A chain: each bone's own stretch along what of the body lies on it, so its joints stay on the drawing's; what a bone
   * inside an end can't take goes to all of the body, below. */
  for (size_t j = 0; bones > 1 && j < bones; j++) {
    float mine = 0.0f;
    for (size_t i = j * FIT_CELLS; i < (j + 1) * FIT_CELLS; i++) {
      mine += weight[i] / FIT_CELLS;
    }
    fit_stretch(fit.density, weight, lengths, j * FIT_CELLS, (j + 1) * FIT_CELLS,
                1.0f + (curve_stretch(j) - 1.0f) * smooth_step(mine / 0.16f));
  }
  float long_now = 0.0f;
  for (size_t i = 0; i < n; i++) {
    long_now += fit.density[i] * lengths[i];
  }
  if (long_now > 1e-9f) {
    fit_stretch(fit.density, weight, lengths, 0, n, 1.0f + (now.along.back() / long_now - 1.0f) * reach);
  }
  fit.to.resize(n + 1);
  fit.to[0] = 0.0f;
  for (size_t i = 0; i < n; i++) {
    fit.to[i + 1] = fit.to[i] + fit.density[i] * lengths[i];
  }
  if (tail > head) {
    const float shift = now.along.back() - fit.to[n];
    for (float &to : fit.to) {
      to += shift;
    }
  }
  /* Past an end kept its size the drawing goes on in its own, on a bone too short for both ends as well: there is room out
   * there. Past one that isn't, stretched with the bone there (which bending alone doesn't). */
  const auto past = [&](size_t j) { return 1.0f + ((j < now.stretches.size() ? now.stretches[j] : 1.0f) - 1.0f) * reach; };
  const float head_kept = smooth_step(head / 0.05f), tail_kept = smooth_step(tail / 0.05f);
  fit.before = mix(past(0), 1.0f, head_kept);
  fit.after = mix(past(bones - 1), 1.0f, tail_kept);
  /* How wide: each bone's own width, one running into the next about their joint; an end kept its size keeps this too. */
  fit.width.resize(n);
  for (size_t j = 0; j < bones; j++) {
    const auto width_of = [&](size_t b) { return b < now.widths.size() ? now.widths[b] : 1.0f; };
    for (size_t k = 0; k < FIT_CELLS; k++) {
      const float u = (float(k) + 0.5f) / FIT_CELLS;
      float wide = width_of(j);
      if (j > 0 && u < 0.25f) {
        wide = mix(0.5f * (wide + width_of(j - 1)), wide, smooth_step(u / 0.25f));
      }
      else if (j + 1 < bones && u > 0.75f) {
        wide = mix(0.5f * (wide + width_of(j + 1)), wide, smooth_step((1.0f - u) / 0.25f));
      }
      const size_t i = j * FIT_CELLS + k;
      const float at = (fit.at[i] + 0.5f * lengths[i]) / total;
      float mine = weight[i];
      if (at < head + head_blend) {
        mine = std::max(mine, 1.0f - head_kept);
      }
      else if (at > 1.0f - tail - tail_blend) {
        mine = std::max(mine, 1.0f - tail_kept);
      }
      fit.width[i] = 1.0f + (wide - 1.0f) * mine * reach;
    }
  }
  return fit;
}

namespace {
struct FitPlace {
  float along, density, width;
};
}  // namespace

/* Where the place `s` along the line at rest is along it now, and how stretched and how wide the drawing is there. */
static FitPlace fit_place(const BoneCurveFit &fit, float s)
{
  if (fit.density.empty()) {
    return {s, 1.0f, 1.0f};
  }
  if (s <= 0.0f) {
    return {fit.to.front() + s * fit.before, fit.before, fit.width.front()};
  }
  if (s >= fit.at.back()) {
    return {fit.to.back() + (s - fit.at.back()) * fit.after, fit.after, fit.width.back()};
  }
  const size_t n = fit.density.size();
  const size_t i = std::min(size_t(std::upper_bound(fit.at.begin(), fit.at.end(), s) - fit.at.begin()), n) - 1;
  const float cell = fit.at[i + 1] - fit.at[i];
  const float u = cell > 0.0f ? (s - fit.at[i]) / cell : 0.0f;
  /* Between the middles of the pieces (of the same bone: two may stretch unlike each other). */
  const size_t to = u < 0.5f ? (i % FIT_CELLS == 0 ? i : i - 1) : (i % FIT_CELLS == FIT_CELLS - 1 ? i : i + 1);
  const float part = std::abs(u - 0.5f);
  return {mix(fit.to[i], fit.to[i + 1], u), mix(fit.density[i], fit.density[to], part),
          mix(fit.width[i], fit.width[to], part)};
}

float bone_curve_fit_along(const BoneCurveFit &fit, float s)
{
  return fit_place(fit, s).along;
}

BoneCurvePlace bone_curve_line_at(const BoneCurveLine &line, float along)
{
  if (line.empty()) {
    return {};
  }
  const LinePlace place = line_place(line, along);
  return {place.at, place.tangent};
}

Transform2D bone_curve_line_skin(const BoneCurveLine &rest, const BoneCurveLine &now, const BoneCurveFit &fit, float2 q)
{
  if (rest.empty() || now.empty()) {
    return {};
  }
  /* Its nearest place on the rest line (the end pieces carried on past the ends). */
  const size_t m = rest.points.size();
  float best = 1e30f, s = 0.0f;
  for (size_t j = 0; j + 1 < m; j++) {
    const float2 a = rest.points[j], v = rest.points[j + 1] - a;
    const float vv = std::max(dot(v, v), 1e-18f);
    float u = dot(q - a, v) / vv;
    if (j > 0) {
      u = std::max(0.0f, u);
    }
    if (j + 2 < m) {
      u = std::min(1.0f, u);
    }
    const float d = distance(q, a + v * u);
    if (d < best) {
      best = d;
      s = rest.along[j] + u * std::sqrt(vv);
    }
  }
  const LinePlace was = line_place(rest, s);
  const float2 r = q - was.at;
  const float along = dot(r, was.tangent), across = dot(r, perpendicular(was.tangent));
  const FitPlace place = fit_place(fit, s);
  const LinePlace is = line_place(now, place.along);
  /* Along a flipped bone, on the line's other side, mirrored across it. */
  const float width = line_side(now, place.along) < 0.0f ? -place.width : place.width;
  const float2 moved = is.at + is.tangent * along + perpendicular(is.tangent) * (across * width);
  return Transform2D::translate(moved) * Transform2D::rotate(angle_of(is.tangent)) *
         Transform2D::scaling({place.density, width}) * Transform2D::rotate(-angle_of(was.tangent)) *
         Transform2D::translate(-q);
}

bool bone_curve_chain_reaches(const Layer &armature, uint64_t start, uint64_t end)
{
  int x = bone_index(armature, end);
  for (int guard = 0; x >= 0 && guard <= int(armature.bones.size()); guard++) {
    if (armature.bones[size_t(x)].id == start) {
      return true;
    }
    x = chain_parent(armature, size_t(x));
  }
  return false;
}

bool layer_curve_chain_extend(const Layer &armature, const Layer &layer, uint64_t to, uint64_t &top, uint64_t &end,
                              bool *inside, std::string *why)
{
  top = layer.parent_bone;
  end = layer.points_follow_bone() && layer.parent_bone_chain_end != 0 ? layer.parent_bone_chain_end : top;
  if (inside) {
    *inside = false;
  }
  const Bone *bone = bone_find(armature, to);
  if (!bone || !bone_find(armature, top)) {
    if (why) {
      *why = bone ? layer.name + " has no Parent Bone" : "No such bone";
    }
    return false;
  }
  if (bone_curve_chain_reaches(armature, top, to) && bone_curve_chain_reaches(armature, to, end)) {
    if (inside) {
      *inside = true;
    }
    if (why) {
      *why = bone->name + " is already in the chain";
    }
    return false;
  }
  if (bone_curve_chain_reaches(armature, to, top)) {
    top = to;
    return true;
  }
  if (bone_curve_chain_reaches(armature, end, to)) {
    end = to;
    return true;
  }
  if (why) {
    *why = bone->name + " isn't connected to the chain";
  }
  return false;
}

/* The bones Deform: Curve runs along, whether or not they do more to the drawing than the one bone's move. */
static std::vector<size_t> curve_bones(const Layer &armature, const Layer &layer)
{
  if (!layer.points_follow_bone()) {
    return {};
  }
  const int start = bone_index(armature, layer.parent_bone);
  if (start < 0 || !bone_curve_able(armature.bones[size_t(start)])) {
    return {};
  }
  std::vector<size_t> chain;
  int x = layer.parent_bone_chain_end != 0 ? bone_index(armature, layer.parent_bone_chain_end) : -1;
  for (int guard = 0; x >= 0 && guard <= int(armature.bones.size()); guard++) {
    chain.push_back(size_t(x));
    if (x == start) {
      std::reverse(chain.begin(), chain.end());
      return chain;
    }
    x = chain_parent(armature, size_t(x));
  }
  return {size_t(start)};
}

std::vector<size_t> layer_curve_chain(const Layer &armature, const Layer &layer)
{
  std::vector<size_t> chain = curve_bones(armature, layer);
  /* One straight bone stretching all of it: its own move says the same, and holds a skew too. */
  if (chain.size() == 1 && layer.parent_bone_head <= 0.0f && layer.parent_bone_tail <= 0.0f &&
      !bone_curve_has(armature.bones[chain.front()]))
  {
    return {};
  }
  return chain;
}

bool layer_bends_along_curve(const Document &doc, const Layer &layer)
{
  const Layer *armature = layer_armature(doc, layer.id);
  return armature && !layer_curve_chain(*armature, layer).empty();
}

bool layer_curve_bones_bendy(Layer &armature, const Layer &layer)
{
  bool changed = false;
  for (const size_t i : curve_bones(armature, layer)) {
    changed = changed || !armature.bones[i].bendy;
    armature.bones[i].bendy = true;
  }
  return changed;
}

/* --- Editing ------------------------------------------------------------------------------------------------ */

static void handle_set_alone(Layer &armature, const std::vector<BonePose> &poses, size_t i, bool head, float2 at,
                             bool alone)
{
  const BoneCurveShape s = bone_curve_shape(armature, poses, i, false);
  if (s.length < 1e-9f) {
    return;
  }
  const float2 joint = head ? poses[i].head : poses[i].tail;
  const float2 w = head ? at - joint : joint - at;
  if (length(w) < 1e-12f) {
    /* On its joint: no direction to take, only the reach. */
    (head ? armature.bones[i].curve_head_reach
          : (s.kid >= 0 ? armature.bones[size_t(s.kid)].curve_parent_reach : armature.bones[i].curve_tail_reach)) =
        0.0f;
    return;
  }
  const float way = angle_of(w);
  const float dev = turn_clamp(wrap_angle(way - s.angle));
  const float reach = std::min(3.0f, length(w) / arc_reach(s.length, dev));
  /* The channels' angles, turned the other way on a bone a pose flips (bone_curve_shape). */
  const float own = dev * s.side;
  Bone &b = armature.bones[i];
  if (head) {
    if (s.parent >= 0) {
      if (alone) {
        const BoneCurveShape other = bone_curve_shape(armature, poses, size_t(s.parent), false);
        b.curve_parent_angle = other.tail_turn * other.side;
        b.curve_head_angle = own;
        b.curve_lined = 0.0f;
      }
      else {
        b.curve_turn = side_of(poses[size_t(s.parent)], false) *
                       wrap_angle(way - halfway(angle_of(way_of(poses, size_t(s.parent), false)), s.angle));
        b.curve_lined = 1.0f;
      }
    }
    else if (b.curve_lined < 0.5f) {
      b.curve_head_angle = own;
      b.curve_lined = 0.0f;
    }
    else {
      b.curve_turn = s.side * wrap_angle(dev - s.head_mirror);
      b.curve_lined = 1.0f;
    }
    b.curve_head_reach = reach;
    return;
  }
  if (s.kid >= 0) {
    const BoneCurveShape other = bone_curve_shape(armature, poses, size_t(s.kid), false);
    Bone &k = armature.bones[size_t(s.kid)];
    if (alone) {
      k.curve_head_angle = other.head_turn * other.side;
      k.curve_parent_angle = own;
      k.curve_lined = 0.0f;
    }
    else {
      k.curve_turn = s.side * wrap_angle(way - halfway(s.angle, angle_of(way_of(poses, size_t(s.kid), false))));
      k.curve_lined = 1.0f;
    }
    k.curve_parent_reach = reach;
    return;
  }
  if (b.curve_tail_lined < 0.5f) {
    b.curve_tail_angle = own;
    b.curve_tail_lined = 0.0f;
  }
  else {
    b.curve_tail_turn = s.side * wrap_angle(dev - s.tail_mirror);
    b.curve_tail_lined = 1.0f;
  }
  b.curve_tail_reach = reach;
}

void bone_curve_handle_set(Layer &armature, const std::vector<BonePose> &poses, size_t i, bool head, float2 at,
                           bool alone)
{
  if (i >= armature.bones.size() || i >= poses.size() || !bone_curve_has(armature.bones[i])) {
    return;
  }
  /* The bones whose curves the drag can change: this one, and the one across the joint dragged. */
  std::vector<size_t> touched = {i};
  if (const int across = head ? bone_curve_parent(armature, i) : bone_curve_kid(armature, i);
      across >= 0 && size_t(across) < poses.size())
  {
    touched.push_back(size_t(across));
  }
  std::vector<BoneCurveShape> before;
  for (const size_t b : touched) {
    before.push_back(bone_curve_shape(armature, poses, b, false));
  }
  handle_set_alone(armature, poses, i, head, at, alone);
  /* Only the handle dragged moves (and, lined up at a joint, its partner there): a free end lined up mirrors the other
   * end, so it would swing round with it. It stays where it showed, its offset from the mirror taken up. */
  for (size_t k = 0; k < touched.size(); k++) {
    const size_t b = touched[k];
    Bone &bone = armature.bones[b];
    const BoneCurveShape after = bone_curve_shape(armature, poses, b, false);
    const bool dragged_head = b == i && head, dragged_tail = b == i && !head;
    if (after.parent < 0 && !dragged_head && bone.curve_lined >= 1.0f) {
      bone.curve_turn = after.side * wrap_angle(before[k].head_turn - after.head_mirror);
    }
    if (after.kid < 0 && !dragged_tail && bone.curve_tail_lined >= 1.0f) {
      bone.curve_tail_turn = after.side * wrap_angle(before[k].tail_turn - after.tail_mirror);
    }
  }
}

void bone_curve_flatten(Layer &armature, const std::vector<BonePose> &poses, size_t i)
{
  if (i >= armature.bones.size() || !bone_curve_has(armature.bones[i])) {
    return;
  }
  const BoneCurveShape s = bone_curve_shape(armature, poses, i, false);
  /* The handles across its joints stay as they show. */
  const BoneCurveShape above = s.parent >= 0 ? bone_curve_shape(armature, poses, size_t(s.parent), false)
                                             : BoneCurveShape();
  const BoneCurveShape below = s.kid >= 0 ? bone_curve_shape(armature, poses, size_t(s.kid), false) : BoneCurveShape();
  Bone &b = armature.bones[i];
  b.curve_lined = 0.0f;
  b.curve_head_angle = 0.0f;
  b.curve_parent_angle = above.tail_turn * above.side;
  if (s.kid >= 0) {
    Bone &k = armature.bones[size_t(s.kid)];
    k.curve_lined = 0.0f;
    k.curve_head_angle = below.head_turn * below.side;
    k.curve_parent_angle = 0.0f;
  }
  else {
    b.curve_tail_lined = 0.0f;
    b.curve_tail_angle = 0.0f;
  }
}

void bone_curve_sharp_corner(Layer &armature, size_t i, bool head)
{
  if (i >= armature.bones.size() || !bone_curve_has(armature.bones[i])) {
    return;
  }
  Bone &b = armature.bones[i];
  if (head) {
    b.curve_lined = 0.0f;
    b.curve_head_angle = 0.0f;
    if (bone_curve_parent(armature, i) >= 0) {
      b.curve_parent_angle = 0.0f;
    }
    return;
  }
  const int kid = bone_curve_kid(armature, i);
  if (kid >= 0) {
    Bone &k = armature.bones[size_t(kid)];
    k.curve_lined = 0.0f;
    k.curve_head_angle = 0.0f;
    k.curve_parent_angle = 0.0f;
    return;
  }
  b.curve_tail_lined = 0.0f;
  b.curve_tail_angle = 0.0f;
}

void bone_curve_reset(Layer &armature, size_t i)
{
  if (i >= armature.bones.size()) {
    return;
  }
  bone_curve_values_reset(armature.bones[i]);
  const int kid = bone_curve_kid(armature, i);
  if (kid >= 0) {
    Bone &k = armature.bones[size_t(kid)];
    k.curve_turn = 0.0f;
    k.curve_lined = 1.0f;
    k.curve_head_angle = 0.0f;
    k.curve_parent_angle = 0.0f;
    k.curve_head_reach = 1.0f;
    k.curve_parent_reach = 1.0f;
  }
}

float2 bone_curve_handle_at(const Layer &armature, const std::vector<BonePose> &poses, size_t i, bool head)
{
  return bone_curve_controls(armature, poses, i, false)[head ? 1 : 2];
}

}  // namespace oanim
