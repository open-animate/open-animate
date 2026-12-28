/* The render-command layer on OpenGL 3.3 (4.0 or GL_ARB_sample_shading for Program::Run).
 *
 * Each draw's state is compared with what was last set and only what differs is sent; begin() forgets what was set,
 * since the UI draws with OpenGL between renders. */

#include <cstring>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <unordered_map>


#include "core/log.hh"
#include "core/profile.hh"
#include "gpu/brush_dabs.hh"
#include "gpu/gl.hh"
#include "gpu/gpu_device.hh"
#include "gpu/tessellate.hh"

#ifdef __EMSCRIPTEN__
#  include <emscripten/html5_webgl.h>
/* WebGL2's getBufferSubData (Emscripten's, declared by glext.h only with its prototypes on). */
extern "C" void glGetBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, void *data);
#else
#  include <SDL3/SDL_video.h>
#endif

namespace oanim::gpu {

/* The current context, which spares and meshes waiting to be deleted belong to. */
static void *gl_context()
{
#ifdef __EMSCRIPTEN__
  return reinterpret_cast<void *>(uintptr_t(emscripten_webgl_get_current_context()));
#else
  return SDL_GL_GetCurrentContext();
#endif
}

static std::atomic<int64_t> g_meshes_made{0}, g_mesh_bytes{0}, g_mesh_buffers{0}, g_layout_bytes[4];
static TargetsMade g_targets;

TargetsMade targets_made()
{
  return g_targets;
}

MeshesMade meshes_made()
{
  return {g_meshes_made.load(),
          g_mesh_bytes.load(),
          g_mesh_buffers.load(),
          g_layout_bytes[int(Layout::Color)].load(),
          g_layout_bytes[int(Layout::Batch)].load(),
          g_layout_bytes[int(Layout::Brush)].load()};
}

/* (memory_held_set) By GL name, renderbuffers' apart: what each holds. */
static std::unordered_map<uint64_t, std::pair<const char *, int64_t>> g_held;

/* (gl_context_destroyed) The app's GL context is gone, and every GL object with it. */
static bool g_context_destroyed = false;

void gl_context_destroyed()
{
  g_context_destroyed = true;
}

void memory_held_set(unsigned int name, bool renderbuffer, const char *kind, int64_t bytes)
{
  const uint64_t key = uint64_t(name) | (renderbuffer ? uint64_t(1) << 32 : 0);
  if (bytes <= 0) {
    g_held.erase(key);
  }
  else {
    g_held[key] = {kind, bytes};
  }
}

std::vector<MemoryHeld> memory_held()
{
  std::map<std::string, MemoryHeld> kinds;
  for (const auto &[key, held] : g_held) {
    MemoryHeld &k = kinds[held.first];
    k.kind = held.first;
    k.bytes += held.second;
    k.count++;
  }
  std::vector<MemoryHeld> out;
  for (auto &[kind, k] : kinds) {
    out.push_back(k);
  }
  return out;
}

/* Bytes a pixel takes in a target's colour format. */
static int64_t color_bytes(bool float_color)
{
  return float_color ? 8 : 4;
}

/* A stroke thinner than half a pixel (a_half, its widest half width; 0 for what isn't a stroke) is drawn half a pixel
 * wide, each vertex moved out from the line along its offset, and as much fainter: so its weight stays true however
 * far the view is zoomed out, and its triangles serve every zoom. u_half_px: half the target's size in pixels. */
static const char *COLOR_VERTEX_SHADER = R"(#version 330 core
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec2 a_offset;
layout(location = 3) in float a_half;
uniform mat3 u_matrix;
uniform float u_depth;
uniform vec2 u_half_px;
out vec4 v_color;
void main()
{
  float k = 1.0;
  if (a_half > 0.0) {
    float px = sqrt(abs(determinant(mat2(u_matrix))) * u_half_px.x * u_half_px.y);
    k = max(1.0, 0.5 / (px * a_half));
  }
  vec3 p = u_matrix * vec3(a_pos + a_offset * (k - 1.0), 1.0);
  gl_Position = vec4(p.xy, u_depth * 2.0 - 1.0, 1.0);
  v_color = a_color / k;
}
)";

/* Batched steps: each vertex's slot picks its step's place (clip space) and opacity. */
static const char *BATCH_VERTEX_SHADER = R"(#version 330 core
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec4 a_color;
layout(location = 2) in float a_slot;
layout(location = 3) in vec2 a_offset;
layout(location = 4) in float a_half;
uniform vec4 u_slots[64];
uniform float u_depth;
uniform vec2 u_half_px;
out vec4 v_color;
void main()
{
  int s = int(a_slot + 0.5) * 2;
  vec4 m = u_slots[s];
  vec4 t = u_slots[s + 1];
  /* A hairline as the Color program's. */
  float k = 1.0;
  if (a_half > 0.0) {
    float px = sqrt(abs(m.x * m.w - m.z * m.y) * u_half_px.x * u_half_px.y);
    k = max(1.0, 0.5 / (px * a_half));
  }
  vec2 q = a_pos + a_offset * (k - 1.0);
  gl_Position = vec4(m.x * q.x + m.z * q.y + t.x, m.y * q.x + m.w * q.y + t.y, u_depth * 2.0 - 1.0, 1.0);
  v_color = a_color * t.z / k;
}
)";

static const char *BATCH_FRAGMENT_SHADER = R"(#version 330 core
in vec4 v_color;
out vec4 frag_color;
void main()
{
  frag_color = v_color;
}
)";

static const char *COLOR_FRAGMENT_SHADER = R"(#version 330 core
in vec4 v_color;
uniform float u_opacity;
out vec4 frag_color;
void main()
{
  frag_color = v_color * u_opacity;
}
)";

/* Brush dabs: a textured quad each. Ink brushes are white with coverage as alpha, so the dab's
 * colour tints them; a colour brush in its own colours keeps the texture's colour. */
static const char *BRUSH_VERTEX_SHADER = R"(#version 330 core
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec4 a_color;
layout(location = 3) in vec2 a_grain;
layout(location = 4) in float a_grain_depth;
layout(location = 5) in float a_strength;
layout(location = 6) in float a_bleed;
layout(location = 7) in vec2 a_tip_r;
layout(location = 8) in float a_white;
uniform mat3 u_matrix;
uniform float u_depth;
out vec2 v_uv;
out vec4 v_color;
out vec2 v_grain;
out float v_grain_depth;
out float v_strength;
out float v_bleed;
out vec2 v_tip_r;
out float v_white;
void main()
{
  v_white = a_white;
  vec3 p = u_matrix * vec3(a_pos, 1.0);
  v_tip_r = a_tip_r;
  gl_Position = vec4(p.xy, u_depth * 2.0 - 1.0, 1.0);
  v_bleed = a_bleed;
  v_uv = a_uv;
  v_color = a_color;
  v_grain = a_grain;
  v_grain_depth = a_grain_depth;
  v_strength = a_strength;
}
)";

/* Bleed, the grain and how it combines: the brush shader's, and GrainThrough's (which sets `v_grain` and `v_bleed`
 * at each sample from the marks). */
static const char GRAIN_GLSL[] = R"(/* Bleed: what is left of coverage `a` once its faintest `v_bleed` is left out, as a share of `a`. */
float bleed_keeps(float a)
{
  if (v_bleed <= 0.0) {
    return 1.0;
  }
  return a > 0.0 ? clamp((a - v_bleed) / max(1.0 - v_bleed, 1e-3), 0.0, 1.0) / a : 0.0;
}
/* What the grain takes away here (brush_dynamics.hh's brush_grain_taken). */
float grain_taken()
{
  float t;
  if (u_grain_snap > 0.5) {
    /* The paper as its painter reads it at the document's pixel this is in: however finely the line is drawn, each of
     * those pixels shows one value of it (nearest at its corner, or between texels at its middle). */
    mat2 m = mat2(u_grain_cell.xy, u_grain_cell.zw);
    vec2 d = inverse(m) * v_grain;
    d = u_grain_snap < 1.5 ? floor(d + 0.5) : floor(d) + 0.5;
    vec2 uv = m * d;
    if (u_grain_snap < 1.5) {
      vec2 size = vec2(textureSize(u_grain, 0));
      /* On a texel's very edge the texel after it, as the painter reads it (grain_t_at's TEXEL_TIE). */
      t = texelFetch(u_grain, ivec2(floor(mod(uv * size + 1.0 / 256.0, size))), 0).a;
    }
    else {
      t = textureLod(u_grain, uv, 0.0).a;
    }
  }
  else {
    t = texture(u_grain, v_grain).a;
  }
  t = clamp(mix(t, 1.0 - t, u_grain_invert), 0.0, 1.0);
  /* brush_grain_taken's Brightness and Contrast: the brightness-contrast curve on the grain's lightness (see it
   * there; one curve for every line, whatever `u_grain_levels` says). */
  float b = 0.5 * clamp(u_grain_brightness, -1.0, 1.0); /* BRUSH_GRAIN_BRIGHTNESS_SHIFT */
  float c = clamp(u_grain_contrast, -1.0, 1.0);
  if (b == 0.0 && c == 0.0) {
    return t;
  }
  float light = c <= 0.0 ? (0.5 - t) * (1.0 + c) + 0.5 + b :
                           (0.5 - t + b) / max(1.0 - c, 1.0 / 64.0) + 0.5; /* BRUSH_GRAIN_SLANT_MOST */
  return clamp(1.0 - light, 0.0, 1.0);
}
/* What amount `a` comes to through the grain taking `t` away at depth `d` (brush_grain_amount). */
float grain_amount(float a, float t, float d, float flow)
{
  /* brush_grain_amount's modes, word for word (see it there for each one's source; the constants are its
   * BRUSH_GRAIN_EMPHASIZE 10, BRUSH_GRAIN_NORMAL_LIFT 0.5, BRUSH_GRAIN_BURN_LEAST 1e-4 and BRUSH_GRAIN_HEIGHT_GAIN
   * 10). */
  int mode = int(u_grain_mode + 0.5);
  bool emphasize = u_grain_emphasize > 0.5;
  a = max(a, 0.0);
  t = clamp(t, 0.0, 1.0);
  d = clamp(d, 0.0, 1.0);
  flow = clamp(flow, 1e-6, 1.0);
  float k = emphasize ? clamp(u_grain_mean + 10.0 * d * (t - u_grain_mean), 0.0, 1.0) : t * d;
  float s = 1.0 - k;
  float held = emphasize ? flow : 1.0;
  float r;
  if (mode == 0) {
    r = a * ((emphasize ? u_grain_mean : 0.5) + s);
  }
  else if (mode == 2) {
    r = a - held * k;
  }
  else if (mode == 3) {
    r = min(a, held * s);
  }
  else if (mode == 4) {
    r = emphasize ? 0.5 + 10.0 * d * (a - 0.5) - flow * k : a + d * (a - t);
  }
  else if (mode == 5) {
    r = a <= 0.5 ? 2.0 * a * s : 1.0 - 2.0 * (1.0 - a) * (1.0 - s);
  }
  else if (mode == 6) {
    r = a <= 0.0 ? 0.0 : s >= 1.0 ? 1.0 : min(1.0, a / (1.0 - s));
  }
  else if (mode == 7) {
    r = a >= 1.0 ? 1.0 : emphasize && !(s > 0.0) ? 0.0 : 1.0 - min(1.0, (1.0 - a) / max(s, 1e-4));
  }
  else if (mode == 8) {
    r = 2.0 * a - k;
  }
  else if (mode == 9) {
    r = min(10.0 * d * a - flow * (1.0 - t), flow);
  }
  else {
    r = a * s;
  }
  return clamp(r, 0.0, 1.0);
}
)";

/* With a grain: printed through it, as paper's tooth. A grain picture is an ink image (coverage as alpha), so its light
 * parts, where the paint shows, are where alpha is low. */
