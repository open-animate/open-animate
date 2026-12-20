/* Media in the iPad's engine: none decoded there. A Media layer's pictures stay the PC's, sent as pixels for the frame
 * shown (media_web_put); a file with none sent is left out, as the PC's renderer does while a frame is still
 * decoding. */

#include "media/media.hh"

#include <algorithm>
#include <cmath>
#include <map>

namespace oanim {

void media_fit_size(int w, int h, int *r_w, int *r_h)
{
  /* As the PC's (media.cc). */
  const int longer = std::max(w, h);
  if (longer <= MEDIA_MAX_SIZE) {
    *r_w = w;
    *r_h = h;
    return;
  }
  const double scale = double(MEDIA_MAX_SIZE) / double(longer);
  *r_w = std::max(1, int(std::lround(w * scale)));
  *r_h = std::max(1, int(std::lround(h * scale)));
}

void media_init() {}
void media_shutdown() {}

MediaKind media_kind_from_path(const std::string &)
{
  return MediaKind::None;
}

std::vector<std::string> media_sequence_files(const std::string &)
{
  return {};
}

MediaInfo media_probe(const std::string &, bool)
{
  MediaInfo info;
  info.error = "Media isn't read on the iPad";
  return info;
}

static std::map<std::string, MediaFramePtr> &frames_put()
{
  static std::map<std::string, MediaFramePtr> frames;
  return frames;
}

void media_web_put(const std::string &path, std::shared_ptr<MediaFrame> frame)
{
  /* A new serial, so the renderer's texture of it is made again. */
  static uint64_t serial = 0;
  frame->serial = ++serial;
  frames_put()[path] = std::move(frame);
}

MediaFramePtr media_frame(const std::string &path, bool, double, bool, bool *r_exact)
{
  const auto it = frames_put().find(path);
  if (r_exact) {
    *r_exact = it != frames_put().end();
  }
  return it != frames_put().end() ? it->second : nullptr;
}

MediaSoundPtr media_sound(const std::string &, bool)
{
  return nullptr;
}

MediaThumbsPtr media_thumbnails(const std::string &, bool)
{
  return nullptr;
}

void media_reload(const std::string &) {}

uint64_t media_generation()
{
  return 0;
}

}  // namespace oanim
