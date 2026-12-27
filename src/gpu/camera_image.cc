#include "gpu/camera_image.hh"

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <tuple>
#include <utility>

#ifndef __EMSCRIPTEN__
#  include <SDL3/SDL.h>
#endif

#include "core/log.hh"
#include "gpu/gl.hh"
#include "gpu/gpu_device.hh"

namespace oanim {

/* Each shader's first lines: the PC's OpenGL 3.3, or the iPad engine's WebGL2 (GLSL ES 3.00). */
#ifdef __EMSCRIPTEN__
static const char *SHADER_HEAD = "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n";
#else
static const char *SHADER_HEAD = "#version 330 core\n";
#endif

/* One triangle over the whole viewport; the fragment shader finds the picture's place for each pixel. */
static const char *VERTEX_SHADER = R"(
void main()
{
  vec2 corner = vec2(float((gl_VertexID & 1) << 2) - 1.0, float((gl_VertexID & 2) << 1) - 1.0);
  gl_Position = vec4(corner, 0.0, 1.0);
}
)";

/* u_mode: 0 Fast, 1 Default, 2 High Quality (CameraQuality). u_foot: the picture's pixels across one screen pixel. */
static const char *FRAGMENT_SHADER = R"(
uniform sampler2D u_image;
uniform ivec2 u_size;
uniform mat3 u_to_image;
uniform int u_mode;
uniform float u_foot;
uniform int u_lod;
uniform vec4 u_tint;
uniform float u_opacity;
out vec4 frag_color;

/* A pixel of the picture, the nearest edge one past its sides (the picture reaches past the view already). */
vec4 texel(ivec2 i)
{
  return texelFetch(u_image, clamp(i, ivec2(0), u_size - 1), u_lod);
}

vec4 bilinear(vec2 p)
{
  vec2 t = p - 0.5;
  ivec2 i = ivec2(floor(t));
  vec2 f = t - floor(t);
  return mix(mix(texel(i), texel(i + ivec2(1, 0)), f.x), mix(texel(i + ivec2(0, 1)), texel(i + ivec2(1, 1)), f.x),
             f.y);
}

/* The picture as squares, averaged over the square of side 2 h around p: each pixel by how much of it lies there. */
vec4 area(vec2 p, float h)
{
  vec2 lo = p - h, hi = p + h;
  ivec2 i0 = ivec2(floor(lo));
  ivec2 i1 = min(ivec2(ceil(hi)) - 1, i0 + 9);
  vec4 sum = vec4(0.0);
  for (int y = i0.y; y <= i1.y; y++) {
    float wy = min(hi.y, float(y + 1)) - max(lo.y, float(y));
    for (int x = i0.x; x <= i1.x; x++) {
      float wx = min(hi.x, float(x + 1)) - max(lo.x, float(x));
      sum += texel(ivec2(x, y)) * (wx * wy);
    }
  }
  return sum / (4.0 * h * h);
}

void main()
{
  vec2 p = (u_to_image * vec3(gl_FragCoord.xy, 1.0)).xy;
  if (p.x < 0.0 || p.y < 0.0 || p.x > float(u_size.x) || p.y > float(u_size.y)) {
    discard;
  }
  bool magnified = u_foot < 0.9999;
  if (u_mode == 0) {
    frag_color = magnified ? texel(ivec2(floor(p))) : bilinear(p);
  }
  else if (u_mode == 2 && magnified) {
    /* High Quality zoomed in: smooth between the pixels' centres. */
    frag_color = bilinear(p);
  }
  else {
    /* Default, and High Quality zoomed out (read from a level twice as fine): the area under the screen pixel, so
     * zoomed in each square pixel is as wide as the next, its edges blended over one screen pixel. */
    frag_color = area(p, 0.5 * u_foot);
  }
  frag_color = vec4(mix(frag_color.rgb, u_tint.rgb * frag_color.a, u_tint.a), frag_color.a) * u_opacity;
}
)";