static const std::string BRUSH_FRAGMENT_SHADER = std::string(R"(#version 330 core
uniform ivec2 u_from_source;
uniform ivec2 u_from_base;
uniform ivec2 u_from_line;
uniform ivec2 u_from_ends;
uniform ivec2 u_origin;
in vec2 v_uv;
in vec4 v_color;
in vec2 v_grain;
in float v_grain_depth;
in float v_strength;
in float v_bleed;
in vec2 v_tip_r;
in float v_white;
uniform sampler2D u_image;
uniform sampler2D u_grain;
uniform float u_opacity;
uniform float u_own_colors;
/* A stamp's colour from the line's (`line`) and the tip's own (`own`), both premultiplied by the same alpha: the line's
 * (u_own_colors 0), the tip's own (1), the tip's times the line's (2, Multiply: its shading kept), or the tip's screened
 * with the line's (3, Screen: its black in the line's colour, its white white, or the grey `v_white` the stamp's colour
 * changes made of it). */
vec4 tip_colored(vec4 line, vec4 own)
{
  if (u_own_colors > 2.5) {
    return vec4(own.rgb * v_white + line.rgb - own.rgb * line.rgb / max(line.a, 1e-6), line.a);
  }
  if (u_own_colors > 1.5) {
    return vec4(own.rgb * line.rgb / max(line.a, 1e-6), line.a);
  }
  return mix(line, own, u_own_colors);
}
uniform float u_alpha_test;
uniform sampler2D u_line;
uniform float u_grain_on;
uniform float u_grain_contrast;
uniform float u_grain_invert;
uniform float u_grain_mode;
uniform float u_grain_brightness;
uniform float u_grain_levels;
uniform float u_grain_snap;
uniform vec4 u_grain_cell;
uniform float u_grain_emphasize;
uniform float u_grain_mean;
uniform float u_grain_line;
uniform float u_grain_marks;
uniform float u_grain_rank;
uniform float u_flow;
uniform float u_build;
/* What a line's flat end leaves of a stamp here (stamps_end_flat): nothing past it, its edge a pixel's fade. Out of the
 * stamp's cap, not its strength, or the stamps overlapping there would build the fade up. */
float end_keeps()
{
  if (v_grain_depth >= 0.0) {
    return 1.0;
  }
  vec2 a_pixel = max(fwidth(v_grain), vec2(1e-9));
  vec2 keeps = clamp(0.5 - v_grain / a_pixel, 0.0, 1.0);
  return keeps.x * keeps.y;
}
uniform float u_glaze;
uniform float u_glaze_exact;
uniform float u_multiply;
uniform float u_traced_tip;
uniform float u_tip_round;
uniform float u_tip_aa;
uniform float u_tip_emphasised;
uniform float u_tip_pixel;
uniform float u_tip_finer;
uniform float u_tip_smooth;
uniform float u_tip_halvings;
layout(location = 0, index = 0) out vec4 frag_color;
/* How much of what is there a glaze's stamp keeps (Blend::Glaze, dual-source blending). */
layout(location = 0, index = 1) out vec4 frag_weight;
)") + GRAIN_GLSL + R"(/* Whether a picture tip's tap at `at` is past the picture's edge, on the sides that end there (tip_sample). */
bool tap_past(vec2 at, bvec2 ends)
{
  return (ends.x && (at.x < 0.0 || at.x >= 1.0)) || (ends.y && (at.y < 0.0 || at.y >= 1.0));
}
/* Where a row of pixels `y` above a stamp's middle crosses an ellipse of half sizes `a` turned as it: its middle and
 * half its length there, under 0 where it misses (round_tip_rows). */
vec2 row_crossing(float y, vec2 a, vec2 right, vec2 up)
{
  vec2 i = 1.0 / (a * a);
  float k = dot(right * right, i), b = y * dot(right * up, i), c = y * y * dot(up * up, i) - 1.0;
  float under = b * b - k * c;
  return vec2(-b / k, under > 0.0 ? sqrt(under) / k : -1.0);
}
/* A squashed Round tip's coverage with Edge Inside, by the row of pixels (raster_traced.cc's round_tip_rows). */
float round_tip_rows(vec2 at, float edge, vec2 r, vec2 right, vec2 up)
{
  right /= max(length(right), 1e-9);
  up /= max(length(up), 1e-9);
  float x = dot(at, right), y = dot(at, up);
  vec2 outer = row_crossing(y, r, right, up);
  if (outer.y <= 0.0) {
    return 0.0;
  }
  bool left = x <= outer.x + 1e-3;
  float inside = outer.y - abs(x - outer.x);
  vec2 inner = min(r.x, r.y) > edge ? row_crossing(y, r - edge, right, up) : vec2(0.0, -1.0);
  if (inner.y > 0.0) {
    if (abs(x - inner.x) < inner.y) {
      return 1.0;
    }
    float between = left ? (inner.x - inner.y) - (outer.x - outer.y) : (outer.x + outer.y) - (inner.x + inner.y);
    return clamp(inside / (between + 1.0), 0.0, 1.0);
  }
  float row = length(r * up) - abs(y) + (y > 0.0 ? 0.5 : -0.5);
  return clamp(inside / (outer.y + (left ? 0.5 : 1.5)), 0.0, 1.0) * clamp(row / edge, 0.0, 1.0);
}
/* A Traced line's stamp: its tip as the Traced engine samples it (raster_traced.cc's stamp_cover), premultiplied. */
vec4 traced_tip()
{
  /* stamp_cover's coverage, word for word (raster_traced.cc's stamp_edge_distance, round_tip_cover, tip_level and
   * tip_sample have the rules and their sources). `v_uv` is the place on the stamp (0-1 across and down; a Round
   * tip's quad grown past it), `v_tip_r` its half sizes in the engine's pixels where given, else from how fast `v_uv`
   * runs across the screen (`u_tip_pixel` the screen's pixels to one of the engine's). */
  vec2 uv = v_uv * 2.0 - 1.0;
  float q = length(uv);
  vec2 du = vec2(dFdx(v_uv.x), dFdy(v_uv.x)), dv = vec2(dFdx(v_uv.y), dFdy(v_uv.y));
  if (u_tip_round > 0.5) {
    vec2 r = v_tip_r;
    if (!(r.x > 0.0 && r.y > 0.0)) {
      r = 0.5 / max(vec2(length(du), length(dv)) * u_tip_pixel, vec2(1e-9));
    }
    /* The distance from the edge (stamp_edge_distance), then the ramp over the Anti-aliasing, never wider than the
     * stamp's narrower diameter, or hard, a stamp under 2 pixels across with its slack of a 32nd of a pixel
     * (round_tip_cover). */
    float g = length(uv / r);
    float d = g > 1e-12 ? (q - 1.0) * q / g : -min(r.x, r.y);
    float cov;
    if (u_tip_round > 1.5 && !(u_tip_aa > 0.0) && min(r.x, r.y) < 2.0 && abs(r.x - r.y) >= 1e-3 * max(r.x, r.y)) {
      /* Hard and squashed thin: a rectangle (round_tip_inside). */
      vec2 at = r.x < r.y ? uv * r : (uv * r).yx;
      float wide = max(r.x, r.y), side = min(r.x, r.y) - 0.5;
      cov = at.x > 1e-3 - side && at.x <= 1e-3 + side && abs(at.y) < (wide < 4.0 ? 0.8 * wide : wide - 0.8) ? 1.0 : 0.0;
    }
    else if (u_tip_round > 1.5 && u_tip_aa > 0.0) {
      /* The fade wholly inside the stamp (round_tip_inside). */
      float narrow = min(r.x, r.y), wide = max(r.x, r.y);
      if (wide - narrow < 1e-3 * wide) {
        cov = clamp(-d / max(min(u_tip_aa, narrow), 1e-6), 0.0, 1.0);
      }
      else if (narrow < 2.0 + 0.5 * u_tip_aa) {
        /* How far the stamp's own axes go for a pixel to the right. */
        vec2 right = vec2(du.x, dv.x) * r;
        right /= max(length(right), 1e-9);
        vec2 at = r.x < r.y ? uv * r : (uv * r).yx, go = r.x < r.y ? right : right.yx;
        float ends = wide < 4.0 ? 0.8 * wide : wide - 0.8;
        float ramp = wide < 4.0 ? max(ends - 0.75, 0.05) : min(min(narrow, u_tip_aa), wide - 3.0) + 1.5;
        vec2 reach = vec2(narrow - 0.5, ends), inside = vec2(-0.5, 0.5);
        for (int i = 0; i < 2; i++) {
          if (abs(go[i]) < 1e-3) {
            inside.y = abs(at[i]) > reach[i] + 1e-3 ? inside.x : inside.y;
          }
          else {
            float a = (-reach[i] - at[i]) / go[i], b = (reach[i] - at[i]) / go[i];
            inside = vec2(max(inside.x, min(a, b)), min(inside.y, max(a, b)));
          }
        }
        cov = max(inside.y - inside.x, 0.0) * clamp((ends - abs(at.y - 0.5 * go.y)) / ramp, 0.0, 1.0);
      }
      else {
        cov = round_tip_rows(uv * r, u_tip_aa, r, vec2(du.x, dv.x) * r, vec2(du.y, dv.y) * r);
      }
    }
    else if (u_tip_aa > 0.0) {
      float w = min(u_tip_aa, 2.0 * min(r.x, r.y));
      cov = clamp(0.5 - d / max(w, 1e-6), 0.0, 1.0);
    }
    else {
      cov = d < (min(r.x, r.y) < 1.0 ? 1.0 / 32.0 : 0.0) ? 1.0 : 0.0;
    }
    if (u_tip_emphasised > 0.0) {
      /* An emphasised paper's own falloff, past full in its middle (brush_emphasised_tip). */
      float f = min(q, 1.0);
      return vec4(cov * u_tip_emphasised * (f < 0.5 ? 1.0 - 2.0 * f * f : 2.0 * (1.0 - f) * (1.0 - f)));
    }
    /* The falloff from the picture along its middle row, kept off its own soft edge (its outer three texels). */
    float fall = textureLod(u_image, vec2(0.5 + 0.5 * min(q, 1.0 - 6.0 / float(textureSize(u_image, 0).x)), 0.5), 0.0).a;
    return vec4(cov * fall);
  }
  /* A picture tip (tip_level, tip_copies_most and tip_sample): zoomed in, shown larger than its own pixels
   * (`u_tip_smooth`), read smoothly between texels and copies. Otherwise with Anti-aliasing 0 the texel of the picture
   * itself the pixel's middle falls in; else the picture itself under 2 px of Anti-aliasing, and from there its copy by
   * the texels a pixel spans along the stamp's longer axis (`v_tip_r` its half sizes in the engine's pixels; a
   * Stretched slice's share of the picture from how fast `v_uv` runs) and brush_edge_tip_read, halved no more than
   * `u_tip_halvings` times; and the mean of four taps, the pixel's middle and half the engine's pixel left, up and
   * both of it along the canvas's axes, each the texel it falls in or nothing past the picture's edge. */
  vec2 size0 = vec2(textureSize(u_image, 0));
  /* Its last copy, a texel (GenerateMipmap makes them all, as tip_of does). */
  int last = int(floor(log2(max(size0.x, size0.y)) + 1e-3));
  /* (The quad reaches past the picture for the taps.) */
  bvec2 out_of = bvec2(v_uv.x < 0.0 || v_uv.x > 1.0, v_uv.y < 0.0 || v_uv.y > 1.0);
  /* (Not along a Stretched slice, `v_tip_r` under 0 that way, which reads its ends on past them.) */
  bool past = (out_of.x && !(v_tip_r.x < 0.0)) || (out_of.y && !(v_tip_r.y < 0.0));
  if (u_tip_smooth > 0.5) {
    mat2 j = mat2(dFdx(v_uv) * size0, dFdy(v_uv) * size0);
    float sq = dot(j[0], j[0]) + dot(j[1], j[1]), det = abs(determinant(j));
    float sigma = sqrt(max(0.5 * (sq + sqrt(max(sq * sq - 4.0 * det * det, 0.0))), 0.0));
    float level = max(log2(max(sigma * u_tip_pixel, 1e-6)), 0.0);
    return past ? vec4(0.0) : textureLod(u_image, v_uv, clamp(level, 0.0, float(last)));
  }
  if (!(u_tip_aa > 0.0)) {
    ivec2 sz = textureSize(u_image, 0);
    vec2 at = v_uv;
    if (v_tip_r.y < 0.0) {
      /* Laid by rows (stamp_by_rows): read as far right of its middle as the row's left end is past a whole pixel. */
      vec2 go = vec2(du.x, dv.x);
      float from = -1e9;
      for (int i = 0; i < 2; i++) {
        if (abs(go[i]) > 1e-7) {
          from = max(from, min(-at[i] / go[i], (1.0 - at[i]) / go[i]));
        }
      }
      at += go * fract(0.5 + from + 1e-4);
      past = any(lessThan(at, vec2(0.0))) || any(greaterThan(at, vec2(1.0)));
    }
    return past ? vec4(0.0) : texelFetch(u_image, clamp(ivec2(floor(at * vec2(sz))), ivec2(0), sz - 1), 0);
  }
  vec2 r = abs(v_tip_r);
  if (!(r.x > 0.0 && r.y > 0.0)) {
    r = 0.5 / max(vec2(length(du), length(dv)) * u_tip_pixel, vec2(1e-9));
  }
  /* The share of the picture across the stamp: 1 but on a Stretched slice. */
  vec2 span = vec2(length(du), length(dv)) * u_tip_pixel * 2.0 * r;
  span.x = abs(span.x - 1.0) < 1e-3 ? 1.0 : span.x;
  span.y = abs(span.y - 1.0) < 1e-3 ? 1.0 : span.y;
  /* The sides the picture ends on: not those a Stretched slice goes on past into the next (`v_tip_r` under 0 that way,
   * its share of the picture a whole copy or not). */
  bvec2 ends = bvec2(span.x == 1.0 && !(v_tip_r.x < 0.0), span.y == 1.0 && !(v_tip_r.y < 0.0));
  float rho = min(size0.x * span.x / max(2.0 * r.x, 1e-6), size0.y * span.y / max(2.0 * r.y, 1e-6));
  int most = clamp(int(u_tip_halvings + 0.5), 0, last);
  int n = u_tip_aa < 2.0 ? 0 : clamp(int(floor(log2(max(rho, 1e-6)) + u_tip_aa - 2.5)), 0, most);
  ivec2 sz = textureSize(u_image, n);
  /* The copy's texels across and down the whole picture, each 2 or 4 of the picture's own, the copy in its middle: what
   * an uneven side leaves over reads as nothing, but where a Stretched slice goes on. */
  vec2 across = mix(vec2(sz), size0 / float(1 << n), vec2(ends));
  vec2 left = -0.5 * u_tip_pixel * vec2(du.x, dv.x), up = 0.5 * u_tip_pixel * vec2(du.y, dv.y);
  vec4 sum = vec4(0.0);
  for (int k = 0; k < 4; k++) {
    vec2 at = v_uv + ((k & 1) == 0 ? vec2(0.0) : left) + (k < 2 ? vec2(0.0) : up);
    /* On a Stretched slice the two upper taps say for the two under them, read there too where those are past. */
    if (k < 2 && !all(ends) && (tap_past(at, ends) || tap_past(at + up, ends))) {
      at += up;
    }
    if (tap_past(at, ends)) {
      continue;
    }
    ivec2 texel = ivec2(floor((at - 0.5) * across + 0.5 * vec2(sz)));
    if ((ends.x && (texel.x < 0 || texel.x >= sz.x)) || (ends.y && (texel.y < 0 || texel.y >= sz.y))) {
      continue;
    }
    sum += texelFetch(u_image, clamp(texel, ivec2(0), sz - 1), n);
  }
  return sum * 0.25;
}
/* A glaze's stamp laid on its own over the line so far, `base` (premultiplied): its coverage up toward its cap only
 * where the line is fainter, its colour `col` over the line's by its share of the coverage there, as the painter lays
 * it (raster_traced.cc's paint_stamp), also where it adds none. The same colour as the line's leaves it as it is. */
vec4 laid_alone(vec4 base, vec3 col, float s, float cap)
{
  if (s <= 0.0) {
    return base;
  }
  float a = cap > base.a ? base.a + s * (cap - base.a) : base.a;
  vec3 was = base.a > 0.0 ? base.rgb / base.a : col;
  if (all(lessThan(abs(was - col), vec3(1.0 / 512.0)))) {
    return cap > base.a ? vec4(base.rgb + (a - base.a) * col, a) : base;
  }
  return vec4(mix(was, col, clamp(s * cap / max(a, 1e-6), 0.0, 1.0)) * a, a);
}
#ifdef ORDERED
/* Program::BrushOrdered: the line's image read and written here in the stamps' order, each fragment's turn kept by
 * the interlock (tests first, so a stencil clips it as before). */
layout(pixel_interlock_ordered) in;
layout(early_fragment_tests) in;
layout(binding = 0, rgba16f) coherent uniform image2D u_line_image;
/* The blender's rounding, to match the stamps blended by Blend::Glaze to the last bit: a half float is kept by
 * cutting toward zero (as the blender takes the shader's colour and weight, and as imageStore writes), and its sum is
 * rounded to the nearest (ties to even). Found by trying the ways on an RTX 3060 Ti against the stamps laid by the
 * blender: these left 60 of a Watery ink line's pixels a 255th off, half up, half down. */
float half_toward_zero(float x)
{
  if (abs(x) < 6.103515625e-05) {
    return trunc(x * 16777216.0) / 16777216.0;
  }
  return uintBitsToFloat(floatBitsToUint(x) & 0xFFFFE000u);
}
float half_nearest(float x)
{
  if (abs(x) < 6.103515625e-05) {
    return roundEven(x * 16777216.0) / 16777216.0;
  }
  uint b = floatBitsToUint(x);
  b += 0x0FFFu + ((b >> 13) & 1u);
  return uintBitsToFloat(b & 0xFFFFE000u);
}
vec4 half_nearest(vec4 v)
{
  return vec4(half_nearest(v.x), half_nearest(v.y), half_nearest(v.z), half_nearest(v.w));
}
vec4 half_toward_zero(vec4 v)
{
  return vec4(half_toward_zero(v.x), half_toward_zero(v.y), half_toward_zero(v.z), half_toward_zero(v.w));
}
void main()
{
  frag_color = vec4(0.0);
  frag_weight = vec4(0.0);
  /* A stamp laid alone (glaze_stamps_alone) has its strength's sign bit set. */
  bool alone = (floatBitsToUint(v_strength) & 0x80000000u) != 0u;
  float strength = abs(v_strength);
  /* As main's glaze below, word for word: keep the two in step. */
  bool grained = u_grain_on > 0.5;
  float taken = grained ? grain_taken() : 0.0;
  float depth = clamp(v_grain_depth, 0.0, 1.0);
  vec4 color = v_color * end_keeps();
  float cap = color.a;
  vec4 t = u_traced_tip > 0.5 ? traced_tip() : texture(u_image, v_uv);
  float s = min(t.a * u_flow * strength, max(u_tip_emphasised, 1.0));
  if (u_build > 1.0) {
    s = 1.0 - pow(1.0 - s, u_build);
  }
  float through = grained && s > 0.0 ? grain_amount(s, taken, depth, u_flow * strength) / s : 1.0;
  s *= through * bleed_keeps(t.a * through);
  vec4 own = vec4(t.a > 0.0 ? t.rgb / t.a : vec3(0.0), 1.0) * cap;
  vec4 colored = tip_colored(color, own);
  ivec2 at = ivec2(gl_FragCoord.xy) + u_from_line;
  beginInvocationInterlockARB();
  vec4 base = imageLoad(u_line_image, at);
  vec4 now = base;
  if (alone) {
    now = laid_alone(base, colored.rgb / max(cap, 1e-6), s, cap);
  }
  else {
    /* Blend::Glaze's: the stamp's colour plus what is there times one less its weight. */
    float w = s * u_opacity;
    vec4 src = colored * s * u_opacity;
    /* As the blender works it (its rounding above): fma(base, 1 - w, src). */
    now = half_nearest(fma(base, vec4(half_nearest(1.0 - half_toward_zero(w))), half_toward_zero(src)));
  }
  imageStore(u_line_image, at, now);
  endInvocationInterlockARB();
}
#else
void main()
{
  frag_weight = vec4(0.0);
  bool grained = u_grain_on > 0.5;
  float taken = grained ? grain_taken() : 0.0;
  float depth = clamp(v_grain_depth, 0.0, 1.0);
  /* The line's opacity there: its colour's alpha, faded by its ends and its points. */
  vec4 color = v_color * end_keeps();
  float cap = color.a;
  if (u_grain_marks > 0.5) {
    /* What prints the grain here, for GrainThrough (any sample with an opacity, however faint, is marked). */
    frag_color = vec4(u_grain_rank, depth, max(cap, 1e-6), v_bleed);
    return;
  }
  if (u_grain_line > 0.5) {
    /* A grain printed once in its mode: the line drawn so far through it, its amount there out of its opacity (a
     * Traced line's with its opacity in, as its engine lays it: the modes other than Multiply aren't in proportion). */
    vec4 line = texelFetch(u_line, ivec2(gl_FragCoord.xy) + u_from_line, 0);
    float a = clamp(u_grain_levels > 0.5 ? line.a : line.a / max(cap, 1e-4), 0.0, 1.0);
    float f = a > 0.0 ? grain_amount(a, taken, depth, u_grain_levels > 0.5 ? cap : 1.0) / a : 0.0;
    frag_color = line * f * bleed_keeps(f);
    return;
  }
  if (u_multiply > 0.5) {
    /* A grain printed once (Multiply): Bleed leaves out its lighter tooth too. */
    float through = grain_amount(1.0, taken, depth, 1.0);
    frag_color = vec4(through * bleed_keeps(through));
    return;
  }
  vec4 t = u_traced_tip > 0.5 ? traced_tip() : texture(u_image, v_uv);
  if (u_glaze > 0.5) {
    /* A glaze: each stamp takes the line part of the way to its colour at the line's opacity there (`cap`), as far as
     * the stamp's strength goes, so overlaps build up to that opacity and never past it, and a stronger stamp laid
     * over a fainter one (at a tapered start) brings it up to its own. */
    float s = min(t.a * u_flow * v_strength, max(u_tip_emphasised, 1.0));
    if (u_build > 1.0) {
      s = 1.0 - pow(1.0 - s, u_build);
    }
    float through = grained && s > 0.0 ? grain_amount(s, taken, depth, u_flow * v_strength) / s : 1.0;
    s *= through * bleed_keeps(t.a * through);
    vec4 own = vec4(t.a > 0.0 ? t.rgb / t.a : vec3(0.0), 1.0) * cap;
    if (u_glaze_exact > 0.5) {
      /* Laid on its own over the line so far (laid_alone). */
      vec4 base = texelFetch(u_line, ivec2(gl_FragCoord.xy) + u_from_line, 0);
      vec4 now = laid_alone(base, tip_colored(color, own).rgb / max(cap, 1e-6), s, cap);
      if (now == base) {
        discard;
      }
      frag_color = now;
      frag_weight = vec4(0.0);
      return;
    }
    frag_color = tip_colored(color, own) * s * u_opacity;
    frag_weight = vec4(s * u_opacity);
    return;
  }
  vec4 c = tip_colored(color * t.a, t * color.a);
  c *= u_flow * v_strength;
  if (u_build > 1.0 && c.a > 0.0) {
    c *= (1.0 - pow(1.0 - min(c.a, 1.0), u_build)) / c.a;
  }
  /* The stamp's amount there (its coverage, flow and strength, built up), through the grain. */
  float amount = cap > 0.0 ? c.a / cap : 0.0;
  float through = grained && amount > 0.0 ? grain_amount(amount, taken, depth, u_flow * v_strength) / amount : 1.0;
  c *= through * bleed_keeps(t.a * through);
  /* (Under 0: by how much the stamp covers there, whatever its own opacity.) */
  if (u_alpha_test < 0.0 ? amount * end_keeps() < -u_alpha_test : c.a < u_alpha_test) {
    discard;
  }
  frag_color = c * u_opacity;
}
#endif
)";

/* The blend modes' colour rules, brush_dynamics.hh's brush_blend_channel and brush_blend_color word for word (see them
 * there for each one's source), shared by a line's blend (LINE_BLEND) and a layer's (LAYER_BLEND): a layer's Glow
 * Dodge and Add (Glow) are mixed as any other mode's (a line's fade its colour first, and Dark Burn and Light Burn, lines'
 * only, are worked out there). */
#define OANIM_BLEND_GLSL R"(float lum(vec3 c)
{
  return dot(c, vec3(0.30, 0.59, 0.11));
}
vec3 clip_color(vec3 c)
{
  float l = lum(c), n = min(min(c.r, c.g), c.b), x = max(max(c.r, c.g), c.b);
  if (n < 0.0) {
    c = l + (c - l) * l / max(l - n, 1e-6);
  }
  if (x > 1.0) {
    c = l + (c - l) * (1.0 - l) / max(x - l, 1e-6);
  }
  return c;
}
vec3 set_lum(vec3 c, float l)
{
  return clip_color(c + (l - lum(c)));
}
float sat_of(vec3 c)
{
  return max(max(c.r, c.g), c.b) - min(min(c.r, c.g), c.b);
}
vec3 set_sat(vec3 c, float s)
{
  float mx = max(max(c.r, c.g), c.b), mn = min(min(c.r, c.g), c.b);
  return mx > mn ? (c - mn) * s / (mx - mn) : vec3(0.0);
}
float burn(float b, float s)
{
  return b >= 1.0 ? 1.0 : s <= 0.0 ? 0.0 : 1.0 - min(1.0, (1.0 - b) / s);
}
float dodge(float b, float s)
{
  return b <= 0.0 ? 0.0 : s >= 1.0 ? 1.0 : min(1.0, b / (1.0 - s));
}
float channel(int m, float b, float s)
{
  if (m == 1) return min(b, s);
  if (m == 2) return b * s;
  if (m == 3) return burn(b, s);
  if (m == 4) return max(0.0, b + s - 1.0);
  if (m == 5) return max(0.0, b - s);
  if (m == 7) return max(b, s);
  if (m == 8) return 1.0 - (1.0 - b) * (1.0 - s);
  if (m == 9) return dodge(b, s);
  if (m == 10) return s <= 0.0 ? 0.0 : b >= 1.0 ? 1.0 : min(1.0, s / (1.0 - b));
  if (m == 12) return min(1.0, b + s);
  if (m == 11) return min(1.0, b + s);
  if (m == 14) return b < 0.5 ? 2.0 * b * s : 1.0 - 2.0 * (1.0 - b) * (1.0 - s);
  if (m == 15) {
    if (s <= 0.5) {
      return b - (1.0 - 2.0 * s) * b * (1.0 - b);
    }
    float d = b <= 0.25 ? ((16.0 * b - 12.0) * b + 4.0) * b : sqrt(b);
    return b + (2.0 * s - 1.0) * (d - b);
  }
  if (m == 16) return s < 0.5 ? 2.0 * b * s : 1.0 - 2.0 * (1.0 - b) * (1.0 - s);
  if (m == 17) return s < 0.5 ? burn(b, 2.0 * s) : dodge(b, 2.0 * (s - 0.5));
  if (m == 18) return clamp(b + 2.0 * s - 1.0, 0.0, 1.0);
  if (m == 19) return s < 0.5 ? min(b, 2.0 * s) : max(b, 2.0 * s - 1.0);
  if (m == 20) return b + s >= 1.0 - 1e-5 ? 1.0 : 0.0;
  if (m == 21) return abs(b - s);
  if (m == 22) return b + s - 2.0 * b * s;
  if (m == 27) return s <= 0.0 ? 1.0 : min(1.0, b / s);
  return s;
}
vec3 blend_color(int m, vec3 b, vec3 s)
{
  /* Darker Color and Lighter Color: the darker or lighter whole colour by Lum, the base where they tie
   * (brush_blend_color's). */
  if (m == 6) {
    return lum(s) < lum(b) ? s : b;
  }
  if (m == 13) {
    return lum(s) > lum(b) ? s : b;
  }
  if (m == 23) return set_lum(set_sat(s, sat_of(b)), lum(b));
  if (m == 24) return set_lum(set_sat(b, sat_of(s)), lum(b));
  if (m == 25) return set_lum(s, lum(b));
  if (m == 26) return set_lum(b, lum(s));
  return vec3(channel(m, b.r, s.r), channel(m, b.g, s.g), channel(m, b.b, s.b));
}
)"

/* A line laid on what is under it by its blend mode (brush_dynamics.hh's brush_put_down, the same rules). */
static const char *LINE_BLEND_FRAGMENT_SHADER = R"(#version 330 core
uniform ivec2 u_from_source;
uniform ivec2 u_from_base;
uniform ivec2 u_from_line;
uniform ivec2 u_from_ends;
uniform ivec2 u_origin;
in vec2 v_uv;
uniform sampler2D u_source;
uniform sampler2D u_base;
uniform float u_opacity;
uniform float u_line_blend;
uniform float u_line_cap;
out vec4 frag_color;
float q8(float v)
{
  return floor(clamp(v, 0.0, 1.0) * 255.0 + 0.5) / 255.0;
}
)" OANIM_BLEND_GLSL R"(/* brush_blend_keeps_alpha's modes. */
bool keeps_alpha(int m)
{
  return m == 3 || (m >= 6 && m <= 15) || (m >= 17 && m <= 20) || (m >= 23 && m <= 25) || m == 27 || m == 31 ||
         m == 32;
}
void main()
{
  /* Each pixel's own (never between pixels: laid back over every line, any blur would add up). */
  ivec2 at = ivec2(gl_FragCoord.xy);
  vec4 base = texelFetch(u_base, at + u_from_base, 0);
  vec4 line = texelFetch(u_source, at + u_from_source, 0) * u_opacity;
  /* LINE_BLEND_CHANGE (64): only what the line adds, nothing where it lays nothing. */
  int m = int(u_line_blend + 0.5);
  bool change = m >= 64;
  m = change ? m - 64 : m;
  if (line.a <= 0.0) {
    frag_color = change ? vec4(0.0) : base;
    return;
  }
  /* brush_put_down's rules, word for word (see it there for each mode's source): `base` what is under the line
   * (premultiplied), `line` the line (premultiplied, its coverage times its opacity `u_line_cap`), both as 8-bit
   * values, the result too. (`u_line_blend` must stay read: the C++ binds `u_base` only where it is.) */
  float as = q8(line.a);
  float opacity = q8(u_line_cap);
  float cover = q8(u_line_cap > 0.0 ? line.a / u_line_cap : 0.0);
  vec3 cs = vec3(q8(line.r / line.a), q8(line.g / line.a), q8(line.b / line.a));
  float ab = clamp(base.a, 0.0, 1.0);
  float ab8 = q8(ab);
  vec3 cb = ab > 0.0 ? vec3(q8(base.r / ab), q8(base.g / ab), q8(base.b / ab)) : vec3(0.0);
  vec4 px = base;
  if (as <= 0.0) {
    frag_color = change ? vec4(0.0) : base;
    return;
  }
  /* The pixel as it shows over white paper, what the source-over modes blend with (Brightness, 26, its own colour). */
  vec3 under = m == 26 && ab > 0.0 ? cb : clamp(1.0 - ab8 * (1.0 - cb), 0.0, 1.0);
  if (change) {
    /* The source-over modes' outcome is base * (1 - as) plus this, laid over base: over a picture showing base, it
     * makes the outcome. The others take from base or change it in place, which no picture laid over can (left to the
     * caller). */
    if (m >= 28 || keeps_alpha(m)) {
      frag_color = vec4(0.0);
      return;
    }
    frag_color = vec4(as * clamp(blend_color(m, under, cs), 0.0, 1.0), as);
    return;
  }
  if (m == 28) {
    px = base * (1.0 - as);
  }
  else if (m == 29) {
    px = vec4(base.rgb + (1.0 - ab) * as * cs, ab + (1.0 - ab) * as);
  }
  else if (m == 30) {
    if (cover <= 0.0) {
      frag_color = base;
      return;
    }
    float a = q8(ab + (opacity - ab) * cover);
    px = vec4((cb + (cs - cb) * cover) * a, a);
  }
  else if (m == 33) {
    if (as < ab8) {
      frag_color = base;
      return;
    }
    px = vec4(cs * as, as);
  }
  else if (m == 34) {
    float most = 1.0 - as;
    if (ab <= most) {
      frag_color = base;
      return;
    }
    px = base * (ab > 0.0 ? most / ab : 0.0);
  }
  else if (keeps_alpha(m)) {
    if (ab <= 0.0) {
      frag_color = base;
      return;
    }
    /* Glow Dodge and Add (Glow) blend their colour faded by its alpha, laid whole; Dark Burn and Light Burn move every
     * channel alike (0.25 is BRUSH_BURN_STEP). */
    float w = (m == 10 || m == 12 || m >= 31) ? 1.0 : as;
    vec3 mixed = m >= 31 ? cb + (m == 31 ? -0.25 : 0.25) * as * as :
                 (m == 10 || m == 12) ? blend_color(m == 10 ? 9 : m, cb, cs * as) : blend_color(m, cb, cs);
    mixed = clamp(mixed, 0.0, 1.0);
    px = vec4((cb + (mixed - cb) * w) * ab, ab);
  }
  else {
    vec3 mixed = clamp(blend_color(m, under, cs), 0.0, 1.0);
    px = vec4(as * mixed + (1.0 - as) * base.rgb, as + ab * (1.0 - as));
  }
  float a = q8(px.a);
  frag_color = vec4(min(vec3(q8(px.r), q8(px.g), q8(px.b)), vec3(a)), a);
}
)";

