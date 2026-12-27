#include "editors/brush_outline.hh"

#include <algorithm>
#include <cmath>
#include <map>
#include <unordered_map>

namespace oanim {

/* The most cells along a picture's longer side its outline is read from. */
static constexpr int OUTLINE_CELLS = 96;
/* A cell is in the outline from this share of the picture's strongest. */
static constexpr float OUTLINE_FROM = 0.2f;
/* The least a piece's area, and a hole's, may be of the largest piece's to be drawn, and the most pieces. */
static constexpr float PIECE_LEAST = 0.01f, HOLE_LEAST = 0.08f;
static constexpr size_t PIECES_MOST = 40;
/* A picture broken into more pieces and holes than this is grain, blurred on till its edge is one, at most so many times
 * over. */
static constexpr size_t GRAIN_PIECES = 24;
static constexpr int BLURS_MOST = 32;

static float loop_area(const OutlineLoop &l)
{
  float a = 0.0f;
  for (size_t i = 0; i < l.size(); i++) {
    const float2 p = l[i], q = l[(i + 1) % l.size()];
    a += p.x * q.y - q.x * p.y;
  }
  return a * 0.5f;
}

/* Marching squares over the picture's coverage, averaged into cells and blurred by one `blurs` times, empty cells all
 * round it. */
static std::vector<OutlineLoop> picture_loops_blurred(const BrushImage &image, int blurs)
{
  std::vector<OutlineLoop> loops;
  const int iw = image.width, ih = image.height;
  if (iw <= 0 || ih <= 0 || image.rgba.size() < size_t(iw) * size_t(ih) * 4) {
    return loops;
  }
  const float shrink = std::max(float(std::max(iw, ih)) / float(OUTLINE_CELLS), 1.0f);
  const int gw = std::max(int(std::lround(float(iw) / shrink)), 1), gh = std::max(int(std::lround(float(ih) / shrink)), 1);
  const int w = gw + 4, h = gh + 4;
  std::vector<float> mean(size_t(w) * size_t(h), 0.0f), cells(mean.size(), 0.0f);
  for (int y = 0; y < gh; y++) {
    const int y0 = int(int64_t(y) * ih / gh), y1 = std::max(int(int64_t(y + 1) * ih / gh), y0 + 1);
    for (int x = 0; x < gw; x++) {
      const int x0 = int(int64_t(x) * iw / gw), x1 = std::max(int(int64_t(x + 1) * iw / gw), x0 + 1);
      uint64_t sum = 0;
      for (int j = y0; j < y1; j++) {
        for (int i = x0; i < x1; i++) {
          sum += image.rgba[(size_t(j) * size_t(iw) + size_t(i)) * 4 + 3];
        }
      }
      mean[size_t(y + 2) * size_t(w) + size_t(x + 2)] = float(sum) / (255.0f * float((y1 - y0) * (x1 - x0)));
    }
  }
  float most = 0.0f;
  for (int pass = 0; pass < blurs; pass++) {
    most = 0.0f;
    for (int y = 1; y < h - 1; y++) {
      for (int x = 1; x < w - 1; x++) {
        float sum = 0.0f;
        for (int j = -1; j <= 1; j++) {
          for (int i = -1; i <= 1; i++) {
            sum += mean[size_t(y + j) * size_t(w) + size_t(x + i)] * float((2 - std::abs(i)) * (2 - std::abs(j)));
          }
        }
        cells[size_t(y) * size_t(w) + size_t(x)] = sum / 16.0f;
        most = std::max(most, sum / 16.0f);
      }
    }
    if (pass + 1 < blurs) {
      mean = cells;
    }
  }
  if (!(most > 0.0f)) {
    return loops;
  }
  const float from = most * OUTLINE_FROM;
  const auto at = [&](int x, int y) { return cells[size_t(y) * size_t(w) + size_t(x)]; };
  /* A cell side the outline crosses: 2 x its corner's number, one more down than across. Each is left once and come to
   * once, the covered part on the same hand all along, so the pieces join up into loops. */
  const auto across = [&](int x, int y) { return 2 * (y * w + x); };
  const auto down = [&](int x, int y) { return 2 * (y * w + x) + 1; };
  std::unordered_map<int, int> next;
  for (int y = 0; y + 1 < h; y++) {
    for (int x = 0; x + 1 < w; x++) {
      const int in = (at(x, y) >= from ? 1 : 0) | (at(x + 1, y) >= from ? 2 : 0) | (at(x + 1, y + 1) >= from ? 4 : 0) |
                     (at(x, y + 1) >= from ? 8 : 0);
      const int t = across(x, y), b = across(x, y + 1), l = down(x, y), r = down(x + 1, y);
      switch (in) {
        case 1: next[l] = t; break;
        case 2: next[t] = r; break;
        case 3: next[l] = r; break;
        case 4: next[r] = b; break;
        case 5: next[l] = t; next[r] = b; break;
        case 6: next[t] = b; break;
        case 7: next[l] = b; break;
        case 8: next[b] = l; break;
        case 9: next[b] = t; break;
        case 10: next[t] = r; next[b] = l; break;
        case 11: next[b] = r; break;
        case 12: next[r] = l; break;
        case 13: next[r] = t; break;
        case 14: next[t] = l; break;
        default: break;
      }
    }
  }
  const auto place = [&](int side) {
    const int x = (side / 2) % w, y = (side / 2) / w;
    const float a = at(x, y), b = (side & 1) ? at(x, y + 1) : at(x + 1, y);
    const float f = std::abs(b - a) > 1e-9f ? std::clamp((from - a) / (b - a), 0.0f, 1.0f) : 0.5f;
    const float gx = float(x) + ((side & 1) ? 0.0f : f) - 1.5f, gy = float(y) + ((side & 1) ? f : 0.0f) - 1.5f;
    return float2{std::clamp(gx / float(gw), 0.0f, 1.0f) * 2.0f - 1.0f, 1.0f - std::clamp(gy / float(gh), 0.0f, 1.0f) * 2.0f};
  };
  while (!next.empty()) {
    OutlineLoop loop;
    int side = next.begin()->first;
    for (auto it = next.find(side); it != next.end(); it = next.find(side)) {
      loop.push_back(place(side));
      side = it->second;
      next.erase(it);
    }
    if (loop.size() >= 3) {
      loops.push_back(std::move(loop));
    }
  }
  return loops;
}

static std::vector<OutlineLoop> picture_loops(const BrushImage &image)
{
  int blurs = 1;
  std::vector<OutlineLoop> loops = picture_loops_blurred(image, blurs);
  while (loops.size() > GRAIN_PIECES && blurs * 2 <= BLURS_MOST) {
    blurs *= 2;
    loops = picture_loops_blurred(image, blurs);
  }
  /* The largest first; a hole goes round the other way. */
  std::sort(loops.begin(), loops.end(),
            [](const OutlineLoop &a, const OutlineLoop &b) { return std::abs(loop_area(a)) > std::abs(loop_area(b)); });
  const float largest = loops.empty() ? 0.0f : loop_area(loops.front());
  std::erase_if(loops, [&](const OutlineLoop &l) {
    const float share = largest != 0.0f ? loop_area(l) / largest : 0.0f;
    return share < 0.0f ? -share < HOLE_LEAST : share < PIECE_LEAST;
  });
  if (loops.size() > PIECES_MOST) {
    loops.resize(PIECES_MOST);
  }
  return loops;
}

const std::vector<OutlineLoop> &brush_picture_loops(const BrushImage &image)
{
  static std::map<uint64_t, std::vector<OutlineLoop>> kept;
  if (const auto it = kept.find(image.id); it != kept.end()) {
    return it->second;
  }
  if (kept.size() >= 256) {
    kept.clear();
  }
  return kept[image.id] = picture_loops(image);
}

static float dynamic_middle(const BrushSettings &b, BrushDynamic of, const BrushInputs &pen)
{
  return std::max(brush_dynamic(b.dynamics[of], pen, []() { return 0.5f; }), 0.0f);
}

float brush_outline_size(const BrushSettings &b, const BrushInputs &pen)
{
  return dynamic_middle(b, BrushDynamic::Size, pen);
}

std::vector<OutlineLoop> brush_outline(const BrushSettings &b, float dir, const float *lean, const BrushInputs &pen)
{
  std::vector<OutlineLoop> out;
  if (brush_sprays(b)) {
    return out;
  }
  /* As make_stamp (gpu/raster_traced.cc) shapes a stamp. */
  const float thick = std::clamp(b.roundness, 0.01f, BRUSH_ROUNDNESS_MOST) * dynamic_middle(b, BrushDynamic::Thickness, pen);
  float rx = b.thick_one_side ? 1.0f : std::max(thick, 1.0f), ry = b.thick_one_side ? thick : std::min(thick, 1.0f);
  const Brush *brush = b.name.empty() || b.name == BRUSH_ROUND_TIP ? nullptr : brush_find(b.name);
  const std::vector<BrushImage> *images = brush ? &brush_images_read(*brush, b.tip_image_mode) : nullptr;
  if (images && !images->empty()) {
    const int first = brush_tip_image(b, 0, int(images->size()), brush_tip_list(b.tip_list), []() { return 0.0f; });
    const BrushImage &image = (*images)[size_t(first)];
    const float aspect = float(std::max(image.width, 1)) / float(std::max(image.height, 1));
    (aspect < 1.0f ? rx : ry) *= aspect < 1.0f ? aspect : 1.0f / aspect;
    out = brush_picture_loops(image);
  }
  else if (std::abs(rx - ry) > 1e-3f) {
    OutlineLoop &loop = out.emplace_back();
    for (int i = 0; i < 96; i++) {
      const float a = 2.0f * PI * float(i) / 96.0f;
      loop.push_back({std::cos(a), std::sin(a)});
    }
  }
  const float angle = b.tip_angle * brush_dynamic(b.dynamics[BrushDynamic::Rotation], pen, []() { return 0.5f; }) +
                      (brush_aligned(b) ? dir : 0.0f) +
                      (b.draw_follow_pen && lean ? b.draw_pen_amount * *lean + b.draw_pen_offset * PI / 180.0f : 0.0f);
  const float ca = std::cos(angle), sa = std::sin(angle);
  rx = b.flip_x_mode == int(BrushFlip::Always) ? -rx : rx;
  ry = b.flip_y_mode == int(BrushFlip::Always) ? -ry : ry;
  for (OutlineLoop &loop : out) {
    for (float2 &p : loop) {
      const float u = p.x * rx, v = p.y * ry;
      p = {u * ca - v * sa, u * sa + v * ca};
    }
  }
  return out;
}

}  // namespace oanim
