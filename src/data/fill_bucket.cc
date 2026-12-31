#include "data/fill_bucket.hh"

#include <algorithm>
#include <array>
#include <cmath>
#include <queue>
#include <unordered_set>
#include <utility>

namespace oanim {

std::vector<float> bucket_wall_distance(const BucketGrid &g, const std::vector<uint8_t> &walls)
{
  const int W = g.w, H = g.h;
  const float INF = 1e9f, a = 1.0f, b = 1.41421356f;
  std::vector<float> d(g.size());
  for (size_t p = 0; p < d.size(); p++) {
    d[p] = walls[p] ? 0.0f : INF;
  }
  for (int y = 0; y < H; y++) {
    for (int x = 0; x < W; x++) {
      const size_t p = size_t(y) * W + x;
      float v = d[p];
      if (x > 0) {
        v = std::min(v, d[p - 1] + a);
      }
      if (y > 0) {
        v = std::min(v, d[p - W] + a);
        if (x > 0) {
          v = std::min(v, d[p - W - 1] + b);
        }
        if (x < W - 1) {
          v = std::min(v, d[p - W + 1] + b);
        }
      }
      d[p] = v;
    }
  }
  for (int y = H - 1; y >= 0; y--) {
    for (int x = W - 1; x >= 0; x--) {
      const size_t p = size_t(y) * W + x;
      float v = d[p];
      if (x < W - 1) {
        v = std::min(v, d[p + 1] + a);
      }
      if (y < H - 1) {
        v = std::min(v, d[p + W] + a);
        if (x < W - 1) {
          v = std::min(v, d[p + W + 1] + b);
        }
        if (x > 0) {
          v = std::min(v, d[p + W - 1] + b);
        }
      }
      d[p] = v;
    }
  }
  return d;
}

/* The 4 neighbours of `p` in the grid (SIZE_MAX past its edges). */
static std::array<size_t, 4> neighbours(const BucketGrid &g, size_t p)
{
  const int x = int(p % size_t(g.w)), y = int(p / size_t(g.w));
  return {x + 1 < g.w ? p + 1 : SIZE_MAX, x > 0 ? p - 1 : SIZE_MAX, y + 1 < g.h ? p + size_t(g.w) : SIZE_MAX,
          y > 0 ? p - size_t(g.w) : SIZE_MAX};
}

std::vector<uint8_t> bucket_flood(const BucketGrid &g, const std::vector<uint8_t> &walls, size_t seed)
{
  std::vector<uint8_t> cov(g.size(), 0);
  if (seed >= cov.size() || walls[seed]) {
    return cov;
  }
  std::vector<size_t> q = {seed};
  cov[seed] = 1;
  while (!q.empty()) {
    const size_t p = q.back();
    q.pop_back();
    for (const size_t n : neighbours(g, p)) {
      if (n != SIZE_MAX && !cov[n] && !walls[n]) {
        cov[n] = 1;
        q.push_back(n);
      }
    }
  }
  return cov;
}

void bucket_grow_into(const BucketGrid &g, std::vector<uint8_t> &cov, const std::vector<uint8_t> &into, int rings)
{
  std::vector<size_t> front;
  for (size_t p = 0; p < cov.size(); p++) {
    if (cov[p]) {
      for (const size_t n : neighbours(g, p)) {
        if (n != SIZE_MAX && !cov[n] && into[n]) {
          front.push_back(p);
          break;
        }
      }
    }
  }
  for (int k = 0; k < rings && !front.empty(); k++) {
    std::vector<size_t> next;
    for (const size_t p : front) {
      for (const size_t n : neighbours(g, p)) {
        if (n != SIZE_MAX && !cov[n] && into[n]) {
          cov[n] = 1;
          next.push_back(n);
        }
      }
    }
    front = std::move(next);
  }
}

/* The ball's fill: a flood where a ball of radius `r` fits (from the nearest such place to the seed, if it doesn't fit
 * there), grown back out `grow` rings into what isn't wall. */
static std::vector<uint8_t> trapped_ball(const BucketGrid &g, const std::vector<uint8_t> &walls,
                                         const std::vector<float> &dist, size_t seed, float r, int grow)
{
  std::vector<uint8_t> cov(g.size(), 0);
  if (seed >= cov.size() || walls[seed]) {
    return cov;
  }
  const auto open = [&](size_t p) { return dist[p] > r; };
  size_t start = seed;
  if (!open(seed)) {
    const int x = int(seed % size_t(g.w)), y = int(seed / size_t(g.w)), m = int(std::ceil(r)) + 2;
    int bd = INT32_MAX;
    start = SIZE_MAX;
    for (int dy = -m; dy <= m; dy++) {
      for (int dx = -m; dx <= m; dx++) {
        const int nx = x + dx, ny = y + dy;
        if (nx < 0 || ny < 0 || nx >= g.w || ny >= g.h) {
          continue;
        }
        const size_t n = size_t(ny) * g.w + nx;
        if (open(n) && dx * dx + dy * dy < bd) {
          bd = dx * dx + dy * dy;
          start = n;
        }
      }
    }
    if (start == SIZE_MAX) {
      return cov;
    }
  }
  std::vector<uint8_t> seen(g.size(), 0);
  std::vector<size_t> q = {start}, front;
  seen[start] = 1;
  while (!q.empty()) {
    const size_t p = q.back();
    q.pop_back();
    cov[p] = 1;
    front.push_back(p);
    for (const size_t n : neighbours(g, p)) {
      if (n != SIZE_MAX && !seen[n] && open(n)) {
        seen[n] = 1;
        q.push_back(n);
      }
    }
  }
  /* Every other ring goes to the corners too (not between two walls): as far on a slant as straight on, so no strip is
   * left beside a slanted line, which would pass for a leak. */
  for (int k = 0; k < grow; k++) {
    std::vector<size_t> next;
    const auto take = [&](size_t n) {
      if (!cov[n] && !walls[n]) {
        cov[n] = 1;
        next.push_back(n);
      }
    };
    for (const size_t p : front) {
      const std::array<size_t, 4> beside = neighbours(g, p);
      for (const size_t n : beside) {
        if (n != SIZE_MAX) {
          take(n);
        }
      }
      if (k % 2 == 0) {
        continue;
      }
      const int x = int(p % size_t(g.w)), y = int(p / size_t(g.w));
      for (const int dy : {-1, 1}) {
        for (const int dx : {-1, 1}) {
          const int nx = x + dx, ny = y + dy;
          if (nx >= 0 && ny >= 0 && nx < g.w && ny < g.h && !walls[size_t(y) * g.w + nx] && !walls[size_t(ny) * g.w + x]) {
            take(size_t(ny) * g.w + nx);
          }
        }
      }
    }
    front = std::move(next);
  }
  return cov;
}

namespace {
struct P2 {
  float x, y;
};
/* A bridge: a cubic from one line's tip to the other's, `w0` wide at its start and `w1` at its end. */
struct Bridge {
  P2 c[4];
  float w0, w1;
};
}  // namespace

static P2 cubic_at(const P2 (&c)[4], float t)
{
  const float u = 1.0f - t;
  const float a = u * u * u, b = 3.0f * u * u * t, cc = 3.0f * u * t * t, d = t * t * t;
  return {a * c[0].x + b * c[1].x + cc * c[2].x + d * c[3].x, a * c[0].y + b * c[1].y + cc * c[2].y + d * c[3].y};
}

/* The bridges' band: each cubic as wide as the lines (blended end to end), round at both ends. */
static std::vector<uint8_t> bridge_band(const BucketGrid &g, const std::vector<Bridge> &bridges)
{
  std::vector<uint8_t> band(g.size(), 0);
  for (const Bridge &br : bridges) {
    float len = 0.0f;
    P2 prev = br.c[0];
    for (int i = 1; i <= 24; i++) {
      const P2 at = cubic_at(br.c, float(i) / 24.0f);
      len += std::hypot(at.x - prev.x, at.y - prev.y);
      prev = at;
    }
    const int n = std::max(2, int(std::ceil(len * 2.0f)));
    for (int i = 0; i <= n; i++) {
      const float t = float(i) / float(n);
      const P2 at = cubic_at(br.c, t);
      const float rad = std::max(0.75f, (br.w0 + (br.w1 - br.w0) * t) * 0.5f);
      const int x0 = std::max(0, int(std::floor(at.x - rad - 1.0f))), x1 = std::min(g.w - 1, int(std::ceil(at.x + rad)));
      const int y0 = std::max(0, int(std::floor(at.y - rad - 1.0f))), y1 = std::min(g.h - 1, int(std::ceil(at.y + rad)));
      for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
          const float dx = float(x) + 0.5f - at.x, dy = float(y) + 0.5f - at.y;
          if (dx * dx + dy * dy <= rad * rad) {
            band[size_t(y) * g.w + x] = 1;
          }
        }
      }
    }
  }
  return band;
}

