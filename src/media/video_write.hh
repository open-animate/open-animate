#pragma once

/* Writes pictures and sound into an MP4 file (H.264 video, AAC sound) with Windows' own encoders, or FFmpeg's on
 * Linux, as media.cc reads them. The file is made beside its place under another name and put there by `finish`, so a render stopped halfway
 * leaves a file that was there as it was. */

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace oanim {

/* What Windows' H.264 encoder takes: no picture larger, or smaller, than these (sides swapped for a tall one). The same
 * on Linux, so a project renders on both. */
inline constexpr int VIDEO_MAX_LONG = 4096, VIDEO_MAX_SHORT = 2304, VIDEO_MIN = 48;

class VideoWriter {
 public:
  /* Null with `r_error` filled when it can't be made. `sound`: the file has a sound track, stereo at MEDIA_AUDIO_RATE.
   * An odd side is written a pixel longer, its edge repeated (the encoder takes even ones only). */
  static std::unique_ptr<VideoWriter> open(const std::string &path, int width, int height, double fps, bool sound,
                                           std::string *r_error);
  /* Not finished: the part file is deleted. */
  ~VideoWriter();

  /* The next frame: width * height RGBA pixels, the top row first (alpha left out), and its share of the sound
   * (`count` stereo floats, interleaved; null without a sound track). */
  bool frame(const uint8_t *rgba, const float *sound, size_t count, std::string *r_error);
  bool finish(std::string *r_error);

 private:
  VideoWriter();
  struct Data;
  std::unique_ptr<Data> d_;
};

}  // namespace oanim
