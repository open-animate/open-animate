#include "wm/cursor.hh"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <utility>

#include <SDL3/SDL.h>
#include <imgui.h>

#include "core/math.hh"

namespace oanim {

/* The shapes, in a 32 unit square, y down, pointing up: lines from the middle (or the turn's arc) with arrowheads. */
static constexpr float MIDDLE = 16.0f;
static constexpr float ARC_RADIUS = 11.0f, ARC_REACH = 50.0f * PI / 180.0f;
static constexpr float2 ARC_CENTRE = {16.0f, 22.5f};
/* Half the widths drawn: the black of the lines and round the heads, then the white. */
static constexpr float LINE_BLACK = 2.5f, HEAD_BLACK = 2.2f, LINE_WHITE = 1.1f, HEAD_WHITE = 0.8f;

struct Head {
  float2 a, b, c;
};

static Head head(float2 at, float angle, float reach, float half)
{
  const float2 u(std::cos(angle), std::sin(angle)), v(-u.y, u.x);
  return {at + u * reach, at - u * 0.4f + v * half, at - u * 0.4f - v * half};
}

static float segment_distance(float2 p, float2 a, float2 b)
{
  const float2 d = b - a;
  const float t = std::clamp(dot(p - a, d) / std::max(dot(d, d), 1e-12f), 0.0f, 1.0f);
  return distance(p, a + d * t);
}

/* How far outside the triangle (negative inside). */
static float head_distance(float2 p, const Head &h)
{
  const float d = std::min({segment_distance(p, h.a, h.b), segment_distance(p, h.b, h.c), segment_distance(p, h.c, h.a)});
  const float s0 = cross(h.b - h.a, p - h.a), s1 = cross(h.c - h.b, p - h.b), s2 = cross(h.a - h.c, p - h.c);
  const bool inside = (s0 >= 0 && s1 >= 0 && s2 >= 0) || (s0 <= 0 && s1 <= 0 && s2 <= 0);
  return inside ? -d : d;
}

std::vector<uint8_t> cursor_image(CursorSign sign, float degrees, int size)
{
  std::vector<float> arms;
  std::vector<Head> heads;
  float reach = 0.0f, from = 0.0f;
  const bool cross = sign == CursorSign::Cross;
  const float line_black = cross ? 2.1f : LINE_BLACK, line_white = cross ? 1.0f : LINE_WHITE;
  if (sign == CursorSign::Turn) {
    for (const float side : {-1.0f, 1.0f}) {
      const float2 end(ARC_CENTRE.x + side * ARC_RADIUS * std::sin(ARC_REACH), ARC_CENTRE.y - ARC_RADIUS * std::cos(ARC_REACH));
      heads.push_back(head(end, side < 0.0f ? PI - ARC_REACH : ARC_REACH, 4.6f, 3.3f));
    }
  }
  else if (sign != CursorSign::None) {
    const bool move = sign == CursorSign::Move || sign == CursorSign::Plus || cross;
    arms = {-PI * 0.5f, PI * 0.5f};
    if (move) {
      arms.insert(arms.end(), {0.0f, PI});
    }
    /* The Shape tool's plus is smaller than Move's arrows: 15 pixels across at 100%. */
    reach = cross ? 10.0f : sign == CursorSign::Plus ? 5.0f : move ? 8.0f : 7.5f;
    from = cross ? 4.0f : 0.0f;
    for (const float a : sign == CursorSign::Plus || cross ? std::vector<float>{} : arms) {
      heads.push_back(head({MIDDLE + reach * std::cos(a), MIDDLE + reach * std::sin(a)}, a, move ? 3.6f : 4.2f,
                           move ? 2.6f : 3.0f));
    }
  }
  std::vector<uint8_t> rgba(size_t(size) * size_t(size) * 4, 0);
  const float unit = 32.0f / float(size);
  const float turn = -degrees * PI / 180.0f, cs = std::cos(turn), sn = std::sin(turn);
  for (int y = 0; y < size; y++) {
    for (int x = 0; x < size; x++) {
      const float2 q((float(x) + 0.5f) * unit - MIDDLE, (float(y) + 0.5f) * unit - MIDDLE);
      const float2 p(MIDDLE + q.x * cs - q.y * sn, MIDDLE + q.x * sn + q.y * cs);
      float line = 1e9f, tip = 1e9f;
      if (sign == CursorSign::Turn) {
        const float2 d = p - ARC_CENTRE;
        const float a = std::atan2(d.x, -d.y);
        if (std::fabs(a) <= ARC_REACH) {
          line = std::fabs(length(d) - ARC_RADIUS);
        }
      }
      for (const float a : arms) {
        const float2 way(std::cos(a), std::sin(a));
        line = std::min(line, segment_distance(p, float2(MIDDLE, MIDDLE) + way * from, float2(MIDDLE, MIDDLE) + way * reach));
      }
      for (const Head &h : heads) {
        tip = std::min(tip, head_distance(p, h));
      }
      const auto cover = [&](float out) { return std::clamp(0.5f - out / unit, 0.0f, 1.0f); };
      const float black = std::max(cover(line - line_black), cover(tip - HEAD_BLACK));
      const float white = std::max(cover(line - line_white), cover(tip - HEAD_WHITE));
      const float alpha = white + black * (1.0f - white);
      uint8_t *out = &rgba[(size_t(y) * size_t(size) + size_t(x)) * 4];
      const uint8_t grey = uint8_t(std::lround(alpha > 0.0f ? 255.0f * white / alpha : 0.0f));
      out[0] = out[1] = out[2] = grey;
      out[3] = uint8_t(std::lround(255.0f * alpha));
    }
  }
  return rgba;
}

static SDL_Surface *cursor_surface_sized(CursorSign sign, float degrees, int size)
{
  SDL_Surface *surface = SDL_CreateSurface(size, size, SDL_PIXELFORMAT_RGBA32);
  if (surface) {
    const std::vector<uint8_t> rgba = cursor_image(sign, degrees, size);
    for (int y = 0; y < size; y++) {
      std::memcpy(static_cast<uint8_t *>(surface->pixels) + size_t(y) * size_t(surface->pitch),
                  rgba.data() + size_t(y) * size_t(size) * 4, size_t(size) * 4);
    }
  }
  return surface;
}

SDL_Surface *cursor_surface(CursorSign sign, float degrees, float scale, float density)
{
  const int pixels = int(std::lround(32.0f * scale));
  const int units = std::max(int(std::lround(32.0f * scale / std::max(density, 1.0f))), 1);
  SDL_Surface *surface = cursor_surface_sized(sign, degrees, units);
  if (surface && units != pixels) {
    if (SDL_Surface *sharp = cursor_surface_sized(sign, degrees, pixels)) {
      SDL_AddSurfaceAlternateImage(surface, sharp);
      SDL_DestroySurface(sharp);
    }
  }
  return surface;
}

struct CursorWanted {
  CursorSign sign = CursorSign::None;
  int degrees = 0;
};
static CursorWanted g_want;
static CursorSign g_last_shown = CursorSign::None;
static bool g_last_hidden = false;

CursorSign cursor_last_shown()
{
  return g_last_shown;
}

bool cursor_last_hidden()
{
  return g_last_hidden;
}

void cursor_want(CursorSign sign, float angle)
{
  g_want.sign = sign;
  g_want.degrees = ((int(std::lround(angle * 180.0f / PI)) % 360) + 360) % 360;
}

static CursorGrab g_grab;

void cursor_grab_want(float lo_x, float lo_y, float hi_x, float hi_y, bool hidden)
{
  if (hidden) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_None);
  }
  else {
    cursor_want(CursorSign::Move);
  }
  /* Too small to go round in: held, no wrap. */
  if (hi_x - lo_x < 8.0f || hi_y - lo_y < 8.0f) {
    return;
  }
  g_grab = {true, hidden, lo_x, lo_y, hi_x, hi_y};
}