std::vector<uint8_t> bucket_close_gaps(const BucketGrid &g, const std::vector<uint8_t> &walls,
                                       const std::vector<float> &dist, size_t seed, float r)
{
  const int W = g.w, H = g.h;
  std::vector<uint8_t> tb = trapped_ball(g, walls, dist, seed, r, int(std::ceil(r)) + 1);
  if (r <= 0.0f) {
    return tb;
  }
  const std::vector<uint8_t> plain = bucket_flood(g, walls, seed);
  /* What a plain flood reaches past the ball's fill, in pieces: the big ones are leaks through gaps, the small ones
   * only corners the ball couldn't round into, which stay filled. */
  std::vector<int32_t> leak_id(g.size(), -1);
  std::vector<int64_t> leak_size;
  for (size_t p = 0; p < g.size(); p++) {
    if (!plain[p] || tb[p] || leak_id[p] >= 0) {
      continue;
    }
    const int32_t id = int32_t(leak_size.size());
    std::vector<size_t> q = {p};
    leak_id[p] = id;
    int64_t n = 0;
    while (!q.empty()) {
      const size_t c = q.back();
      q.pop_back();
      n++;
      for (const size_t k : neighbours(g, c)) {
        if (k != SIZE_MAX && plain[k] && !tb[k] && leak_id[k] < 0) {
          leak_id[k] = id;
          q.push_back(k);
        }
      }
    }
    leak_size.push_back(n);
  }
  const double big = std::max(60.0, 8.0 * double(r) * double(r));
  const auto leaking = [&](size_t k) { return k != SIZE_MAX && leak_id[k] >= 0 && double(leak_size[size_t(leak_id[k])]) > big; };
  /* The mouths: ball-fill pixels next to a leak. */
  std::vector<uint8_t> mouth(g.size(), 0);
  std::vector<size_t> list;
  for (size_t p = 0; p < g.size(); p++) {
    if (!tb[p]) {
      continue;
    }
    for (const size_t k : neighbours(g, p)) {
      if (leaking(k)) {
        mouth[p] = 1;
        list.push_back(p);
        break;
      }
    }
  }
  if (list.empty()) {
    /* Nothing leaks: the corners the ball couldn't round into are filled too. A corner only narrows from the ball's fill
     * inwards; what widens again on the way is a small place past a gap, and stays empty. */
    std::vector<uint8_t> widens(leak_size.size(), 0), reached(g.size(), 0);
    std::priority_queue<std::pair<float, size_t>> widest;
    for (size_t p = 0; p < g.size(); p++) {
      if (!tb[p]) {
        continue;
      }
      for (const size_t k : neighbours(g, p)) {
        if (k != SIZE_MAX && leak_id[k] >= 0) {
          widest.emplace(dist[p], p);
          break;
        }
      }
    }
    while (!widest.empty()) {
      const auto [narrowest, p] = widest.top();
      widest.pop();
      for (const size_t k : neighbours(g, p)) {
        if (k == SIZE_MAX || leak_id[k] < 0 || reached[k]) {
          continue;
        }
        reached[k] = 1;
        if (dist[k] > narrowest + 1.5f) {
          widens[size_t(leak_id[k])] = 1;
        }
        widest.emplace(std::min(narrowest, dist[k]), k);
      }
    }
    for (size_t p = 0; p < g.size(); p++) {
      if (leak_id[p] >= 0 && !widens[size_t(leak_id[p])]) {
        tb[p] = 1;
      }
    }
    return tb;
  }
  const int reach = int(std::ceil(r)) + 4;
  const auto nearest_wall = [&](size_t p) {
    const int px = int(p % size_t(W)), py = int(p / size_t(W));
    size_t best = SIZE_MAX;
    int bd = INT32_MAX;
    for (int dy = -reach; dy <= reach; dy++) {
      for (int dx = -reach; dx <= reach; dx++) {
        const int nx = px + dx, ny = py + dy;
        if (nx < 0 || ny < 0 || nx >= W || ny >= H) {
          continue;
        }
        if (walls[size_t(ny) * W + nx] && dx * dx + dy * dy < bd) {
          bd = dx * dx + dy * dy;
          best = size_t(ny) * W + nx;
        }
      }
    }
    return best;
  };
  std::vector<Bridge> bridges;
  /* The bridge across one gap, from the walls nearest its two ends. Each side's line near the gap: its wall pixels
   * near that side, nearer it than the other. Where the two lines come closest are the tips; a line's direction runs
   * from the middle of its pixels there to its tip, and its width is how deep it peels. The bridge goes from tip to tip
   * through the lines' middles, on in each line's direction, as wide as the lines. */
  const auto bridge = [&](size_t wa, size_t wb) {
    const int ax = int(wa % size_t(W)), ay = int(wa / size_t(W)), bx = int(wb % size_t(W)), by = int(wb / size_t(W));
    const int rho = std::max(10, reach + 4);
    const auto side = [&](int px, int py, int qx, int qy) {
      std::vector<std::pair<int, int>> s;
      for (int dy = -rho; dy <= rho; dy++) {
        for (int dx = -rho; dx <= rho; dx++) {
          const int x2 = px + dx, y2 = py + dy;
          if (x2 < 0 || y2 < 0 || x2 >= W || y2 >= H || dx * dx + dy * dy > rho * rho) {
            continue;
          }
          if (walls[size_t(y2) * W + x2] &&
              dx * dx + dy * dy < (x2 - qx) * (x2 - qx) + (y2 - qy) * (y2 - qy))
          {
            s.emplace_back(x2, y2);
          }
        }
      }
      return s;
    };
    const auto sa = side(ax, ay, bx, by), sb = side(bx, by, ax, ay);
    if (sa.empty() || sb.empty()) {
      return;
    }
    std::pair<int, int> ta = sa[0], tb2 = sb[0];
    int64_t bd = INT64_MAX;
    for (const auto &a : sa) {
      for (const auto &b : sb) {
        const int64_t d = int64_t(a.first - b.first) * (a.first - b.first) + int64_t(a.second - b.second) * (a.second - b.second);
        if (d < bd) {
          bd = d;
          ta = a;
          tb2 = b;
        }
      }
    }
    const auto width = [&](const std::vector<std::pair<int, int>> &s) {
      std::unordered_set<int64_t> set;
      for (const auto &[x2, y2] : s) {
        set.insert(int64_t(y2) * W + x2);
      }
      int k = 0;
      while (!set.empty() && k < 20) {
        std::vector<int64_t> gone;
        for (const int64_t p : set) {
          if (!set.count(p - 1) || !set.count(p + 1) || !set.count(p - W) || !set.count(p + W)) {
            gone.push_back(p);
          }
        }
        for (const int64_t p : gone) {
          set.erase(p);
        }
        k++;
      }
      return float(std::max(2, 2 * k));
    };
    const auto dir_of = [&](const std::vector<std::pair<int, int>> &s, std::pair<int, int> t) {
      double mx = 0.0, my = 0.0;
      for (const auto &[x2, y2] : s) {
        mx += x2;
        my += y2;
      }
      mx /= double(s.size());
      my /= double(s.size());
      const float dx = float(t.first - mx), dy = float(t.second - my), l = std::max(std::hypot(dx, dy), 1e-6f);
      return P2{dx / l, dy / l};
    };
    const float w_a = width(sa), w_b = width(sb);
    const P2 da = dir_of(sa, ta), db = dir_of(sb, tb2);
    /* The tips are on the lines' caps: half a width back to their middles. */
    const P2 ca{float(ta.first) - da.x * w_a * 0.5f + 0.5f, float(ta.second) - da.y * w_a * 0.5f + 0.5f};
    const P2 cb{float(tb2.first) - db.x * w_b * 0.5f + 0.5f, float(tb2.second) - db.y * w_b * 0.5f + 0.5f};
    const float L = std::hypot(cb.x - ca.x, cb.y - ca.y) / 3.0f;
    Bridge br;
    br.c[0] = ca;
    br.c[1] = {ca.x + da.x * L, ca.y + da.y * L};
    br.c[2] = {cb.x + db.x * L, cb.y + db.y * L};
    br.c[3] = cb;
    br.w0 = w_a;
    br.w1 = w_b;
    bridges.push_back(br);
  };
  /* Each mouth (joined within 2 pixels) is one gap: a bridge between the walls nearest its two ends. */
  std::vector<uint8_t> seen(g.size(), 0);
  for (const size_t s0 : list) {
    if (seen[s0]) {
      continue;
    }
    std::vector<size_t> grp, q = {s0};
    seen[s0] = 1;
    while (!q.empty()) {
      const size_t p = q.back();
      q.pop_back();
      grp.push_back(p);
      const int px = int(p % size_t(W)), py = int(p / size_t(W));
      for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
          const int nx = px + dx, ny = py + dy;
          if (nx < 0 || ny < 0 || nx >= W || ny >= H) {
            continue;
          }
          const size_t n = size_t(ny) * W + nx;
          if (mouth[n] && !seen[n]) {
            seen[n] = 1;
            q.push_back(n);
          }
        }
      }
    }
    const auto far = [&](size_t from) {
      size_t best = grp[0];
      int64_t bd = -1;
      const int64_t fx = int64_t(from % size_t(W)), fy = int64_t(from / size_t(W));
      for (const size_t p : grp) {
        const int64_t dx = int64_t(p % size_t(W)) - fx, dy = int64_t(p / size_t(W)) - fy;
        if (dx * dx + dy * dy > bd) {
          bd = dx * dx + dy * dy;
          best = p;
        }
      }
      return best;
    };
    const size_t a = far(grp[0]), b = far(a), wa = nearest_wall(a), wb = nearest_wall(b);
    if (wa != SIZE_MAX && wb != SIZE_MAX) {
      bridge(wa, wb);
    }
  }
  std::vector<uint8_t> band = bridge_band(g, bridges), extra = walls;
  for (size_t p = 0; p < g.size(); p++) {
    if (band[p] && !walls[p]) {
      extra[p] = 1;
    }
    else {
      band[p] = 0;
    }
  }
  if (extra[seed]) {
    return tb;
  }
  std::vector<uint8_t> straight = bucket_flood(g, extra, seed);
  int64_t n = 0, m = 0;
  for (size_t p = 0; p < g.size(); p++) {
    n += straight[p];
    m += tb[p];
  }
  /* A bridge that missed lets it leak: the ball's fill. */
  if (double(n) > double(m) * 1.5 || double(n) < double(m) * 0.7) {
    return tb;
  }
  /* The bridges whole, out to the lines' outer edges. */
  bucket_grow_into(g, straight, band, 20);
  return straight;
}

}  // namespace oanim