static unsigned int compile(GLenum type, const char *source)
{
  const GLuint shader = gl::CreateShader(type);
  const char *sources[2] = {SHADER_HEAD, source};
  gl::ShaderSource(shader, 2, sources, nullptr);
  gl::CompileShader(shader);
  GLint ok = 0;
  gl::GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[1024];
    gl::GetShaderInfoLog(shader, sizeof(log), nullptr, log);
    report(ReportType::Error, std::string("Camera image shader error: ") + log);
  }
  return shader;
}

namespace {
struct Program {
  bool tried = false;
  unsigned int program = 0, vao = 0;
  int image = -1, size = -1, to_image = -1, mode = -1, foot = -1, lod = -1, tint = -1, opacity = -1;
};
}  // namespace

static Program &program()
{
  static Program p;
  if (p.tried) {
    return p;
  }
  p.tried = true;
  const GLuint program = gl::CreateProgram();
  const GLuint vs = compile(GL_VERTEX_SHADER, VERTEX_SHADER);
  const GLuint fs = compile(GL_FRAGMENT_SHADER, FRAGMENT_SHADER);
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
    report(ReportType::Error, std::string("Camera image shader link error: ") + log);
    gl::DeleteProgram(program);
    return p;
  }
  p.program = program;
  p.image = gl::GetUniformLocation(program, "u_image");
  p.size = gl::GetUniformLocation(program, "u_size");
  p.to_image = gl::GetUniformLocation(program, "u_to_image");
  p.mode = gl::GetUniformLocation(program, "u_mode");
  p.foot = gl::GetUniformLocation(program, "u_foot");
  p.lod = gl::GetUniformLocation(program, "u_lod");
  p.tint = gl::GetUniformLocation(program, "u_tint");
  p.opacity = gl::GetUniformLocation(program, "u_opacity");
  gl::GenVertexArrays(1, &p.vao);
  return p;
}

void camera_image_draw(unsigned int texture, int width, int height, const Transform2D &framebuffer_to_image,
                       CameraQuality quality, int lod, const CameraImageLook &look)
{
  const Program &p = program();
  if (!p.program || texture == 0 || width <= 0 || height <= 0) {
    return;
  }
  gl::UseProgram(p.program);
  gl::ActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  gl::Uniform1i(p.image, 0);
  const GLint size[2] = {width, height};
  gl::Uniform2iv(p.size, 1, size);
  const Transform2D &t = framebuffer_to_image;
  const float m[9] = {t.a, t.b, 0.0f, t.c, t.d, 0.0f, t.tx, t.ty, 1.0f};
  gl::UniformMatrix3fv(p.to_image, 1, GL_FALSE, m);
  gl::Uniform1i(p.mode, int(quality));
  gl::Uniform1f(p.foot, t.scale());
  gl::Uniform1i(p.lod, lod);
  gl::Uniform4fv(p.tint, 1, look.tint);
  gl::Uniform1f(p.opacity, look.opacity);
  glEnable(GL_BLEND);
  gl::BlendEquation(GL_FUNC_ADD);
  gl::BlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_CULL_FACE);
  gl::BindVertexArray(p.vao);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  gl::BindVertexArray(0);
}

