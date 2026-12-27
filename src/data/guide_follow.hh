#pragma once

/* Follow Guides (the Draw tool): a stroke kept on the document's drawing guides (data/annotations.hh), as along a ruler.
 *
 * Each guide offers the ways a line can go from where the stroke starts: a Line guide its own way, a Grid its two, and a
 * Perspective one toward each vanishing point, with one or two of them also square to the horizon, and with one along it
 * too. Once the pen has gone a few pixels the one nearest its way is taken and kept to the end; the samples until
 * then wait, so nothing is drawn that would have to change. A stroke started by a Line guide starts on it and goes along
 * it from the first sample. */

#include <vector>

#include "core/math.hh"
#include "data/ink_stroke.hh"

namespace oanim {

struct Document;
struct DrawingGuide;

/* How far the pen goes before the way is picked, and how near a Line guide a stroke starts on it (screen pixels). */
inline constexpr float GUIDE_FOLLOW_PICK = 10.0f;
inline constexpr float GUIDE_FOLLOW_REACH = 12.0f;

/* The guides a stroke on `doc` goes along: those shown. */
std::vector<DrawingGuide> guides_followed(const Document &doc);

class GuideFollow {
 public:
  /* For a stroke on a layer placed by `to_document`, `pixel` document units a screen pixel: off when no guide shows. */
  void begin(const Document &doc, const Transform2D &to_document, float pixel);
  /* The same by `guides`, all of them followed, in a space of their own `to_guides` carries the layer's to. */
  void begin(const std::vector<DrawingGuide> &guides, const Transform2D &to_guides, float pixel);
  bool on() const { return on_; }
  /* A sample (layer space, as the stroke takes it): those to draw now, on the guide. */
  std::vector<InkSample> take(const InkSample &sample);
  /* The pen lifted: those still waiting (a stroke too short to have picked a way: where it was drawn). */
  std::vector<InkSample> finish();
  /* The stroke starts again from its first sample. */
  void restart();
  /* The line it goes along (document space: a place and a unit way): false till it is picked. */
  bool way(float2 &r_at, float2 &r_way) const;
  /* Samples are waiting for the way to be picked. */
  bool waiting() const { return !waiting_.empty(); }
  /* `p` (layer space) on the guide, or where the stroke starts while no way is picked. */
  float2 on_guide(float2 p) const;

 private:
  /* A place or a way in document space: toward `at`, or along it. */
  struct Way {
    float2 at;
    bool toward = false;
  };
  bool on_ = false, begun_ = false, picked_ = false;
  float pixel_ = 1.0f;
  Transform2D to_document_, to_layer_;
  std::vector<Way> ways_;
  /* The Line guides, to start on: a point and a unit way each. */
  std::vector<std::pair<float2, float2>> lines_;
  float2 start_, way_;
  std::vector<InkSample> waiting_;
};

}  // namespace oanim
