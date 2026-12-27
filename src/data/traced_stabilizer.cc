/* The Traced engine's stabilizer (traced_stabilizer.hh), written from public descriptions and our own measurements.
 *
 * Sources:
 * - S. W. Smith, "The Scientist and Engineer's Guide to Digital Signal Processing" (California Technical Publishing,
 *   1997), chapter 15, "Moving Average Filters": the output is the plain mean of the newest samples, the filter that
 *   takes out random noise best for a given sharpness of change. Its length here may be fractional: the newest
 *   floor(n) samples weigh 1 and the next one the fraction left, so the length can change by less than a sample.
 * - G. Chaikin, "An algorithm for high speed curve generation", Computer Graphics and Image Processing 3 (1974),
 *   pp. 346-349, and the uniform quadratic B-spline it converges to: a curve through a polygon's edge midpoints, each
 *   corner a control point between them. The line's points are those midpoints between successive averages, starting
 *   on the touch-down point and ending on the last average.
 * - A rate limiter (a slew-rate limit, as on an amplifier's output or a control signal): Settle lets a pen's smoothed
 *   pressure fall by at most 1 / Settle a sample, so a line thins gently however suddenly the pen eases off.
 *
 * How it works. The touch-down sample is the line's first point. Every sample goes into a queue, and the average for it
 * is the mean of the newest n samples (fewer at first: missing ones count as the first one's place, for a pen at no
 * pressure, as it had none before it came down; a mouse's keep its own). The touch-down's average holds a whole number
 * of samples: 2, or Settle / 2 if more, at most 15 and at most half of Stabilization; its share of the pen's pressure is
 * the first point's. Where the pen rests there the point is pressed harder as the averages come. n then grows by half a
 * sample a sample until halfway to Stabilization, then ever more slowly (each step 1 - 1/Stabilization
 * of the last) up to it. Faster Less grows it by 0.5 - d / (200 + 4 Stabilization) a sample, d the screen pixels the
 * pen moved since the sample before, never slowing. Slow Straight More below Stabilization 40 starts it at 0.25 and moves
 * it toward a length of its own, a quarter sample a sample up and an eighth down: 26.5 less 4.8 d^2, and never under
 * Stabilization, d the pen's step (screen pixels a sample) averaged as it goes, each new one a tenth. So a pen moving a
 * pixel a sample is smoothed over some 22 samples whatever its Stabilization, and one past two pixels by its
 * Stabilization alone. Positions and pressure are averaged alike; an average landing where the last
 * one did adds no point. With Settle, a pen's averaged pressure falls by at most 1 / Settle a sample. Lifted, copies
 * of the lift place go in, one a step, the length still growing, until the average holds only copies, or the run-on's
 * steps get short: once past a window's worth of copies less Settle (floor(n) + 2 - Settle, n its length at the lift) and
 * a step is under 2 - Settle / 10 screen pixels, never less than half a one: so with a little Settle a line runs on nearly
 * to the lift, and with more it stops where it only creeps. Where Settle is holding the pressure up, a step under
 * SETTLE_FALL_STEP pixels for each unit the pressure fell in it stops it too. A pen's copies carry its pressure's trend on:
 * each is twice the pressure before it less the one before that (the first from the last two samples), kept within
 * -0.2..0, until together they come to -0.4, then 0. A pen lifted at an even pressure gives 0, -0.2, -0.2; one lifted
 * while easing off starts lower. So its pressure runs out along the run-on; where the average's pressure reaches 0
 * the line ends there: where Settle holds the pressure up (it falls by at most 1 / Settle a step), at that average
 * and the pressure Settle allows; otherwise at the place the pressure crosses 0 between the last two averages. The
 * line's last point is the last average, with the pressure it has (never under 0); where the average holds only copies,
 * so the line is at the lift, with the next average's. Unsmoothed, a pen's line ends at no pressure. A tap is its one
 * point, as hard as it was pressed.
 *
 * Measured: the constants were fitted to recorded lines (pen samples and the finished line points another stabilizer
 * made of them, at Stabilization 0-100, Settle 0-100, each Speed Scaling and three zooms, and real tablet strokes),
 * by solving for the average's length at every sample, and for the copies' pressures from the line's own, and reading
 * off the rules above; with them those lines' points come out within a thousandth of a pixel, and pressure within a few
 * thousandths. The start and the end's pressure were measured again (2026-12-23: 8 pairs of Stabilization and Settle, a
 * pen coming down from a hover, moving in, or pressed harder as it goes, and lines of two and three samples): the first
 * point's pressure to the third decimal, the last one's exact but for one line (.067 off), places mostly within .4 of
 * a screen pixel, 1.8 at worst (up to 8 before). Slow Straight More was measured again from the reference (2026-12-22: 46 strokes at Stabilization 6 and
 * 15, 0.1 to 1 screen pixels a millisecond, waves, corners and arcs, samples 5 and 10 ms apart; it goes by the step a
 * sample, not by the time): lines within 0.1 of a screen pixel on average, 0.7 at worst (3 before). At Stabilization 40
 * its lines are Off's. The copies'
 * pressures hold whatever the time between the last samples (a tablet's lift report comes about a millisecond after
 * its last move). The run-on's stop was
 * measured at Settle 0, 4, 10, 25, 30, 50, 75 and 100: its step is between 1.05 and 1.94 pixels at 4, 0.99 and 1.04 at 10,
 * 0.49 and 0.52 from 25 up; SETTLE_FALL_STEP is between 14.2 (Settle 25) and 15.6 (Settle 30).
 */

