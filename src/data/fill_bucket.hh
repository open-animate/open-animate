#pragma once

/* The Fill Bucket's regions on a grid of pixels: a flood inside walls, and Close Gaps,
 * which finds the gaps with a trapped ball (Zhang et al. 2009: a ball as wide as the gap can't pass a gap narrower than
 * it) and shuts each with a bridge from line tip to line tip, curved on in each line's direction and as wide as the
 * lines, so the fill's open part is as smooth as the line art round it (not the ball's round bulge). */

#include <cstdint>
#include <vector>

namespace oanim {

/* A grid of `w` by `h` pixels, a row after another. */
struct BucketGrid {
  int w = 0, h = 0;
  size_t size() const { return size_t(w) * size_t(h); }
};

/* How far each pixel is from the nearest wall (a two-pass chamfer). */
std::vector<float> bucket_wall_distance(const BucketGrid &g, const std::vector<uint8_t> &walls);
/* Every pixel joined to `seed` (4 ways) not through a wall: 1 or 0. */
std::vector<uint8_t> bucket_flood(const BucketGrid &g, const std::vector<uint8_t> &walls, size_t seed);
/* Close Gaps of radius `r` (half the gap) from `seed`: the ball's fill, with its bulges into the gaps traded for bridges
 * wherever a bridge holds the flood in. `dist` is bucket_wall_distance's. */
std::vector<uint8_t> bucket_close_gaps(const BucketGrid &g, const std::vector<uint8_t> &walls,
                                       const std::vector<float> &dist, size_t seed, float r);
/* `cov` grown `rings` pixels into `into` (4 ways): the fill run on under the line art's middle. */
void bucket_grow_into(const BucketGrid &g, std::vector<uint8_t> &cov, const std::vector<uint8_t> &into, int rings);

}  // namespace oanim
