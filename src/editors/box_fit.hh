/* The Transform boxes' turning stops: the angles at which a box round a set of places really fits them. */

#pragma once

#include <vector>

#include "core/math.hh"

namespace oanim {

/* An angle of the box (radians, its own x axis's) and what it lies on there: nothing (a 45 degree step), one place
 * (its top handle is on it) or two (its top lies along them). */
struct BoxStop {
  float angle = 0.0f;
  std::vector<float2> at;
};

/* Where a box round `places` fits them: its top handle on one of them, or its top along two outer ones that cover at
 * least BOX_FIT_SIDE of it. A place is left out where the box on it would be more than BOX_FIT_ROOM times the smallest
 * box (a rectangle's corners, which give a diamond). */
inline constexpr float BOX_FIT_SIDE = 0.5f, BOX_FIT_ROOM = 1.5f;
std::vector<BoxStop> box_fit_stops(const std::vector<float2> &places);

/* The places' outer ones, anticlockwise from the lowest left one, none on a line between two others. */
std::vector<float2> convex_hull(std::vector<float2> places);

/* Every 45 degrees on screen, as angles of a box in the space `to_document` places in the document (turned, stretched or
 * mirrored). */
std::vector<BoxStop> box_eighth_stops(const Transform2D &to_document);

/* The stop nearest in angle to `angle`, whole turns apart or not (none of `stops`: null). */
const BoxStop *box_nearest_stop(const std::vector<BoxStop> &stops, float angle);
/* `stop`'s angle with the whole turns that bring it nearest to `angle`. */
float box_stop_near(const BoxStop &stop, float angle);

}  // namespace oanim
