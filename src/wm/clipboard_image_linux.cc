/* An image on the clipboard on Linux (wm/clipboard_image.hh): a PNG, which every app there that pastes pictures reads. */

#include "wm/clipboard_image.hh"

#include <SDL3/SDL.h>

#include <memory>
#include <vector>

namespace oanim {

/* The PNG stays the clipboard's until another app takes its place: SDL asks for it each time one pastes. */
static const void *SDLCALL give_png(void *userdata, const char *, size_t *r_size)
{
  const auto *png = static_cast<const std::vector<uint8_t> *>(userdata);
  *r_size = png->size();
  return png->data();
}

static void SDLCALL free_png(void *userdata)
{
  delete static_cast<std::vector<uint8_t> *>(userdata);
}

bool clipboard_set_image(const uint8_t *rgba, int width, int height, std::string *r_error)
{
  const auto fail = [&](const char *what) {
    if (r_error) {
      *r_error = what;
    }
    return false;
  };
  if (!rgba || width <= 0 || height <= 0) {
    return fail("there is no image");
  }
  if (!SDL_WasInit(SDL_INIT_VIDEO)) {
    return fail("there is no window, which the clipboard needs");
  }
  auto png = std::make_unique<std::vector<uint8_t>>();
  SDL_Surface *surface = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, const_cast<uint8_t *>(rgba),
                                               width * 4);
  SDL_IOStream *io = surface ? SDL_IOFromDynamicMem() : nullptr;
  if (io && SDL_SavePNG_IO(surface, io, false)) {
    const Sint64 size = SDL_GetIOSize(io);
    const auto *data = static_cast<const uint8_t *>(
        SDL_GetPointerProperty(SDL_GetIOProperties(io), SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER, nullptr));
    if (data && size > 0) {
      png->assign(data, data + size);
    }
  }
  if (io) {
    SDL_CloseIO(io);
  }
  SDL_DestroySurface(surface);
  if (png->empty()) {
    return fail("it could not be made into a PNG");
  }
  const char *types[] = {"image/png"};
  /* SDL's from here on: it frees the PNG whether this works or not. */
  return SDL_SetClipboardData(give_png, free_png, png.release(), types, 1) || fail("the clipboard didn't take it");
}

}  // namespace oanim