#include "data/traced_stabilizer.hh"

#include <algorithm>
#include <cmath>

#include "data/ink_stroke.hh"

namespace oanim {

/* The average's length at the touch-down (samples), and the most Settle makes it. */
static constexpr int START_LENGTH = 2, SETTLE_START_MOST = 15;
/* Its growth a sample until halfway, the first step past halfway (shrinking by 1 - 1/Stabilization a sample). */
static constexpr double GROWTH = 0.5;
/* Faster Less: the growth 0.5 - d / (FASTER_BASE + FASTER_PER x Stabilization), d the pen's step (screen pixels). */
static constexpr double FASTER_BASE = 200.0, FASTER_PER = 4.0;
/* Slow Straight More, below SLOW_BELOW: the length starts at SLOW_START and goes by SLOW_GROWTH a sample up, or SLOW_FALL
 * down, to SLOW_MOST less SLOW_PER_STEP times the pen's average step squared, no less than Stabilization; the average
 * takes SLOW_FOLLOW of each new step (screen pixels). */
static constexpr double SLOW_BELOW = 40.0, SLOW_START = 0.25, SLOW_GROWTH = 0.25, SLOW_FALL = 0.125;
static constexpr double SLOW_MOST = 26.5, SLOW_PER_STEP = 4.8, SLOW_FOLLOW = 0.1;
/* A pen's run-on copies carry its pressure's trend on (each copy's twice the one before less the one before that, from
 * the last two samples), kept within RUN_ON_LOWEST..0, until together they come to RUN_ON_TOTAL; later ones 0. */
static constexpr double RUN_ON_LOWEST = -0.2, RUN_ON_TOTAL = -0.4;
static constexpr int RUN_ON_COPIES_MOST = 8;
/* The run-on goes on past floor(n) + RUN_ON_PAST - Settle copies only while its steps are longer than RUN_ON_STEP_MOST -
 * Settle / RUN_ON_STEP_SETTLE screen pixels, RUN_ON_STEP_LEAST at the least; and, where Settle holds the pressure up,
 * longer than SETTLE_FALL_STEP for each unit the pressure fell in the step. */
static constexpr int RUN_ON_PAST = 2;
static constexpr double RUN_ON_STEP_MOST = 2.0, RUN_ON_STEP_LEAST = 0.5, RUN_ON_STEP_SETTLE = 10.0;
static constexpr double SETTLE_FALL_STEP = 15.0;
/* An average this close to the last one (screen pixels) is where it was: no new point. */
static constexpr double SAME_PLACE = 1e-9;
/* The time between samples before any is seen (a 200 Hz tablet), and the range a gap is taken in (ms). */
static constexpr double GAP_FIRST = 5.0, GAP_SHORTEST = 1.0, GAP_LONGEST = 33.0, GAP_FOLLOW = 0.2;

static bool same_place(const StabilizerSample &a, const StabilizerSample &b)
{
  return std::abs(a.x - b.x) < SAME_PLACE && std::abs(a.y - b.y) < SAME_PLACE;
}

static StabilizerSample midpoint(const StabilizerSample &a, const StabilizerSample &b)
{
  StabilizerSample m = b;
  m.x = 0.5 * (a.x + b.x);
  m.y = 0.5 * (a.y + b.y);
  /* (A run-on's average may dip under no pressure just before it ends; a point never does.) */
  m.pressure = std::max(0.5 * (a.pressure + b.pressure), 0.0);
  return m;
}

/* A pen's run-on copies' pressures (the first ones; later ones 0), from its last two samples' pressures. */
struct CopyPressures {
  double p[RUN_ON_COPIES_MOST] = {};
};

static CopyPressures copy_pressures(double before, double last)
{
  CopyPressures c;
  double total = 0.0;
  for (int i = 0; i < RUN_ON_COPIES_MOST && total > RUN_ON_TOTAL + 1e-9; i++) {
    c.p[i] = std::clamp(2.0 * last - before, RUN_ON_LOWEST, 0.0);
    total += c.p[i];
    before = last;
    last = c.p[i];
  }
  return c;
}

/* The mean of the newest `length` entries: `copies` copies of `lift` (the newest last pushed; a pen's carrying
 * `pressures`, a mouse's the lift's own) and before them `recent` from its back; past its front, its front again, at
 * `before`'s pressure. */
static StabilizerSample average(const std::deque<StabilizerSample> &recent, double length, int copies,
                                const StabilizerSample &lift, const CopyPressures *pressures, double before)
{
  const int whole = int(std::floor(length + 1e-9));
  const double part = length - double(whole);
  const int count = whole + (part > 1e-12 ? 1 : 0);
  double x = 0.0, y = 0.0, pressure = 0.0, total = 0.0;
  for (int i = 0; i < std::max(count, 1); i++) {
    const double w = i < whole ? 1.0 : (count > whole ? part : 1.0);
    double px, py, pp;
    if (i < copies) {
      px = lift.x;
      py = lift.y;
      const int copy = copies - i;
      pp = !pressures ? lift.pressure : copy <= RUN_ON_COPIES_MOST ? pressures->p[copy - 1] : 0.0;
    }
    else {
      const size_t back = size_t(i - copies);
      const StabilizerSample &p = back < recent.size() ? recent[recent.size() - 1 - back] : recent.front();
      px = p.x;
      py = p.y;
      pp = back < recent.size() ? p.pressure : before;
    }
    x += w * px;
    y += w * py;
    pressure += w * pp;
    total += w;
  }
  StabilizerSample out = copies > 0 ? lift : recent.back();
  out.x = x / total;
  out.y = y / total;
  out.pressure = pressure / total;
  return out;
}

void TracedStabilizer::begin(const StabilizerSettings &settings)
{
  *this = TracedStabilizer();
  s_ = settings;
  s_.window = std::clamp(s_.window, 0, 100);
  s_.settle = std::clamp(s_.settle, 0, 100);
  s_.by_speed = std::clamp(s_.by_speed, 0, STABILIZE_BY_SPEED_COUNT - 1);
  s_.interval_ms = std::isfinite(s_.interval_ms) ? std::max(s_.interval_ms, 0.0) : 0.0;
  gap_ms_ = GAP_FIRST;
  const double w = double(s_.window);
  if (s_.by_speed == int(StabilizeBySpeed::SlowStraightMore) && w < SLOW_BELOW) {
    length_ = SLOW_START;
  }
  else {
    length_ = double(std::max(START_LENGTH, std::min({s_.settle / 2, SETTLE_START_MOST, s_.window / 2}))) + GROWTH;
  }
  length_ = std::min(length_, std::max(w, 1.0));
  pace_ = GROWTH;
}

double TracedStabilizer::before_pressure() const
{
  return s_.pen ? 0.0 : recent_.front().pressure;
}

void TracedStabilizer::set_pen(bool pen)
{
  s_.pen = pen;
}

void TracedStabilizer::grow(double &n, double &pace, double moved) const
{
  const double w = double(s_.window);
  if (s_.by_speed == int(StabilizeBySpeed::FasterLess)) {
    n += GROWTH - moved / (FASTER_BASE + FASTER_PER * w);
  }
  else if (s_.by_speed == int(StabilizeBySpeed::SlowStraightMore) && w < SLOW_BELOW) {
    const double wanted = std::max(SLOW_MOST - SLOW_PER_STEP * step_ * step_, w);
    n = n < wanted ? std::min(n + SLOW_GROWTH, wanted) : std::max(n - SLOW_FALL, wanted);
    return;
  }
  else if (n < (w + 3.0) / 2.0 - 1e-9) {
    n += GROWTH;
  }
  else {
    pace *= 1.0 - 1.0 / w;
    n += pace;
  }
  n = std::clamp(n, 1.0, w);
}

/* Smoothed at all (Stabilization 0 and 1 are none). */
static bool smoothing(const StabilizerSettings &s)
{
  return s.window > 1;
}

void TracedStabilizer::push(const StabilizerSample &sample)
{
  if (lifted_ || !std::isfinite(sample.x) || !std::isfinite(sample.y)) {
    return;
  }
  StabilizerSample in = sample;
  if (!std::isfinite(in.pressure)) {
    in.pressure = count_ == 0 ? 1.0 : newest_.pressure;
  }
  /* Times only go forward (a sample with no time of its own comes at the last one's). */
  const double last_ms = count_ == 0 ? 0.0 : newest_.time_ms;
  if (!std::isfinite(in.time_ms)) {
    in.time_ms = last_ms;
  }
  pressed_ = count_ == 0 ? in.pressure : std::max(pressed_, in.pressure);
  if (count_ == 0) {
    newest_ = in;
    recent_.push_back(in);
    if (smoothing(s_)) {
      /* Its own average is half a sample shorter than the next one's, a whole number. */
      const double touch = std::max(std::ceil(length_ - GROWTH), 1.0);
      in.pressure = average(recent_, touch, 0, in, nullptr, before_pressure()).pressure;
    }
    average_ = kept_ = in;
    outputs_.push_back(in);
    count_ = 1;
    return;
  }
  in.time_ms = std::max(in.time_ms, last_ms);
  const double dt = in.time_ms - newest_.time_ms;
  if (dt > 0.0) {
    gap_ms_ += GAP_FOLLOW * (std::clamp(dt, GAP_SHORTEST, GAP_LONGEST) - gap_ms_);
  }
  const double moved = std::hypot(in.x - newest_.x, in.y - newest_.y);
  newest_ = in;
  count_++;

  StabilizerSample out = in;
  if (smoothing(s_)) {
    recent_.push_back(in);
    step_ = count_ == 2 ? moved : step_ + SLOW_FOLLOW * (moved - step_);
    while (recent_.size() > std::max(size_t(s_.window), size_t(SLOW_MOST)) + 2) {
      recent_.pop_front();
    }
    if (count_ > 2) {
      grow(length_, pace_, moved);
    }
    out = average(recent_, std::max(length_, 1.0), 0, in, nullptr, before_pressure());
    out.time_ms = in.time_ms;
    out.tilt_x = in.tilt_x;
    out.tilt_y = in.tilt_y;
    if (s_.settle > 0 && count_ > 2) {
      out.pressure = std::max(out.pressure, average_.pressure - 1.0 / double(s_.settle));
    }
  }
  average_ = out;
  if (same_place(out, kept_)) {
    /* The pen rests: the line's point there is pressed as the averages come to be. (Unsmoothed it adds nothing.) */
    if (smoothing(s_)) {
      if (same_place(out, outputs_.back())) {
        outputs_.back().pressure = std::max(0.5 * (kept_.pressure + out.pressure), 0.0);
      }
      kept_.pressure = out.pressure;
    }
    outputs_.back().held++;
    return;
  }
  if (out.time_ms - kept_.time_ms < s_.interval_ms) {
    outputs_.back().held++;
    return;
  }
  outputs_.push_back(midpoint(kept_, out));
  kept_ = out;
}

std::vector<StabilizerSample> TracedStabilizer::ending() const
{
  std::vector<StabilizerSample> points;
  if (count_ == 0) {
    return points;
  }
  /* A tap is its one point. */
  if (count_ == 1) {
    return points;
  }
  const double gap = std::max(gap_ms_, GAP_SHORTEST);
  StabilizerSample kept = kept_;
  double ended = -1.0;
  if (smoothing(s_)) {
    const StabilizerSample &lift = newest_;
    const int past = int(std::floor(length_ + 1e-9)) + RUN_ON_PAST - s_.settle;
    const double step_least = std::max(RUN_ON_STEP_MOST - double(s_.settle) / RUN_ON_STEP_SETTLE, RUN_ON_STEP_LEAST);
    double n = length_, pace = pace_;
    StabilizerSample last = average_;
    const double pressed = recent_.size() > 1 ? recent_[recent_.size() - 2].pressure : lift.pressure;
    const CopyPressures pressures = copy_pressures(pressed, lift.pressure);
    for (int copies = 1; copies <= s_.window + 2 * RUN_ON_PAST + 200; copies++) {
      grow(n, pace, 0.0);
      n = std::max(n, 1.0);
      StabilizerSample out = average(recent_, n, copies, lift, s_.pen ? &pressures : nullptr, before_pressure());
      out.time_ms = lift.time_ms + double(copies) * gap;
      bool end = false, crossed = false, holding = false;
      if (s_.pen && out.pressure <= 0.0) {
        /* Settle may hold the pressure up: the line ends here, at what it allows. */
        const double held = s_.settle > 0 ? std::max(out.pressure, last.pressure - 1.0 / double(s_.settle)) :
                                            out.pressure;
        if (held > 0.0) {
          out.pressure = held;
          holding = true;
        }
        else {
          /* Where the pressure crosses 0 between the last average and this one. */
          const double t = last.pressure > out.pressure ? last.pressure / (last.pressure - out.pressure) : 1.0;
          out.x = last.x + t * (out.x - last.x);
          out.y = last.y + t * (out.y - last.y);
          out.pressure = 0.0;
          crossed = true;
        }
        end = true;
      }
      else if (s_.settle > 0) {
        const double least = last.pressure - 1.0 / double(s_.settle);
        holding = least > out.pressure;
        out.pressure = std::max(out.pressure, least);
      }
      const double step = std::hypot(out.x - last.x, out.y - last.y);
      const bool short_step = copies >= past &&
                              (step < step_least ||
                               (holding && step < SETTLE_FALL_STEP * (last.pressure - out.pressure)));
      /* (With Settle a short step cuts the line short even where the pressure ran out there too, if Settle held it.) */
      if ((!end || (s_.settle > 0 && !crossed)) && short_step && step > SAME_PLACE) {
        end = true;
      }
      if (!end) {
        /* Only copies left in the average. */
        bool only = true;
        const int reach = int(std::ceil(n - 1e-9));
        for (int i = copies; i < reach && only; i++) {
          const size_t back = size_t(i - copies);
          const StabilizerSample &p = back < recent_.size() ? recent_[recent_.size() - 1 - back] : recent_.front();
          only = same_place(p, lift);
        }
        end = only;
        if (end && s_.pen) {
          /* The line is at the lift: one more average there, its pressure a step further down. */
          grow(n, pace, 0.0);
          const double next = average(recent_, n, copies + 1, lift, &pressures, 0.0).pressure;
          ended = std::max({next, s_.settle > 0 ? out.pressure - 1.0 / double(s_.settle) : 0.0, 0.0});
        }
      }
      last = out;
      if (!same_place(out, kept)) {
        if (end) {
          out.time_ms = std::max(out.time_ms, kept.time_ms + s_.interval_ms);
        }
        if (end || out.time_ms - kept.time_ms >= s_.interval_ms) {
          points.push_back(midpoint(kept, out));
          kept = out;
        }
      }
      if (end) {
        break;
      }
    }
  }
  /* The last average ends the line, with what pressure it has; unsmoothed, a pen's has none. */
  StabilizerSample end = kept;
  if (s_.pen) {
    end.pressure = !smoothing(s_) ? 0.0 : ended >= 0.0 ? ended : std::max(end.pressure, 0.0);
  }
  end.time_ms = std::max(kept.time_ms, newest_.time_ms) + std::max(gap, s_.interval_ms);
  points.push_back(end);
  return points;
}

void TracedStabilizer::lift()
{
  if (lifted_) {
    return;
  }
  const std::vector<StabilizerSample> end = ending();
  /* A pen that never moved leaves a dot as strong as it was pressed, not as the smoothing's first average has it. */
  if (outputs_.size() == 1) {
    outputs_[0].pressure = pressed_;
  }
  outputs_.insert(outputs_.end(), end.begin(), end.end());
  lifted_ = true;
}

std::vector<StabilizerSample> TracedStabilizer::tail() const
{
  if (!s_.pen || lifted_) {
    return {};
  }
  return ending();
}

double TracedStabilizer::window() const
{
  return smoothing(s_) ? std::max(length_, 1.0) : 1.0;
}

int TracedStabilizer::samples() const
{
  return count_;
}

bool TracedStabilizer::lifted() const
{
  return lifted_;
}

/* A pen held still is still being drawn with: a tablet keeps sending its place, so the line keeps creeping up to it.
 * InkStroke records each wait as a sample whose place is not a number; it goes in here as copies of the last sample,
 * one every usual gap between samples (the middle of the last few). A tablet's samples reach us a little after the
 * moment they carry, so a wait counts only HOLD_LATE_MS after it: a moving pen heard late is not held. */
static constexpr double HOLD_LATE_MS = 40.0, HOLD_GAP_FIRST = 5.0, HOLD_GAP_LONGEST = 25.0;
static constexpr size_t HOLD_GAPS_KEPT = 16, HOLD_COPIES_MOST = 512;

void stabilizer_feed(TracedStabilizer &stabilizer, StabilizerFeed &feed, const std::vector<InkSample> &inputs,
                     float pixel)
{
  const double unit = 1.0 / std::max(double(pixel), 1e-12);
  for (; feed.taken < inputs.size(); feed.taken++) {
    const InkSample &in = inputs[feed.taken];
    const double now = double(in.time) * 1000.0;
    if (std::isfinite(in.pos.x) && std::isfinite(in.pos.y)) {
      StabilizerSample s;
      s.x = double(in.pos.x) * unit;
      s.y = double(in.pos.y) * unit;
      s.pressure = double(in.pressure);
      s.tilt_x = double(in.tilt.x);
      s.tilt_y = double(in.tilt.y);
      s.time_ms = std::isfinite(now) ? now : feed.last_ms;
      if (feed.any) {
        const double gap = s.time_ms - feed.last.time_ms;
        if (gap > 0.0 && gap < GAP_LONGEST) {
          feed.gaps.push_back(gap);
          if (feed.gaps.size() > HOLD_GAPS_KEPT) {
            feed.gaps.erase(feed.gaps.begin());
          }
        }
        s.time_ms = std::max(s.time_ms, feed.last_ms);
      }
      stabilizer.push(s);
      feed.last = s;
      feed.last_ms = s.time_ms;
      feed.any = true;
      continue;
    }
    if (!feed.any || !std::isfinite(now)) {
      continue;
    }
    double usual = HOLD_GAP_FIRST;
    if (!feed.gaps.empty()) {
      std::vector<double> gaps = feed.gaps;
      std::nth_element(gaps.begin(), gaps.begin() + std::ptrdiff_t(gaps.size() / 2), gaps.end());
      usual = std::clamp(gaps[gaps.size() / 2], GAP_SHORTEST, HOLD_GAP_LONGEST);
    }
    for (size_t n = 0; n < HOLD_COPIES_MOST && feed.last_ms + usual <= now - HOLD_LATE_MS; n++) {
      StabilizerSample held = feed.last;
      held.time_ms = feed.last_ms + usual;
      stabilizer.push(held);
      feed.last_ms = held.time_ms;
    }
  }
}

}  // namespace oanim
