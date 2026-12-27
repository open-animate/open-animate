#pragma once

/* FFmpeg's libraries with their objects freed by themselves, for media_decode_ffmpeg.cc and video_write_ffmpeg.cc. */

#include <memory>
#include <string>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace oanim {

struct AvFree {
  void operator()(AVCodecContext *c) const { avcodec_free_context(&c); }
  void operator()(AVFrame *f) const { av_frame_free(&f); }
  void operator()(AVPacket *p) const { av_packet_free(&p); }
  void operator()(SwsContext *s) const { sws_freeContext(s); }
  void operator()(SwrContext *s) const { swr_free(&s); }
};
template<typename T> using AvPtr = std::unique_ptr<T, AvFree>;

inline std::string av_error_text(int code)
{
  char text[AV_ERROR_MAX_STRING_SIZE] = {};
  av_strerror(code, text, sizeof(text));
  return text;
}

}  // namespace oanim
