#pragma once

/* A cage: a grid of nodes over a box that bends what lies in the box (a Catmull-Rom surface through the nodes, linear
 * past its edges). One cell is a box made a quad (exact for any move, turn, scale or shear); more are Warp's grid. The
 * Transform boxes' Distort and Warp (editors/viewport.cc) and Transform Pixels (data/pixel_transform.hh) use it. */

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/math.hh"

namespace oanim {

struct CageMap {
  float2 lo, hi;
  int cells = 1;
  /* (cells + 1)^2 nodes, row by row from the bottom, each row left to right. */
  std::vector<float2> nodes;

  int side() const { return cells + 1; }
  float2 rest(int i, int j) const
  {
    return {lo.x + (hi.x - lo.x) * float(i) / float(cells), lo.y + (hi.y - lo.y) * float(j) / float(cells)};
  }
  void reset(float2 box_lo, float2 box_hi, int n)
  {
    lo = box_lo;
    hi = box_hi;
    cells = std::clamp(n, 1, 8);
    nodes.clear();
    for (int j = 0; j <= cells; j++) {
      for (int i = 0; i <= cells; i++) {
        nodes.push_back(rest(i, j));
      }
    }
  }
  bool moved() const
  {
    for (int j = 0; j <= cells; j++) {
      for (int i = 0; i <= cells; i++) {
        if (distance(nodes[size_t(j * side() + i)], rest(i, j)) > 1e-7f) {
          return true;
        }
      }
    }
    return false;
  }
  /* The grid's place for a box place: (0..cells, 0..cells) across the box. */
  float2 param(float2 p) const
  {
    const float w = std::max(hi.x - lo.x, 1e-12f), h = std::max(hi.y - lo.y, 1e-12f);
    return {(p.x - lo.x) / w * float(cells), (p.y - lo.y) / h * float(cells)};
  }
  static float2 curve(const float2 *v, int n, float u)
  {
    if (u <= 0.0f) {
      return v[0] + (v[1] - v[0]) * u;
    }
    if (u >= float(n)) {
      return v[n] + (v[n] - v[n - 1]) * (u - float(n));
    }
    const int k = std::min(int(std::floor(u)), n - 1);
    const float t = u - float(k);
    const float2 p1 = v[k], p2 = v[k + 1];
    const float2 p0 = k > 0 ? v[k - 1] : p1 * 2.0f - p2;
    const float2 p3 = k + 2 <= n ? v[k + 2] : p2 * 2.0f - p1;
    const float t2 = t * t, t3 = t2 * t;
    return (p1 * 2.0f + (p2 - p0) * t + (p0 * 2.0f - p1 * 5.0f + p2 * 4.0f - p3) * t2 +
            (p1 * 3.0f - p0 - p2 * 3.0f + p3) * t3) *
           0.5f;
  }
  float2 at_param(float2 uv) const
  {
    std::vector<float2> column(static_cast<size_t>(side()));
    for (int j = 0; j <= cells; j++) {
      column[size_t(j)] = curve(&nodes[size_t(j * side())], cells, uv.x);
    }
    return curve(column.data(), cells, uv.y);
  }
  float2 map(float2 p) const { return at_param(param(p)); }
  /* The box place the cage takes to `p` (Newton's method from where it would be unbent). */
  float2 unmap(float2 p) const
  {
    float2 q = p;
    for (int it = 0; it < 24; it++) {
      const float2 f = map(q) - p;
      if (length(f) < 1e-7f) {
        break;
      }
      const float e = std::max(hi.x - lo.x, hi.y - lo.y) * 1e-3f + 1e-9f;
      const float2 dx = (map(q + float2(e, 0)) - map(q - float2(e, 0))) / (2.0f * e);
      const float2 dy = (map(q + float2(0, e)) - map(q - float2(0, e))) / (2.0f * e);
      const float det = dx.x * dy.y - dy.x * dx.y;
      if (std::fabs(det) < 1e-12f) {
        break;
      }
      q = q - float2((dy.y * f.x - dy.x * f.y) / det, (-dx.y * f.x + dx.x * f.y) / det);
    }
    return q;
  }
  /* How much node k moves map(p): the map is linear in its nodes, so this is one number per node. */
  float weight(int k, float2 p) const
  {
    CageMap bumped = *this;
    bumped.nodes[size_t(k)].x += 1.0f;
    return bumped.map(p).x - map(p).x;
  }
  /* Drags the place `grab` (box space) by `d`: the four nodes round it move, each by its share, so the
   * place goes exactly with the mouse. */
  void drag_place(const CageMap &start, float2 grab, float2 d)
  {
    nodes = start.nodes;
    const float2 uv = param(grab);
    const int i0 = std::clamp(int(std::floor(uv.x)), 0, cells - 1), j0 = std::clamp(int(std::floor(uv.y)), 0, cells - 1);
    const int ks[4] = {j0 * side() + i0, j0 * side() + i0 + 1, (j0 + 1) * side() + i0, (j0 + 1) * side() + i0 + 1};
    float w[4], sum = 0.0f;
    for (int n = 0; n < 4; n++) {
      w[n] = start.weight(ks[n], grab);
      sum += w[n] * w[n];
    }
    if (sum < 1e-12f) {
      return;
    }
    for (int n = 0; n < 4; n++) {
      nodes[size_t(ks[n])] = start.nodes[size_t(ks[n])] + d * (w[n] / sum);
    }
  }
};

}  // namespace oanim