/* A layer laid on what is under it by its blend mode (Layer::blend_mode, Normal to Divide), by the W3C compositing
 * rules: where both have colour, the mode's mix of the two; where only one does,
 * its own. `u_source` is the layer's own image, `u_base` what is under it. Only the layer's share is given, blended over
 * the target as any paint: what is under keeps the rest sample by sample. (Written whole instead, the pixel's averaged
 * colour went to the samples the layer's masks leave, beside those they keep, and the edge of a shape the layer is cut
 * by came out thicker.) */
static const char *LAYER_BLEND_FRAGMENT_SHADER = R"(#version 330 core
uniform ivec2 u_from_source;
uniform ivec2 u_from_base;
uniform ivec2 u_from_line;
uniform ivec2 u_from_ends;
uniform ivec2 u_origin;
in vec2 v_uv;
uniform sampler2D u_source;
uniform sampler2D u_base;
uniform float u_opacity;
uniform float u_line_blend;
uniform vec4 u_page;
out vec4 frag_color;
)" OANIM_BLEND_GLSL R"(
void main()
{
  /* Each pixel's own: both images are the target's size. */
  ivec2 at = ivec2(gl_FragCoord.xy);
  vec4 base = texelFetch(u_base, at + u_from_base, 0);
  /* (The page the image is shown over, where it has one: under what is there, as a final render has it.) */
  base += u_page * (1.0 - base.a);
  vec4 layer = texelFetch(u_source, at + u_from_source, 0) * u_opacity;
  if (layer.a <= 0.0) {
    discard;
  }
  int m = int(u_line_blend + 0.5);
  vec3 cs = clamp(layer.rgb / layer.a, 0.0, 1.0);
  vec3 cb = base.a > 0.0 ? clamp(base.rgb / base.a, 0.0, 1.0) : vec3(0.0);
  vec3 mixed = clamp(blend_color(m, cb, cs), 0.0, 1.0);
  frag_color = vec4(layer.a * ((1.0 - base.a) * cs + base.a * mixed), layer.a);
}
)";

/* A Media layer's picture (premultiplied): greyscale and the light table's tint work on its
 * colours, the dark parts taking the tint and the light ones staying white, as blue-line pencil. */
static const char *MEDIA_FRAGMENT_SHADER = R"(#version 330 core
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_image;
uniform float u_opacity;
uniform float u_grey;
uniform vec4 u_tint;
uniform float u_pixel_exact;
uniform vec2 u_shrink;
out vec4 frag_color;
void main()
{
  ivec2 size = textureSize(u_image, 0);
  if (u_shrink.x > 0.0) {
    /* Shrunk: every texel under the pixel by how much of it is (premultiplied; outside the picture, nothing). */
    vec2 c = v_uv * vec2(size);
    vec2 lo = c - 0.5 * u_shrink, hi = c + 0.5 * u_shrink;
    ivec2 a = ivec2(floor(lo)), b = ivec2(ceil(hi)) - 1;
    vec4 sum = vec4(0.0);
    for (int y = max(a.y, 0); y <= min(b.y, size.y - 1); y++) {
      float wy = min(hi.y, float(y + 1)) - max(lo.y, float(y));
      for (int x = max(a.x, 0); x <= min(b.x, size.x - 1); x++) {
        float wx = min(hi.x, float(x + 1)) - max(lo.x, float(x));
        sum += texelFetch(u_image, ivec2(x, y), 0) * (wx * wy);
      }
    }
    frag_color = sum / (u_shrink.x * u_shrink.y) * u_opacity;
    return;
  }
  /* Laid pixel for pixel (a painted line's picture): the texel under this pixel, whole. Read between texels, wherever
   * a multisampled target has the fragment shaded, it came out smoothed. */
  vec4 t = u_pixel_exact > 0.5 ? texelFetch(u_image, clamp(ivec2(floor(v_uv * vec2(size))), ivec2(0), size - 1), 0) :
                                 texture(u_image, v_uv);
  vec3 c = t.a > 0.0 ? t.rgb / t.a : vec3(0.0);
  float l = dot(c, vec3(0.299, 0.587, 0.114));
  c = mix(c, vec3(l), u_grey);
  c = mix(c, mix(u_tint.rgb, vec3(1.0), l), u_tint.a);
  frag_color = vec4(c * t.a, t.a) * u_opacity;
}
)";

/* How far along a gradient's path a place is: data/gradient.cc's gradient_along by the same steps, in single floats
 * (places taken from the path's middle and divided by its length, so they stay near 1; each weight and moment written
 * without taking near-equal numbers from each other). Its pieces in `u_pieces` (gpu_device.hh's PaintField). */
#define OANIM_GRADIENT_ALONG_GLSL \
  "uniform sampler2D u_pieces;\n" \
  "float gradient_along(vec2 at)\n" \
  "{\n" \
  "  int n = int(u_paint[0].w + 0.5);\n" \
  "  float soft = u_paint[0].z;\n" \
  "  float num = 0.0, den = 0.0;\n" \
  "  for (int j = 0; j < n; j++) {\n" \
  "    ivec2 t = ivec2(j % 4096, 2 * (j / 4096));\n" \
  "    vec4 a = texelFetch(u_pieces, t, 0);\n" \
  "    vec4 b = texelFetch(u_pieces, t + ivec2(0, 1), 0);\n" \
  "    vec2 d = at - a.xy;\n" \
  "    float u = dot(d, a.zw);\n" \
  "    float across = d.x * a.w - d.y * a.z;\n" \
  "    float v2 = across * across + soft;\n" \
  "    float c0 = -u, a0 = abs(c0);\n" \
  "    float d0 = sqrt(c0 * c0 + v2);\n" \
  "    float w, m;\n" \
  "    if (b.x < 0.0) {\n" \
  "      w = c0 >= 0.0 ? 1.0 / (d0 * (d0 + c0)) : (1.0 + a0 / d0) / v2;\n" \
  "      m = 1.0 / d0;\n" \
  "    }\n" \
  "    else {\n" \
  "      float len = b.x, c1 = len - u, a1 = abs(c1);\n" \
  "      float d1 = sqrt(c1 * c1 + v2);\n" \
  "      w = (c0 >= 0.0 || c1 <= 0.0) ? len * (a0 + a1) / (d0 * d1 * (a1 * d0 + a0 * d1)) : (a0 / d0 + c1 / d1) / v2;\n" \
  "      m = len * (c0 + c1) / (d0 * d1 * (d0 + d1));\n" \
  "    }\n" \
  "    num += (b.y + b.z * u) * w + b.z * m;\n" \
  "    den += w;\n" \
  "  }\n" \
  "  return den > 0.0 ? num / den : 0.0;\n" \
  "}\n"

/* A GradientLattice's field: along at each node of the lattice (gpu_device.hh's PaintField). */
static const char *GRADIENT_FIELD_COMPUTE_SHADER = "#version 430\n"
                                                   "layout(local_size_x = 8, local_size_y = 8) in;\n"
                                                   "layout(r32f, binding = 0) writeonly uniform image2D u_out;\n"
                                                   "uniform vec4 u_paint[4];\n"
                                                   "uniform ivec2 u_size;\n" OANIM_GRADIENT_ALONG_GLSL
                                                   "void main()\n"
                                                   "{\n"
                                                   "  ivec2 p = ivec2(gl_GlobalInvocationID.xy);\n"
                                                   "  if (p.x >= u_size.x || p.y >= u_size.y) {\n"
                                                   "    return;\n"
                                                   "  }\n"
                                                   "  vec2 at = u_paint[1].xy + vec2(p) * u_paint[1].z;\n"
                                                   "  imageStore(u_out, p, vec4(gradient_along(at), 0.0, 0.0, 0.0));\n"
                                                   "}\n";

/* What every paint (Program::Paint) starts from: what it is given, the gradients' ramp and dither. A paint is the
 * function `paint` after this. */
static const char *PAINT_HEAD_GLSL = R"(#version 330 core
uniform ivec2 u_from_source;
uniform ivec2 u_from_base;
uniform ivec2 u_from_line;
uniform ivec2 u_from_ends;
uniform ivec2 u_origin;
in vec2 v_uv;
uniform float u_opacity;
uniform vec4 u_paint[4];
uniform sampler2D u_ramp;
uniform sampler2D u_field;
out vec4 frag_color;
/* What a paint is given: its place (its own space), how that changes a pixel across and a pixel up (its footprint),
 * and the pixel of the target. */
struct PaintIn {
  vec2 at;
  vec2 dx;
  vec2 dy;
  ivec2 pixel;
};
/* data/gradient.cc's gradient_dither: triangular noise in -1..1 from a pixel's place. */
float paint_dither(ivec2 q)
{
  uint h = uint(q.x) * 0x8da6b343u ^ uint(q.y) * 0xd8163841u;
  h ^= h >> 13;
  h *= 0x5bd1e995u;
  h ^= h >> 15;
  return float(h & 0xffffu) / 65535.0 - float(h >> 16) / 65535.0;
}
/* A gradient's colour that far along (gradient_color_along: its ends, then its ramp read whole and mixed between),
 * dithered to bytes as gradient_image does. */
vec4 gradient_out(float a, ivec2 pixel)
{
  float L = u_paint[0].y;
  int ends = int(u_paint[0].x + 0.5);
  if (ends == 1) {
    a = mod(a, L);
  }
  else if (ends == 2) {
    float m = mod(a, 2.0 * L);
    a = m <= L ? m : 2.0 * L - m;
  }
  float x = isnan(a) ? 0.0 : clamp(a / L, 0.0, 1.0) * 2048.0;
  int i = min(int(x), 2047);
  float t = x - float(i);
  vec4 c0 = texelFetch(u_ramp, ivec2(i, 0), 0), c1 = texelFetch(u_ramp, ivec2(i + 1, 0), 0);
  vec4 c = c0 + (c1 - c0) * t;
  float n = paint_dither(pixel);
  float alpha = clamp(floor(c.a * 255.0 + n + 0.5), 0.0, 255.0);
  vec3 rgb = clamp(floor(c.rgb * 255.0 + n + 0.5), vec3(0.0), vec3(alpha));
  return vec4(rgb, alpha) / 255.0;
}
vec4 paint(PaintIn p);
void main()
{
  PaintIn p;
  p.at = v_uv;
  p.dx = dFdx(v_uv);
  p.dy = dFdy(v_uv);
  p.pixel = ivec2(gl_FragCoord.xy) + u_origin;
  frag_color = paint(p) * u_opacity;
}
)";

/* Each paint, by PaintKind. */
static const char *PAINT_GLSL[PAINT_KINDS] = {
    /* GradientLattice: along read between the lattice's nodes (gradient_lattice_read). */
    R"(
vec4 paint(PaintIn p)
{
  vec2 g = (p.at - u_paint[1].xy) / u_paint[1].z;
  ivec2 size = ivec2(u_paint[2].xy + 0.5);
  ivec2 i = clamp(ivec2(floor(g)), ivec2(0), size - 2);
  vec2 t = clamp(g - vec2(i), 0.0, 1.0);
  float n00 = texelFetch(u_field, i, 0).r, n10 = texelFetch(u_field, i + ivec2(1, 0), 0).r;
  float n01 = texelFetch(u_field, i + ivec2(0, 1), 0).r, n11 = texelFetch(u_field, i + ivec2(1, 1), 0).r;
  float a = (n00 * (1.0 - t.x) + n10 * t.x) * (1.0 - t.y) + (n01 * (1.0 - t.x) + n11 * t.x) * t.y;
  return gradient_out(a, p.pixel);
}
)",
    /* GradientRadial: worked out at each pixel (gradient_along's Radial). */
    R"(
vec4 paint(PaintIn p)
{
  vec2 d = p.at - u_paint[1].xy;
  vec2 way = u_paint[1].zw;
  float u = dot(d, way), v = way.x * d.y - way.y * d.x;
  return gradient_out(length(vec2(u, v / u_paint[2].x)), p.pixel);
}
)",
};

/* A full-screen triangle from gl_VertexID. */
static const char *COMPOSITE_VERTEX_SHADER = R"(#version 330 core
uniform float u_depth;
out vec2 v_uv;
void main()
{
  vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
  v_uv = p;
  gl_Position = vec4(p * 2.0 - 1.0, u_depth * 2.0 - 1.0, 1.0);
}
)";

/* An image the target's size laid over it pixel for pixel: read whole, never between pixels (where a multisampled target
 * has its fragments shaded away from the pixel's middle, a filtered read there smoothed every image laid). */
static const char *COMPOSITE_FRAGMENT_SHADER = R"(#version 330 core
uniform ivec2 u_from_source;
uniform ivec2 u_from_base;
uniform ivec2 u_from_line;
uniform ivec2 u_from_ends;
uniform ivec2 u_origin;
in vec2 v_uv;
uniform sampler2D u_source;
uniform float u_opacity;
uniform float u_whole_levels;
out vec4 frag_color;
void main()
{
  frag_color = texelFetch(u_source, ivec2(gl_FragCoord.xy) + u_from_source, 0) * u_opacity;
  /* brush_whole_level, BRUSH_LEVEL_SLACK its 0.07. */
  if (u_whole_levels > 0.5 && frag_color.a > 0.0) {
    frag_color *= floor(min(frag_color.a, 1.0) * 255.0 + 0.07) / 255.0 / frag_color.a;
  }
}
)";

/* Alpha Masks (Program::AlphaMask): a layer's alpha, or a mask image's red, painted onto a mask image; or a layer's
 * picture laid through its mask image. */
static const char *ALPHA_MASK_FRAGMENT_SHADER = R"(#version 330 core
uniform ivec2 u_from_source;
uniform ivec2 u_from_base;
uniform ivec2 u_from_line;
uniform ivec2 u_from_ends;
uniform ivec2 u_origin;
in vec2 v_uv;
uniform sampler2D u_source;
uniform sampler2D u_base;
uniform float u_opacity;
uniform float u_line_blend;
out vec4 frag_color;
void main()
{
  ivec2 at = ivec2(gl_FragCoord.xy);
  vec4 s = texelFetch(u_source, at + u_from_source, 0);
  int m = int(u_line_blend + 0.5);
  if ((m & 8) != 0) {
    vec4 b = texelFetch(u_base, at + u_from_base, 0);
    float mask = clamp((m & 16) != 0 ? b.a : b.r, 0.0, 1.0);
    if ((m & 32) != 0) {
      mask = (255.0 - floor(mask * 255.0 + 0.5)) / 255.0;
    }
    frag_color = s * mask * u_opacity;
    return;
  }
  float a = clamp(((m & 1) != 0 ? s.r : s.a) * u_opacity, 0.0, 1.0);
  if ((m & 2) != 0) {
    a = 1.0 - a;
  }
  frag_color = (m & 4) != 0 ? vec4(0.0, 0.0, 0.0, a) : vec4(a);
}
)";

/* A layer run's image laid over the target, each sample over the same sample (gl_SampleID runs it per sample). */
static const char *RUN_FRAGMENT_SHADER = R"(#version 400 core
uniform ivec2 u_from_source;
uniform ivec2 u_from_base;
uniform ivec2 u_from_line;
uniform ivec2 u_from_ends;
uniform ivec2 u_origin;
uniform sampler2DMS u_run;
out vec4 frag_color;
void main()
{
  frag_color = texelFetch(u_run, ivec2(gl_FragCoord.xy) + u_from_source, gl_SampleID);
}
)";
/* The same where the context is OpenGL 3.3 with per-sample shading as an extension. */
static const char *RUN_FRAGMENT_SHADER_ARB = R"(#version 330 core
#extension GL_ARB_sample_shading : require
uniform ivec2 u_from_source;
uniform ivec2 u_from_base;
uniform ivec2 u_from_line;
uniform ivec2 u_from_ends;
uniform ivec2 u_origin;
uniform sampler2DMS u_run;
out vec4 frag_color;
void main()
{
  frag_color = texelFetch(u_run, ivec2(gl_FragCoord.xy) + u_from_source, gl_SampleID);
}
)";

/* A grain printed once through a line being drawn, from its stamps' marks (Program::GrainThrough): per sample, as
 * the stamps marked them. */
static const std::string GRAIN_THROUGH_FRAGMENT_SHADER = std::string(R"(#version 400 core
uniform ivec2 u_from_source;
uniform ivec2 u_from_base;
uniform ivec2 u_from_line;
uniform ivec2 u_from_ends;
uniform ivec2 u_origin;
uniform sampler2DMS u_run;
uniform sampler2DMS u_ends;
uniform sampler2D u_line;
uniform sampler2D u_grain;
uniform float u_grain_contrast;
uniform float u_grain_invert;
uniform float u_grain_mode;
uniform float u_grain_brightness;
uniform float u_grain_levels;
uniform float u_grain_snap;
uniform vec4 u_grain_cell;
uniform float u_grain_emphasize;
uniform float u_grain_mean;
uniform float u_multiply;
uniform vec3 u_grain_place[2];
out vec4 frag_color;
vec2 v_grain;
float v_bleed;
)") + GRAIN_GLSL + R"(
void main()
{
  /* The paper at the pixel's middle, where the stamp's own fragment read it (before any sample is left out: the
   * read's level goes by its neighbours'). */
  vec3 px = vec3(floor(gl_FragCoord.xy) + vec2(u_origin) + 0.5, 1.0);
  v_grain = vec2(dot(u_grain_place[0], px), dot(u_grain_place[1], px));
  float taken = grain_taken();
  ivec2 at = ivec2(gl_FragCoord.xy);
  /* The first stamp over this sample: the settled ones' unless the moving end's comes from an image before theirs
   * (within an image the settled stamps come first). */
  vec4 m = texelFetch(u_run, at + u_from_source, gl_SampleID);
  vec4 e = texelFetch(u_ends, at + u_from_ends, gl_SampleID);
  if (m.z <= 0.0 || (e.z > 0.0 && e.x < m.x - 0.5)) {
    m = e;
  }
  if (m.z <= 0.0) {
    discard;
  }
  v_bleed = m.w;
  float depth = m.y, cap = m.z;
  if (u_multiply > 0.5) {
    float through = grain_amount(1.0, taken, depth, 1.0);
    frag_color = vec4(through * bleed_keeps(through));
    return;
  }
  vec4 line = texelFetch(u_line, at + u_from_line, 0);
  float a = clamp(u_grain_levels > 0.5 ? line.a : line.a / max(cap, 1e-4), 0.0, 1.0);
  float f = a > 0.0 ? grain_amount(a, taken, depth, u_grain_levels > 0.5 ? cap : 1.0) / a : 0.0;
  frag_color = line * f * bleed_keeps(f);
}
)";
static const std::string GRAIN_THROUGH_FRAGMENT_SHADER_ARB = std::string(R"(#version 330 core
#extension GL_ARB_sample_shading : require
uniform ivec2 u_from_source;
uniform ivec2 u_from_base;
uniform ivec2 u_from_line;
uniform ivec2 u_from_ends;
uniform ivec2 u_origin;
uniform sampler2DMS u_run;
uniform sampler2DMS u_ends;
uniform sampler2D u_line;
uniform sampler2D u_grain;
uniform float u_grain_contrast;
uniform float u_grain_invert;
uniform float u_grain_mode;
uniform float u_grain_brightness;
uniform float u_grain_levels;
uniform float u_grain_snap;
uniform vec4 u_grain_cell;
uniform float u_grain_emphasize;
uniform float u_grain_mean;
uniform float u_multiply;
uniform vec3 u_grain_place[2];
out vec4 frag_color;
vec2 v_grain;
float v_bleed;
)") + GRAIN_GLSL + R"(
void main()
{
  /* The paper at the pixel's middle, where the stamp's own fragment read it (before any sample is left out: the
   * read's level goes by its neighbours'). */
  vec3 px = vec3(floor(gl_FragCoord.xy) + vec2(u_origin) + 0.5, 1.0);
  v_grain = vec2(dot(u_grain_place[0], px), dot(u_grain_place[1], px));
  float taken = grain_taken();
  ivec2 at = ivec2(gl_FragCoord.xy);
  /* The first stamp over this sample: the settled ones' unless the moving end's comes from an image before theirs
   * (within an image the settled stamps come first). */
  vec4 m = texelFetch(u_run, at + u_from_source, gl_SampleID);
  vec4 e = texelFetch(u_ends, at + u_from_ends, gl_SampleID);
  if (m.z <= 0.0 || (e.z > 0.0 && e.x < m.x - 0.5)) {
    m = e;
  }
  if (m.z <= 0.0) {
    discard;
  }
  v_bleed = m.w;
  float depth = m.y, cap = m.z;
  if (u_multiply > 0.5) {
    float through = grain_amount(1.0, taken, depth, 1.0);
    frag_color = vec4(through * bleed_keeps(through));
    return;
  }
  vec4 line = texelFetch(u_line, at + u_from_line, 0);
  float a = clamp(u_grain_levels > 0.5 ? line.a : line.a / max(cap, 1e-4), 0.0, 1.0);
  float f = a > 0.0 ? grain_amount(a, taken, depth, u_grain_levels > 0.5 ? cap : 1.0) / a : 0.0;
  frag_color = line * f * bleed_keeps(f);
}
)";

