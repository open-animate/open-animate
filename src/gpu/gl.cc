#include "gpu/gl.hh"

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
  for (const char *n : {"glCopyImageSubData", "glQueryCounter", "glGetQueryObjectui64v", "glTexImage2DMultisample",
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
  return ok;
}

}  // namespace oanim::gl
