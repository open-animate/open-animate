#include "ui/rings.hh"

#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <tuple>
#include <vector>

namespace oanim {

namespace {

/* Where in its pixel a centre sits, in eighths (finer can't be seen), and the samples a pixel each way. */
constexpr int PLACES = 8;
constexpr int SAMPLES = 16;

struct RingsKey {
  std::array<int, 4> radii{};
  std::array<ImU32, 4> colours{};
  int count = 0, fx = 0, fy = 0;
  bool operator<(const RingsKey &o) const
  {
    return std::tie(radii, colours, count, fx, fy) < std::tie(o.radii, o.colours, o.count, o.fx, o.fy);
  }
};

struct RingsTexture {
  GLuint texture = 0;
  int side = 0;
};

/* The texture: `side` pixels square, the centre `side / 2 + (fx, fy) / PLACES` from its top left. Colour and alpha
 * kept apart (ImGui blends by alpha): each pixel's colour is the average of the discs' over the part it covers. */
RingsTexture rings_make(const RingsKey &key, const float *radii)
{
  RingsTexture made;
  made.side = 2 * int(std::ceil(radii[0])) + 3;
  const int side = made.side;
  const float cx = float(side / 2) + float(key.fx) / PLACES, cy = float(side / 2) + float(key.fy) / PLACES;
  std::vector<uint8_t> rgba(size_t(side) * size_t(side) * 4, 0);
  float r2[4];
  float col[4][4];
  for (int k = 0; k < key.count; k++) {
    r2[k] = radii[k] * radii[k];
    for (int c = 0; c < 4; c++) {
      col[k][c] = float((key.colours[size_t(k)] >> (8 * c)) & 0xff);
    }
  }
  for (int y = 0; y < side; y++) {
    for (int x = 0; x < side; x++) {
      float sum[4] = {0, 0, 0, 0};
      int covered = 0;
      for (int sy = 0; sy < SAMPLES; sy++) {
        const float dy = float(y) + (float(sy) + 0.5f) / SAMPLES - cy;
        for (int sx = 0; sx < SAMPLES; sx++) {
          const float dx = float(x) + (float(sx) + 0.5f) / SAMPLES - cx;
          const float d2 = dx * dx + dy * dy;
          int in = -1;
          for (int k = 0; k < key.count && d2 <= r2[k]; k++) {
            in = k;
          }
          if (in >= 0) {
            covered++;
            for (int c = 0; c < 4; c++) {
              sum[c] += col[in][c];
            }
          }
        }
      }
      uint8_t *p = &rgba[(size_t(y) * size_t(side) + size_t(x)) * 4];
      if (covered > 0) {
        for (int c = 0; c < 3; c++) {
          p[c] = uint8_t(std::lround(sum[c] / float(covered)));
        }
        const float share = float(covered) / float(SAMPLES * SAMPLES);
        p[3] = uint8_t(std::lround(sum[3] / float(covered) * share));
      }
    }
  }
  glGenTextures(1, &made.texture);
  glBindTexture(GL_TEXTURE_2D, made.texture);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, side, side, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  return made;
}

}  // namespace

void ui_rings(ImDrawList *dl, ImVec2 centre, const float *radii, const ImU32 *colours, int count)
{
  count = std::clamp(count, 0, 4);
  /* Nothing to draw into without a window (a background run). */
  if (!SDL_GL_GetCurrentContext()) {
    return;
  }
  if (count == 0 || radii[0] <= 0.0f || radii[0] > 64.0f || !std::isfinite(centre.x) || !std::isfinite(centre.y)) {
    return;
  }
  /* Which pixel the centre is in, and where in it (the screen's pixels are ImGui's at display scale 1, as the
   * viewport draws). */
  const float px = std::floor(centre.x), py = std::floor(centre.y);
  int fx = int(std::lround((centre.x - px) * PLACES)), fy = int(std::lround((centre.y - py) * PLACES));
  float ox = px, oy = py;
  if (fx == PLACES) {
    fx = 0;
    ox += 1.0f;
  }
  if (fy == PLACES) {
    fy = 0;
    oy += 1.0f;
  }
  RingsKey key;
  key.count = count;
  key.fx = fx;
  key.fy = fy;
  for (int k = 0; k < count; k++) {
    key.radii[size_t(k)] = int(std::lround(radii[k] * 64.0f));
    key.colours[size_t(k)] = colours[k];
  }
  /* Kept: a kind of disc moved through every place in a pixel makes 64, each a few hundred bytes (never let go of
   * here, as one may already be in this frame's draw list). */
  static std::map<RingsKey, RingsTexture> textures;
  auto it = textures.find(key);
  if (it == textures.end()) {
    it = textures.emplace(key, rings_make(key, radii)).first;
  }
  const RingsTexture &t = it->second;
  const ImVec2 at(ox - float(t.side / 2), oy - float(t.side / 2));
  dl->AddImage(ImTextureRef(ImTextureID(intptr_t(t.texture))), at, ImVec2(at.x + float(t.side), at.y + float(t.side)));
}

}  // namespace oanim