/* A layer's own image laid over the target sample for sample, faded (a see-through layer as a whole). */
static const char *FADE_SAMPLES_FRAGMENT_SHADER = R"(#version 400 core
uniform ivec2 u_from_source;
uniform ivec2 u_from_base;
uniform ivec2 u_from_line;
uniform ivec2 u_from_ends;
uniform ivec2 u_origin;
uniform sampler2DMS u_run;
uniform float u_opacity;
out vec4 frag_color;
void main()
{
  frag_color = texelFetch(u_run, ivec2(gl_FragCoord.xy) + u_from_source, gl_SampleID) * u_opacity;
}
)";
static const char *FADE_SAMPLES_FRAGMENT_SHADER_ARB = R"(#version 330 core
#extension GL_ARB_sample_shading : require
uniform ivec2 u_from_source;
uniform ivec2 u_from_base;
uniform ivec2 u_from_line;
uniform ivec2 u_from_ends;
uniform ivec2 u_origin;
uniform sampler2DMS u_run;
uniform float u_opacity;
out vec4 frag_color;
void main()
{
  frag_color = texelFetch(u_run, ivec2(gl_FragCoord.xy) + u_from_source, gl_SampleID) * u_opacity;
}
)";

/* Stencil-only passes write no colour. */
static const char *STENCIL_FRAGMENT_SHADER = R"(#version 330 core
out vec4 frag_color;
void main()
{
  frag_color = vec4(0.0);
}
)";

#ifdef __EMSCRIPTEN__
/* Whether the page's WebGL2 blends by a shader's second output (WEBGL_blend_func_extended): Blend::Glaze. */
static bool g_dual_source = false;

/* A shader as WebGL2 takes it: GLSL ES 3.00 in place of OpenGL 3.3's (the same language but for its first line and
 * the precisions it asks for), the second output by WEBGL_blend_func_extended where it has it. Shaders of later
 * OpenGL versions (per-sample shading, the interlock, compute) aren't asked for: init's version and functions keep
 * them out. */
static std::string webgl_source(const char *source)
{
  std::string s = source;
  const std::string was = "#version 330 core";
  if (s.compare(0, was.size(), was) != 0) {
    return s;
  }
  const bool second = s.find("index = 1) out") != std::string::npos;
  std::string head = "#version 300 es\n";
  if (second && g_dual_source) {
    head += "#extension GL_EXT_blend_func_extended : require\n";
  }
  head += "precision highp float;\nprecision highp int;\nprecision highp sampler2D;\n";
  s.replace(0, was.size(), head);
  if (second && !g_dual_source) {
    /* No second output: the weight is worked out and dropped (Blend::Glaze then falls back as init says). */
    const std::string first = "layout(location = 0, index = 0) out vec4", other = "layout(location = 0, index = 1) out vec4";
    if (const size_t at = s.find(first); at != std::string::npos) {
      s.replace(at, first.size(), "layout(location = 0) out vec4");
    }
    if (const size_t at = s.find(other); at != std::string::npos) {
      s.replace(at, other.size(), "vec4");
    }
  }
  return s;
}
#endif

static unsigned int compile(GLenum type, const char *source)
{
  const GLuint shader = gl::CreateShader(type);
#ifdef __EMSCRIPTEN__
  const std::string webgl = webgl_source(source);
  source = webgl.c_str();
#endif
  gl::ShaderSource(shader, 1, &source, nullptr);
  gl::CompileShader(shader);
  GLint ok = 0;
  gl::GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[1024];
    gl::GetShaderInfoLog(shader, sizeof(log), nullptr, log);
    report(ReportType::Error, std::string("Shader error: ") + log);
  }
  return shader;
}

/* The canvas read back for the overlays, made smaller (each pixel the average of the `u_shrink` by `u_shrink` it
 * covers) and written as RGBA bytes, bottom row first, into a buffer kept mapped: no glReadPixels, which waits a frame
 * for a driver drawing on a thread of its own. */
static const char *READ_COMPUTE_SHADER = R"(#version 430
layout(local_size_x = 16, local_size_y = 16) in;
layout(binding = 0) uniform sampler2D u_image;
layout(std430, binding = 0) writeonly buffer Pixels {
  uint pixels[];
};
uniform int u_width;
uniform int u_height;
uniform int u_shrink;
void main()
{
  ivec2 p = ivec2(gl_GlobalInvocationID.xy);
  if (p.x >= u_width || p.y >= u_height) {
    return;
  }
  ivec2 full = textureSize(u_image, 0);
  vec4 sum = vec4(0.0);
  int n = 0;
  for (int j = 0; j < u_shrink; j++) {
    for (int i = 0; i < u_shrink; i++) {
      ivec2 q = p * u_shrink + ivec2(i, j);
      if (q.x < full.x && q.y < full.y) {
        sum += texelFetch(u_image, q, 0);
        n++;
      }
    }
  }
  pixels[p.y * u_width + p.x] = packUnorm4x8(sum / float(max(n, 1)));
}
)";

static unsigned int link(const char *vertex, const char *fragment)
{
  const GLuint program = gl::CreateProgram();
  const GLuint vs = compile(GL_VERTEX_SHADER, vertex);
  const GLuint fs = compile(GL_FRAGMENT_SHADER, fragment);
  gl::AttachShader(program, vs);
  gl::AttachShader(program, fs);
  gl::LinkProgram(program);
  gl::DeleteShader(vs);
  gl::DeleteShader(fs);
  GLint ok = 0;
  gl::GetProgramiv(program, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[1024];
    gl::GetProgramInfoLog(program, sizeof(log), nullptr, log);
    report(ReportType::Error, std::string("Shader link error: ") + log);
    return 0;
  }
  return program;
}

/* Handles index these; slot 0 is never used, so a 0 handle is none. Freed slots are given out again. */
template<typename T> struct Slots {
  std::vector<T> items = std::vector<T>(1);
  std::vector<uint32_t> free;
  uint32_t add(const T &item)
  {
    if (!free.empty()) {
      const uint32_t id = free.back();
      free.pop_back();
      items[id] = item;
      return id;
    }
    items.push_back(item);
    return uint32_t(items.size() - 1);
  }
  T &operator[](uint32_t id) { return items[id]; }
  const T &operator[](uint32_t id) const { return items[id]; }
  void remove(uint32_t id)
  {
    items[id] = T();
    free.push_back(id);
  }
};

/* What a draw state's parts were last set to, or unknown (begin). */
static constexpr GLuint UNKNOWN = ~GLuint(0);

class GLDevice final : public Device {
 public:
  struct SpareTarget;
  static std::vector<SpareTarget> &spares();
  static void spares_trim();
  ~GLDevice() override;
  bool init() override;
  const Caps &caps() const override { return caps_; }
  void begin() override;
  void end() override;
  Mesh make_mesh(Layout layout, const void *data, size_t bytes, const uint32_t *indices = nullptr,
                 size_t index_count = 0) override;
  void free_mesh(Mesh &mesh) override;
  Texture make_texture(bool repeat = false, bool sharp = false) override;
  void upload_texture(Texture texture, int width, int height, const uint8_t *rgba) override;
  void upload_texture_half(Texture texture, int width, int height, const uint16_t *rgba) override;
  void upload_texture_float(Texture texture, int width, int height, int channels, const float *data) override;
  void paint_field(const PaintField &field) override;
  void free_texture(Texture &texture) override;
  DepthStencil make_depth_stencil(int width, int height, int samples) override;
  void free_depth_stencil(DepthStencil &depth_stencil) override;
  Target make_target(const TargetDesc &desc) override;
  void free_target(Target &target) override;
  void target_depth_give(Target target) override;
  void target_resize(Target target, int width, int height) override;
  void target_stored(Target target, int &r_width, int &r_height) const override;
  void target_place(Target target, int x, int y, int frame_width, int frame_height) override;
  bool has_sample_texture(Target target) const override { return targets_[target.id].color_texture; }
  Texture resolved_texture(Target target) const override { return targets_[target.id].resolved; }
  Texture sample_texture(Target target) const override { return targets_[target.id].samples; }
  unsigned int native_texture(Target target) const override
  {
    return textures_[targets_[target.id].resolved.id].name;
  }
  Texture texture_borrow(unsigned int native) override
  {
    if (borrowed_ == 0) {
      GLTexture t;
      t.borrowed = true;
      borrowed_ = textures_.add(t);
    }
    textures_[borrowed_].name = native;
    return Texture{borrowed_};
  }
  void set_scissor(bool on, int x0, int y0, int x1, int y1) override;
  void bind_target(Target target) override;
  void clear(const float premultiplied[4]) override;
  void draw(const Draw &draw) override;
  void resolve(Target target) override;
  void copy_part(Target from, Target to, int x0, int y0, int x1, int y1, int to_x, int to_y) override;
  void read_pixels(Target target, std::vector<uint8_t> &r_rgba) override;
  void read_pixels_begin(Target target, int shrink) override;
  bool read_pixels_take(std::vector<uint8_t> &r_rgba, int *r_width, int *r_height) override;
  void set_timing(bool on) override { timing_ = on; }
  std::vector<Timing> timings() override;

 private:
  /* A read without waiting: pixels copied into a buffer of the GPU's, and a fence passed once they are there. */
  GLuint read_buffer_ = 0;
  GLsync read_fence_ = nullptr;
  int read_width_ = 0, read_height_ = 0;
  size_t read_bytes_ = 0;
  /* OpenGL 4.4's buffer kept mapped (read_buffer_ then holds read_bytes_ for good): mapping it for each read waited a
   * frame for the driver, mapped once it is only read. */
  bool read_persistent_ = false;
  const void *read_mapped_ = nullptr;
  /* READ_COMPUTE_SHADER, filling read_buffer_ (0: not made, or it couldn't be). */
  GLuint read_program_ = 0;
  bool read_program_tried_ = false;
  /* The smaller image a shrunk read is made in first. */
  GLuint read_small_framebuffer_ = 0, read_small_color_ = 0;
  int read_small_width_ = 0, read_small_height_ = 0;
  /* Timing: a timestamp each time the kind of draw changes. */
  void mark(const char *kind);
  static const char *kind_of(const Draw &d);
  bool timing_ = false;
  const char *last_kind_ = nullptr;
  std::vector<std::pair<const char *, GLuint>> marks_;
  /* The CPU's time in the device's calls and how many, by kind. */
  struct CallTime {
    const char *kind;
    double ms;
    int calls;
  };
  std::vector<CallTime> call_times_;
  void add_call_time(const char *kind, std::chrono::steady_clock::time_point start);
  std::vector<GLuint> queries_;
  struct GLMesh {
    GLuint vao = 0, vbo = 0, ebo = 0;
  };
  struct GLTexture {
    GLuint name = 0;
    GLenum kind = GL_TEXTURE_2D;
    int width = 0, height = 0;
    bool repeat = false;
    /* Floats a texel (upload_texture_float), 0: not floats. */
    int channels = 0;
    /* Nearest where shrunk, no mipmaps (make_texture's `sharp`). */
    bool sharp = false;
    /* A target's own (freed with it). */
    bool of_target = false;
    /* A target's own: where its corner lies on the canvas (target_place). */
    int origin_x = 0, origin_y = 0;
    /* Another device's (texture_borrow): never deleted here. */
    bool borrowed = false;
  };
  uint32_t borrowed_ = 0;
  struct GLTarget {
    GLuint draw_framebuffer = 0, color = 0;
    bool color_texture = false;
    /* (Borrowed: the slot's attached last, which may be another's by now.) */
    GLuint depth_stencil = 0;
    bool own_depth_stencil = true;
    /* Its depth-stencil a depth slot's (depth_take), and the slot it keeps now (-1: none). */
    bool borrows_depth = false;
    int slot = -1;
    GLuint resolve_framebuffer = 0;
    /* Drawn straight into `resolved` (TargetDesc::direct), with no `color` of its own. */
    bool direct = false;
    Texture resolved, samples;
    /* The part drawn, resolved and read (TargetDesc's size); its images are `stored_width` by `stored_height`, as big
     * or bigger (TargetDesc::loose). */
    int width = 0, height = 0;
    int stored_width = 0, stored_height = 0;
    /* What its images are: samples a pixel (0: plain), half floats. */
    int sample_count = 0;
    bool float_color = false;
    /* Where it lies on the canvas it is drawn for, and that canvas's size (target_place; 0: its own). */
    int origin_x = 0, origin_y = 0, frame_width = 0, frame_height = 0;
  };
  /* A target let go of, its GL objects kept for the next make_target on the same context to take (TargetDesc::
   * loose), out of every device's tables. */

 public:
  struct SpareTarget {
    GLTarget t;
    GLTexture samples, resolved;
    void *context = nullptr;
    uint64_t freed_ns = 0;
    int64_t bytes = 0;
  };

 private:
  static int64_t target_bytes(const GLTarget &t);
  static void target_held(const GLTarget &t, const GLTexture *samples, const GLTexture *resolved, const char *kind);
  static void spare_delete(SpareTarget &spare);
  /* (`color_texture`, here and in the two below: its samples a texture, or, plain, drawn straight into its image.)
   * A spare that fits: images of the same kind at least `width` by `height`, not much bigger (-1: none). */
  static int spare_find(int width, int height, int samples, bool float_color, bool color_texture, bool resolved,
                        bool loose, bool borrows_depth);
  /* A new loose image's size grown over the spares of its kind it outgrew, those first to go (spares_trim). */
  static void spares_outgrow(int &width, int &height, int samples, bool float_color, bool color_texture,
                             bool resolved, bool borrows_depth);
  /* Whether spare `i` fits (spare_find). */
  static bool spare_fits(size_t i, int width, int height, int samples, bool float_color, bool color_texture,
                         bool resolved, bool loose, bool borrows_depth);
  /* A depth slot taken for `t` and attached to it (Device::target_depth_give), and given back. */
  void depth_take(GLTarget &t);
  static void depth_give(GLTarget &t);
  /* A texture of a target's taken out of this device's table without deleting it. */
  GLTexture texture_forget(Texture &texture);
  /* Each program's uniforms (-1: it hasn't that one). */
  struct Uniforms {
    GLint matrix = -1, opacity = -1, slots = -1, own_colors = -1, alpha_test = -1, grey = -1, tint = -1, depth = -1,
          half_px = -1, grain_on = -1, grain_contrast = -1, grain_invert = -1, flow = -1, build = -1, glaze = -1,
          multiply = -1, glaze_exact = -1, grain_mode = -1, grain_brightness = -1, grain_levels = -1, grain_emphasize = -1,
          grain_mean = -1, grain_line = -1, line_blend = -1, page = -1, line_cap = -1, traced_tip = -1, tip_round = -1,
          tip_aa = -1, tip_emphasised = -1, tip_pixel = -1, tip_finer = -1, tip_smooth = -1, tip_halvings = -1, pixel_exact = -1, whole_levels = -1, shrink = -1, grain_snap = -1,
          grain_cell = -1, grain_marks = -1, grain_rank = -1, grain_place = -1, paint = -1, size = -1;
    /* What a pixel of the bound target is in each image read by the pixel, and on the canvas (target_place). */
    GLint from_source = -1, from_base = -1, from_line = -1, from_ends = -1, origin = -1;
  };
  static constexpr int PROGRAMS = int(Program::Paint) + 1;

  void layout_attributes(Layout layout);
  void use_program(Program program);
  void use_program_name(GLuint name);
  void bind_vertex_array(GLuint vao);
  void bind_array_buffer(GLuint vbo);
  void bind_texture(GLenum kind, GLuint name);
  void bind_framebuffer(GLuint framebuffer);
  void set_state(const DrawState &state);

  Caps caps_;
  bool initialized_ = false;
  GLuint programs_[PROGRAMS] = {};
  Uniforms uniforms_[PROGRAMS];
  /* Program::Paint's, one a PaintKind, and the compute programs working their fields out (0: none). */
  GLuint paint_programs_[PAINT_KINDS] = {};
  Uniforms paint_uniforms_[PAINT_KINDS];
  GLuint field_programs_[PAINT_KINDS] = {};
  Uniforms field_uniforms_[PAINT_KINDS];
  /* Vertices uploaded for one draw, a buffer for each layout. */
  GLMesh stream_[4];
  GLuint empty_vao_ = 0;
  Slots<GLMesh> meshes_;
  Slots<GLTexture> textures_;
  Slots<GLTarget> targets_;
  Slots<GLuint> depth_stencils_;

  /* As last set. */
  GLuint program_ = UNKNOWN, vao_ = UNKNOWN, array_buffer_ = UNKNOWN, framebuffer_ = UNKNOWN;
  GLuint texture_2d_ = UNKNOWN, texture_ms_ = UNKNOWN;
  /* The viewport as last set: its size (the bound target's canvas) and where its corner is (minus the target's place
   * on the canvas). */
  int viewport_[2] = {-1, -1};
  int viewport_at_[2] = {0, 0};
  /* The bound target's images are bigger than the part drawn (TargetDesc::loose): a clear keeps to the part. */
  bool bound_bigger_ = false;
  /* The bound target's place on its canvas, and the part of it drawn (target_place). */
  int bound_origin_[2] = {0, 0};
  int bound_size_[2] = {0, 0};
  /* The scissor as last set (begin: off, box unknown), in the bound target's pixels; and as asked, in its canvas's. */
  bool scissor_on_ = false;
  int scissor_[4] = {0, 0, 0, 0};
  int scissor_asked_[4] = {0, 0, 0, 0};
  void scissor_apply();
  void scissor_apply_at(int origin_x, int origin_y);
  void blit_scissored(const GLTarget &t, const std::function<void()> &blit);
  bool state_known_ = false;
  DrawState state_;
};

static GLenum gl_compare(Compare compare)
{
  switch (compare) {
    case Compare::Equal:
      return GL_EQUAL;
    case Compare::NotEqual:
      return GL_NOTEQUAL;
    case Compare::Less:
      return GL_LESS;
    case Compare::LessEqual:
      return GL_LEQUAL;
    case Compare::Greater:
      return GL_GREATER;
    case Compare::Always:
      break;
  }
  return GL_ALWAYS;
}

static GLenum gl_op(StencilOp op)
{
  switch (op) {
    case StencilOp::Replace:
      return GL_REPLACE;
    case StencilOp::Zero:
      return GL_ZERO;
    case StencilOp::Keep:
      break;
  }
  return GL_KEEP;
}

GLDevice::~GLDevice()
{
  /* Once the context is gone its objects went with it, and a renderer held in a static goes at exit, after this file's
   * tables (the spares, the deletes waiting) may be gone: nothing to free and nothing to touch. */
  if (!initialized_ || !gl::DeleteProgram || g_context_destroyed) {
    return;
  }
  if (read_fence_) {
    gl::DeleteSync(read_fence_);
  }
  if (read_buffer_) {
    gl::DeleteBuffers(1, &read_buffer_);
  }
  if (read_small_framebuffer_) {
    gl::DeleteFramebuffers(1, &read_small_framebuffer_);
    gl::DeleteRenderbuffers(1, &read_small_color_);
  }
  if (read_program_) {
    gl::DeleteProgram(read_program_);
  }
  for (uint32_t id = 1; id < targets_.items.size(); id++) {
    if (targets_[id].draw_framebuffer) {
      Target t{id};
      free_target(t);
    }
  }
  for (uint32_t id = 1; id < depth_stencils_.items.size(); id++) {
    if (depth_stencils_[id]) {
      gl::DeleteRenderbuffers(1, &depth_stencils_[id]);
    }
  }
  for (uint32_t id = 1; id < textures_.items.size(); id++) {
    if (textures_[id].name && !textures_[id].borrowed) {
      glDeleteTextures(1, &textures_[id].name);
    }
  }
  for (uint32_t id = 1; id < meshes_.items.size(); id++) {
    if (meshes_[id].vao) {
      gl::DeleteVertexArrays(1, &meshes_[id].vao);
      gl::DeleteBuffers(1, &meshes_[id].vbo);
      if (meshes_[id].ebo) {
        gl::DeleteBuffers(1, &meshes_[id].ebo);
      }
    }
  }
  for (GLMesh &stream : stream_) {
    if (stream.vao) {
      gl::DeleteVertexArrays(1, &stream.vao);
      gl::DeleteBuffers(1, &stream.vbo);
    }
  }
  gl::DeleteVertexArrays(1, &empty_vao_);
  for (const GLuint program : programs_) {
    if (program) {
      gl::DeleteProgram(program);
    }
  }
  for (int k = 0; k < PAINT_KINDS; k++) {
    for (const GLuint program : {paint_programs_[k], field_programs_[k]}) {
      if (program) {
        gl::DeleteProgram(program);
      }
    }
  }
}

