#include "gpu/gl.hh"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#ifdef __EMSCRIPTEN__
#  include <emscripten/html5_webgl.h>
#else
#  include <SDL3/SDL_video.h>
#endif

#include "core/log.hh"

namespace oanim::gl {

#define OANIM_GL_DEFINE(type, name) type name = nullptr;
OANIM_GL_FUNCTIONS(OANIM_GL_DEFINE)
OANIM_GL_OPTIONAL_FUNCTIONS(OANIM_GL_DEFINE)
#undef OANIM_GL_DEFINE

#ifdef __EMSCRIPTEN__
/* WebGL2's, from the page's current context. */
static void *proc(const char *name)
{
  return emscripten_webgl_get_proc_address(name);
}
/* What WebGL2 hasn't of the required list: the device asks before using them (null), or reads a buffer by copying it
 * out rather than mapping it. */
static bool missing_ok(const char *name)
{
  for (const char *n : {"glQueryCounter", "glGetQueryObjectui64v", "glTexImage2DMultisample",
                        "glMapBufferRange", "glUnmapBuffer"})
  {
    if (std::strcmp(n, name) == 0) {
      return true;
    }
  }
  return false;
}
#else
static void *proc(const char *name)
{
  return reinterpret_cast<void *>(SDL_GL_GetProcAddress(name));
}
static bool missing_ok(const char *)
{
  return false;
}
#endif

bool load()
{
  bool ok = true;
#define OANIM_GL_LOAD(type, name) \
  name = reinterpret_cast<type>(proc("gl" #name)); \
  if (!name && !missing_ok("gl" #name)) { \
    report(ReportType::Error, "OpenGL function missing: gl" #name); \
    ok = false; \
  }
  OANIM_GL_FUNCTIONS(OANIM_GL_LOAD)
#undef OANIM_GL_LOAD
#define OANIM_GL_LOAD_OPTIONAL(type, name) name = reinterpret_cast<type>(proc("gl" #name));
  OANIM_GL_OPTIONAL_FUNCTIONS(OANIM_GL_LOAD_OPTIONAL)
#undef OANIM_GL_LOAD_OPTIONAL
#pragma warning(suppress : 4996)
  if (std::getenv("OANIM_GL_OLDEST")) {
    /* For tests: as on a computer whose OpenGL has nothing past 4.1. */
#define OANIM_GL_FORGET(type, name) name = nullptr;
    OANIM_GL_OPTIONAL_FUNCTIONS(OANIM_GL_FORGET)
#undef OANIM_GL_FORGET
  }
  return ok;
}

void texture_storage(int levels, GLenum format, int width, int height)
{
  if (TexStorage2D) {
    TexStorage2D(GL_TEXTURE_2D, levels, format, width, height);
    return;
  }
  /* What the pixels would be given as, which only has to suit the format: none are given. */
  GLenum type = GL_UNSIGNED_BYTE;
  if (format == GL_RGBA16F) {
    type = GL_HALF_FLOAT;
  }
  else if (format == GL_RGBA32F) {
    type = GL_FLOAT;
  }
  for (int i = 0; i < levels; i++) {
    glTexImage2D(GL_TEXTURE_2D, i, GLint(format), std::max(1, width >> i), std::max(1, height >> i), 0, GL_RGBA, type,
                 nullptr);
  }
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, levels - 1);
}

void texture_copy(GLuint from, GLuint to, int width, int height)
{
  if (CopyImageSubData) {
    CopyImageSubData(from, GL_TEXTURE_2D, 0, 0, 0, 0, to, GL_TEXTURE_2D, 0, 0, 0, 0, width, height, 1);
    return;
  }
  GLint draw_was = 0, read_was = 0;
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw_was);
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_was);
  const GLboolean scissor_was = glIsEnabled(GL_SCISSOR_TEST);
  GLuint framebuffers[2] = {};
  GenFramebuffers(2, framebuffers);
  BindFramebuffer(GL_READ_FRAMEBUFFER, framebuffers[0]);
  FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, from, 0);
  BindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[1]);
  FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, to, 0);
  glDisable(GL_SCISSOR_TEST);
  BlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  if (scissor_was) {
    glEnable(GL_SCISSOR_TEST);
  }
  BindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(read_was));
  BindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(draw_was));
  DeleteFramebuffers(2, framebuffers);
}

}  // namespace oanim::gl
