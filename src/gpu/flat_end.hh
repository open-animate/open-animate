#pragma once

/* Where a line ends flat because another look's goes on from it (a sub shape's own, CurvePoint::line_joined), what of it
 * near that end is cut off, so nothing round of it lies over the other line: the brushed stamps' (raster_traced.cc) and
 * an export's outline's (io/vector_export.cc) alike.
 *
 * Mostly straight across the line at the end itself. But where the line turns just before it, in less than its own
 * width (a small Smoothing's rounding into the parent's side), that cut would go along the line and not across it,
 * and take a strip off a width of it: what comes before the turn is cut across the way it runs itself there. */

#include <algorithm>
#include <vector>

#include "core/math.hh"

namespace oanim {

/* A place on the line near its end: a stamp, or a piece of its outline. */
struct FlatEndPlace {
  float2 middle;
  /* Half as wide as the line is there, and the way it runs there, towards the end (a unit). */
  float half = 0.0f;
  float2 way;
};

struct FlatEnd {
  float2 end;
  /* The way the line goes on past its end (a unit). */
  float2 past;
  /* How far what comes before a turn is cut its own way (0-1): all where the line has turned an eighth round within a
   * fifth of its width from the end, none from a quarter of it on (what is left past the end there is little). */
  float own_way = 0.0f;
  /* How far such a turn is round as any other of the line's (0-1): where it all but folds back on itself, both ways cut
   * across would leave just a slit between them. By the way it runs an eighth of its width back. */
  float folded = 0.0f;

  /* `places`: the line's from the end on back. Those an eighth of its width from the end or nearer go the way it ends:
   * a rounding that small turns more ways than are seen. */
  FlatEnd(float2 end_, float2 past_, std::vector<FlatEndPlace> &places) : end(end_), past(past_)
  {
    float walked = 0.0f;
    float2 last = end;
    for (FlatEndPlace &p : places) {
      walked += distance(last, p.middle);
      last = p.middle;
      if (walked > p.half * 0.25f) {
        folded = std::clamp((-0.4f - dot(p.way, past)) * 4.0f, 0.0f, 1.0f);
        break;
      }
      p.way = past;
    }
    for (const FlatEndPlace &p : places) {
      if (dot(p.way, past) < 0.7f) {
        own_way = std::clamp((0.5f - behind(p)) * 8.0f, 0.0f, 1.0f);
        break;
      }
    }
  }

  /* What of the line at `p` is cut off: what lies past `r_on` going `r_way`. */
  void cut_at(const FlatEndPlace &p, float2 &r_on, float2 &r_way) const
  {
    r_on = end;
    r_way = past;
    const float turned = std::clamp((0.9f - dot(p.way, past)) / 0.3f, 0.0f, 1.0f);
    /* (A line folded back past its end isn't its end's.) */
    const float own = turned * std::max(own_way, std::clamp(1.0f - behind(p) * 4.0f, 0.0f, 1.0f));
    if (own <= 0.0f) {
      return;
    }
    const float2 way = past * (1.0f - own) + p.way * own;
    r_way = length(way) > 0.01f ? normalize(way) : p.way;
    /* Never short of the place itself: the line goes on from it. */
    r_on = end + r_way * (own * std::max(dot(p.middle - end, r_way) + folded * p.half, 0.0f));
  }

 private:
  /* How far short of the end's cut `p` is, in the line's half widths. */
  float behind(const FlatEndPlace &p) const
  {
    return p.half > 0.0f ? dot(end - p.middle, past) / p.half : 1.0f;
  }
};

}  // namespace oanim