bool GLDevice::init()
{
  if (!gl::load()) {
    return false;
  }
#ifdef __EMSCRIPTEN__
  /* WebGL2's extensions the renderer needs: half-float images drawn into (a glaze's, a painted line's), and a
   * shader's second output blended by (Blend::Glaze). */
  {
    const EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context = emscripten_webgl_get_current_context();
    if (!emscripten_webgl_enable_extension(context, "EXT_color_buffer_float")) {
      report(ReportType::Error, "WebGL2 can't draw into half-float images (EXT_color_buffer_float)");
      return false;
    }
    emscripten_webgl_enable_extension(context, "EXT_float_blend");
    emscripten_webgl_enable_extension(context, "OES_texture_float_linear");
    g_dual_source = emscripten_webgl_enable_extension(context, "WEBGL_blend_func_extended");
    caps_.glaze_blend = g_dual_source;
  }
#endif
  const auto add = [this](Program p, const char *vertex, const char *fragment) {
    const GLuint program = link(vertex, fragment);
    programs_[int(p)] = program;
    if (!program) {
      return;
    }
    Uniforms &u = uniforms_[int(p)];
    u.matrix = gl::GetUniformLocation(program, "u_matrix");
    u.depth = gl::GetUniformLocation(program, "u_depth");
    u.half_px = gl::GetUniformLocation(program, "u_half_px");
    u.opacity = gl::GetUniformLocation(program, "u_opacity");
    u.slots = gl::GetUniformLocation(program, "u_slots");
    u.own_colors = gl::GetUniformLocation(program, "u_own_colors");
    u.alpha_test = gl::GetUniformLocation(program, "u_alpha_test");
    u.grey = gl::GetUniformLocation(program, "u_grey");
    u.tint = gl::GetUniformLocation(program, "u_tint");
    u.pixel_exact = gl::GetUniformLocation(program, "u_pixel_exact");
    u.whole_levels = gl::GetUniformLocation(program, "u_whole_levels");
    u.shrink = gl::GetUniformLocation(program, "u_shrink");
    u.grain_snap = gl::GetUniformLocation(program, "u_grain_snap");
    u.grain_cell = gl::GetUniformLocation(program, "u_grain_cell");
    u.grain_on = gl::GetUniformLocation(program, "u_grain_on");
    u.grain_contrast = gl::GetUniformLocation(program, "u_grain_contrast");
    u.grain_invert = gl::GetUniformLocation(program, "u_grain_invert");
    u.flow = gl::GetUniformLocation(program, "u_flow");
    u.build = gl::GetUniformLocation(program, "u_build");
    u.glaze = gl::GetUniformLocation(program, "u_glaze");
    u.multiply = gl::GetUniformLocation(program, "u_multiply");
    u.glaze_exact = gl::GetUniformLocation(program, "u_glaze_exact");
    u.traced_tip = gl::GetUniformLocation(program, "u_traced_tip");
    u.tip_round = gl::GetUniformLocation(program, "u_tip_round");
    u.tip_aa = gl::GetUniformLocation(program, "u_tip_aa");
    u.tip_emphasised = gl::GetUniformLocation(program, "u_tip_emphasised");
    u.tip_pixel = gl::GetUniformLocation(program, "u_tip_pixel");
    u.tip_smooth = gl::GetUniformLocation(program, "u_tip_smooth");
    u.tip_finer = gl::GetUniformLocation(program, "u_tip_finer");
    u.tip_halvings = gl::GetUniformLocation(program, "u_tip_halvings");
    u.grain_mode = gl::GetUniformLocation(program, "u_grain_mode");
    u.grain_brightness = gl::GetUniformLocation(program, "u_grain_brightness");
    u.grain_levels = gl::GetUniformLocation(program, "u_grain_levels");
    u.grain_emphasize = gl::GetUniformLocation(program, "u_grain_emphasize");
    u.grain_mean = gl::GetUniformLocation(program, "u_grain_mean");
    u.grain_line = gl::GetUniformLocation(program, "u_grain_line");
    u.line_blend = gl::GetUniformLocation(program, "u_line_blend");
    u.page = gl::GetUniformLocation(program, "u_page");
    u.line_cap = gl::GetUniformLocation(program, "u_line_cap");
    u.grain_marks = gl::GetUniformLocation(program, "u_grain_marks");
    u.grain_rank = gl::GetUniformLocation(program, "u_grain_rank");
    u.grain_place = gl::GetUniformLocation(program, "u_grain_place");
    u.from_source = gl::GetUniformLocation(program, "u_from_source");
    u.from_base = gl::GetUniformLocation(program, "u_from_base");
    u.from_line = gl::GetUniformLocation(program, "u_from_line");
    u.from_ends = gl::GetUniformLocation(program, "u_from_ends");
    u.origin = gl::GetUniformLocation(program, "u_origin");
    /* Every program samples texture unit 0; a brush's grain is on unit 1, the line it is printed through on 2. */
    gl::UseProgram(program);
    for (const char *sampler : {"u_image", "u_source", "u_run"}) {
      const GLint at = gl::GetUniformLocation(program, sampler);
      if (at >= 0) {
        gl::Uniform1i(at, 0);
      }
    }
    if (const GLint at = gl::GetUniformLocation(program, "u_grain"); at >= 0) {
      gl::Uniform1i(at, 1);
    }
    if (const GLint at = gl::GetUniformLocation(program, "u_line"); at >= 0) {
      gl::Uniform1i(at, 2);
    }
    if (const GLint at = gl::GetUniformLocation(program, "u_base"); at >= 0) {
      gl::Uniform1i(at, 3);
    }
    if (const GLint at = gl::GetUniformLocation(program, "u_ends"); at >= 0) {
      gl::Uniform1i(at, 4);
    }
    gl::UseProgram(0);
  };
  add(Program::Color, COLOR_VERTEX_SHADER, COLOR_FRAGMENT_SHADER);
  add(Program::Batch, BATCH_VERTEX_SHADER, BATCH_FRAGMENT_SHADER);
  add(Program::Composite, COMPOSITE_VERTEX_SHADER, COMPOSITE_FRAGMENT_SHADER);
  add(Program::Stencil, COMPOSITE_VERTEX_SHADER, STENCIL_FRAGMENT_SHADER);
  add(Program::Brush, BRUSH_VERTEX_SHADER, BRUSH_FRAGMENT_SHADER.c_str());
  add(Program::Media, BRUSH_VERTEX_SHADER, MEDIA_FRAGMENT_SHADER);
  add(Program::LineBlend, COMPOSITE_VERTEX_SHADER, LINE_BLEND_FRAGMENT_SHADER);
  add(Program::LayerBlend, COMPOSITE_VERTEX_SHADER, LAYER_BLEND_FRAGMENT_SHADER);
  add(Program::AlphaMask, COMPOSITE_VERTEX_SHADER, ALPHA_MASK_FRAGMENT_SHADER);
  /* Layer runs need per-sample shading (OpenGL 4.0, or the extension). */
  GLint major = 0, minor = 0;
  glGetIntegerv(GL_MAJOR_VERSION, &major);
  glGetIntegerv(GL_MINOR_VERSION, &minor);
  read_persistent_ = gl::BufferStorage != nullptr && gl::BindBufferBase != nullptr && gl::DispatchCompute != nullptr &&
                     gl::MemoryBarrier != nullptr && (major > 4 || (major == 4 && minor >= 4));
  caps_.sample_textures = gl::TexImage2DMultisample != nullptr;
  if (caps_.sample_textures) {
    add(Program::Run, COMPOSITE_VERTEX_SHADER, major >= 4 ? RUN_FRAGMENT_SHADER : RUN_FRAGMENT_SHADER_ARB);
    add(Program::FadeSamples, COLOR_VERTEX_SHADER,
        major >= 4 ? FADE_SAMPLES_FRAGMENT_SHADER : FADE_SAMPLES_FRAGMENT_SHADER_ARB);
    caps_.sample_shading = programs_[int(Program::Run)] != 0 && programs_[int(Program::FadeSamples)] != 0;
    add(Program::GrainThrough, COMPOSITE_VERTEX_SHADER,
        major >= 4 ? GRAIN_THROUGH_FRAGMENT_SHADER.c_str() : GRAIN_THROUGH_FRAGMENT_SHADER_ARB.c_str());
    caps_.grain_through = programs_[int(Program::GrainThrough)] != 0;
  }
  /* A Traced line's glaze in one draw: the brush shader as OpenGL 4.5 with the fragment shader interlock (NVIDIA's and
   * Intel's drivers have it; without, each stamp that could take the line down is laid on its own). */
  if (gl::BindImageTexture && gl::MemoryBarrier && gl::GetStringi && (major > 4 || (major == 4 && minor >= 5))) {
    GLint extensions = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &extensions);
    bool interlock = false;
    for (GLint i = 0; i < extensions && !interlock; i++) {
      const char *name = reinterpret_cast<const char *>(gl::GetStringi(GL_EXTENSIONS, GLuint(i)));
      interlock = name && std::strcmp(name, "GL_ARB_fragment_shader_interlock") == 0;
    }
    if (interlock) {
      std::string ordered = BRUSH_FRAGMENT_SHADER;
      const std::string was = "#version 330 core";
      ordered.replace(0, was.size(),
                      "#version 450 core\n#extension GL_ARB_fragment_shader_interlock : require\n#define ORDERED 1");
      add(Program::BrushOrdered, BRUSH_VERTEX_SHADER, ordered.c_str());
      caps_.glaze_ordered = programs_[int(Program::BrushOrdered)] != 0;
    }
  }
  caps_.batching = programs_[int(Program::Batch)] != 0;
  /* The paints: the head every paint shares, then each paint's own piece; each one's field worked out by a compute
   * program where there are compute shaders (OpenGL 4.3). */
  for (int k = 0; k < PAINT_KINDS; k++) {
    const std::string fragment = std::string(PAINT_HEAD_GLSL) + PAINT_GLSL[k];
    const GLuint program = link(BRUSH_VERTEX_SHADER, fragment.c_str());
    paint_programs_[k] = program;
    if (!program) {
      continue;
    }
    Uniforms &u = paint_uniforms_[k];
    u.matrix = gl::GetUniformLocation(program, "u_matrix");
    u.depth = gl::GetUniformLocation(program, "u_depth");
    u.opacity = gl::GetUniformLocation(program, "u_opacity");
    u.paint = gl::GetUniformLocation(program, "u_paint");
    u.origin = gl::GetUniformLocation(program, "u_origin");
    gl::UseProgram(program);
    if (const GLint at = gl::GetUniformLocation(program, "u_ramp"); at >= 0) {
      gl::Uniform1i(at, 5);
    }
    if (const GLint at = gl::GetUniformLocation(program, "u_field"); at >= 0) {
      gl::Uniform1i(at, 6);
    }
    gl::UseProgram(0);
  }
  if (gl::DispatchCompute && gl::BindImageTexture && gl::MemoryBarrier && (major > 4 || (major == 4 && minor >= 3))) {
    const GLuint program = gl::CreateProgram();
    const GLuint cs = compile(GL_COMPUTE_SHADER, GRADIENT_FIELD_COMPUTE_SHADER);
    gl::AttachShader(program, cs);
    gl::LinkProgram(program);
    gl::DeleteShader(cs);
    GLint ok = 0;
    gl::GetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok) {
      const int k = int(PaintKind::GradientLattice);
      field_programs_[k] = program;
      field_uniforms_[k].paint = gl::GetUniformLocation(program, "u_paint");
      field_uniforms_[k].size = gl::GetUniformLocation(program, "u_size");
      gl::UseProgram(program);
      if (const GLint at = gl::GetUniformLocation(program, "u_pieces"); at >= 0) {
        gl::Uniform1i(at, 7);
      }
      gl::UseProgram(0);
      caps_.paint_fields = true;
    }
    else {
      char log[1024];
      gl::GetProgramInfoLog(program, sizeof(log), nullptr, log);
      report(ReportType::Error, std::string("Shader link error: ") + log);
      gl::DeleteProgram(program);
    }
  }
  GLint max_samples = 1;
  glGetIntegerv(GL_MAX_SAMPLES, &max_samples);
  caps_.max_samples = int(max_samples);
  for (const Program p : {Program::Color, Program::Composite, Program::Stencil, Program::Brush, Program::Media}) {
    if (!programs_[int(p)]) {
      return false;
    }
  }
  for (const Layout layout : {Layout::Color, Layout::Batch, Layout::Brush}) {
    GLMesh &stream = stream_[int(layout)];
    gl::GenVertexArrays(1, &stream.vao);
    gl::GenBuffers(1, &stream.vbo);
    gl::BindVertexArray(stream.vao);
    gl::BindBuffer(GL_ARRAY_BUFFER, stream.vbo);
    layout_attributes(layout);
  }
  gl::GenVertexArrays(1, &empty_vao_);
  gl::BindVertexArray(0);
  initialized_ = true;
  return true;
}

void GLDevice::layout_attributes(Layout layout)
{
  const auto attribute = [](GLuint index, GLint size, GLsizei stride, size_t offset, GLenum type = GL_FLOAT,
                            GLboolean normalized = GL_FALSE) {
    gl::EnableVertexAttribArray(index);
    gl::VertexAttribPointer(index, size, type, normalized, stride, reinterpret_cast<void *>(offset));
  };
  switch (layout) {
    case Layout::Color:
      attribute(0, 2, sizeof(Vertex), offsetof(Vertex, x));
      attribute(1, 4, sizeof(Vertex), offsetof(Vertex, rgba), GL_UNSIGNED_BYTE, GL_TRUE);
      attribute(2, 2, sizeof(Vertex), offsetof(Vertex, ox), GL_HALF_FLOAT);
      attribute(3, 1, sizeof(Vertex), offsetof(Vertex, w), GL_HALF_FLOAT);
      break;
    case Layout::Batch:
      attribute(0, 2, sizeof(BatchVertex), offsetof(BatchVertex, x));
      attribute(1, 4, sizeof(BatchVertex), offsetof(BatchVertex, rgba), GL_UNSIGNED_BYTE, GL_TRUE);
      attribute(2, 1, sizeof(BatchVertex), offsetof(BatchVertex, slot), GL_UNSIGNED_SHORT);
      attribute(3, 2, sizeof(BatchVertex), offsetof(BatchVertex, ox), GL_HALF_FLOAT);
      attribute(4, 1, sizeof(BatchVertex), offsetof(BatchVertex, w), GL_HALF_FLOAT);
      break;
    case Layout::Brush:
      attribute(0, 2, sizeof(BrushVertex), offsetof(BrushVertex, x));
      attribute(1, 2, sizeof(BrushVertex), offsetof(BrushVertex, u));
      attribute(2, 4, sizeof(BrushVertex), offsetof(BrushVertex, r));
      attribute(3, 2, sizeof(BrushVertex), offsetof(BrushVertex, gx));
      attribute(4, 1, sizeof(BrushVertex), offsetof(BrushVertex, gd));
      attribute(5, 1, sizeof(BrushVertex), offsetof(BrushVertex, strength));
      attribute(6, 1, sizeof(BrushVertex), offsetof(BrushVertex, bleed));
      attribute(7, 2, sizeof(BrushVertex), offsetof(BrushVertex, tip_rx));
      attribute(8, 1, sizeof(BrushVertex), offsetof(BrushVertex, white));
      break;
    case Layout::None:
      break;
  }
}

void GLDevice::begin()
{
  marks_.clear();
  call_times_.clear();
  last_kind_ = nullptr;
  program_ = vao_ = array_buffer_ = framebuffer_ = texture_2d_ = texture_ms_ = UNKNOWN;
  viewport_[0] = viewport_[1] = -1;
  bound_origin_[0] = bound_origin_[1] = 0;
  glDisable(GL_SCISSOR_TEST);
  scissor_on_ = false;
  /* The UI and other renderers share the context and set their own boxes. */
  scissor_[0] = scissor_[1] = scissor_[2] = scissor_[3] = -1;
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  gl::ActiveTexture(GL_TEXTURE0);
  /* Premultiplied "over" (Blend::Max changes only the equation, Blend::Multiply the factors). */
  glEnable(GL_BLEND);
  gl::BlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  state_known_ = false;
}

void GLDevice::end()
{
  mark("end");
  glDisable(GL_SCISSOR_TEST);
  scissor_on_ = false;
  /* As the UI's drawing expects: stencil off and writable, all colour written, nothing bound. Blending stays on,
   * premultiplied over. */
  glDisable(GL_STENCIL_TEST);
  glStencilMask(0xFF);
  glDisable(GL_DEPTH_TEST);
  glDepthMask(GL_TRUE);
  glDepthFunc(GL_LESS);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  gl::BlendEquation(GL_FUNC_ADD);
  gl::BlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
  gl::BindVertexArray(0);
  gl::UseProgram(0);
  program_ = vao_ = array_buffer_ = framebuffer_ = texture_2d_ = texture_ms_ = UNKNOWN;
  state_known_ = false;
}

void GLDevice::use_program(Program program)
{
  const GLuint name = programs_[int(program)];
  if (program_ != name) {
    gl::UseProgram(name);
    program_ = name;
  }
}

void GLDevice::use_program_name(GLuint name)
{
  if (program_ != name) {
    gl::UseProgram(name);
    program_ = name;
  }
}

void GLDevice::bind_vertex_array(GLuint vao)
{
  if (vao_ != vao) {
    gl::BindVertexArray(vao);
    vao_ = vao;
  }
}

void GLDevice::bind_array_buffer(GLuint vbo)
{
  if (array_buffer_ != vbo) {
    gl::BindBuffer(GL_ARRAY_BUFFER, vbo);
    array_buffer_ = vbo;
  }
}

void GLDevice::bind_texture(GLenum kind, GLuint name)
{
  GLuint &bound = kind == GL_TEXTURE_2D ? texture_2d_ : texture_ms_;
  if (bound != name) {
    glBindTexture(kind, name);
    bound = name;
  }
}

void GLDevice::bind_framebuffer(GLuint framebuffer)
{
  if (framebuffer_ != framebuffer) {
    gl::BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    framebuffer_ = framebuffer;
  }
}

void GLDevice::set_state(const DrawState &state)
{
  const bool all = !state_known_;
  const DrawState &was = state_;
  if (all || state.write_color != was.write_color) {
    const GLboolean on = state.write_color ? GL_TRUE : GL_FALSE;
    glColorMask(on, on, on, on);
  }
  if (all || state.blend != was.blend) {
    gl::BlendEquation(state.blend == Blend::Max ? GL_MAX : GL_FUNC_ADD);
    if (state.blend == Blend::Multiply) {
      gl::BlendFuncSeparate(GL_ZERO, GL_SRC_COLOR, GL_ZERO, GL_SRC_ALPHA);
    }
    else if (state.blend == Blend::Glaze) {
      gl::BlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC1_ALPHA, GL_ONE, GL_ONE_MINUS_SRC1_ALPHA);
    }
    else if (state.blend == Blend::Replace) {
      gl::BlendFuncSeparate(GL_ONE, GL_ZERO, GL_ONE, GL_ZERO);
    }
    else if (state.blend == Blend::Atop) {
      gl::BlendFuncSeparate(GL_DST_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    }
    else if (all || was.blend == Blend::Multiply || was.blend == Blend::Glaze || was.blend == Blend::Replace ||
             was.blend == Blend::Atop)
    {
      gl::BlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }
  }
  const StencilState &s = state.stencil, &w = was.stencil;
  if (all || s.test != w.test) {
    if (s.test) {
      glEnable(GL_STENCIL_TEST);
    }
    else {
      glDisable(GL_STENCIL_TEST);
    }
  }
  if (all || s.compare != w.compare || s.ref != w.ref || s.read_mask != w.read_mask) {
    glStencilFunc(gl_compare(s.compare), GLint(s.ref), s.read_mask);
  }
  if (all || s.fail != w.fail || s.pass != w.pass || s.winding != w.winding || s.depth_fail != w.depth_fail) {
    if (s.winding) {
      gl::StencilOpSeparate(GL_FRONT, gl_op(s.fail), gl_op(s.depth_fail), GL_INCR_WRAP);
      gl::StencilOpSeparate(GL_BACK, gl_op(s.fail), gl_op(s.depth_fail), GL_DECR_WRAP);
    }
    else {
      glStencilOp(gl_op(s.fail), gl_op(s.depth_fail), gl_op(s.pass));
    }
  }
  if (all || s.write_mask != w.write_mask) {
    glStencilMask(s.write_mask);
  }
  /* Depth is written only with the test on (as Always, if that's all). */
  const bool depth_on = state.depth_test != Compare::Always || state.depth_write;
  const bool depth_was = was.depth_test != Compare::Always || was.depth_write;
  if (all || depth_on != depth_was) {
    if (depth_on) {
      glEnable(GL_DEPTH_TEST);
    }
    else {
      glDisable(GL_DEPTH_TEST);
    }
  }
  if (all || state.depth_test != was.depth_test) {
    glDepthFunc(gl_compare(state.depth_test));
  }
  if (all || state.depth_write != was.depth_write) {
    glDepthMask(state.depth_write ? GL_TRUE : GL_FALSE);
  }
  state_ = state;
  state_known_ = true;
}

void GLDevice::mark(const char *kind)
{
  if (!timing_ || kind == last_kind_ || !gl::QueryCounter) {
    return;
  }
  if (marks_.size() == queries_.size()) {
    const size_t more = std::max<size_t>(64, queries_.size());
    queries_.resize(queries_.size() + more);
    gl::GenQueries(GLsizei(more), queries_.data() + queries_.size() - more);
  }
  const GLuint query = queries_[marks_.size()];
  gl::QueryCounter(query, GL_TIMESTAMP);
  marks_.emplace_back(kind, query);
  last_kind_ = kind;
}

void GLDevice::add_call_time(const char *kind, std::chrono::steady_clock::time_point start)
{
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  for (CallTime &c : call_times_) {
    if (c.kind == kind) {
      c.ms += ms;
      c.calls++;
      return;
    }
  }
  call_times_.push_back({kind, ms, 1});
}

std::vector<Timing> GLDevice::timings()
{
  std::vector<Timing> out;
  const auto find = [&](const std::string &kind) -> Timing & {
    for (Timing &t : out) {
      if (t.kind == kind) {
        return t;
      }
    }
    out.push_back({kind});
    return out.back();
  };
  for (const CallTime &c : call_times_) {
    Timing &t = find(c.kind);
    t.cpu_ms += c.ms;
    t.calls += c.calls;
  }
  if (marks_.size() < 2) {
    return out;
  }
  std::vector<GLuint64> at(marks_.size());
  for (size_t i = 0; i < marks_.size(); i++) {
    gl::GetQueryObjectui64v(marks_[i].second, GL_QUERY_RESULT, &at[i]);
  }
  /* From each mark to the next is the GPU's time on that kind of draw (and any wait for the CPU before the next). */
  for (size_t i = 0; i + 1 < marks_.size(); i++) {
    find(marks_[i].first).gpu_ms += double(at[i + 1] - at[i]) / 1e6;
  }
  return out;
}