CursorGrab cursor_grab_take()
{
  return std::exchange(g_grab, {});
}

float cursor_wrap(float v, float lo, float hi)
{
  /* Two pixels in from each edge: a cursor put on the edge itself would wrap again at once. */
  lo += 2.0f;
  hi -= 2.0f;
  const float w = hi - lo;
  if (!(w > 0.0f) || !std::isfinite(v)) {
    return v;
  }
  if (v < lo) {
    v += w * std::ceil((lo - v) / w);
  }
  else if (v > hi) {
    v -= w * std::ceil((v - hi) / w);
  }
  return std::clamp(v, lo, hi);
}

void cursor_apply(SDL_Window *window)
{
  static std::map<std::pair<int, int>, SDL_Cursor *> made;
  static float made_scale = 0.0f, made_density = 0.0f;
  static bool showing = false;
  const CursorWanted want = std::exchange(g_want, {});
  const bool imgui_wins = ImGui::GetMouseCursor() != ImGuiMouseCursor_Arrow || ImGui::GetIO().MouseDrawCursor;
  g_last_hidden = ImGui::GetMouseCursor() == ImGuiMouseCursor_None;
  g_last_shown = imgui_wins ? CursorSign::None : want.sign;
  if (want.sign == CursorSign::None || imgui_wins) {
    if (showing) {
      /* ImGui's backend believes its own arrow still shows. */
      showing = false;
      if (ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow) {
        SDL_SetCursor(SDL_GetDefaultCursor());
      }
    }
    return;
  }
  const float scale = std::clamp(SDL_GetWindowDisplayScale(window), 1.0f, 4.0f);
  const float density = std::max(SDL_GetWindowPixelDensity(window), 1.0f);
  if (scale != made_scale || density != made_density) {
    SDL_SetCursor(SDL_GetDefaultCursor());
    for (const auto &[key, cursor] : made) {
      SDL_DestroyCursor(cursor);
    }
    made.clear();
    made_scale = scale;
    made_density = density;
  }
  SDL_Cursor *&cursor = made[{int(want.sign), want.degrees}];
  if (!cursor) {
    if (SDL_Surface *surface = cursor_surface(want.sign, float(want.degrees), scale, density)) {
      cursor = SDL_CreateColorCursor(surface, surface->w / 2, surface->h / 2);
      SDL_DestroySurface(surface);
    }
  }
  /* None could be made: the arrow, not the sign of the frame before. */
  SDL_Cursor *shown = cursor ? cursor : SDL_GetDefaultCursor();
  if ((cursor || showing) && SDL_GetCursor() != shown) {
    SDL_SetCursor(shown);
  }
  showing = cursor != nullptr;
}

}  // namespace oanim