void camera_image_halve(unsigned int texture, int width, int height, int levels, unsigned int &r_texture)
{
#ifdef __EMSCRIPTEN__
  /* (WebGL2 has no texture queries or image copies: the iPad's engine shows its pictures at their own level.) */
  (void)texture, (void)width, (void)height, (void)levels, (void)r_texture;
#else
  if (texture == 0 || width <= 0 || height <= 0) {
    return;
  }
  /* Its own texture, the render's left as it is (other views read it unfiltered). */
  GLint w = 0, h = 0, most = -1, format = 0, own_format = 0;
  glBindTexture(GL_TEXTURE_2D, texture);
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &format);
  if (r_texture != 0) {
    glBindTexture(GL_TEXTURE_2D, r_texture);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &most);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &own_format);
  }
  /* Kept for a smaller picture while it holds it, not much bigger, and halves as exactly (each level's size even):
   * a zoom's rests went back and forth between a few sizes, each a new texture made and the last deleted. Only the
   * part copied is read (texelFetch, within the picture's size). */
  const int step = 1 << levels;
  const bool fits = r_texture != 0 && own_format == format && most >= levels && w >= width && h >= height &&
                    w % step == 0 && h % step == 0 && double(w) * h <= 4.5 * double(width) * height;
  if (!fits) {
    if (r_texture != 0) {
      gpu::texture_delete(r_texture);
      r_texture = 0;
    }
    w = width;
    h = height;
    glGenTextures(1, &r_texture);
    glBindTexture(GL_TEXTURE_2D, r_texture);
    /* The render's own format, for the copy. */
    gl::texture_storage(levels + 1, GLenum(format), w, h);
    gpu::memory_held_set(r_texture, false, "canvas halves",
                         int64_t(w) * h * (format == GL_RGBA16F ? 8 : 4) * 4 / 3);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, levels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }
  gl::texture_copy(texture, r_texture, width, height);
  /* Each copy's pixel the average of the four under it (the sizes halve exactly). */
  glBindTexture(GL_TEXTURE_2D, r_texture);
  gl::GenerateMipmap(GL_TEXTURE_2D);
#endif
}

#ifdef __EMSCRIPTEN__
/* The pictures' sizes: WebGL2 can't be asked for a texture's. */
static std::map<unsigned int, std::pair<GLint, GLint>> g_picture_sizes;
#endif

/* `draw` into a picture of its own, `out_width` by `out_height` (`r_texture`, made or remade as needed), cleared first;
 * the framebuffer, viewport and scissor left as they were. */
static void draw_into_picture(int out_width, int out_height, unsigned int &r_texture, const std::function<void()> &draw)
{
  GLint w = 0, h = 0;
  if (r_texture != 0) {
#ifdef __EMSCRIPTEN__
    std::tie(w, h) = g_picture_sizes[r_texture];
#else
    glBindTexture(GL_TEXTURE_2D, r_texture);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
#endif
  }
  if (r_texture == 0 || w != out_width || h != out_height) {
    camera_image_free(r_texture);
    glGenTextures(1, &r_texture);
    glBindTexture(GL_TEXTURE_2D, r_texture);
    gl::texture_storage(1, GL_RGBA8, out_width, out_height);
#ifdef __EMSCRIPTEN__
    g_picture_sizes[r_texture] = {out_width, out_height};
#endif
    gpu::memory_held_set(r_texture, false, "view pictures", int64_t(out_width) * out_height * 4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }
  GLint framebuffer_was = 0, viewport_was[4] = {0, 0, 0, 0};
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer_was);
  glGetIntegerv(GL_VIEWPORT, viewport_was);
  const GLboolean scissor_was = glIsEnabled(GL_SCISSOR_TEST);
  static GLuint framebuffer = 0;
  if (framebuffer == 0) {
    gl::GenFramebuffers(1, &framebuffer);
  }
  gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
  gl::FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r_texture, 0);
  glViewport(0, 0, out_width, out_height);
  glDisable(GL_SCISSOR_TEST);
  glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  draw();
  gl::UseProgram(0);
  gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(framebuffer_was));
  glViewport(viewport_was[0], viewport_was[1], viewport_was[2], viewport_was[3]);
  if (scissor_was) {
    glEnable(GL_SCISSOR_TEST);
  }
}

void camera_image_view(unsigned int texture, int width, int height, const Transform2D &image_to_view, int out_width,
                       int out_height, CameraQuality quality, int lod, unsigned int &r_texture)
{
  if (texture == 0 || width <= 0 || height <= 0 || out_width <= 0 || out_height <= 0) {
    return;
  }
  draw_into_picture(out_width, out_height, r_texture, [&] {
    camera_image_draw(texture, width, height, image_to_view.inverted(), quality, lod);
  });
}