const char *GLDevice::kind_of(const Draw &d)
{
  const StencilState &s = d.state.stencil;
  switch (d.state.program) {
    case Program::Batch:
      return "batches";
    case Program::Brush:
      return d.state.write_color ? "stamps" : "mask shapes";
    case Program::BrushOrdered:
      return "ordered stamps";
    case Program::Media:
      return "media";
    case Program::Paint:
      return "paints";
    case Program::Composite:
    case Program::Run:
    case Program::FadeSamples:
    case Program::LineBlend:
    case Program::LayerBlend:
    case Program::GrainThrough:
    case Program::AlphaMask:
      return "composites";
    case Program::Stencil:
      return d.state.depth_write ? "mask depth" : "mask passes";
    case Program::Color:
      if (s.winding) {
        return "fill fans";
      }
      if (d.state.write_color) {
        return s.test && s.pass == StencilOp::Zero ? "fill covers" : "colour draws";
      }
      return s.pass == StencilOp::Zero && s.fail == StencilOp::Zero ? "fan clears" : "mask shapes";
  }
  return "other";
}

void GLDevice::draw(const Draw &d)
{
  if (d.count <= 0) {
    return;
  }
  const char *kind = kind_of(d);
  mark(kind);
  const auto call_start = timing_ ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();
  set_state(d.state);
  const bool paint = d.state.program == Program::Paint;
  if (paint) {
    use_program_name(paint_programs_[int(d.paint)]);
  }
  else {
    use_program(d.state.program);
  }
  const Uniforms &u = paint ? paint_uniforms_[int(d.paint)] : uniforms_[int(d.state.program)];
  if (paint) {
    if (u.paint >= 0) {
      gl::Uniform4fv(u.paint, PAINT_NUMBERS / 4, d.paint_numbers);
    }
    /* Units 5 and 6 aren't tracked: set, then back to unit 0, which bind_texture keeps. */
    gl::ActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_2D, d.paint_ramp ? textures_[d.paint_ramp.id].name : 0);
    gl::ActiveTexture(GL_TEXTURE6);
    glBindTexture(GL_TEXTURE_2D, d.paint_field ? textures_[d.paint_field.id].name : 0);
    gl::ActiveTexture(GL_TEXTURE0);
  }
  if (u.matrix >= 0) {
    const Transform2D &m = d.to_clip;
    const float matrix[9] = {m.a, m.b, 0.0f, m.c, m.d, 0.0f, m.tx, m.ty, 1.0f};
    gl::UniformMatrix3fv(u.matrix, 1, GL_FALSE, matrix);
  }
  if (u.opacity >= 0) {
    gl::Uniform1f(u.opacity, d.opacity);
  }
  if (u.depth >= 0) {
    gl::Uniform1f(u.depth, d.state.depth);
  }
  if (u.half_px >= 0) {
    gl::Uniform2f(u.half_px, 0.5f * float(viewport_[0]), 0.5f * float(viewport_[1]));
  }
  /* Images read by the pixel: a pixel of the bound target is that much further on in each (target_place). */
  const auto from = [&](GLint at, Texture texture, const int *shift = nullptr) {
    if (at >= 0) {
      const GLTexture *t = texture ? &textures_[texture.id] : nullptr;
      gl::Uniform2i(at, bound_origin_[0] - (t ? t->origin_x : 0) + (shift ? shift[0] : 0),
                    bound_origin_[1] - (t ? t->origin_y : 0) + (shift ? shift[1] : 0));
    }
  };
  from(u.from_source, d.texture, d.texture_shift);
  from(u.from_base, d.base, d.base_shift);
  from(u.from_line, d.line);
  from(u.from_ends, d.ends);
  if (u.origin >= 0) {
    gl::Uniform2i(u.origin, bound_origin_[0], bound_origin_[1]);
  }
  if (u.own_colors >= 0) {
    gl::Uniform1f(u.own_colors, float(d.own_colors));
  }
  if (u.alpha_test >= 0) {
    gl::Uniform1f(u.alpha_test, d.alpha_test);
  }
  if (u.flow >= 0) {
    gl::Uniform1f(u.flow, d.flow);
    gl::Uniform1f(u.build, d.build);
    gl::Uniform1f(u.glaze, d.glaze ? 1.0f : 0.0f);
    gl::Uniform1f(u.glaze_exact, d.glaze_exact ? 1.0f : 0.0f);
    if (d.glaze_exact && d.line) {
      /* Unit 2 isn't tracked either. */
      gl::ActiveTexture(GL_TEXTURE2);
      glBindTexture(GL_TEXTURE_2D, textures_[d.line.id].name);
      gl::ActiveTexture(GL_TEXTURE0);
    }
  }
  if (u.multiply >= 0) {
    gl::Uniform1f(u.multiply, d.multiply ? 1.0f : 0.0f);
  }
  if (u.grain_marks >= 0) {
    gl::Uniform1f(u.grain_marks, d.grain_marks ? 1.0f : 0.0f);
    gl::Uniform1f(u.grain_rank, d.grain_rank);
  }
  if (u.grain_place >= 0) {
    gl::Uniform3fv(u.grain_place, 2, d.grain_place);
    if (d.ends) {
      /* Unit 4 isn't tracked either. */
      gl::ActiveTexture(GL_TEXTURE4);
      glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, textures_[d.ends.id].name);
      gl::ActiveTexture(GL_TEXTURE0);
    }
  }
  if (u.traced_tip >= 0) {
    gl::Uniform1f(u.traced_tip, d.traced_tip ? 1.0f : 0.0f);
    gl::Uniform1f(u.tip_round, d.tip_inside ? 2.0f : d.tip_round ? 1.0f : 0.0f);
    gl::Uniform1f(u.tip_aa, float(d.tip_aa));
    gl::Uniform1f(u.tip_emphasised, d.tip_emphasised);
    gl::Uniform1f(u.tip_pixel, d.tip_pixel);
    gl::Uniform1f(u.tip_smooth, d.tip_smooth ? 1.0f : 0.0f);
    gl::Uniform1f(u.tip_finer, d.tip_finer);
    gl::Uniform1f(u.tip_halvings, float(d.tip_halvings));
  }
  if (u.grey >= 0) {
    gl::Uniform1f(u.grey, d.grey);
  }
  if (u.whole_levels >= 0) {
    gl::Uniform1f(u.whole_levels, d.whole_levels ? 1.0f : 0.0f);
  }
  if (u.pixel_exact >= 0) {
    gl::Uniform1f(u.pixel_exact, d.pixel_exact ? 1.0f : 0.0f);
  }
  if (u.shrink >= 0) {
    gl::Uniform2f(u.shrink, d.shrink[0], d.shrink[1]);
  }
  if (u.tint >= 0) {
    gl::Uniform4f(u.tint, d.tint[0], d.tint[1], d.tint[2], d.tint[3]);
  }
  if (u.slots >= 0 && d.slots) {
    gl::Uniform4fv(u.slots, GLsizei(d.slot_count * 2), d.slots);
  }
  if (d.texture) {
    const GLTexture &t = textures_[d.texture.id];
    bind_texture(t.kind, t.name);
  }
  if (u.grain_on >= 0 || u.grain_mode >= 0) {
    /* (GrainThrough has no u_grain_on: a location of -1 sets nothing.) */
    gl::Uniform1f(u.grain_on, d.grain ? 1.0f : 0.0f);
    if (d.grain) {
      gl::Uniform1f(u.grain_contrast, d.grain_contrast);
      gl::Uniform1f(u.grain_invert, d.grain_invert ? 1.0f : 0.0f);
      gl::Uniform1f(u.grain_mode, float(d.grain_mode));
      gl::Uniform1f(u.grain_brightness, d.grain_brightness);
      gl::Uniform1f(u.grain_levels, d.grain_levels ? 1.0f : 0.0f);
      gl::Uniform1f(u.grain_snap, float(d.grain_snap));
      gl::Uniform4f(u.grain_cell, d.grain_cell[0], d.grain_cell[1], d.grain_cell[2], d.grain_cell[3]);
      gl::Uniform1f(u.grain_emphasize, d.grain_emphasize ? 1.0f : 0.0f);
      gl::Uniform1f(u.grain_mean, d.grain_mean);
      /* Units 1 and 2 aren't tracked: set, then back to unit 0, which bind_texture keeps. */
      gl::ActiveTexture(GL_TEXTURE1);
      glBindTexture(GL_TEXTURE_2D, textures_[d.grain.id].name);
      if (d.line) {
        gl::ActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, textures_[d.line.id].name);
      }
      gl::ActiveTexture(GL_TEXTURE0);
    }
    gl::Uniform1f(u.grain_line, d.grain && d.line && !d.glaze_exact ? 1.0f : 0.0f);
  }
  if (u.page >= 0) {
    gl::Uniform4f(u.page, d.page[0], d.page[1], d.page[2], d.page[3]);
  }
  if (u.line_blend >= 0) {
    gl::Uniform1f(u.line_blend, float(d.line_blend));
    gl::Uniform1f(u.line_cap, d.line_cap);
    if (d.base) {
      /* Unit 3 isn't tracked either. */
      gl::ActiveTexture(GL_TEXTURE3);
      glBindTexture(GL_TEXTURE_2D, textures_[d.base.id].name);
      gl::ActiveTexture(GL_TEXTURE0);
    }
  }
  if (d.mesh) {
    bind_vertex_array(meshes_[d.mesh.id].vao);
  }
  else if (d.stream) {
    const GLMesh &stream = stream_[int(d.stream_layout)];
    bind_vertex_array(stream.vao);
    bind_array_buffer(stream.vbo);
    gl::BufferData(GL_ARRAY_BUFFER, GLsizeiptr(d.stream_bytes), d.stream, GL_STREAM_DRAW);
  }
  else {
    bind_vertex_array(empty_vao_);
  }
  const bool ordered = d.state.program == Program::BrushOrdered && d.line;
  if (ordered) {
    /* The line's image, read and written in place (image unit 0). */
    gl::BindImageTexture(0, textures_[d.line.id].name, 0, GL_FALSE, 0, GL_READ_WRITE, GL_RGBA16F);
  }
  if (d.indexed) {
    glDrawElements(GL_TRIANGLES, d.count, GL_UNSIGNED_INT,
                   reinterpret_cast<const void *>(size_t(d.first) * sizeof(uint32_t)));
  }
  else {
    glDrawArrays(GL_TRIANGLES, d.first, d.count);
  }
  if (ordered) {
    /* Its writes seen by whatever reads the image next: a copy, a texture, another such draw. */
    gl::MemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT |
                      GL_TEXTURE_UPDATE_BARRIER_BIT);
  }
  if (timing_) {
    add_call_time(kind, call_start);
  }
#ifdef __EMSCRIPTEN__
  /* The images it read let go of: a browser refuses a draw into an image still bound where its program could read it,
   * and these units keep theirs until another draw reads one (a line stamped in the image an earlier line's stamps were
   * read back from was missing from its first picture). */
  const auto unbind = [](bool on, GLenum unit, GLenum kind) {
    if (on) {
      gl::ActiveTexture(unit);
      glBindTexture(kind, 0);
    }
  };
  unbind(bool(d.line), GL_TEXTURE2, GL_TEXTURE_2D);
  unbind(bool(d.base), GL_TEXTURE3, GL_TEXTURE_2D);
  unbind(bool(d.ends), GL_TEXTURE4, GL_TEXTURE_2D_MULTISAMPLE);
  gl::ActiveTexture(GL_TEXTURE0);
#endif
}

Mesh GLDevice::make_mesh(Layout layout, const void *data, size_t bytes, const uint32_t *indices,
                         size_t index_count)
{
  OANIM_PROFILE("make_mesh");
  g_meshes_made++;
  g_mesh_bytes += int64_t(bytes) + int64_t(index_count * sizeof(uint32_t));
  g_mesh_buffers += indices && index_count > 0 ? 2 : 1;
  g_layout_bytes[std::min(int(layout), 3)] += int64_t(bytes);
  GLMesh mesh;
  gl::GenVertexArrays(1, &mesh.vao);
  gl::GenBuffers(1, &mesh.vbo);
  bind_vertex_array(mesh.vao);
  bind_array_buffer(mesh.vbo);
  gl::BufferData(GL_ARRAY_BUFFER, GLsizeiptr(bytes), data, GL_STATIC_DRAW);
  layout_attributes(layout);
  if (indices && index_count > 0) {
    /* Part of the vertex array's state, as it is bound. */
    gl::GenBuffers(1, &mesh.ebo);
    gl::BindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh.ebo);
    gl::BufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(index_count * sizeof(uint32_t)), indices, GL_STATIC_DRAW);
  }
  return Mesh{meshes_.add(mesh)};
}

namespace {
/* A mesh's GL objects let go of (free_mesh), deleted a few each frame (meshes_delete_some). */
struct MeshLater {
  void *context = nullptr;
  GLuint vao = 0, vbo = 0, ebo = 0;
};
std::vector<MeshLater> &meshes_later()
{
  static std::vector<MeshLater> list;
  return list;
}
}  // namespace

void GLDevice::free_mesh(Mesh &mesh)
{
  if (!mesh) {
    return;
  }
  OANIM_PROFILE("free_mesh");
  GLMesh &m = meshes_[mesh.id];
  if (vao_ == m.vao) {
    vao_ = UNKNOWN;
  }
  if (array_buffer_ == m.vbo) {
    array_buffer_ = UNKNOWN;
  }
  /* Deleted after the frame is shown, a little at a time (spares_tidy): a zoom's rest let go of a whole zoom's
   * drawings in its frame, 9.7 ms of deletes in a test rig's. */
  meshes_later().push_back({gl_context(), m.vao, m.vbo, m.ebo});
  meshes_.remove(mesh.id);
  mesh = Mesh();
}

/* Meshes let go of (free_mesh) deleted on the current context, for up to MESH_DELETE_MS a call. */
static void meshes_delete_some()
{
  constexpr double MESH_DELETE_MS = 1.0;
  std::vector<MeshLater> &list = meshes_later();
  if (list.empty()) {
    return;
  }
  OANIM_PROFILE("meshes_delete");
  void *context = gl_context();
  const auto start = std::chrono::steady_clock::now();
  size_t kept = 0;
  bool time_left = true;
  for (size_t i = 0; i < list.size(); i++) {
    const MeshLater &m = list[i];
    if (time_left && m.context == context) {
      gl::DeleteVertexArrays(1, &m.vao);
      gl::DeleteBuffers(1, &m.vbo);
      if (m.ebo) {
        gl::DeleteBuffers(1, &m.ebo);
      }
      /* (Checked every few: the clock costs more than a delete.) */
      if ((i & 15) == 15) {
        time_left = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() <
                    MESH_DELETE_MS;
      }
      continue;
    }
    list[kept++] = m;
  }
  list.resize(kept);
}

int meshes_waiting()
{
  return int(meshes_later().size());
}

Texture GLDevice::make_texture(bool repeat, bool sharp)
{
  GLTexture t;
  t.repeat = repeat;
  t.sharp = sharp;
  glGenTextures(1, &t.name);
  return Texture{textures_.add(t)};
}

void GLDevice::upload_texture(Texture texture, int width, int height, const uint8_t *rgba)
{
  GLTexture &t = textures_[texture.id];
  bind_texture(GL_TEXTURE_2D, t.name);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  if (t.width != width || t.height != height) {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    t.width = width;
    t.height = height;
    memory_held_set(t.name, false, "textures", int64_t(width) * height * 4 * (t.sharp ? 3 : 4) / 3);
  }
  else {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  }
  if (t.sharp) {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  }
  else {
    gl::GenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  }
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  const GLint wrap = t.repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE;
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
}

void GLDevice::upload_texture_half(Texture texture, int width, int height, const uint16_t *rgba)
{
  GLTexture &t = textures_[texture.id];
  bind_texture(GL_TEXTURE_2D, t.name);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
  /* Its storage made once with all its levels (immutable): one made a level at a time is made again whole by each
   * GenerateMipmap, milliseconds a tile on NVIDIA, which painted tiles paid one by one (a long line finished at once). */
  if (t.width != width || t.height != height) {
    if (t.width != 0) {
      memory_held_set(t.name, false, nullptr, 0);
      glDeleteTextures(1, &t.name);
      texture_2d_ = 0;
      glGenTextures(1, &t.name);
      bind_texture(GL_TEXTURE_2D, t.name);
    }
    int levels = 1;
    while ((std::max(width, height) >> levels) > 0) {
      levels++;
    }
    gl::texture_storage(levels, GL_RGBA16F, width, height);
    memory_held_set(t.name, false, "painted tiles", int64_t(width) * height * 8 * 4 / 3);
    t.width = width;
    t.height = height;
  }
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_HALF_FLOAT, rgba);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  gl::GenerateMipmap(GL_TEXTURE_2D);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  const GLint wrap = t.repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE;
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
}

void GLDevice::upload_texture_float(Texture texture, int width, int height, int channels, const float *data)
{
  GLTexture &t = textures_[texture.id];
  bind_texture(GL_TEXTURE_2D, t.name);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  const GLenum format = channels == 1 ? GL_RED : GL_RGBA;
  const GLint internal = channels == 1 ? GL_R32F : GL_RGBA32F;
  if (t.width != width || t.height != height || t.channels != channels) {
    glTexImage2D(GL_TEXTURE_2D, 0, internal, width, height, 0, format, GL_FLOAT, data);
    t.width = width;
    t.height = height;
    t.channels = channels;
    memory_held_set(t.name, false, "paints", int64_t(width) * height * 4 * channels);
  }
  else if (data) {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, format, GL_FLOAT, data);
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  /* Read whole (texelFetch): no mipmaps, or the texture would be incomplete. */
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

void GLDevice::paint_field(const PaintField &f)
{
  const GLuint program = field_programs_[int(f.kind)];
  if (!program || !f.out || !f.pieces || f.width <= 0 || f.height <= 0) {
    return;
  }
  mark("paint fields");
  /* Its storage: one channel of floats, only ever grown (by 256 nodes at a time): the lattice's size changes with
   * every zoom, and storage made again under a texture the card still reads stalled the zoom 150-450 ms (a test rig's
   * masked eye gradients). The paint reads the lattice's own size from its numbers, not the texture's. */
  {
    GLTexture &t = textures_[f.out.id];
    const auto up = [](int have, int need) { return have >= need ? have : (need + 255) / 256 * 256; };
    const int w = up(t.channels == 1 ? t.width : 0, f.width), h = up(t.channels == 1 ? t.height : 0, f.height);
    upload_texture_float(f.out, w, h, 1, nullptr);
  }
  use_program_name(program);
  const Uniforms &u = field_uniforms_[int(f.kind)];
  if (u.paint >= 0) {
    gl::Uniform4fv(u.paint, PAINT_NUMBERS / 4, f.numbers);
  }
  if (u.size >= 0) {
    const GLint size[2] = {f.width, f.height};
    gl::Uniform2iv(u.size, 1, size);
  }
  gl::ActiveTexture(GL_TEXTURE7);
  glBindTexture(GL_TEXTURE_2D, textures_[f.pieces.id].name);
  gl::ActiveTexture(GL_TEXTURE0);
  gl::BindImageTexture(0, textures_[f.out.id].name, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32F);
  gl::DispatchCompute(GLuint((f.width + 7) / 8), GLuint((f.height + 7) / 8), 1);
  /* Its writes seen by the draws that read it as a texture. */
  gl::MemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
}

void GLDevice::free_texture(Texture &texture)
{
  if (!texture) {
    return;
  }
  GLTexture &t = textures_[texture.id];
  if (texture_2d_ == t.name || texture_ms_ == t.name) {
    texture_2d_ = texture_ms_ = UNKNOWN;
  }
  memory_held_set(t.name, false, nullptr, 0);
  glDeleteTextures(1, &t.name);
  textures_.remove(texture.id);
  texture = Texture();
}

static uint64_t steady_ns()
{
  return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}

/* When deletes_hold was last called (0: never). */
static uint64_t g_deletes_held_ns = 0;

static bool deletes_held_now()
{
  return g_deletes_held_ns != 0 && steady_ns() - g_deletes_held_ns < uint64_t(DELETES_QUIET * 1e9);
}

void deletes_hold()
{
  g_deletes_held_ns = steady_ns();
}

namespace {
/* A delete waiting for deletes to be no longer held, on the context it was asked on, and what it frees. */
struct DeleteLater {
  void *context = nullptr;
  std::function<void()> run;
  int64_t bytes = 0;
};
}  // namespace

static std::vector<DeleteLater> &deletes_later()
{
  static std::vector<DeleteLater> list;
  return list;
}

/* What a GL object holds (memory_held_set), 0 when not counted. */
static int64_t memory_held_bytes(unsigned int name, bool renderbuffer)
{
  const auto found = g_held.find(uint64_t(name) | (renderbuffer ? uint64_t(1) << 32 : 0));
  return found == g_held.end() ? 0 : found->second.second;
}

/* `run` (GL objects deleted, freeing `bytes`) now, or, while deletes are held, once they aren't (spares_trim, one at a
 * time). */
static void delete_when_quiet(std::function<void()> run, int64_t bytes)
{
  void *context = gl_context();
  if (!context || !deletes_held_now()) {
    run();
    return;
  }
  deletes_later().push_back({context, std::move(run), bytes});
}

int deletes_waiting()
{
  return int(deletes_later().size());
}

int64_t deletes_waiting_bytes()
{
  int64_t bytes = 0;
  for (const DeleteLater &later : deletes_later()) {
    bytes += later.bytes;
  }
  return bytes;
}

void texture_delete(unsigned int name)
{
  if (name == 0) {
    return;
  }
  delete_when_quiet([name] {
    memory_held_set(name, false, nullptr, 0);
    const GLuint n = name;
    glDeleteTextures(1, &n);
  }, memory_held_bytes(name, false));
}

DepthStencil GLDevice::make_depth_stencil(int width, int height, int samples)
{
  GLuint buffer = 0;
  gl::GenRenderbuffers(1, &buffer);
  gl::BindRenderbuffer(GL_RENDERBUFFER, buffer);
  gl::RenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, width, height);
  memory_held_set(buffer, true, "depth and stencil", int64_t(width) * height * 4 * std::max(samples, 1));
  return DepthStencil{depth_stencils_.add(buffer)};
}

