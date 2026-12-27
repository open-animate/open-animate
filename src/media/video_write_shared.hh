#pragma once

/* What both video writers share (video_write.cc on Windows, video_write_ffmpeg.cc on Linux). */

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#include "core/parallel.hh"
#include "media/video_write.hh"

namespace oanim {

/* Empty when a picture of this (even) size can be written, else why not. */
inline std::string video_size_refused(int even_w, int even_h)
{
  if (std::min(even_w, even_h) >= VIDEO_MIN && std::max(even_w, even_h) <= VIDEO_MAX_LONG &&
      std::min(even_w, even_h) <= VIDEO_MAX_SHORT)
  {
    return {};
  }
  char text[128];
  std::snprintf(text, sizeof(text), "Video must be from %d to %d x %d pixels. Use a PNG sequence for this size",
                VIDEO_MIN, VIDEO_MAX_LONG, VIDEO_MAX_SHORT);
  return text;
}

/* A rate as the whole-number ratio players expect: 24/1, or 24000/1001 for 23.976. */
inline void video_rate_ratio(double fps, uint32_t *r_num, uint32_t *r_den)
{
  const double whole = std::round(fps), ntsc = std::round(fps * 1.001);
  if (std::abs(fps - whole) < 1e-4) {
    *r_num = uint32_t(whole);
    *r_den = 1;
  }
  else if (std::abs(fps * 1.001 - ntsc) < 1.5e-3) {
    *r_num = uint32_t(ntsc) * 1000;
    *r_den = 1001;
  }
  else {
    *r_num = uint32_t(std::lround(fps * 1000.0));
    *r_den = 1000;
  }
}

/* Enough for flat colour's clean edges: 10 Mbit a second at 1080p and 24 frames a second. */
inline double video_bits(int even_w, int even_h, double fps)
{
  return std::clamp(double(even_w) * even_h * fps * 0.2, 1.0e6, 1.0e8);
}

/* RGBA to NV12, the encoder's own layout, in BT.709's limited range (as the file is tagged): done here, as Windows'
 * converter picks its matrix by itself. */
inline void video_nv12_from_rgba(const uint8_t *rgba, int width, int height, int even_w, int even_h, uint8_t *out)
{
  uint8_t *chroma = out + size_t(even_w) * even_h;
  parallel_for(size_t(even_h / 2), 16, [&](size_t begin, size_t end) {
    for (size_t pair = begin; pair < end; pair++) {
      const uint8_t *rows[2];
      for (int k = 0; k < 2; k++) {
        rows[k] = rgba + size_t(std::min(int(pair) * 2 + k, height - 1)) * width * 4;
      }
      uint8_t *uv = chroma + pair * even_w;
      for (int x = 0; x < even_w; x += 2) {
        float r = 0.0f, g = 0.0f, b = 0.0f;
        for (int k = 0; k < 4; k++) {
          const uint8_t *p = rows[k / 2] + size_t(std::min(x + k % 2, width - 1)) * 4;
          out[(pair * 2 + k / 2) * even_w + x + k % 2] =
              uint8_t(16.5f + 0.182586f * p[0] + 0.614231f * p[1] + 0.062007f * p[2]);
          r += p[0];
          g += p[1];
          b += p[2];
        }
        uv[x] = uint8_t(128.5f + 0.25f * (-0.100644f * r - 0.338572f * g + 0.439216f * b));
        uv[x + 1] = uint8_t(128.5f + 0.25f * (0.439216f * r - 0.398942f * g - 0.040274f * b));
      }
    }
  });
}

}  // namespace oanim
