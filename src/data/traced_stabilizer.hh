#pragma once

/* The Traced engine's stabilizer: smooths the pen's samples into where the line goes, as they come.
 *
 * Samples go in as the tablet gives them (screen pixels, times in milliseconds); outputs() are the line's points: a
 * moving average over the newest samples whose length grows in from the pen down, the line's points the midpoints
 * between successive averages, and once the pen lifts a run-on toward where it left (traced_stabilizer.cc has the
 * sources and how the numbers were measured). See the brush's Smoothing settings, BrushSettings::stabilize_*. */

#include <cstdint>
#include <deque>
#include <vector>

namespace oanim {

/* How the smoothing follows the pen's speed (BrushSettings::stabilize_by_speed). The values are saved. */
enum class StabilizeBySpeed : int {
  /* The amount the brush sets. */
  Off = 0,
  /* A faster pen is smoothed less: the smoothing grows in more slowly the further apart its samples are. */
  FasterLess = 1,
  /* Below Stabilization 40 a slowly moving pen is smoothed more, up to some 26 samples however low the amount, and the
   * smoothing grows in from the pen down at half the pace, and from less; from 40 up as Off. */
  SlowStraightMore = 2,
};
inline constexpr int STABILIZE_BY_SPEED_COUNT = 3;

struct StabilizerSettings {
  /* Stabilization (0-100): how much the line is smoothed; 0 is none. */
  int window = 0;
  /* Settle (0-100): how much smoothing the line starts with, and how slowly a pen's pressure may fall. */
  int settle = 0;
  int by_speed = 0;
  /* A pen (not a mouse or a finger). */
  bool pen = true;
  /* At most one output every this many milliseconds (0: one for every sample). */
  double interval_ms = 0.0;
};

struct StabilizerSample {
  double x = 0.0, y = 0.0;
  double pressure = 1.0;
  double time_ms = 0.0;
  /* The pen's tilt (degrees across and up): the newest sample's, not smoothed. */
  double tilt_x = 0.0, tilt_y = 0.0;
  /* A point's: how many more samples came before the line moved on from it (Continuous Spraying). */
  int held = 0;
};

class TracedStabilizer {
 public:
  void begin(const StabilizerSettings &settings);
  /* A sample from the pen; adds outputs when they are due. */
  void push(const StabilizerSample &sample);
  /* The pen lifted: the line runs on toward where it left, and ends. Nothing goes in after. */
  void lift();
  /* The line's points (each with the time it stands for). Nothing already output ever changes but
   * the last one's `held`, its pressure while the pen rests there, and at the lift a tap's pressure. */
  const std::vector<StabilizerSample> &outputs() const { return outputs_; }
  /* A throwaway preview while drawing: the points lift() would add now (empty for a mouse, and after the lift). */
  std::vector<StabilizerSample> tail() const;
  /* How much smoothing is in effect now, in samples (for tests and the UI). */
  double window() const;
  int samples() const;
  bool lifted() const;
  /* A pen or a mouse. */
  void set_pen(bool pen);

 private:
  /* The points lift() adds: the run-on and the line's end. */
  std::vector<StabilizerSample> ending() const;
  /* The pressure before the pen came down: a pen's none, a mouse's its first sample's. */
  double before_pressure() const;
  /* One step of the smoothing's growth, the pen having moved `moved` screen pixels since the sample before. */
  void grow(double &n, double &pace, double moved) const;

  StabilizerSettings s_;
  std::vector<StabilizerSample> outputs_;
  /* The rest of the state is the implementation's own (a plain copyable value: strokes copy their stabilizer). */
  /* The samples, the newest at the back (as many as the longest average reaches). */
  std::deque<StabilizerSample> recent_;
  /* The last one in, and the hardest any was pressed. */
  StabilizerSample newest_;
  double pressed_ = 0.0;
  /* The averages: the last one worked out, and the last one the line's points are made from. */
  StabilizerSample average_, kept_;
  /* The average's length now (samples), and how fast it is still growing once past halfway. */
  double length_ = 1.0;
  double pace_ = 0.5;
  /* The pen's step (screen pixels a sample), averaged as it goes (Slow Straight More). */
  double step_ = 0.0;
  /* The usual time between samples (ms), for the run-on's times. */
  double gap_ms_ = 5.0;
  int count_ = 0;
  bool lifted_ = false;
};

/* Feeds a stroke's samples (InkStroke::inputs: layer space) to a stabilizer, from where the last feed left off, in
 * screen pixels (`pixel` layer units each) and milliseconds. */
struct StabilizerFeed {
  size_t taken = 0;
  double last_ms = 0.0;
  bool any = false;
  StabilizerSample last;
  std::vector<double> gaps;
};
struct InkSample;
void stabilizer_feed(TracedStabilizer &stabilizer, StabilizerFeed &feed, const std::vector<InkSample> &inputs,
                     float pixel);

}  // namespace oanim