void GLDevice::free_depth_stencil(DepthStencil &depth_stencil)
{
  if (!depth_stencil) {
    return;
  }
  const GLuint buffer = depth_stencils_[depth_stencil.id];
  delete_when_quiet([buffer] {
    memory_held_set(buffer, true, nullptr, 0);
    gl::DeleteRenderbuffers(1, &buffer);
  }, memory_held_bytes(buffer, true));
  depth_stencils_.remove(depth_stencil.id);
  depth_stencil = DepthStencil();
}

namespace {
/* A depth-stencil buffer targets borrow (depth_take): of `samples` a pixel, on `context`, `width` by `height`. */
struct DepthSlot {
  void *context = nullptr;
  int samples = 0, width = 0, height = 0;
  GLuint name = 0;
  bool busy = false;
  uint64_t used_ns = 0;
};
}  // namespace

static bool g_depth_slots_on = true;

/* Never shortened, so a target's slot number holds while it keeps it. */
static std::vector<DepthSlot> &depth_slots()
{
  static std::vector<DepthSlot> list;
  return list;
}

void depth_slots_set(bool on)
{
  g_depth_slots_on = on;
}

bool depth_slots_on()
{
  return g_depth_slots_on;
}

std::vector<DepthSlotHeld> depth_slots_held()
{
  std::vector<DepthSlotHeld> out;
  const uint64_t now = steady_ns();
  for (const DepthSlot &s : depth_slots()) {
    out.push_back({s.width, s.height, s.samples, s.busy, s.used_ns ? double(now - s.used_ns) * 1e-9 : 0.0});
  }
  return out;
}

void GLDevice::depth_take(GLTarget &t)
{
  if (!t.borrows_depth || t.slot >= 0) {
    return;
  }
  void *context = gl_context();
  std::vector<DepthSlot> &slots = depth_slots();
  const int w = t.stored_width, h = t.stored_height;
  /* The smallest free one that fits; else the biggest free one, grown (the least made new); else a new one. */
  int best = -1;
  bool best_fits = false;
  int64_t best_pixels = 0;
  for (size_t i = 0; i < slots.size(); i++) {
    const DepthSlot &s = slots[i];
    if (s.busy || s.context != context || s.samples != t.sample_count) {
      continue;
    }
    const bool fits = s.width >= w && s.height >= h;
    const int64_t pixels = int64_t(s.width) * s.height;
    if (best < 0 || (fits && !best_fits) || (fits && best_fits && pixels < best_pixels) ||
        (!fits && !best_fits && pixels > best_pixels))
    {
      best = int(i);
      best_fits = fits;
      best_pixels = pixels;
    }
  }
  if (best < 0) {
    DepthSlot s;
    s.context = context;
    s.samples = t.sample_count;
    gl::GenRenderbuffers(1, &s.name);
    slots.push_back(s);
    best = int(slots.size()) - 1;
  }
  DepthSlot &s = slots[size_t(best)];
  if (s.width < w || s.height < h) {
    /* Grown each way to the most asked of it, a step at a time: a zoom's rests at sizes between take it as it is. */
    OANIM_PROFILE("depth_slot_grow");
    const auto up = [](int v) { return (std::max(v, 1) + TARGET_STEP - 1) / TARGET_STEP * TARGET_STEP; };
    s.width = up(std::max(s.width, w));
    s.height = up(std::max(s.height, h));
    gl::BindRenderbuffer(GL_RENDERBUFFER, s.name);
    gl::RenderbufferStorageMultisample(GL_RENDERBUFFER, s.samples, GL_DEPTH24_STENCIL8, s.width, s.height);
    const int64_t bytes = int64_t(s.width) * s.height * 4 * std::max(s.samples, 1);
    memory_held_set(s.name, true, "depth slots", bytes);
    g_targets.slots_grown++;
    g_targets.slots_grown_bytes += bytes;
  }
  s.busy = true;
  t.slot = best;
  /* Attached once; a slot grown keeps its name, so targets it was attached to take its new storage. */
  if (t.depth_stencil != s.name) {
    const GLuint was = framebuffer_;
    gl::BindFramebuffer(GL_FRAMEBUFFER, t.draw_framebuffer);
    gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, s.name);
    gl::BindFramebuffer(GL_FRAMEBUFFER, was == UNKNOWN ? 0 : was);
    framebuffer_ = was == UNKNOWN ? 0 : was;
    t.depth_stencil = s.name;
  }
}

void GLDevice::depth_give(GLTarget &t)
{
  if (t.slot < 0) {
    return;
  }
  DepthSlot &s = depth_slots()[size_t(t.slot)];
  s.busy = false;
  s.used_ns = steady_ns();
  t.slot = -1;
}

void GLDevice::target_depth_give(Target target)
{
  if (target) {
    depth_give(targets_[target.id]);
  }
}

/* A slot unused for DEPTH_SLOT_IDLE seconds made a pixel big (its name kept: targets it is attached to grow it again
 * as they take it), one a call, when deletes aren't held. */
static bool depth_slots_trim(void *context, uint64_t now)
{
  for (DepthSlot &s : depth_slots()) {
    if (!s.busy && s.context == context && s.width > 1 && now - s.used_ns > uint64_t(DEPTH_SLOT_IDLE * 1e9)) {
      OANIM_PROFILE("depth_slot_trim");
      s.width = s.height = 1;
      gl::BindRenderbuffer(GL_RENDERBUFFER, s.name);
      gl::RenderbufferStorageMultisample(GL_RENDERBUFFER, s.samples, GL_DEPTH24_STENCIL8, 1, 1);
      memory_held_set(s.name, true, "depth slots", int64_t(4) * std::max(s.samples, 1));
      return true;
    }
  }
  return false;
}

/* Whether the framebuffer bound can be drawn into. In a browser the question waits for everything sent to the GPU so far
 * (a line being drawn stalled 30 ms each time it outgrew its images), and the answer goes by the kind of images, not
 * their size: there each kind (`kind`, its bits) is asked about once. */
static bool framebuffer_whole(uint32_t kind)
{
#ifdef __EMSCRIPTEN__
  static std::set<uint32_t> whole;
  if (whole.count(kind)) {
    return true;
  }
  if (gl::CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
    return false;
  }
  whole.insert(kind);
  return true;
#else
  (void)kind;
  return gl::CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
#endif
}

Target GLDevice::make_target(const TargetDesc &desc)
{
  /* 0 samples asks for a plain (not multisampled) buffer. */
  const int samples = desc.samples > 1 ? desc.samples : 0;
  const bool color_texture = samples > 0 && desc.sample_texture && caps_.sample_textures;
  const bool borrows = !desc.depth_stencil && g_depth_slots_on;
  const bool direct = desc.direct && samples == 0 && desc.resolved;
  if (!desc.depth_stencil) {
    std::vector<SpareTarget> &list = spares();
    const int found = spare_find(desc.width, desc.height, samples, desc.float_color, color_texture || direct, desc.resolved,
                                 desc.loose, borrows);
    if (found >= 0) {
      SpareTarget spare = list[size_t(found)];
      list.erase(list.begin() + found);
      GLTarget t = spare.t;
      t.width = desc.width;
      t.height = desc.height;
      t.origin_x = t.origin_y = t.frame_width = t.frame_height = 0;
      spare.samples.origin_x = spare.samples.origin_y = 0;
      spare.resolved.origin_x = spare.resolved.origin_y = 0;
      t.samples = t.color_texture ? Texture{textures_.add(spare.samples)} : Texture();
      t.resolved = t.resolve_framebuffer ? Texture{textures_.add(spare.resolved)} : Texture();
      target_held(t, t.color_texture ? &spare.samples : nullptr, t.resolve_framebuffer ? &spare.resolved : nullptr,
                  nullptr);
      return Target{targets_.add(t)};
    }
  }
  GLTarget t;
  t.width = desc.width;
  t.height = desc.height;
  /* Rounded up, so a renderer a little bigger (a view a pixel wider) can take it when it is let go of. */
  const auto up = [](int v) { return (std::max(v, 1) + TARGET_STEP - 1) / TARGET_STEP * TARGET_STEP; };
  t.stored_width = desc.loose && !desc.depth_stencil ? up(desc.width) : std::max(desc.stored_width, desc.width);
  t.stored_height = desc.loose && !desc.depth_stencil ? up(desc.height) : std::max(desc.stored_height, desc.height);
  if (desc.loose && !desc.depth_stencil) {
    spares_outgrow(t.stored_width, t.stored_height, samples, desc.float_color, color_texture || direct, desc.resolved,
                   borrows);
  }
  t.sample_count = samples;
  t.float_color = desc.float_color;
  const int w = t.stored_width, h = t.stored_height;
  const GLenum color_format = desc.float_color ? GL_RGBA16F : GL_RGBA8;
  t.color_texture = color_texture;
  t.direct = direct;
  if (t.direct) {
    /* (Its image made below, `resolved`.) */
  }
  else if (t.color_texture) {
    GLTexture color;
    color.kind = GL_TEXTURE_2D_MULTISAMPLE;
    color.of_target = true;
    color.width = w;
    color.height = h;
    glGenTextures(1, &color.name);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, color.name);
    gl::TexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, samples, color_format, w, h, GL_TRUE);
    memory_held_set(color.name, false, "multisampled targets",
                    int64_t(w) * h * color_bytes(desc.float_color) * samples);
    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
    texture_ms_ = 0;
    t.color = color.name;
    t.samples = Texture{textures_.add(color)};
  }
  else {
    gl::GenRenderbuffers(1, &t.color);
    gl::BindRenderbuffer(GL_RENDERBUFFER, t.color);
    gl::RenderbufferStorageMultisample(GL_RENDERBUFFER, samples, color_format, w, h);
    memory_held_set(t.color, true, samples > 0 ? "multisampled targets" : "plain targets",
                    int64_t(w) * h * color_bytes(desc.float_color) * std::max(samples, 1));
  }
  t.own_depth_stencil = !desc.depth_stencil && !borrows;
  t.borrows_depth = borrows;
  if (t.own_depth_stencil) {
    gl::GenRenderbuffers(1, &t.depth_stencil);
    gl::BindRenderbuffer(GL_RENDERBUFFER, t.depth_stencil);
    gl::RenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, w, h);
    memory_held_set(t.depth_stencil, true, "depth and stencil",
                    int64_t(w) * h * 4 * std::max(samples, 1));
  }
  else if (desc.depth_stencil) {
    t.depth_stencil = depth_stencils_[desc.depth_stencil.id];
  }
  const GLuint was = framebuffer_;
  const uint32_t kind = uint32_t(samples) << 4 | uint32_t(t.depth_stencil != 0) << 3 | uint32_t(t.color_texture) << 2 |
                        uint32_t(desc.float_color) << 1;
  gl::GenFramebuffers(1, &t.draw_framebuffer);
  gl::BindFramebuffer(GL_FRAMEBUFFER, t.draw_framebuffer);
  if (t.color_texture) {
    gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE, t.color, 0);
  }
  else if (!t.direct) {
    gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, t.color);
  }
  if (t.depth_stencil) {
    gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, t.depth_stencil);
  }
  if (!t.direct && !framebuffer_whole(kind)) {
    report(ReportType::Error, desc.resolved ? "Could not create a multisampled image for drawing" :
                                              "Could not create an image for a run of layers");
  }
  if (desc.resolved) {
    GLTexture image;
    image.of_target = true;
    image.width = w;
    image.height = h;
    glGenTextures(1, &image.name);
    glBindTexture(GL_TEXTURE_2D, image.name);
    texture_2d_ = image.name;
    glTexImage2D(GL_TEXTURE_2D, 0, color_format, w, h, 0, GL_RGBA,
                 desc.float_color ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE, nullptr);
    memory_held_set(image.name, false, "resolved targets",
                    int64_t(w) * h * color_bytes(desc.float_color));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl::GenFramebuffers(1, &t.resolve_framebuffer);
    gl::BindFramebuffer(GL_FRAMEBUFFER, t.resolve_framebuffer);
    gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image.name, 0);
    /* (An image alone, or with `kind`'s depth and stencil beside it: kinds of their own.) */
    if (!framebuffer_whole(1u << 16 | uint32_t(desc.float_color))) {
      report(ReportType::Error, "Could not create an offscreen image for drawing");
    }
    if (t.direct) {
      gl::BindFramebuffer(GL_FRAMEBUFFER, t.draw_framebuffer);
      gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image.name, 0);
      if (!framebuffer_whole(1u << 17 | kind)) {
        report(ReportType::Error, "Could not create an image to draw straight into");
      }
    }
    t.resolved = Texture{textures_.add(image)};
  }
  /* What was bound stays bound. */
  gl::BindFramebuffer(GL_FRAMEBUFFER, was == UNKNOWN ? 0 : was);
  framebuffer_ = was == UNKNOWN ? 0 : was;
  g_targets.made++;
  g_targets.made_bytes += target_bytes(t);
  return Target{targets_.add(t)};
}

std::vector<GLDevice::SpareTarget> &GLDevice::spares()
{
  static std::vector<SpareTarget> list;
  return list;
}

int64_t GLDevice::target_bytes(const GLTarget &t)
{
  const int64_t pixels = int64_t(t.stored_width) * t.stored_height;
  const int64_t each = std::max(t.sample_count, 1);
  int64_t bytes = t.direct ? 0 : pixels * color_bytes(t.float_color) * each;
  if (t.own_depth_stencil) {
    bytes += pixels * 4 * each;
  }
  if (t.resolve_framebuffer) {
    bytes += pixels * color_bytes(t.float_color);
  }
  return bytes;
}

/* Its GL objects counted under their kinds, or all under `kind` (a spare's). */
void GLDevice::target_held(const GLTarget &t, const GLTexture *samples, const GLTexture *resolved, const char *kind)
{
  const int64_t pixels = int64_t(t.stored_width) * t.stored_height;
  const int64_t each = std::max(t.sample_count, 1);
  const char *colour = t.sample_count > 0 ? "multisampled targets" : "plain targets";
  if (samples) {
    memory_held_set(samples->name, false, kind ? kind : colour, pixels * color_bytes(t.float_color) * each);
  }
  else if (!t.direct) {
    memory_held_set(t.color, true, kind ? kind : colour, pixels * color_bytes(t.float_color) * each);
  }
  if (t.own_depth_stencil) {
    memory_held_set(t.depth_stencil, true, kind ? kind : "depth and stencil", pixels * 4 * each);
  }
  if (resolved) {
    memory_held_set(resolved->name, false, kind ? kind : "resolved targets", pixels * color_bytes(t.float_color));
  }
}

void GLDevice::spare_delete(SpareTarget &spare)
{
  OANIM_PROFILE("spare_delete");
  GLTarget &t = spare.t;
  g_targets.deleted++;
  g_targets.deleted_bytes += spare.bytes;
  gl::DeleteFramebuffers(1, &t.draw_framebuffer);
  if (t.resolve_framebuffer) {
    gl::DeleteFramebuffers(1, &t.resolve_framebuffer);
    memory_held_set(spare.resolved.name, false, nullptr, 0);
    glDeleteTextures(1, &spare.resolved.name);
  }
  if (t.color_texture) {
    memory_held_set(spare.samples.name, false, nullptr, 0);
    glDeleteTextures(1, &spare.samples.name);
  }
  else if (!t.direct) {
    memory_held_set(t.color, true, nullptr, 0);
    gl::DeleteRenderbuffers(1, &t.color);
  }
  if (t.own_depth_stencil) {
    memory_held_set(t.depth_stencil, true, nullptr, 0);
    gl::DeleteRenderbuffers(1, &t.depth_stencil);
  }
}

/* Spares let go of more than a moment ago, the oldest first, while they hold more than SPARE_MOST_BYTES: the scratch
 * images of the biggest render or two, which the views' renderers take in turn. (Each renderer kept its own, four
 * views and their stand-ins some 3 GB of an 8 GB card, the driver moving images out to make room.) Half what it was
 * before spares borrowed their depth-stencil (depth slots): a set of colour images alone. */
static constexpr int64_t SPARE_MOST_BYTES = int64_t(512) << 20;
static constexpr uint64_t SPARE_KEPT_NS = 2'000'000'000;
/* How many times the pixels a render needs a spare it takes may have. */
static constexpr double SPARE_MOST_BIGGER = 4.5;
/* Spares deleted one at a time, this long apart at least: a zoom's rest at a new size let go of a whole set (some 2 GB
 * at once in a test rig, zoomed out past the camera), deleted on one frame with the driver taking 50 to 70 ms. */
static constexpr uint64_t SPARE_DELETE_APART_NS = 10'000'000;
/* While deletes are held (deletes_hold), spares go only past this many bytes: a long while of zooming makes a set of
 * images at each rest's new size, and those the card can't hold it moves out, a stall of its own. (Halved with
 * SPARE_MOST_BYTES.) */
static constexpr int64_t SPARE_HELD_MOST_BYTES = int64_t(1024) << 20;
/* While deletes are held, the deletes waiting go past this many bytes only by the one let go of last: past it the oldest
 * is deleted anyway, one at a time. A long zoom with no rest let go of a canvas-sized image about once a second (a
 * layer run's, a test rig), each waiting, 72 of them 4.4 GB after 45 s, the card moving images out and every frame
 * slower (gaps of 300 to 630 ms); deleting one is a few milliseconds against that. */
static constexpr int64_t DELETES_HELD_MOST_BYTES = int64_t(256) << 20;
/* (spare_budget_set: changed only to measure.) */
static int64_t g_spare_most = SPARE_MOST_BYTES, g_spare_held_most = SPARE_HELD_MOST_BYTES;
static int64_t g_deletes_held_most = DELETES_HELD_MOST_BYTES;
static bool g_spares_outgrow = true;
static bool g_spare_fit_stored = true;

void spare_budget_set(const SpareBudget &budget)
{
  g_spare_most = budget.most;
  g_spare_held_most = budget.held_most;
  g_deletes_held_most = budget.waiting_most;
  g_spares_outgrow = budget.outgrow;
  g_spare_fit_stored = budget.fit_stored;
}

SpareBudget spare_budget()
{
  return {g_spare_most, g_spare_held_most, g_spares_outgrow, g_deletes_held_most, g_spare_fit_stored};
}

void GLDevice::spares_trim()
{
  std::vector<SpareTarget> &list = spares();
  void *context = gl_context();
  int64_t held = 0;
  for (const SpareTarget &spare : list) {
    held += spare.bytes;
  }
  const uint64_t now = steady_ns();
  static uint64_t deleted_ns = 0;
  const bool hold = deletes_held_now();
  /* What waited for a quiet moment, one at a time. */
  std::vector<DeleteLater> &later = deletes_later();
  /* Held, they go only past their budget: the oldest, until under it (a render at a new size lets go of several at
   * once, a run's image and its depth-stencil each; one a frame let them run to twice the budget). */
  if (hold && g_deletes_held_most > 0) {
    int64_t waiting = 0;
    for (const DeleteLater &d : later) {
      waiting += d.context == context ? d.bytes : 0;
    }
    for (size_t i = 0; i < later.size() && waiting > g_deletes_held_most;) {
      if (later[i].context != context) {
        i++;
        continue;
      }
      OANIM_PROFILE("delete_later");
      waiting -= later[i].bytes;
      const std::function<void()> run = std::move(later[i].run);
      later.erase(later.begin() + ptrdiff_t(i));
      run();
      deleted_ns = now;
    }
  }
  if (!hold && now - deleted_ns >= SPARE_DELETE_APART_NS) {
    for (size_t i = 0; i < later.size(); i++) {
      if (later[i].context == context) {
        OANIM_PROFILE("delete_later");
        const std::function<void()> run = std::move(later[i].run);
        later.erase(later.begin() + ptrdiff_t(i));
        run();
        deleted_ns = now;
        break;
      }
    }
  }
  if (!hold && now - deleted_ns >= SPARE_DELETE_APART_NS && depth_slots_trim(context, now)) {
    deleted_ns = now;
  }
  while (held > (hold ? g_spare_held_most : g_spare_most) && now - deleted_ns >= SPARE_DELETE_APART_NS) {
    int oldest = -1;
    for (size_t i = 0; i < list.size(); i++) {
      if (list[i].context == context && now - list[i].freed_ns > SPARE_KEPT_NS &&
          (oldest < 0 || list[i].freed_ns < list[size_t(oldest)].freed_ns))
      {
        oldest = int(i);
      }
    }
    if (oldest < 0) {
      break;
    }
    held -= list[size_t(oldest)].bytes;
    spare_delete(list[size_t(oldest)]);
    list.erase(list.begin() + oldest);
    deleted_ns = now;
  }
}

void spares_tidy()
{
  GLDevice::spares_trim();
  meshes_delete_some();
}

std::vector<SpareHeld> spares_held()
{
  std::vector<SpareHeld> out;
  const uint64_t now = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                    std::chrono::steady_clock::now().time_since_epoch())
                                    .count());
  for (const GLDevice::SpareTarget &spare : GLDevice::spares()) {
    out.push_back({spare.t.stored_width, spare.t.stored_height, spare.t.sample_count, spare.t.float_color,
                   spare.bytes, double(now - spare.freed_ns) * 1e-9});
  }
  return out;
}

/* A new loose image grown each way to the size of the spares of its kind it outgrew (too small one way, not much
 * smaller in all: a zoom that rests on a wider canvas and then a taller one takes that one image again rather than
 * making a third), and those spares the first to go. A long zoom on a test rig left a spare of each rest's size,
 * 1280x1024 up to 3584x2560, all of one kind. */