void camera_image_stack(const std::vector<CameraImageLayer> &layers, int width, int height, unsigned int &r_texture)
{
  if (width <= 0 || height <= 0) {
    return;
  }
  draw_into_picture(width, height, r_texture, [&] {
    for (const CameraImageLayer &layer : layers) {
      camera_image_draw(layer.texture, width, height, Transform2D(), CameraQuality::Fast, 0, layer.look);
    }
  });
  /* Laid moved and scaled while a view zooms. */
  glBindTexture(GL_TEXTURE_2D, r_texture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
}

void camera_image_free(unsigned int &r_texture)
{
  if (r_texture != 0) {
    /* (While a view moves, once it stops: a pan or zoom lets the frame cache's pictures go, up to 1 GB.) */
#ifdef __EMSCRIPTEN__
    g_picture_sizes.erase(r_texture);
#endif
    gpu::texture_delete(r_texture);
    r_texture = 0;
  }
}

/* An OpenGL context to show pictures in: the app's, or (a background run has none) a hidden window's of its own, made
 * once and kept current. */
static bool gl_current()
{
#ifdef __EMSCRIPTEN__
  /* The engine's WebGL2 context, made current before it draws. */
  return true;
#else
  if (SDL_GL_GetCurrentContext()) {
    return gl::CreateProgram != nullptr || gl::load();
  }
  static bool tried = false, made = false;
  if (tried) {
    return made;
  }
  tried = true;
  if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
#ifdef __linux__
    /* No screen to open a window on (a server, a terminal over the network): drawn with none. */
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
      return false;
    }
#else
    return false;
#endif
  }
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_Window *window = SDL_CreateWindow("camera image", 16, 16, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  if (!window) {
    return false;
  }
  SDL_GLContext context = SDL_GL_CreateContext(window);
  if (!context || !SDL_GL_MakeCurrent(window, context) || !gl::load()) {
    return false;
  }
  made = true;
  return true;
#endif
}

bool camera_image_shown(const std::vector<uint8_t> &rgba, int width, int height, const Transform2D &image_to_view,
                        int out_width, int out_height, CameraQuality quality, std::vector<uint8_t> &r_rgba)
{
  if (!gl_current() || width <= 0 || height <= 0 || out_width <= 0 || out_height <= 0 ||
      rgba.size() < size_t(width) * size_t(height) * 4)
  {
    return false;
  }
  GLint framebuffer_was = 0, viewport_was[4] = {};
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &framebuffer_was);
  glGetIntegerv(GL_VIEWPORT, viewport_was);
  const GLboolean scissor_was = glIsEnabled(GL_SCISSOR_TEST);
  GLuint textures[2] = {};
  glGenTextures(2, textures);
  glBindTexture(GL_TEXTURE_2D, textures[0]);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glBindTexture(GL_TEXTURE_2D, textures[1]);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, out_width, out_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  GLuint framebuffer = 0;
  gl::GenFramebuffers(1, &framebuffer);
  gl::BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[1], 0);
  const bool ok = gl::CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  if (ok) {
    glViewport(0, 0, out_width, out_height);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    camera_image_draw(textures[0], width, height, image_to_view.inverted(), quality);
    r_rgba.assign(size_t(out_width) * size_t(out_height) * 4, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, out_width, out_height, GL_RGBA, GL_UNSIGNED_BYTE, r_rgba.data());
  }
  gl::BindFramebuffer(GL_FRAMEBUFFER, GLuint(framebuffer_was));
  gl::DeleteFramebuffers(1, &framebuffer);
  glDeleteTextures(2, textures);
  glViewport(viewport_was[0], viewport_was[1], viewport_was[2], viewport_was[3]);
  if (scissor_was) {
    glEnable(GL_SCISSOR_TEST);
  }
  gl::UseProgram(0);
  return ok;
}

}  // namespace oanim
