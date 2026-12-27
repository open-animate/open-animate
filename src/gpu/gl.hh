#pragma once

/* OpenGL 3.3 functions beyond OpenGL 1.1, loaded through SDL at startup. Call them through the
 * `gl::` names, e.g. gl::GenFramebuffers().
 *
 * In the iPad's engine (Emscripten) the same names are WebGL2's, loaded from the page's context (gl_web.cc); those
 * WebGL2 hasn't (CopyImageSubData, timer queries, multisampled textures, compute) stay null. */

#ifdef __EMSCRIPTEN__
#  include <GL/gl.h>
#  include <GL/glext.h>
#else
#  include <SDL3/SDL_opengl.h>
#endif

namespace oanim::gl {

#define OANIM_GL_FUNCTIONS(X) \
  X(PFNGLACTIVETEXTUREPROC, ActiveTexture) \
  X(PFNGLATTACHSHADERPROC, AttachShader) \
  X(PFNGLBINDBUFFERPROC, BindBuffer) \
  X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) \
  X(PFNGLBINDRENDERBUFFERPROC, BindRenderbuffer) \
  X(PFNGLBINDVERTEXARRAYPROC, BindVertexArray) \
  X(PFNGLBLITFRAMEBUFFERPROC, BlitFramebuffer) \
  X(PFNGLBLENDEQUATIONPROC, BlendEquation) \
  X(PFNGLBLENDFUNCSEPARATEPROC, BlendFuncSeparate) \
  X(PFNGLBUFFERDATAPROC, BufferData) \
  X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, CheckFramebufferStatus) \
  X(PFNGLCOMPILESHADERPROC, CompileShader) \
  X(PFNGLCREATEPROGRAMPROC, CreateProgram) \
  X(PFNGLCREATESHADERPROC, CreateShader) \
  X(PFNGLDELETEBUFFERSPROC, DeleteBuffers) \
  X(PFNGLDELETEFRAMEBUFFERSPROC, DeleteFramebuffers) \
  X(PFNGLDELETEPROGRAMPROC, DeleteProgram) \
  X(PFNGLDELETERENDERBUFFERSPROC, DeleteRenderbuffers) \
  X(PFNGLDELETESHADERPROC, DeleteShader) \
  X(PFNGLDELETEVERTEXARRAYSPROC, DeleteVertexArrays) \
  X(PFNGLDRAWARRAYSINSTANCEDPROC, DrawArraysInstanced) \
  X(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray) \
  X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer) \
  X(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D) \
  X(PFNGLGENBUFFERSPROC, GenBuffers) \
  X(PFNGLGENERATEMIPMAPPROC, GenerateMipmap) \
  X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) \
  X(PFNGLGENQUERIESPROC, GenQueries) \
  X(PFNGLDELETEQUERIESPROC, DeleteQueries) \
  X(PFNGLQUERYCOUNTERPROC, QueryCounter) \
  X(PFNGLGETQUERYOBJECTUI64VPROC, GetQueryObjectui64v) \
  X(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers) \
  X(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays) \
  X(PFNGLGETPROGRAMINFOLOGPROC, GetProgramInfoLog) \
  X(PFNGLGETPROGRAMIVPROC, GetProgramiv) \
  X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) \
  X(PFNGLGETSHADERIVPROC, GetShaderiv) \
  X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) \
  X(PFNGLLINKPROGRAMPROC, LinkProgram) \
  X(PFNGLMAPBUFFERRANGEPROC, MapBufferRange) \
  X(PFNGLUNMAPBUFFERPROC, UnmapBuffer) \
  X(PFNGLFENCESYNCPROC, FenceSync) \
  X(PFNGLCLIENTWAITSYNCPROC, ClientWaitSync) \
  X(PFNGLDELETESYNCPROC, DeleteSync) \
  X(PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC, RenderbufferStorageMultisample) \
  X(PFNGLSHADERSOURCEPROC, ShaderSource) \
  X(PFNGLSTENCILOPSEPARATEPROC, StencilOpSeparate) \
  X(PFNGLTEXIMAGE2DMULTISAMPLEPROC, TexImage2DMultisample) \
  X(PFNGLUNIFORM1FPROC, Uniform1f) \
  X(PFNGLUNIFORM1IPROC, Uniform1i) \
  X(PFNGLUNIFORM2FPROC, Uniform2f) \
  X(PFNGLUNIFORM2IVPROC, Uniform2iv) \
  X(PFNGLUNIFORM2IPROC, Uniform2i) \
  X(PFNGLUNIFORM3FVPROC, Uniform3fv) \
  X(PFNGLUNIFORM4FPROC, Uniform4f) \
  X(PFNGLUNIFORM4FVPROC, Uniform4fv) \
  X(PFNGLUNIFORMMATRIX3FVPROC, UniformMatrix3fv) \
  X(PFNGLUSEPROGRAMPROC, UseProgram) \
  X(PFNGLVERTEXATTRIBDIVISORPROC, VertexAttribDivisor) \
  X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer)

/* Newer ones used where the driver has them (null otherwise; check the context's version too). */
#define OANIM_GL_OPTIONAL_FUNCTIONS(X)   X(PFNGLCOPYIMAGESUBDATAPROC, CopyImageSubData)   X(PFNGLTEXSTORAGE2DPROC, TexStorage2D)   X(PFNGLBUFFERSTORAGEPROC, BufferStorage)   X(PFNGLBINDBUFFERBASEPROC, BindBufferBase)   X(PFNGLDISPATCHCOMPUTEPROC, DispatchCompute)   X(PFNGLMEMORYBARRIERPROC, MemoryBarrier)   X(PFNGLBINDIMAGETEXTUREPROC, BindImageTexture)   X(PFNGLGETSTRINGIPROC, GetStringi)

#define OANIM_GL_DECLARE(type, name) extern type name;
OANIM_GL_FUNCTIONS(OANIM_GL_DECLARE)
OANIM_GL_OPTIONAL_FUNCTIONS(OANIM_GL_DECLARE)
#undef OANIM_GL_DECLARE

/* Loads every function above. Needs a current OpenGL context. Returns false if any is missing (but the optional
 * ones). */
bool load();

/* Makes the bound 2D texture's storage, `levels` of it: at once and for good where the context can (OpenGL 4.2), else
 * a level at a time (a Mac's OpenGL stops at 4.1), with the levels it reads ending at the last one made. */
void texture_storage(int levels, GLenum format, int width, int height);

/* Copies the bottom left `width` x `height` pixels of one 2D texture's first level onto another's, both of one format:
 * straight (OpenGL 4.3), else through two framebuffers. Leaves no texture bound differently than it found it. */
void texture_copy(GLuint from, GLuint to, int width, int height);

}  // namespace oanim::gl