static constexpr double SPARE_GROWN_MOST = 2.0;

void GLDevice::spares_outgrow(int &width, int &height, int samples, bool float_color, bool color_texture,
                              bool resolved, bool borrows_depth)
{
  if (!g_spares_outgrow) {
    return;
  }
  void *context = gl_context();
  const int64_t asked = int64_t(width) * height;
  for (SpareTarget &spare : spares()) {
    const GLTarget &t = spare.t;
    if (spare.context != context || t.sample_count != samples || t.float_color != float_color ||
        (t.color_texture || t.direct) != color_texture || (t.resolve_framebuffer != 0) != resolved ||
        t.borrows_depth != borrows_depth || (t.stored_width >= width && t.stored_height >= height))
    {
      continue;
    }
    const int w = std::max(width, t.stored_width), h = std::max(height, t.stored_height);
    if (double(w) * double(h) <= SPARE_GROWN_MOST * double(asked)) {
      width = w;
      height = h;
      spare.freed_ns = 0;
    }
  }
}

bool GLDevice::spare_fits(size_t i, int width, int height, int samples, bool float_color, bool color_texture,
                          bool resolved, bool loose, bool borrows_depth)
{
  const SpareTarget &spare = spares()[i];
  const GLTarget &t = spare.t;
  if (spare.context != gl_context() || t.sample_count != samples || t.float_color != float_color ||
      (t.color_texture || t.direct) != color_texture || (t.resolve_framebuffer != 0) != resolved || t.borrows_depth != borrows_depth)
  {
    return false;
  }
  /* Any as big each way, not too much bigger (a thumbnail's render taking a view's images): one set made for the
   * biggest view serves the others and their stand-ins, which draw only in their own part of it. */
  const int64_t pixels = int64_t(t.stored_width) * t.stored_height;
  /* Measured against the size a new one would be stored at (rounded up to TARGET_STEP): a line's 64 by 64 image is
   * stored 256 by 256, 16 times its pixels, and against the size asked no spare of its own kind ever fitted it again;
   * zoomed in on a test rig's face every render made its small lines' images anew, 240 in 60 wheel ticks. */
  const auto up = [](int v) { return double((std::max(v, 1) + TARGET_STEP - 1) / TARGET_STEP * TARGET_STEP); };
  return loose ? t.stored_width >= width && t.stored_height >= height &&
                     double(pixels) <= SPARE_MOST_BIGGER * (g_spare_fit_stored ? up(width) * up(height) :
                                                                                 double(std::max(width, 1)) *
                                                                                     double(std::max(height, 1))) :
                 t.stored_width == width && t.stored_height == height;
}

int GLDevice::spare_find(int width, int height, int samples, bool float_color, bool color_texture, bool resolved,
                         bool loose, bool borrows_depth)
{
  const std::vector<SpareTarget> &list = spares();
  int best = -1;
  int64_t best_pixels = 0;
  for (size_t i = 0; i < list.size(); i++) {
    if (!spare_fits(i, width, height, samples, float_color, color_texture, resolved, loose, borrows_depth)) {
      continue;
    }
    const int64_t pixels = int64_t(list[i].t.stored_width) * list[i].t.stored_height;
    if (best < 0 || pixels < best_pixels) {
      best = int(i);
      best_pixels = pixels;
    }
  }
  return best;
}


GLDevice::GLTexture GLDevice::texture_forget(Texture &texture)
{
  const GLTexture t = textures_[texture.id];
  if (texture_2d_ == t.name || texture_ms_ == t.name) {
    texture_2d_ = texture_ms_ = UNKNOWN;
  }
  textures_.remove(texture.id);
  texture = Texture();
  return t;
}

void GLDevice::free_target(Target &target)
{
  if (!target) {
    return;
  }
  GLTarget &t = targets_[target.id];
  if (framebuffer_ == t.draw_framebuffer || framebuffer_ == t.resolve_framebuffer) {
    framebuffer_ = UNKNOWN;
  }
  depth_give(t);
  void *context = gl_context();
  if ((t.own_depth_stencil || t.borrows_depth) && context) {
    SpareTarget spare;
    spare.t = t;
    if (t.color_texture) {
      spare.samples = texture_forget(spare.t.samples);
    }
    if (t.resolve_framebuffer) {
      spare.resolved = texture_forget(spare.t.resolved);
    }
    target_held(spare.t, t.color_texture ? &spare.samples : nullptr, t.resolve_framebuffer ? &spare.resolved : nullptr,
                "spare targets");
    spare.context = context;
    spare.freed_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                  std::chrono::steady_clock::now().time_since_epoch())
                                  .count());
    spare.bytes = target_bytes(spare.t);
    spares().push_back(spare);
    targets_.remove(target.id);
    target = Target();
    spares_trim();
    return;
  }
  /* Out of the tables now; its GL objects deleted now or, while deletes are held, once they aren't. */
  const GLuint draw_framebuffer = t.draw_framebuffer, resolve_framebuffer = t.resolve_framebuffer;
  const GLuint color = t.color_texture ? 0 : t.color;
  const GLuint depth_stencil = t.own_depth_stencil ? t.depth_stencil : 0;
  const GLuint samples = t.color_texture ? texture_forget(t.samples).name : 0;
  const GLuint resolved = t.resolved ? texture_forget(t.resolved).name : 0;
  const int64_t bytes = target_bytes(t);
  targets_.remove(target.id);
  target = Target();
  delete_when_quiet([=] {
    gl::DeleteFramebuffers(1, &draw_framebuffer);
    if (resolve_framebuffer) {
      gl::DeleteFramebuffers(1, &resolve_framebuffer);
    }
    for (const GLuint texture : {samples, resolved}) {
      if (texture) {
        memory_held_set(texture, false, nullptr, 0);
        glDeleteTextures(1, &texture);
      }
    }
    for (const GLuint buffer : {color, depth_stencil}) {
      if (buffer) {
        memory_held_set(buffer, true, nullptr, 0);
        gl::DeleteRenderbuffers(1, &buffer);
      }
    }
  }, bytes);
}

void GLDevice::target_resize(Target target, int width, int height)
{
  GLTarget &t = targets_[target.id];
  t.width = std::clamp(width, 1, t.stored_width);
  t.height = std::clamp(height, 1, t.stored_height);
}

void GLDevice::target_stored(Target target, int &r_width, int &r_height) const
{
  const GLTarget &t = targets_[target.id];
  r_width = t.stored_width;
  r_height = t.stored_height;
}

void GLDevice::target_place(Target target, int x, int y, int frame_width, int frame_height)
{
  GLTarget &t = targets_[target.id];
  t.origin_x = x;
  t.origin_y = y;
  t.frame_width = frame_width;
  t.frame_height = frame_height;
  for (const Texture texture : {t.samples, t.resolved}) {
    if (texture) {
      textures_[texture.id].origin_x = x;
      textures_[texture.id].origin_y = y;
    }
  }
}

void GLDevice::set_scissor(bool on, int x0, int y0, int x1, int y1)
{
  if (on != scissor_on_) {
    if (on) {
      glEnable(GL_SCISSOR_TEST);
    }
    else {
      glDisable(GL_SCISSOR_TEST);
    }
    scissor_on_ = on;
  }
  if (on) {
    scissor_asked_[0] = x0;
    scissor_asked_[1] = y0;
    scissor_asked_[2] = x1;
    scissor_asked_[3] = y1;
    scissor_apply();
  }
}

void GLDevice::scissor_apply()
{
  /* The box asked for (the canvas's pixels) in the bound target's own. */
  scissor_apply_at(bound_origin_[0], bound_origin_[1]);
}

void GLDevice::blit_scissored(const GLTarget &t, const std::function<void()> &blit)
{
  /* A copy within a target honours the scissor: the box asked for in that target's pixels (the bound one may be
   * placed elsewhere on the canvas: in its pixels, a canvas resolved while a layer's image was bound resolved the
   * wrong part), then the bound one's again. */
  const bool other = scissor_on_ && (t.origin_x != bound_origin_[0] || t.origin_y != bound_origin_[1]);
  if (other) {
    scissor_apply_at(t.origin_x, t.origin_y);
  }
  blit();
  if (other) {
    scissor_apply();
  }
}

void GLDevice::scissor_apply_at(int origin_x, int origin_y)
{
  const int x0 = std::max(scissor_asked_[0] - origin_x, 0), y0 = std::max(scissor_asked_[1] - origin_y, 0);
  const int x1 = std::max(scissor_asked_[2] - origin_x, x0), y1 = std::max(scissor_asked_[3] - origin_y, y0);
  if (x0 != scissor_[0] || y0 != scissor_[1] || x1 != scissor_[2] || y1 != scissor_[3]) {
    glScissor(x0, y0, x1 - x0, y1 - y0);
    scissor_[0] = x0;
    scissor_[1] = y0;
    scissor_[2] = x1;
    scissor_[3] = y1;
  }
}

void GLDevice::bind_target(Target target)
{
  GLTarget &t = targets_[target.id];
  depth_take(t);
  bind_framebuffer(t.draw_framebuffer);
  bound_bigger_ = t.stored_width > t.width || t.stored_height > t.height;
  /* Placed on a canvas (target_place): the canvas's viewport, moved so its pixels land on the target's. */
  const int w = t.frame_width > 0 ? t.frame_width : t.width, h = t.frame_height > 0 ? t.frame_height : t.height;
  if (viewport_[0] != w || viewport_[1] != h || viewport_at_[0] != -t.origin_x || viewport_at_[1] != -t.origin_y) {
    glViewport(-t.origin_x, -t.origin_y, w, h);
    viewport_[0] = w;
    viewport_[1] = h;
    viewport_at_[0] = -t.origin_x;
    viewport_at_[1] = -t.origin_y;
  }
  const bool moved = bound_origin_[0] != t.origin_x || bound_origin_[1] != t.origin_y;
  bound_origin_[0] = t.origin_x;
  bound_origin_[1] = t.origin_y;
  bound_size_[0] = t.width;
  bound_size_[1] = t.height;
  if (moved && scissor_on_) {
    scissor_apply();
  }
}

void GLDevice::clear(const float premultiplied[4])
{
  mark("clears");
  if (!state_known_ || !state_.write_color) {
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (state_known_) {
      state_.write_color = true;
    }
  }
  glStencilMask(0xFF);
  glDepthMask(GL_TRUE);
  if (state_known_) {
    /* (set_state takes the depth test to be on wherever depth is written: put on here, or a masked draw right after a
     * clear left it off, and its masks' levels weren't tested.) */
    if (state_.depth_test == Compare::Always && !state_.depth_write) {
      glEnable(GL_DEPTH_TEST);
    }
    state_.stencil.write_mask = 0xFF;
    state_.depth_write = true;
  }
  glClearColor(premultiplied[0], premultiplied[1], premultiplied[2], premultiplied[3]);
  glClearStencil(0);
  glClearDepth(0.0);
  /* Only the part drawn of a bigger image (the rest is never read): a small render in a spare made for a big one
   * clears no more than its own pixels. */
  const bool part = bound_bigger_ && !scissor_on_;
  if (part) {
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, bound_size_[0], bound_size_[1]);
  }
  glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  if (part) {
    glDisable(GL_SCISSOR_TEST);
    scissor_[0] = scissor_[1] = scissor_[2] = scissor_[3] = -1;
  }
}

void GLDevice::resolve(Target target)
{
  if (targets_[target.id].direct) {
    return;
  }
  mark("resolves");
  /* Average each pixel's samples into the target's image. */
  const GLTarget &t = targets_[target.id];
  gl::BindFramebuffer(GL_READ_FRAMEBUFFER, t.draw_framebuffer);
  gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, t.resolve_framebuffer);
  blit_scissored(t, [&]() {
    gl::BlitFramebuffer(0, 0, t.width, t.height, 0, 0, t.width, t.height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  });
  framebuffer_ = UNKNOWN;
}

void GLDevice::copy_part(Target from, Target to, int x0, int y0, int x1, int y1, int to_x, int to_y)
{
  const GLTarget &f = targets_[from.id], &t = targets_[to.id];
  if (f.sample_count > 0 || t.sample_count > 0 || f.float_color != t.float_color) {
    return;
  }
  /* (Each one's own pixels.) */
  int sx = x0 - f.origin_x, sy = y0 - f.origin_y, dx = to_x - t.origin_x, dy = to_y - t.origin_y;
  int w = x1 - x0, h = y1 - y0;
  /* Cut where either starts before its image. */
  const int cut_x = std::max({-sx, -dx, 0}), cut_y = std::max({-sy, -dy, 0});
  sx += cut_x;
  dx += cut_x;
  w -= cut_x;
  sy += cut_y;
  dy += cut_y;
  h -= cut_y;
  w = std::min({w, f.width - sx, t.width - dx});
  h = std::min({h, f.height - sy, t.height - dy});
  if (w <= 0 || h <= 0) {
    return;
  }
  mark("resolves");
  if (!state_known_ || !state_.write_color) {
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (state_known_) {
      state_.write_color = true;
    }
  }
  gl::BindFramebuffer(GL_READ_FRAMEBUFFER, f.draw_framebuffer);
  gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, t.draw_framebuffer);
  if (scissor_on_) {
    glDisable(GL_SCISSOR_TEST);
  }
  gl::BlitFramebuffer(sx, sy, sx + w, sy + h, dx, dy, dx + w, dy + h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  if (scissor_on_) {
    glEnable(GL_SCISSOR_TEST);
  }
  framebuffer_ = UNKNOWN;
}

void GLDevice::read_pixels(Target target, std::vector<uint8_t> &r_rgba)
{
  const GLTarget &t = targets_[target.id];
  r_rgba.resize(size_t(t.width) * size_t(t.height) * 4);
  gl::BindFramebuffer(GL_READ_FRAMEBUFFER, t.resolve_framebuffer);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, t.width, t.height, GL_RGBA, GL_UNSIGNED_BYTE, r_rgba.data());
  gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
  framebuffer_ = UNKNOWN;
}

void GLDevice::read_pixels_begin(Target target, int shrink)
{
  OANIM_PROFILE("read_pixels_begin");
  const GLTarget &t = targets_[target.id];
  if (read_fence_) {
    gl::DeleteSync(read_fence_);
    read_fence_ = nullptr;
  }
  if (!read_buffer_) {
    gl::GenBuffers(1, &read_buffer_);
  }
  shrink = std::max(shrink, 1);
  read_width_ = std::max((t.width + shrink - 1) / shrink, 1);
  read_height_ = std::max((t.height + shrink - 1) / shrink, 1);
  if (read_persistent_ && !read_program_tried_) {
    read_program_tried_ = true;
    const GLuint program = gl::CreateProgram();
    const GLuint cs = compile(GL_COMPUTE_SHADER, READ_COMPUTE_SHADER);
    gl::AttachShader(program, cs);
    gl::LinkProgram(program);
    gl::DeleteShader(cs);
    GLint ok = 0;
    gl::GetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok) {
      read_program_ = program;
    }
    else {
      gl::DeleteProgram(program);
    }
  }
  if (read_program_ && t.resolved) {
    const size_t bytes = size_t(read_width_) * size_t(read_height_) * 4;
    if (bytes != read_bytes_ || !read_mapped_) {
      if (read_mapped_) {
        gl::BindBuffer(GL_PIXEL_PACK_BUFFER, read_buffer_);
        gl::UnmapBuffer(GL_PIXEL_PACK_BUFFER);
        gl::BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        gl::DeleteBuffers(1, &read_buffer_);
        gl::GenBuffers(1, &read_buffer_);
        read_mapped_ = nullptr;
      }
      const GLbitfield flags = GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
      gl::BindBuffer(GL_PIXEL_PACK_BUFFER, read_buffer_);
      gl::BufferStorage(GL_PIXEL_PACK_BUFFER, GLsizeiptr(bytes), nullptr, flags);
      read_mapped_ = gl::MapBufferRange(GL_PIXEL_PACK_BUFFER, 0, GLsizeiptr(bytes), flags);
      gl::BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
      read_bytes_ = bytes;
    }
    if (read_mapped_) {
      OANIM_PROFILE("read_compute");
      gl::UseProgram(read_program_);
      program_ = read_program_;
      gl::Uniform1i(gl::GetUniformLocation(read_program_, "u_width"), read_width_);
      gl::Uniform1i(gl::GetUniformLocation(read_program_, "u_height"), read_height_);
      gl::Uniform1i(gl::GetUniformLocation(read_program_, "u_shrink"), shrink);
      gl::ActiveTexture(GL_TEXTURE0);
      bind_texture(GL_TEXTURE_2D, textures_[t.resolved.id].name);
      gl::BindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, read_buffer_);
      gl::DispatchCompute(GLuint((read_width_ + 15) / 16), GLuint((read_height_ + 15) / 16), 1);
      /* Its writes seen through the mapping once the fence has passed. */
      gl::MemoryBarrier(GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT);
      gl::BindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
      read_fence_ = gl::FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
      return;
    }
  }
  GLuint from = t.resolve_framebuffer;
  if (shrink > 1) {
    /* Made smaller on the GPU first: a whole view's pixels took a frame to copy out (when begun, and again when
     * taken), a hitch a moment after every edit. */
    if (!read_small_framebuffer_) {
      gl::GenFramebuffers(1, &read_small_framebuffer_);
      gl::GenRenderbuffers(1, &read_small_color_);
    }
    if (read_small_width_ != read_width_ || read_small_height_ != read_height_) {
      gl::BindRenderbuffer(GL_RENDERBUFFER, read_small_color_);
      gl::RenderbufferStorageMultisample(GL_RENDERBUFFER, 0, GL_RGBA8, read_width_, read_height_);
      gl::BindRenderbuffer(GL_RENDERBUFFER, 0);
      gl::BindFramebuffer(GL_FRAMEBUFFER, read_small_framebuffer_);
      gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, read_small_color_);
      read_small_width_ = read_width_;
      read_small_height_ = read_height_;
    }
    gl::BindFramebuffer(GL_READ_FRAMEBUFFER, t.resolve_framebuffer);
    gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, read_small_framebuffer_);
    OANIM_PROFILE("read_blit");
    gl::BlitFramebuffer(0, 0, t.width, t.height, 0, 0, read_width_, read_height_, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    from = read_small_framebuffer_;
  }
  const size_t bytes = size_t(read_width_) * size_t(read_height_) * 4;
  if (read_persistent_ && bytes != read_bytes_ && read_mapped_) {
    /* Its size is set for good: a new one for the new size. */
    gl::BindBuffer(GL_PIXEL_PACK_BUFFER, read_buffer_);
    gl::UnmapBuffer(GL_PIXEL_PACK_BUFFER);
    gl::BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    gl::DeleteBuffers(1, &read_buffer_);
    gl::GenBuffers(1, &read_buffer_);
    read_mapped_ = nullptr;
  }
  gl::BindBuffer(GL_PIXEL_PACK_BUFFER, read_buffer_);
  if (bytes != read_bytes_ || (read_persistent_ && !read_mapped_)) {
    if (read_persistent_) {
      const GLbitfield flags = GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
      gl::BufferStorage(GL_PIXEL_PACK_BUFFER, GLsizeiptr(bytes), nullptr, flags);
      read_mapped_ = gl::MapBufferRange(GL_PIXEL_PACK_BUFFER, 0, GLsizeiptr(bytes), flags);
    }
    else {
      gl::BufferData(GL_PIXEL_PACK_BUFFER, GLsizeiptr(bytes), nullptr, GL_STREAM_READ);
    }
    read_bytes_ = bytes;
  }
  gl::BindFramebuffer(GL_READ_FRAMEBUFFER, from);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  /* Into the buffer: returns at once, the copy happening on the GPU after what was drawn. */
  {
    OANIM_PROFILE("read_copy");
    glReadPixels(0, 0, read_width_, read_height_, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  }
  gl::BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
  framebuffer_ = UNKNOWN;
  read_fence_ = gl::FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
}

bool GLDevice::read_pixels_take(std::vector<uint8_t> &r_rgba, int *r_width, int *r_height)
{
  if (!read_fence_) {
    return false;
  }
  /* Only looked at, never waited for. */
  OANIM_PROFILE("read_pixels_poll");
  const GLenum state = gl::ClientWaitSync(read_fence_, GL_SYNC_FLUSH_COMMANDS_BIT, 0);
  if (state != GL_ALREADY_SIGNALED && state != GL_CONDITION_SATISFIED) {
    return false;
  }
  OANIM_PROFILE("read_pixels_take");
  gl::DeleteSync(read_fence_);
  read_fence_ = nullptr;
  const size_t bytes = size_t(read_width_) * size_t(read_height_) * 4;
  if (read_mapped_) {
    /* Kept mapped and coherent: the fence passed, the pixels are there. */
    r_rgba.resize(bytes);
    std::memcpy(r_rgba.data(), read_mapped_, bytes);
    *r_width = read_width_;
    *r_height = read_height_;
    return true;
  }
  gl::BindBuffer(GL_PIXEL_PACK_BUFFER, read_buffer_);
#ifdef __EMSCRIPTEN__
  /* WebGL2 maps no buffers: copied out instead (the fence has passed, so it doesn't wait). */
  r_rgba.resize(bytes);
  glGetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, GLsizeiptr(bytes), r_rgba.data());
  gl::BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  *r_width = read_width_;
  *r_height = read_height_;
  return true;
#endif
  const void *mapped = gl::MapBufferRange(GL_PIXEL_PACK_BUFFER, 0, GLsizeiptr(bytes), GL_MAP_READ_BIT);
  if (mapped) {
    r_rgba.resize(bytes);
    std::memcpy(r_rgba.data(), mapped, bytes);
    gl::UnmapBuffer(GL_PIXEL_PACK_BUFFER);
  }
  gl::BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  *r_width = read_width_;
  *r_height = read_height_;
  return mapped != nullptr;
}

std::unique_ptr<Device> make_gl_device()
{
  return std::make_unique<GLDevice>();
}

}  // namespace oanim::gpu
