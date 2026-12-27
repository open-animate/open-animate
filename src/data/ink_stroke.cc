/* SPDX-License-Identifier: MPL-2.0
 *
 * This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
 * distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
 *
 * Follows the stroke engine of Ruwa (https://github.com/LuskusDeus/Ruwa, version 0.3.5, MPL-2.0): its stroke stabilizer and stroke
 * host (StrokeStabilizer.h, BrushStrokeHost.cpp), written again for Open Animate. Unlike the rest of Open Animate,
 * which is GPL-3.0-or-later, this file stays under the MPL-2.0. */

#include "core/profile.hh"
#include "data/ink_stroke.hh"

#include <algorithm>
#include <cmath>
#include <limits>

#include "data/fill_area.hh"
#include "data/vector.hh"

namespace oanim {

/* Places closer than this (screen pixels) make one point of the line. */
static constexpr float MIN_SPACING = 0.35f;
/* How long (seconds) the samples are kept for: the pen's speed. */
static constexpr double RECENT_SECONDS = 0.16;
/* The steady clock: it moves on by the last few gaps between samples on average, kept within these (seconds); a gap
 * longer than the longest is the pen coming back from a pause, and the clock never runs further than CLOCK_DRIFT from
 * the samples' own times. */
static constexpr double CLOCK_SHORTEST = 0.0002, CLOCK_LONGEST = 0.04, CLOCK_DRIFT = 0.05;
static constexpr size_t GAPS_KEPT = 8;
/* The stabilizer's stages move in steps this long (seconds), at most this many between two samples. */
static constexpr double SUBSTEP = 0.0005;
static constexpr int MAX_SUBSTEPS = 200;
/* The stabilized line this near the pen (screen pixels) is at it. */
static constexpr float SNAP = 0.1f;
/* How far (screen pixels) the points along a curve between two places may be off it. */
static constexpr float CURVE_TOLERANCE = 0.35f;
/* How many more times the last places are evened out when the pen lifts. */
static constexpr int LIFT_PASSES = 8;
/* Lifted, the line runs on to within this of the pen (screen pixels), in at most this many of the pen's sample gaps
 * (the stabilizer's slowest, Stabilization 100%, needs about 1500 at 200 samples a second from 2000 pixels behind). */
static constexpr float RUN_ON_NEAR = 0.01f;
static constexpr int RUN_ON_MOST = 4000;
/* A pen held still is taken again once nothing has come for this long (seconds), or sooner where samples come
 * quickly. */
static constexpr double HOLD_LONGEST = 0.024;
/* The most inputs kept to draw a line again (a few minutes of a pen held down). */
static constexpr size_t INPUTS_KEPT = 100000;
/* How long samples coming late are remembered (seconds), and the latest a sample is taken to come. */
static constexpr double DELAY_SECONDS = 0.5, DELAY_LONGEST = 0.05;

static float smooth_range(float low, float high, float v)
{
  const float t = std::clamp((v - low) / (high - low), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

/* y where a Bezier from (0, 0) to (1, 1) through handles `a` and `b` has x `pressure`. */
static float bezier_pressure(float2 a, float2 b, float pressure)
{
  const auto at = [](float p1, float p2, float t) {
    const float u = 1.0f - t;
    return 3.0f * u * u * t * p1 + 3.0f * u * t * t * p2 + t * t * t;
  };
  float lo = 0.0f, hi = 1.0f;
  for (int i = 0; i < 12; i++) {
    const float mid = 0.5f * (lo + hi);
    (at(a.x, b.x, mid) < pressure ? lo : hi) = mid;
  }
  return std::clamp(at(a.y, b.y, 0.5f * (lo + hi)), 0.0f, 1.0f);
}

/* How a pressure of 0-1 maps to size: y where the curve's x is `pressure`. With Use Pressure off, full. */
static float pressure_curve(const InkSettings &s, float pressure)
{
  return s.pressure_off ? 1.0f : bezier_pressure(s.pressure_curve_a, s.pressure_curve_b, pressure);
}

/* Mouse Pressure: a mouse this fast (screen pixels a second) presses fully (Faster = Heavier) or least (Faster =
 * Lighter); its speed is smoothed over about MOUSE_SPEED_SECONDS, and it never presses under MOUSE_LEAST. */
static constexpr float MOUSE_FULL_SPEED = 1500.0f;
static constexpr double MOUSE_SPEED_SECONDS = 0.05;
static constexpr float MOUSE_LEAST = 0.1f;

float ink_tool_pen_pressure(const InkSettings &s, float pressure)
{
  if (s.pressure_off) {
    return 1.0f;
  }
  pressure = std::clamp(std::isfinite(pressure) ? pressure : 1.0f, 0.0f, 1.0f);
  /* Handles on the diagonal make it straight: the pressure as it came. */
  const float2 a = s.tool_curve_a, b = s.tool_curve_b;
  return a.x == a.y && b.x == b.y ? pressure : bezier_pressure(a, b, pressure);
}

float InkStroke::tool_pressure(const InkSample &sample, bool pen)
{
  const InkSettings &s = settings_;
  if (s.pressure_off) {
    return 1.0f;
  }
  const float pressure = std::clamp(std::isfinite(sample.pressure) ? sample.pressure : 1.0f, 0.0f, 1.0f);
  if (pen) {
    return ink_tool_pen_pressure(s, pressure);
  }
  if (s.touch || s.mouse_pressure == MousePressure::None) {
    return pressure;
  }
  const float2 at = sample.pos / view_.pixel;
  const double time = std::isfinite(sample.time) ? sample.time : mouse_time_;
  if (mouse_seen_) {
    const double dt = time - mouse_time_;
    if (dt > 1e-4) {
      const float speed = float(double(distance(at, mouse_pos_)) / dt);
      mouse_speed_ += (speed - mouse_speed_) * float(std::min(1.0, dt / MOUSE_SPEED_SECONDS));
    }
  }
  mouse_pos_ = at;
  mouse_time_ = std::max(time, mouse_time_);
  mouse_seen_ = true;
  const float fast = std::clamp(mouse_speed_ / MOUSE_FULL_SPEED, 0.0f, 1.0f);
  return s.mouse_pressure == MousePressure::FasterHeavier ? MOUSE_LEAST + (1.0f - MOUSE_LEAST) * fast
                                                          : 1.0f - (1.0f - MOUSE_LEAST) * fast;
}

void InkStroke::begin(const InkSettings &settings, const InkView &view)
{
  *this = {};
  settings_ = settings;
  view_ = view;
}

float2 InkStroke::last_sample() const
{
  return recent_.empty() ? float2() : recent_.back().pos * view_.pixel;
}

float InkStroke::zoom() const
{
  return view_.pixel > 0.0f ? view_.document_pixel / view_.pixel : 1.0f;
}

/* What Speed leaves of the width or opacity: above 0 drawing fast takes `amount` of it away, below 0 drawing slowly
 * does (-100% to 100%). */
static float speed_keeps(float amount, float speed)
{
  const float fast = smooth_range(150.0f, 2500.0f, speed);
  return amount >= 0.0f ? 1.0f - amount * fast : 1.0f + amount * (1.0f - fast);
}

float InkStroke::radius(float pressure, float2 tilt, float speed, float nib) const
{
  const InkSettings &s = settings_;
  float v = (s.use_pressure ? pressure_curve(s, pressure) : 1.0f) * nib;
  v *= speed_keeps(s.speed_width, speed);
  if (s.tilt_width > 0.0f) {
    /* A pen leaning 60 degrees draws its full width. */
    const float lean = std::min(length(tilt) / 60.0f, 1.0f);
    v *= 1.0f + (lean - 1.0f) * s.tilt_width;
  }
  return s.min_size + (1.0f - s.min_size) * v;
}

float InkStroke::opacity(float pressure, float2 tilt, float speed) const
{
  const InkSettings &s = settings_;
  float o = s.opacity_pressure ? s.min_opacity + (1.0f - s.min_opacity) * pressure_curve(s, pressure) : 1.0f;
  o *= speed_keeps(s.speed_opacity, speed);
  if (s.tilt_opacity > 0.0f) {
    /* Leaning the pen over shades lighter, as the side of a pencil. */
    o *= 1.0f - s.tilt_opacity * std::min(length(tilt) / 60.0f, 1.0f);
  }
  return std::clamp(o, 0.0f, 1.0f);
}

float InkStroke::turn(float2 tilt) const
{
  const InkSettings &s = settings_;
  /* A mouse (a pen that never leaned) has no way to follow: not turned at all (raster_traced.cc's pen_turn). */
  if (!s.follow_pen || !leaned_) {
    return 0.0f;
  }
  /* Upright: the way it last leaned. */
  const float azimuth = length(tilt) > 1.0f ? std::atan2(tilt.y, tilt.x) : azimuth_;
  return s.pen_amount * azimuth + s.pen_offset * PI / 180.0f;
}

InkPoint InkStroke::point(const Node &node, float nib) const
{
  InkPoint p;
  p.pos = node.pos * view_.pixel;
  p.radius = radius(node.pressure, node.tilt, node.speed, nib);
  p.speed = node.speed;
  p.opacity = opacity(node.pressure, node.tilt, node.speed);
  p.turn = turn(node.tilt);
  p.pressure = std::clamp(pressure_curve(settings_, node.pressure), 0.0f, 1.0f);
  p.tilt = std::clamp(length(node.tilt) / 90.0f, 0.0f, 1.0f);
  p.time = float(node.time - start_);
  return p;
}

float InkStroke::nib(float2 heading) const
{
  const InkSettings &s = settings_;
  if (s.nib_direction <= 0.0f || length(heading) < 1e-6f) {
    return 1.0f;
  }
  const float across = std::abs(std::sin(std::atan2(heading.y, heading.x) - s.nib_angle * PI / 180.0f));
  return 1.0f - s.nib_direction * (1.0f - across);
}

void InkStroke::emit(std::vector<InkPoint> &out, Emitted &at, const Node &node) const
{
  const float apart = distance(node.pos, at.pos);
  if (!out.empty() && apart < MIN_SPACING) {
    /* A pen resting in place: pressing harder there still shows. */
    const InkPoint now = point(node, nib(at.heading));
    out.back().radius = std::max(out.back().radius, now.radius);
    out.back().opacity = std::max(out.back().opacity, now.opacity);
    out.back().pressure = std::max(out.back().pressure, now.pressure);
    return;
  }
  if (out.empty() && &out != &points_ && apart < 1e-4f) {
    /* The tail starting on the line's last point. */
    return;
  }
  if (!out.empty() || &out != &points_) {
    /* The way over the last few steps, so the nib's width doesn't flicker. */
    const float2 way = normalize(node.pos - at.pos);
    at.heading = length(at.heading) < 1e-6f ? way : normalize(at.heading * 0.75f + way * 0.25f);
  }
  const InkPoint now = point(node, nib(at.heading));
  if (out.size() == 1 && &out == &points_ && settings_.nib_direction > 0.0f) {
    /* The first point had no way to go yet: it takes the next one's. */
    out[0].radius = now.radius;
  }
  out.push_back(now);
  at.pos = node.pos;
}

void InkStroke::emit_curve(std::vector<InkPoint> &out, Emitted &at, const Node &before, const Node &a, const Node &b,
                           const Node &after) const
{
  /* Catmull-Rom, as a Bezier: each place's handles a sixth of the way from the place before it to the one after. */
  const float2 c0 = a.pos, c1 = a.pos + (b.pos - before.pos) / 6.0f, c2 = b.pos - (after.pos - a.pos) / 6.0f,
               c3 = b.pos;
  /* As many straight pieces as keep within the tolerance of the curve (its second differences bound how far a chord
   * strays). */
  const float bend = std::max(length(c0 - c1 * 2.0f + c2), length(c1 - c2 * 2.0f + c3));
  const int pieces = std::clamp(int(std::ceil(std::sqrt(0.75f * bend / CURVE_TOLERANCE))), 1, 64);
  for (int k = 1; k <= pieces; k++) {
    const float t = float(k) / float(pieces), u = 1.0f - t;
    Node n;
    n.pos = c0 * (u * u * u) + c1 * (3.0f * u * u * t) + c2 * (3.0f * u * t * t) + c3 * (t * t * t);
    n.pressure = a.pressure + (b.pressure - a.pressure) * t;
    n.tilt = lerp(a.tilt, b.tilt, t);
    n.speed = a.speed + (b.speed - a.speed) * t;
    n.time = a.time + (b.time - a.time) * double(t);
    emit(out, at, n);
  }
}

void InkStroke::even_out(std::vector<Node> &window, const std::vector<Node> &done, int passes) const
{
  /* Each place but the newest takes half its own place and a quarter of each neighbour's. */
  for (int pass = 0; pass < passes; pass++) {
    const std::vector<Node> was = window;
    for (size_t i = 0; i + 1 < was.size(); i++) {
      const float2 before = i == 0 ? done.back().pos : was[i - 1].pos;
      window[i].pos = was[i].pos * 0.5f + (before + was[i + 1].pos) * 0.25f;
    }
  }
}

void InkStroke::commit(std::vector<InkPoint> &out, Emitted &at, std::vector<Node> &done,
                       std::vector<Node> &window) const
{
  const Node node = window.front();
  window.erase(window.begin());
  const Node &a = done.back();
  const Node &before = done.size() >= 2 ? done[done.size() - 2] : a;
  emit_curve(out, at, before, a, node, window.empty() ? node : window.front());
  done.push_back(node);
  if (done.size() > 3) {
    done.erase(done.begin());
  }
}

/* Pressure follows the pen along the line, critically damped (it carries a rate, so the width never turns a corner),
 * over the larger of 8 screen pixels and half the line's width. A pen nearly still goes by time too (50 ms), so
 * pressing harder in place still shows; a moving one only by how far it went, however its samples come. */
float InkStroke::follow_pressure(const Raw &raw, float moved, double dt)
{
  const float window = std::max(8.0f, 0.5f * view_.half_width / view_.pixel);
  const float speed = dt > 1e-6 ? moved / float(dt) : 0.0f;
  const float still = window * float(std::min(dt, 0.05) / 0.05) / (1.0f + (speed / 24.0f) * (speed / 24.0f));
  const float step = std::hypot(moved, still);
  const float omega = 2.0f / window, x = omega * step;
  /* The spring's exact step for a target held still over it. */
  const float decay = std::exp(-x);
  const float change = pressure_ - raw.pressure;
  const float temp = (pressure_rate_ + omega * change) * step;
  pressure_rate_ = (pressure_rate_ - omega * temp) * decay;
  pressure_ = raw.pressure + (change + temp) * decay;
  return pressure_;
}

/* How far the steady clock moves for a sample at `time`: a pen's samples come in bursts, and uneven steps would show
 * as flats along a stabilized line, so it goes by the last few gaps on average. */
double InkStroke::clock_step(double time)
{
  const double gap = time - recent_.back().time;
  const auto average = [&]() {
    if (gaps_.empty()) {
      return std::clamp(gap, CLOCK_SHORTEST, CLOCK_LONGEST);
    }
    double sum = 0.0;
    for (const double g : gaps_) {
      sum += g;
    }
    return std::clamp(sum / double(gaps_.size()), CLOCK_SHORTEST, CLOCK_LONGEST);
  };
  const double was = f_.clock;
  if (gap > CLOCK_LONGEST || held_) {
    /* Back from a pause, or from a pen held still: one sample's time on, the clock starting over from here. */
    f_.clock += average();
    clock_offset_ = f_.clock - time;
    held_ = false;
  }
  else {
    gaps_.push_back(gap);
    if (gaps_.size() > GAPS_KEPT) {
      gaps_.erase(gaps_.begin());
    }
    f_.clock = std::clamp(f_.clock + average(), time + clock_offset_ - CLOCK_DRIFT, time + clock_offset_ + CLOCK_DRIFT);
  }
  return std::max(f_.clock - was, 0.0);
}

/* The stabilizer: two smoothing stages one after the other, each lagging by half the stabilization's lag, run in
 * short steps with the pen going straight from its last place to this one. Pressure goes through them too, so it
 * stays with its place. One place on the line for each sample. */
void InkStroke::take(Follow &f, std::vector<InkPoint> &out, const Raw &raw, double step, bool held) const
{
  const InkSettings &s = settings_;
  /* A pen zoomed out sends the line further for the same hand's wobble: a little more smoothing of what comes in. */
  const float z = zoom();
  if (settings_.pen && s.stabilization > 0.0f && z < 1.0f) {
    const float reach = std::min((1.0f - z) * 1.25f, 24.0f * z);
    const float off = distance(raw.pos, f.input);
    f.input += (raw.pos - f.input) * std::clamp((off - 0.05f * reach) / (4.0f * reach), 0.08f, 0.65f);
  }
  else {
    f.input = raw.pos;
  }
  Node node;
  node.tilt = raw.tilt;
  node.speed = recent_speed();
  /* When the pen got there (at 0% the line is at the pen; stabilized, worked out below). */
  node.time = raw.time;
  if (s.stabilization <= 0.0f) {
    node.pos = f.input;
    node.pressure = pressure_;
    if (!held) {
      emit(out, f.emitted, node);
      f.done = {node};
    }
    return;
  }
  const double tau = 0.5 * double(s.stabilization) * double(s.stabilization);
  const int steps = std::clamp(int(std::ceil(step / SUBSTEP)), 1, MAX_SUBSTEPS);
  const float alpha = float(1.0 - std::exp(-step / double(steps) / tau));
  const float2 from = f.target;
  const float from_pressure = f.target_pressure;
  for (int k = 1; k <= steps; k++) {
    const float along = float(k) / float(steps);
    const float2 goal = lerp(from, f.input, along);
    const float goal_pressure = from_pressure + (pressure_ - from_pressure) * along;
    f.stage[0] += (goal - f.stage[0]) * alpha;
    f.stage[1] += (f.stage[0] - f.stage[1]) * alpha;
    f.stage_pressure[0] += (goal_pressure - f.stage_pressure[0]) * alpha;
    f.stage_pressure[1] += (f.stage_pressure[0] - f.stage_pressure[1]) * alpha;
  }
  f.target = f.input;
  f.target_pressure = pressure_;
  const float2 near = f.stage[1] - f.input;
  if (dot(near, near) <= SNAP * SNAP) {
    f.stage.fill(f.input);
  }
  node.pos = f.stage[1];
  node.pressure = f.stage_pressure[1];
  /* When the pen was here: the line trails it by about the stabilizer's lag (none yet as the pen goes down, growing to
   * it), and creeping up to a pen held still it is no later than the pen's last sample. (Matching places on the pen's
   * way instead jumps about where the line cuts a quick scribble's corners.) Moving, by the steady clock that moves the
   * line: a pen's samples come in bursts, and by their own moments a burst's places, as far apart as any, would share
   * one moment, a taper by time flat across them. */
  const double at = held ? f.taken_at : f.clock - clock_offset_;
  const double lag = double(s.stabilization) * double(s.stabilization);
  const double behind = lag * (1.0 - std::exp(-std::max(at - start_, 0.0) / lag));
  const Node &last = f.window.empty() ? f.done.back() : f.window.back();
  if (f.run_on_distance > 0.0f) {
    /* Running on to where the pen lifted: timed as the pen went at the lift, from the line's end's moment, so the line
     * goes on as steadily timed as it was drawn and a taper by time narrows along it; slower only as needed to come
     * to the pen's last moment no later than at the pen (a pen slowing to lift). (By the clock they would all be the
     * pen's last moment once the line is a lag behind, the rest of the way at a taper's tip.) */
    const double gone = double(f.run_on_distance - std::min(distance(node.pos, raw.pos), f.run_on_distance));
    const double span = std::max(raw.time - f.run_on_time, 1e-6);
    const double speed = std::max(double(f.run_on_speed), double(f.run_on_distance) / span);
    node.time = std::min(f.run_on_time + gone / speed, raw.time);
  }
  else {
    node.time = std::clamp(at - behind, start_, raw.time);
  }
  /* Never before the last place's (a hold that took a later moment than a sample heard after it). */
  node.time = std::max(node.time, last.time);
  if (distance(node.pos, last.pos) < 1e-3f) {
    /* Nothing moved: a pen resting in place, pressing harder there. */
    Node &kept = f.window.empty() ? f.done.back() : f.window.back();
    kept.pressure = std::max(kept.pressure, node.pressure);
    return;
  }
  f.window.push_back(node);
  /* Zoomed out, a sample covers more of the drawing: evened out more often, and over more places. */
  const float zoomed_out = 1.0f / std::max(z, 1e-3f) - 1.0f;
  const int passes = std::clamp(int(std::lround(zoomed_out * 0.4f)) + 1, 1, 4);
  const size_t held_back = size_t(std::clamp(int(std::lround(zoomed_out * 0.6f)) + 2, 2, 8));
  even_out(f.window, f.done, passes);
  while (f.window.size() > held_back) {
    commit(out, f.emitted, f.done, f.window);
  }
}

void InkStroke::add(const InkSample &sample)
{
  if (finished_ || !std::isfinite(sample.pos.x) || !std::isfinite(sample.pos.y)) {
    return;
  }
  /* A mouse always sends full pressure: anything else is a pen. Asked of the pressure as it came, before Use
   * Pressure's (a mouse's from its speed is still a mouse's). */
  if (sample.pressure != 1.0f) {
    settings_.pen = true;
  }
  InkSample taken = sample;
  taken.pressure = tool_pressure(sample, settings_.pen);
  if (inputs_.size() < INPUTS_KEPT) {
    inputs_.push_back(sample);
    pressed_inputs_.push_back(taken);
  }
  Raw raw{taken.pos / view_.pixel, taken.time, taken.pressure, taken.tilt};
  /* A sample with no moment of its own (not a number) comes at the last one's. */
  if (!std::isfinite(raw.time)) {
    raw.time = recent_.empty() ? 0.0 : recent_.back().time;
  }
  if (length(sample.tilt) > 1.0f) {
    azimuth_ = std::atan2(sample.tilt.y, sample.tilt.x);
    leaned_ = true;
  }
  if (recent_.empty()) {
    /* Pressure starts at what the pen pressed with, and the line at the pen. */
    recent_.push_back(raw);
    pressure_ = f_.target_pressure = raw.pressure;
    f_.stage_pressure.fill(raw.pressure);
    f_.input = f_.target = raw.pos;
    f_.stage.fill(raw.pos);
    f_.clock = f_.taken_at = start_ = latest_ = raw.time;
    path_ = {raw};
    const Node node{raw.pos, raw.pressure, raw.tilt, 0.0f, raw.time};
    f_.done = {node};
    emit(points_, f_.emitted, node);
    return;
  }
  /* Samples can share a moment (a pen with no clock, a frame's mouse). */
  raw.time = std::max(raw.time, recent_.back().time + 1e-4);
  /* A sample made before the moment the last hold took (the pen was moving, only heard late) starts the clock again
   * from its own moment, as after any hold (clock_step). Carried on from the hold's later moment instead, the places
   * after it would share one, a taper by time flat across them. Its lateness counts from the next hold. */
  const float moved = distance(raw.pos, recent_.back().pos);
  const double gap = raw.time - recent_.back().time;
  follow_pressure(raw, moved, gap);
  const double step = clock_step(raw.time);
  recent_.push_back(raw);
  path_.push_back(raw);
  if (path_.size() > 1024) {
    /* Only its end is wanted: where the pen has been still. */
    path_.erase(path_.begin(), path_.begin() + 512);
  }
  while (recent_.size() > 2 && raw.time - recent_[1].time > RECENT_SECONDS) {
    recent_.erase(recent_.begin());
  }
  f_.taken_at = raw.time;
  latest_ = std::max(latest_, raw.time);
  take(f_, points_, raw, step, false);
}

bool InkStroke::hold(double now)
{
  if (recent_.empty() || finished_ || !std::isfinite(now)) {
    return false;
  }
  if (inputs_.size() < INPUTS_KEPT) {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    inputs_.push_back({{nan, nan}, 0.0f, {}, now});
    pressed_inputs_.push_back(inputs_.back());
  }
  /* A tablet's samples carry the moment the pen was there and reach us a little later: a pen moving fast but heard
   * late is not held still. Its wait is counted from that lateness (the most of the last moments', as it varies). */
  if (recent_.back().time != delay_seen_) {
    delay_seen_ = recent_.back().time;
    delays_.emplace_back(now, now - recent_.back().time);
  }
  while (delays_.size() > 1 && now - delays_.front().first > DELAY_SECONDS) {
    delays_.erase(delays_.begin());
  }
  double delay = 0.0;
  for (const auto &[at, late] : delays_) {
    delay = std::max(delay, late);
  }
  now -= std::min(delay, DELAY_LONGEST);
  /* Still down: a taper by time counts the wait. */
  latest_ = std::max(latest_, now);
  if (settings_.stabilization <= 0.0f) {
    return false;
  }
  /* Waiting longer than samples usually take to come (most of them: the slowest quarter left out). */
  double usual = HOLD_LONGEST;
  if (!gaps_.empty()) {
    std::vector<double> gaps = gaps_;
    std::sort(gaps.begin(), gaps.end());
    usual = std::min(HOLD_LONGEST, 1.35 * gaps[(gaps.size() * 3) / 4] + 0.001);
  }
  const double step = std::min(now - f_.taken_at, CLOCK_LONGEST);
  if (now - recent_.back().time <= usual || step <= 0.0) {
    return false;
  }
  const size_t had = points_.size() + f_.window.size();
  const float2 was = f_.stage[1];
  f_.taken_at = now;
  held_ = true;
  f_.clock += step;
  take(f_, points_, recent_.back(), step, true);
  return points_.size() + f_.window.size() != had || distance(f_.stage[1], was) > 1e-4f;
}

InkView InkStroke::view() const
{
  InkView v = view_;
  if (recent_.empty() || finished_) {
    v.end_time = recent_.empty() ? -1.0f : finished_end_;
    return v;
  }
  /* The line's end, at the moment the pen was there, and then however long the pen has been still at its last place:
   * a pause before lifting counts (a round end) even while a stabilized line is still creeping up, and a pen lifted
   * moving ends the line on a point. */
  const Node &last = f_.window.empty() ? f_.done.back() : f_.window.back();
  double arrived = path_.back().time;
  for (size_t k = path_.size(); k-- > 0;) {
    if (distance(path_[k].pos, path_.back().pos) > 1.0f) {
      break;
    }
    arrived = path_[k].time;
  }
  const double still = std::max(latest_ - arrived, 0.0);
  v.end_time = float(std::min(last.time, arrived) + still - start_);
  return v;
}

/* The pen's speed over the last moment (screen pixels a second). Going by where it got to, not the way
 * it went: a wobble in place is not speed. */
float InkStroke::recent_speed() const
{
  const Raw &last = recent_.back();
  size_t from = recent_.size() - 1;
  while (from > 0 && last.time - recent_[from].time < 0.04) {
    from--;
  }
  const double dt = last.time - recent_[from].time;
  return dt > 1e-5 ? float(distance(last.pos, recent_[from].pos) / dt) : 0.0f;
}

/* Lifted, the stabilizer goes on taking the pen's last place until its line gets there (as Ruwa's does):
 * the line ends where the pen left, not a lag behind it. Taken a sample's usual gap at a time, as the stabilizer
 * would with the pen held still there, so it slows into the place on the way the line was going; then, as at any
 * end, the last places evened out a few more times and on to the line. */
std::vector<InkPoint> InkStroke::ending(Follow &f) const
{
  std::vector<InkPoint> out;
  const Raw &pen = recent_.back();
  const float far = distance(f.stage[1], pen.pos);
  const bool run = settings_.stabilization > 0.0f && far > RUN_ON_NEAR;
  if (run) {
    double gap = 1.0 / 200.0;
    if (!gaps_.empty()) {
      gap = 0.0;
      for (const double g : gaps_) {
        gap += g;
      }
      gap = std::clamp(gap / double(gaps_.size()), CLOCK_SHORTEST, CLOCK_LONGEST);
    }
    f.run_on_time = (f.window.empty() ? f.done.back() : f.window.back()).time;
    f.run_on_distance = far;
    f.run_on_speed = recent_speed();
    for (int i = 0; i < RUN_ON_MOST && distance(f.stage[1], pen.pos) > RUN_ON_NEAR; i++) {
      f.clock += gap;
      take(f, out, pen, gap, false);
    }
    f.run_on_distance = 0.0f;
  }
  const Node end = f.window.empty() ? f.done.back() : f.window.back();
  if (!f.window.empty()) {
    even_out(f.window, f.done, LIFT_PASSES);
    while (!f.window.empty()) {
      commit(out, f.emitted, f.done, f.window);
    }
  }
  if (run && !out.empty()) {
    /* Its last places, slowing in, were closer together than points are kept: the last point goes where they got
     * to, at the pen. */
    out.back().pos = end.pos * view_.pixel;
    out.back().time = std::max(out.back().time, float(end.time - start_));
  }
  return out;
}

std::vector<InkPoint> InkStroke::tail() const
{
  if (recent_.empty()) {
    return {};
  }
  Follow f = f_;
  return ending(f);
}

std::vector<InkPoint> InkStroke::tail(float2 pen) const
{
  std::vector<InkPoint> out = tail();
  if (settings_.stabilization > 0.0f || recent_.empty() || finished_) {
    return out;
  }
  Node node{pen / view_.pixel, pressure_, recent_.back().tilt, recent_speed(), latest_};
  Emitted at = f_.emitted;
  if (distance(node.pos, at.pos) >= MIN_SPACING) {
    emit(out, at, node);
  }
  return out;
}

void InkStroke::finish()
{
  if (recent_.empty() || finished_) {
    return;
  }
  const std::vector<InkPoint> rest = ending(f_);
  finished_end_ = view().end_time;
  points_.insert(points_.end(), rest.begin(), rest.end());
  finished_ = true;
}

float ink_stabilization_from_old(int stabilizer, float smoothing, float string_length, float streamline,
                                 float averaging, float motion_filtering)
{
  /* The lag each had (seconds) at an even pace of drawing. */
  double lag = 0.0;
  switch (stabilizer) {
    case 0:
      return 0.0f;
    case 1:
      /* Smart: a critically damped spring, at the stiffness it had for a slow pen. */
      if (smoothing <= 0.0f) {
        return 0.0f;
      }
      lag = 2.0 / (2.0 * PI * 12.0 * std::pow(1.0 / 6.0, double(smoothing)));
      break;
    case 2:
      /* Pulled String: its length, at 300 screen pixels a second. */
      lag = std::max(double(string_length), 0.0) / 300.0;
      break;
    default:
      lag = 0.2 * double(streamline) * double(streamline) + 0.15 * double(averaging);
      if (motion_filtering > 0.0f) {
        lag += 1.0 / (2.0 * PI * 10.0 * std::pow(0.06, double(motion_filtering)));
      }
      break;
  }
  return float(std::clamp(std::sqrt(lag), 0.0, 1.0));
}

float ink_taper_from_old(float fraction)
{
  return std::clamp(std::max(fraction, 0.0f) * TAPER_WIDTHS_MAX / TAPER_WIDTHS, 0.0f, 1.0f);
}

float ink_tolerance(float fidelity)
{
  return 2.5f * std::pow(0.1f, std::clamp(fidelity, 0.0f, 1.0f));
}

void ink_tapers_from_thins(int thins, bool pressure, bool opacity_pressure, float &start, float &end,
                           float &opacity_start, float &opacity_end)
{
  const bool size = thins < 0 ? pressure : (thins & 1) != 0;
  const bool opacity = thins < 0 ? opacity_pressure : (thins & 2) != 0;
  opacity_start = opacity ? start : 0.0f;
  opacity_end = opacity ? end : 0.0f;
  if (!size) {
    start = end = 0.0f;
  }
}

void ink_taper(std::vector<InkPoint> &points, const InkSettings &settings, const InkView &view)
{
  /* Each taper's length as a share of its whole: the size's, then the opacity's; Same Start and End, the end's the
   * start's. */
  const bool same = settings.taper_same;
  const float amounts[4] = {std::clamp(settings.taper_start, 0.0f, 1.0f),
                            std::clamp(same ? settings.taper_start : settings.taper_end, 0.0f, 1.0f),
                            std::clamp(settings.opacity_taper_start, 0.0f, 1.0f),
                            std::clamp(same ? settings.opacity_taper_start : settings.opacity_taper_end, 0.0f, 1.0f)};
  const int end_shape = same ? settings.taper_start_shape : settings.taper_end_shape;
  const TimingCurve &end_curve = same ? settings.taper_start_curve : settings.taper_end_curve;
  const bool tapers = amounts[0] > 0.0f || amounts[1] > 0.0f || amounts[2] > 0.0f || amounts[3] > 0.0f;
  /* One point too: a pen held where it went down, a dot growing as it waits (by time; by length a dot has no taper). */
  if (!tapers || points.empty()) {
    return;
  }
  if (view.half_width > 0.0f) {
    /* A taper is worked out at the points, so points far apart (a quick flick's two samples) get places between them,
     * a brush's width apart at most: or both ends of a two-point line would be a taper's tip, and nothing full. */
    const float most = 2.0f * view.half_width;
    std::vector<InkPoint> dense;
    dense.reserve(points.size());
    for (size_t i = 0; i < points.size(); i++) {
      if (i > 0) {
        const InkPoint &a = points[i - 1], &b = points[i];
        const int pieces = std::min(int(std::ceil(distance(a.pos, b.pos) / most)), 256);
        for (int k = 1; k < pieces; k++) {
          const float t = float(k) / float(pieces);
          InkPoint p = a;
          p.pos = lerp(a.pos, b.pos, t);
          p.radius = a.radius + (b.radius - a.radius) * t;
          p.speed = a.speed + (b.speed - a.speed) * t;
          p.opacity = a.opacity + (b.opacity - a.opacity) * t;
          p.turn = a.turn + (b.turn - a.turn) * t;
          p.pressure = a.pressure + (b.pressure - a.pressure) * t;
          p.tilt = a.tilt + (b.tilt - a.tilt) * t;
          p.time = a.time + (b.time - a.time) * t;
          dense.push_back(p);
        }
      }
      dense.push_back(points[i]);
    }
    points = std::move(dense);
  }
  const size_t n = points.size();
  std::vector<float> along(n, 0.0f);
  for (size_t i = 1; i < n; i++) {
    along[i] = along[i - 1] + distance(points[i - 1].pos, points[i].pos);
  }
  const float total = along.back();
  /* How far into each taper every point is: from the start, and to the end. */
  std::vector<float> from_start(n), to_end(n);
  /* Each taper's length: the size's start and end, then the opacity's. */
  float lengths[4];
  if (settings.taper_time) {
    /* By the pen's time, to the moment the line is seen at (the pen still down, waiting, counts). A point stands for
     * the time from its getting there to the next one's, and shows its widest over it: so a pause leaves the end (or
     * the start) round, the narrowing all hidden under the line's width there. The last point grows by when it got
     * there, not by the wait after it, which would swell a quick flick's end into a blob; but a lone point (a pen held
     * where it went down) stands for the time up to the moment seen, a dot growing as it waits. */
    const float t0 = points.front().time;
    const float t1 = std::max(points.back().time, view.end_time >= 0.0f ? view.end_time : points.back().time);
    for (size_t i = 0; i < n; i++) {
      from_start[i] = (i + 1 < n ? points[i + 1].time : n == 1 ? t1 : points[i].time) - t0;
      to_end[i] = t1 - points[i].time;
    }
    for (int k = 0; k < 4; k++) {
      lengths[k] = amounts[k] * TAPER_SECONDS;
    }
  }
  else {
    /* Each end as long as its share of TAPER_WIDTHS of the brush's size (not the width under the pen: a light press
     * doesn't shorten it), and never more than a third of the line: on a short line the size's both shorten alike,
     * keeping their shape and a full middle, and so do the opacity's. */
    for (size_t i = 0; i < n; i++) {
      from_start[i] = along[i];
      to_end[i] = total - along[i];
    }
    const float size = 2.0f * view.half_width;
    for (int k = 0; k < 4; k++) {
      lengths[k] = amounts[k] * TAPER_WIDTHS * size;
    }
    for (int pair = 0; pair < 4; pair += 2) {
      if (const float longest = std::max(lengths[pair], lengths[pair + 1]); longest > total / 3.0f) {
        lengths[pair] *= total / (3.0f * longest);
        lengths[pair + 1] *= total / (3.0f * longest);
      }
    }
  }
  const float start = lengths[0], end = lengths[1], fade_start = lengths[2], fade_end = lengths[3];
  for (size_t i = 0; i < n; i++) {
    InkPoint &p = points[i];
    /* Each end in its own shape (at first Inverse Square: eased into the line's width, level where it meets it, a
     * drawn point rather than a straight wedge); only inside it, as a Custom curve may end short of full. */
    float f = 1.0f;
    if (start > 0.0f && from_start[i] < start) {
      f = std::min(f, taper_shape_at(settings.taper_start_shape, settings.taper_start_curve, from_start[i] / start));
    }
    if (end > 0.0f && to_end[i] < end) {
      f = std::min(f, taper_shape_at(end_shape, end_curve, to_end[i] / end));
    }
    p.radius *= std::clamp(f, 0.0f, 1.0f);
    /* The opacity's ends fade evenly (even as seen: brush_stroke lays overlapping stamps so they add up to it). */
    float g = 1.0f;
    if (fade_start > 0.0f && from_start[i] < fade_start) {
      g = std::min(g, from_start[i] / fade_start);
    }
    if (fade_end > 0.0f && to_end[i] < fade_end) {
      g = std::min(g, to_end[i] / fade_end);
    }
    p.opacity *= std::clamp(g, 0.0f, 1.0f);
    /* How far into a taper it is (the size's, else the opacity's), for the brush's own dynamics. */
    const float in = start > 0.0f || end > 0.0f ? start : fade_start, out = start > 0.0f || end > 0.0f ? end : fade_end;
    float into = 1.0f;
    if (in > 0.0f) {
      into = std::min(into, from_start[i] / in);
    }
    if (out > 0.0f) {
      into = std::min(into, to_end[i] / out);
    }
    p.taper = std::clamp(into, 0.0f, 1.0f);
  }
}

InkSettings ink_settings_from_brush(const BrushSettings &b, const InkSettings &tool)
{
  InkSettings ink = tool;
  ink.stabilization = b.draw_stabilization;
  /* Pressure's say in the size and opacity is the brush's dynamics, as the Traced engine draws them. */
  ink.use_pressure = b.dynamics[BrushDynamic::Size][BrushInput::Pressure].on;
  ink.pressure_curve_a = {b.draw_curve_ax, b.draw_curve_ay};
  ink.pressure_curve_b = {b.draw_curve_bx, b.draw_curve_by};
  ink.min_size = b.draw_min_size;
  ink.opacity_pressure = b.dynamics[BrushDynamic::Opacity][BrushInput::Pressure].on;
  ink.min_opacity = b.draw_min_opacity;
  ink.flow_pressure = b.draw_flow_pressure;
  ink.bleed_pressure = b.draw_bleed_pressure;
  /* Any of the brush's own dynamics read by the pen (a Fitted brush's Drawing ones are never stored there). */
  ink.pen_dynamics = false;
  for (const BrushDynamics &d : b.dynamics.of) {
    for (const BrushInput input : {BrushInput::Pressure, BrushInput::Tilt, BrushInput::Speed}) {
      ink.pen_dynamics = ink.pen_dynamics || d[input].on;
    }
  }
  ink.speed_width = b.draw_speed_size;
  ink.speed_opacity = b.draw_speed_opacity;
  ink.tilt_width = b.draw_tilt_size;
  ink.tilt_opacity = b.draw_tilt_opacity;
  ink.follow_pen = b.draw_follow_pen;
  ink.pen_amount = b.draw_pen_amount;
  ink.pen_offset = b.draw_pen_offset;
  ink.nib_angle = b.draw_nib_angle;
  ink.nib_direction = b.draw_nib_direction;
  ink.taper_start = b.draw_start_taper;
  ink.taper_end = b.draw_end_taper;
  ink.opacity_taper_start = b.draw_start_opacity_taper;
  ink.opacity_taper_end = b.draw_end_opacity_taper;
  ink.taper_same = b.draw_taper_same;
  ink.taper_time = b.draw_taper_time;
  ink.taper_start_shape = b.draw_start_taper_shape;
  ink.taper_end_shape = b.draw_end_taper_shape;
  ink.taper_start_curve = b.draw_start_taper_curve;
  ink.taper_end_curve = b.draw_end_taper_curve;
  return ink;
}

void ink_settings_to_brush(const InkSettings &ink, BrushSettings &b)
{
  b.draw_stabilization = ink.stabilization;
  b.dynamics[BrushDynamic::Size][BrushInput::Pressure].on = ink.use_pressure;
  b.draw_curve_ax = ink.pressure_curve_a.x;
  b.draw_curve_ay = ink.pressure_curve_a.y;
  b.draw_curve_bx = ink.pressure_curve_b.x;
  b.draw_curve_by = ink.pressure_curve_b.y;
  b.draw_min_size = ink.min_size;
  b.dynamics[BrushDynamic::Opacity][BrushInput::Pressure].on = ink.opacity_pressure;
  b.draw_min_opacity = ink.min_opacity;
  b.draw_flow_pressure = ink.flow_pressure;
  b.draw_bleed_pressure = ink.bleed_pressure;
  b.draw_speed_size = ink.speed_width;
  b.draw_speed_opacity = ink.speed_opacity;
  b.draw_tilt_size = ink.tilt_width;
  b.draw_tilt_opacity = ink.tilt_opacity;
  b.draw_follow_pen = ink.follow_pen;
  b.draw_pen_amount = ink.pen_amount;
  b.draw_pen_offset = ink.pen_offset;
  b.draw_nib_angle = ink.nib_angle;
  b.draw_nib_direction = ink.nib_direction;
  b.draw_start_taper = ink.taper_start;
  b.draw_end_taper = ink.taper_end;
  b.draw_start_opacity_taper = ink.opacity_taper_start;
  b.draw_end_opacity_taper = ink.opacity_taper_end;
  b.draw_taper_same = ink.taper_same;
  b.draw_taper_time = ink.taper_time;
  b.draw_start_taper_shape = ink.taper_start_shape;
  b.draw_end_taper_shape = ink.taper_end_shape;
  b.draw_start_taper_curve = ink.taper_start_curve;
  b.draw_end_taper_curve = ink.taper_end_curve;
}

namespace {

/* One Bezier segment, from sample `first` to sample `last`. */
struct FitSegment {
  int first = 0, last = 0;
  float2 ctrl[4];
};

float2 bezier_at(const float2 c[4], float t)
{
  const float u = 1.0f - t;
  return c[0] * (u * u * u) + c[1] * (3.0f * u * u * t) + c[2] * (3.0f * u * t * t) + c[3] * (t * t * t);
}

/* Schneider's "An Algorithm for Automatically Fitting Digitized Curves" (Graphics Gems I), in screen pixels: a fill's
 * edge (ink_fit_ring). */
struct Fitter {
  const std::vector<float2> &p;
  /* How far along the line each sample is, and its half width. */
  const std::vector<float> &along;
  float tolerance;
  /* Each sample's place along the segment being fitted. */
  std::vector<float> u;
  std::vector<FitSegment> segments;

  /* Which way the line goes from sample i, forward (step 1) or back (step -1), over `reach` pixels: closer
   * than that a sample's step says more about the pen than the line. */
  float2 direction(int i, int step, int limit, float reach = 4.0f) const
  {
    int j = i;
    while (j != limit && std::abs(along[j] - along[i]) < reach) {
      j += step;
    }
    return normalize(p[j] - p[i]);
  }

  /* How far to look for the way a stretch of the line goes: further the longer it is, so what wobble is left
   * doesn't set a long segment's direction. */
  float reach_for(int first, int last) const
  {
    return std::clamp((along[last] - along[first]) * 0.25f, 4.0f, 40.0f);
  }

  void chord_places(int first, int last)
  {
    const float span = along[last] - along[first];
    for (int i = first; i <= last; i++) {
      u[i] = span > 0.0f ? (along[i] - along[first]) / span : 0.0f;
    }
  }

  /* The handles' lengths that fit the samples best, for handles going `t1` and `t2`. */
  void solve(FitSegment &seg, float2 t1, float2 t2) const
  {
    const float2 a = p[seg.first], b = p[seg.last];
    double c00 = 0.0, c01 = 0.0, c11 = 0.0, x0 = 0.0, x1 = 0.0;
    for (int i = seg.first; i <= seg.last; i++) {
      const double t = u[i], v = 1.0 - t;
      const double b0 = v * v * v, b1 = 3.0 * v * v * t, b2 = 3.0 * v * t * t, b3 = t * t * t;
      const double a0x = t1.x * b1, a0y = t1.y * b1, a1x = t2.x * b2, a1y = t2.y * b2;
      c00 += a0x * a0x + a0y * a0y;
      c01 += a0x * a1x + a0y * a1y;
      c11 += a1x * a1x + a1y * a1y;
      const double rx = p[i].x - a.x * (b0 + b1) - b.x * (b2 + b3);
      const double ry = p[i].y - a.y * (b0 + b1) - b.y * (b2 + b3);
      x0 += a0x * rx + a0y * ry;
      x1 += a1x * rx + a1y * ry;
    }
    const double det = c00 * c11 - c01 * c01;
    double left = 0.0, right = 0.0;
    if (std::abs(det) > 1e-12) {
      left = (x0 * c11 - x1 * c01) / det;
      right = (c00 * x1 - c01 * x0) / det;
    }
    const double span = along[seg.last] - along[seg.first];
    /* No good answer (too few samples, or an S the tangents can't make): a third of the way. */
    const auto usable = [span](double v) { return v > 1e-3 * span && v < 1.5 * span; };
    /* Nor handles reaching past each other along the way from end to end: the curve folds back between two samples
     * (a fast pen's are far apart) into a crease the line never had. */
    const float2 chord = b - a;
    const float chord_length = length(chord);
    const bool folds = chord_length > 1e-6f &&
                       left * dot(t1, chord) - right * dot(t2, chord) > double(chord_length) * chord_length;
    if (!usable(left) || !usable(right) || folds) {
      left = right = span / 3.0;
    }
    seg.ctrl[0] = a;
    seg.ctrl[1] = a + t1 * float(left);
    seg.ctrl[2] = b + t2 * float(right);
    seg.ctrl[3] = b;
  }

  /* The worst sample's error, and which it is. */
  float error(const FitSegment &seg, int *r_worst) const
  {
    float worst = 0.0f;
    *r_worst = (seg.first + seg.last) / 2;
    for (int i = seg.first + 1; i < seg.last; i++) {
      const float e = distance(bezier_at(seg.ctrl, u[i]), p[i]);
      if (e > worst) {
        worst = e;
        *r_worst = i;
      }
    }
    return worst;
  }

  /* Newton's step: each sample's place on the segment moved to the nearest to it. */
  void refine_places(const FitSegment &seg)
  {
    const float2 *c = seg.ctrl;
    const float2 d1[3] = {(c[1] - c[0]) * 3.0f, (c[2] - c[1]) * 3.0f, (c[3] - c[2]) * 3.0f};
    const float2 d2[2] = {(d1[1] - d1[0]) * 2.0f, (d1[2] - d1[1]) * 2.0f};
    for (int i = seg.first + 1; i < seg.last; i++) {
      const float t = u[i], v = 1.0f - t;
      const float2 off = bezier_at(c, t) - p[i];
      const float2 q1 = d1[0] * (v * v) + d1[1] * (2.0f * v * t) + d1[2] * (t * t);
      const float2 q2 = d2[0] * v + d2[1] * t;
      const float den = dot(q1, q1) + dot(off, q2);
      if (std::abs(den) > 1e-9f) {
        u[i] = std::clamp(t - dot(off, q1) / den, 0.0f, 1.0f);
      }
    }
  }

  /* One segment over the samples, if one will do. */
  bool fit_one(int first, int last, float2 t1, float2 t2, FitSegment *r_seg, int *r_worst)
  {
    FitSegment &seg = *r_seg;
    seg.first = first;
    seg.last = last;
    chord_places(first, last);
    solve(seg, t1, t2);
    float e = error(seg, r_worst);
    if (e <= tolerance) {
      return true;
    }
    /* Near enough for better places along it to help. */
    if (e <= tolerance * 4.0f) {
      for (int i = 0; i < 4; i++) {
        refine_places(seg);
        solve(seg, t1, t2);
        e = error(seg, r_worst);
        if (e <= tolerance) {
          return true;
        }
      }
    }
    return false;
  }

  /* Where to split near the worst sample: a sample as near the fit as there is, close by. Splitting on what is
   * left of a wobble's crest would pin the line there, and the next crest would then be twice as far off, so
   * every wobble would get a point. */
  int settled(const FitSegment &seg, int worst) const
  {
    int best = worst;
    float best_off = distance(bezier_at(seg.ctrl, u[worst]), p[worst]);
    for (const int step : {-1, 1}) {
      for (int i = worst + step; i > seg.first && i < seg.last && std::abs(along[i] - along[worst]) < 12.0f; i += step) {
        const float off = distance(bezier_at(seg.ctrl, u[i]), p[i]);
        if (off < best_off) {
          best_off = off;
          best = i;
        }
      }
    }
    return best_off < tolerance * 0.35f ? best : worst;
  }

  void fit(int first, int last, float2 t1, float2 t2)
  {
    FitSegment seg;
    int worst = 0;
    if (fit_one(first, last, t1, t2, &seg, &worst) || last - first < 2) {
      segments.push_back(seg);
      return;
    }
    worst = settled(seg, std::clamp(worst, first + 1, last - 1));
    const float reach = reach_for(first, last);
    const float2 middle = normalize(direction(worst, 1, last, reach) - direction(worst, -1, first, reach));
    fit(first, worst, t1, middle * -1.0f);
    fit(worst, last, middle, t2);
  }

  /* Takes away the points the split left that aren't needed: a split falls at the worst place, not the best. */
  void merge(size_t from)
  {
    for (int pass = 0; pass < 3; pass++) {
      bool merged = false;
      for (size_t k = from; k + 1 < segments.size();) {
        const FitSegment &a = segments[k], &b = segments[k + 1];
        FitSegment seg;
        int worst = 0;
        if (fit_one(a.first, b.last, normalize(a.ctrl[1] - a.ctrl[0]), normalize(b.ctrl[2] - b.ctrl[3]), &seg, &worst)) {
          segments[k] = seg;
          segments.erase(segments.begin() + k + 1);
          merged = true;
        }
        else {
          k++;
        }
      }
      if (!merged) {
        break;
      }
    }
  }
};

}  // namespace

std::vector<InkKnot> ink_fit_ring(const std::vector<float2> &ring, float tolerance, float pixel)
{
  OANIM_PROFILE("ink_fit_ring");
  /* Its corners, in screen pixels, with no sides too short to say which way they go. */
  std::vector<float2> sides;
  for (const float2 &point : ring) {
    const float2 at = point / pixel;
    if (sides.empty() || distance(at, sides.back()) >= 0.2f) {
      sides.push_back(at);
    }
  }
  while (sides.size() > 3 && distance(sides.back(), sides.front()) < 0.2f) {
    sides.pop_back();
  }
  const int count = int(sides.size());
  std::vector<InkKnot> knots;
  if (count < 3) {
    return knots;
  }
  std::vector<int> sharp;
  for (int i = 0; i < count; i++) {
    const float2 in = normalize(sides[i] - sides[(i + count - 1) % count]);
    const float2 out = normalize(sides[(i + 1) % count] - sides[i]);
    if (dot(in, out) < std::cos(40.0f * PI / 180.0f)) {
      sharp.push_back(i);
    }
  }
  /* Going round from a corner if it has one, every few pixels: a fit only looks at its samples, and a long
   * straight side has none between its ends. */
  const int first = sharp.empty() ? 0 : sharp.front();
  std::vector<float2> p;
  std::vector<float> along;
  std::vector<int> ends;
  const auto add = [&](float2 at) {
    along.push_back(p.empty() ? 0.0f : along.back() + distance(at, p.back()));
    p.push_back(at);
  };
  for (int k = 0; k < count; k++) {
    const int i = (first + k) % count;
    if (std::binary_search(sharp.begin(), sharp.end(), i)) {
      ends.push_back(int(p.size()));
    }
    const float2 a = sides[i], b = sides[(i + 1) % count];
    const int steps = std::max(int(distance(a, b) / 3.0f), 1);
    for (int s = 0; s < steps; s++) {
      add(lerp(a, b, float(s) / float(steps)));
    }
  }
  add(sides[first]);
  const int last = int(p.size()) - 1;
  const bool cornered = !ends.empty();
  if (!cornered) {
    ends.push_back(0);
  }
  ends.push_back(last);
  /* A loop needs at least three points: runs split at their middles, smoothly, until it has them. */
  std::vector<bool> corner(p.size(), false);
  for (const int end : ends) {
    corner[end] = cornered;
  }
  while (ends.size() < 4) {
    size_t longest = 0;
    for (size_t i = 0; i + 1 < ends.size(); i++) {
      if (ends[i + 1] - ends[i] > ends[longest + 1] - ends[longest]) {
        longest = i;
      }
    }
    if (ends[longest + 1] - ends[longest] < 2) {
      return knots;
    }
    ends.insert(ends.begin() + longest + 1, (ends[longest] + ends[longest + 1]) / 2);
  }

  Fitter fitter{p, along, tolerance, std::vector<float>(p.size(), 0.0f), {}};
  /* The way the line goes through a smooth end. */
  const auto through = [&](int i) {
    const int before = i == 0 ? last : i, after = i == last ? 0 : i;
    return normalize(fitter.direction(after, 1, last) - fitter.direction(before, -1, 0));
  };
  for (size_t i = 0; i + 1 < ends.size(); i++) {
    const int a = ends[i], b = ends[i + 1];
    const float2 t1 = corner[a] ? fitter.direction(a, 1, b, 6.0f) : through(a);
    const float2 t2 = corner[b] ? fitter.direction(b, -1, a, 6.0f) : through(b) * -1.0f;
    const size_t from = fitter.segments.size();
    fitter.fit(a, b, t1, t2);
    fitter.merge(from);
  }

  const std::vector<FitSegment> &segments = fitter.segments;
  knots.resize(segments.size());
  for (size_t i = 0; i < segments.size(); i++) {
    const FitSegment &segment = segments[i], &before = segments[(i + segments.size() - 1) % segments.size()];
    knots[i].pos = p[segment.first] * pixel;
    knots[i].corner = corner[segment.first];
    knots[i].handle_in = (before.ctrl[2] - before.ctrl[3]) * pixel;
    knots[i].handle_out = (segment.ctrl[1] - segment.ctrl[0]) * pixel;
  }
  return knots;
}

InkSweep ink_sweep(std::vector<InkPoint> points, const InkSettings &settings, const InkView &view)
{
  /* A tap: its widest, as a dot's. */
  float widest = 0.0f;
  for (const InkPoint &point : points) {
    widest = std::max(widest, point.radius);
  }
  ink_taper(points, settings, view);
  std::vector<float2> centers;
  std::vector<float> radii;
  const auto add = [&](const InkPoint &point) {
    centers.push_back(point.pos);
    radii.push_back(point.radius * view.half_width);
  };
  /* The samples let go since the last one kept: where the line turned back among them is kept after all, or the turn's
   * tip would be left out. */
  size_t after = 0;
  const auto turns = [&](size_t to) {
    for (;;) {
      size_t tip = to;
      float out = 0.0f;
      for (size_t i = after; i < to; i++) {
        const float d = distance_to_segment(points[i].pos, centers.back(), points[to].pos);
        if (d > std::max({out, view.pixel * 0.5f, points[i].radius * view.half_width * 0.02f})) {
          out = d;
          tip = i;
        }
      }
      if (tip == to) {
        return;
      }
      add(points[tip]);
      after = tip + 1;
    }
  };
  for (size_t i = 0; i < points.size(); i++) {
    /* Fewer than the line has: every sample's disc would only cost time, this close together. */
    if (centers.empty() || distance(points[i].pos, centers.back()) >=
                               std::max(view.pixel, points[i].radius * view.half_width * 0.2f))
    {
      if (!centers.empty()) {
        turns(i);
      }
      add(points[i]);
      after = i + 1;
    }
  }
  if (centers.size() == 1) {
    /* (Moved a little as it was held, it reaches to where the pen lifted.) */
    if (distance(points.back().pos, centers[0]) > view.pixel) {
      turns(points.size() - 1);
      add(points.back());
    }
    std::fill(radii.begin(), radii.end(), widest * view.half_width);
  }
  else if (!centers.empty() && distance(points.back().pos, centers.back()) > 0.0f) {
    turns(points.size() - 1);
    add(points.back());
  }
  InkSweep sweep;
  sweep.centers = std::move(centers);
  sweep.radii = std::move(radii);
  return sweep;
}

std::vector<FillPiece> ink_area(const std::vector<InkPoint> &points, const InkSettings &settings, const InkView &view)
{
  const InkSweep sweep = ink_sweep(points, settings, view);
  return sweep.centers.empty() ? std::vector<FillPiece>() : fill_sweep(sweep.centers, sweep.radii, view.pixel * 0.1f);
}

}  // namespace oanim
