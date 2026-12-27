#pragma once

/* Reading a media file with what the system has: Windows' own decoders (media_decode_win.cc) or FFmpeg on Linux
 * (media_decode_ffmpeg.cc). media.cc keeps what they give, and says when. Every function here may be called from any
 * thread, a reader from one at a time. */

#include <memory>
#include <string>
#include <vector>

#include "media/media.hh"

namespace oanim {

/* Once at startup, on the main thread, and at exit. */
void media_decode_start();
void media_decode_stop();

/* An image file's picture at its own size: premultiplied RGBA, the top row first. */
bool media_decode_image(const std::string &path, MediaFrame &r_frame, std::string *r_error);

/* What a video or sound file holds, from its header. False with `r_error` when it can't be opened. */
struct MediaStreams {
  double duration = 0.0;
  bool video = false;
  bool audio = false;
};
bool media_decode_streams(const std::string &path, MediaStreams *r_streams, std::string *r_error);

/* Decodes a file's first video stream, frame after frame. */
class VideoReader {
 public:
  /* Null when the file or its codec can't be read. */
  static std::unique_ptr<VideoReader> open(const std::string &path);
  virtual ~VideoReader() = default;

  /* The size shown, and the (average) frame rate (0: not said). */
  virtual int width() const = 0;
  virtual int height() const = 0;
  virtual double fps() const = 0;

  /* Goes to the keyframe at or before `seconds`. */
  virtual void seek(double seconds) = 0;
  /* Decodes the next frame, saying where it shows and for how long (seconds; 0: not said). False at the end, or when
   * the file can't be read further. */
  virtual bool next(double *r_time, double *r_duration, bool *r_failed) = 0;
  /* The frame just decoded, as a picture (its size, pixels). */
  virtual bool picture(MediaFrame &r_frame) = 0;
};

/* A sound starting later than this after its picture, in seconds, is a broken file's time, not a start to wait for. */
constexpr double SOUND_LATE_MOST = 3600.0;

/* A file's first sound stream, whole: interleaved floats as the file has them, after as much silence as it starts later
 * than the file does where that has a picture too. */
bool media_decode_sound(const std::string &path, std::vector<float> *r_samples, int *r_channels, int *r_rate);

}  // namespace oanim
