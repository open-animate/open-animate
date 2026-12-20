/* Writing an MP4 with FFmpeg's libraries, on Linux (media/video_write.hh). */

#include "media/video_write.hh"

#include <cstring>
#include <filesystem>
#include <vector>

#include "media/ffmpeg.hh"
#include "media/media.hh"
#include "media/video_write_shared.hh"

namespace oanim {

struct VideoWriter::Data {
  std::filesystem::path path, part;
  AVFormatContext *format = nullptr;
  AvPtr<AVCodecContext> video, audio;
  AVStream *video_stream = nullptr, *audio_stream = nullptr;
  AvPtr<AVFrame> picture, heard;
  AvPtr<AVPacket> packet{av_packet_alloc()};
  bool finished = false;
  int width = 0, height = 0, even_w = 0, even_h = 0;
  int64_t frames = 0, sound_at = 0;
  std::vector<uint8_t> nv12;
  /* Sound waiting to fill one of the encoder's frames: a side after the other. */
  std::vector<float> waiting[2];

  ~Data()
  {
    if (format) {
      avio_closep(&format->pb);
      avformat_free_context(format);
    }
  }

  /* A frame to an encoder (null: no more), and what it gives to the file. */
  int encode(AVCodecContext *encoder, AVStream *stream, const AVFrame *frame)
  {
    int error = avcodec_send_frame(encoder, frame);
    while (error >= 0) {
      error = avcodec_receive_packet(encoder, packet.get());
      if (error == AVERROR(EAGAIN) || error == AVERROR_EOF) {
        return 0;
      }
      if (error >= 0) {
        av_packet_rescale_ts(packet.get(), encoder->time_base, stream->time_base);
        packet->stream_index = stream->index;
        error = av_interleaved_write_frame(format, packet.get());
      }
    }
    return error;
  }

  /* The sound waiting, a frame of it at a time; `all`: the last, shorter one too. */
  int encode_sound(bool all)
  {
    const size_t whole = size_t(std::max(audio->frame_size, 1));
    while (waiting[0].size() >= whole || (all && !waiting[0].empty())) {
      const size_t count = std::min(whole, waiting[0].size());
      int error = av_frame_make_writable(heard.get());
      if (error < 0) {
        return error;
      }
      heard->nb_samples = int(count);
      for (int side = 0; side < 2; side++) {
        std::memcpy(heard->extended_data[side], waiting[side].data(), count * sizeof(float));
        waiting[side].erase(waiting[side].begin(), waiting[side].begin() + ptrdiff_t(count));
      }
      heard->pts = sound_at;
      sound_at += int64_t(count);
      error = encode(audio.get(), audio_stream, heard.get());
      if (error < 0) {
        return error;
      }
    }
    return 0;
  }
};

VideoWriter::VideoWriter() : d_(std::make_unique<Data>()) {}

VideoWriter::~VideoWriter()
{
  const std::filesystem::path part = d_->finished ? std::filesystem::path() : d_->part;
  d_.reset();
  if (!part.empty()) {
    std::error_code ec;
    std::filesystem::remove(part, ec);
  }
}

/* The first H.264 encoder that starts: distributions differ in which of them they ship. */
static AvPtr<AVCodecContext> video_encoder(int even_w, int even_h, double fps, bool global_header)
{
  uint32_t num = 24, den = 1;
  video_rate_ratio(fps, &num, &den);
  for (const char *name : {"libx264", "libopenh264", "h264_nvenc"}) {
    const AVCodec *codec = avcodec_find_encoder_by_name(name);
    if (!codec) {
      continue;
    }
    AvPtr<AVCodecContext> encoder(avcodec_alloc_context3(codec));
    encoder->width = even_w;
    encoder->height = even_h;
    encoder->pix_fmt = AV_PIX_FMT_YUV420P;
    encoder->time_base = {int(den), int(num)};
    encoder->framerate = {int(num), int(den)};
    encoder->sample_aspect_ratio = {1, 1};
    encoder->bit_rate = int64_t(video_bits(even_w, even_h, fps));
    /* No frames made from later ones, as on Windows. */
    encoder->max_b_frames = 0;
    encoder->color_range = AVCOL_RANGE_MPEG;
    encoder->colorspace = AVCOL_SPC_BT709;
    encoder->color_primaries = AVCOL_PRI_BT709;
    encoder->color_trc = AVCOL_TRC_BT709;
    if (global_header) {
      encoder->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }
    av_opt_set(encoder->priv_data, "profile", "high", 0);
    if (avcodec_open2(encoder.get(), codec, nullptr) >= 0) {
      return encoder;
    }
  }
  return nullptr;
}

std::unique_ptr<VideoWriter> VideoWriter::open(const std::string &path, int width, int height, double fps, bool sound,
                                               std::string *r_error)
{
  const auto fail = [&](const std::string &why) {
    *r_error = why;
    return nullptr;
  };
  const int even_w = width + width % 2, even_h = height + height % 2;
  if (const std::string refused = video_size_refused(even_w, even_h); !refused.empty()) {
    return fail(refused);
  }
  std::unique_ptr<VideoWriter> made(new VideoWriter());
  Data &d = *made->d_;
  d.path = std::filesystem::path(path);
  d.width = width;
  d.height = height;
  d.even_w = even_w;
  d.even_h = even_h;
  fps = std::max(fps, 1.0);

  /* (The part file's name doesn't say what it holds.) */
  int error = avformat_alloc_output_context2(&d.format, nullptr, "mp4", nullptr);
  if (error < 0) {
    return fail("This FFmpeg can't write MP4 files");
  }
  const bool global_header = (d.format->oformat->flags & AVFMT_GLOBALHEADER) != 0;
  d.video = video_encoder(even_w, even_h, fps, global_header);
  if (!d.video) {
    return fail("This FFmpeg has no H.264 encoder (its libx264 or libopenh264 isn't installed)");
  }
  d.video_stream = avformat_new_stream(d.format, nullptr);
  d.video_stream->time_base = d.video->time_base;
  d.video_stream->avg_frame_rate = d.video->framerate;
  avcodec_parameters_from_context(d.video_stream->codecpar, d.video.get());
  if (sound) {
    const AVCodec *aac = avcodec_find_encoder(AV_CODEC_ID_AAC);
    d.audio.reset(aac ? avcodec_alloc_context3(aac) : nullptr);
    if (d.audio) {
      d.audio->sample_fmt = AV_SAMPLE_FMT_FLTP;
      d.audio->sample_rate = MEDIA_AUDIO_RATE;
      av_channel_layout_default(&d.audio->ch_layout, 2);
      d.audio->bit_rate = 192000;
      d.audio->time_base = {1, MEDIA_AUDIO_RATE};
      if (global_header) {
        d.audio->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
      }
    }
    if (!d.audio || avcodec_open2(d.audio.get(), aac, nullptr) < 0) {
      return fail("This FFmpeg has no AAC sound encoder");
    }
    d.audio_stream = avformat_new_stream(d.format, nullptr);
    d.audio_stream->time_base = d.audio->time_base;
    avcodec_parameters_from_context(d.audio_stream->codecpar, d.audio.get());
    d.heard.reset(av_frame_alloc());
    d.heard->format = d.audio->sample_fmt;
    d.heard->sample_rate = MEDIA_AUDIO_RATE;
    d.heard->nb_samples = std::max(d.audio->frame_size, 1);
    av_channel_layout_copy(&d.heard->ch_layout, &d.audio->ch_layout);
    if (av_frame_get_buffer(d.heard.get(), 0) < 0) {
      return fail("Not enough memory for the sound");
    }
  }
  d.picture.reset(av_frame_alloc());
  d.picture->format = d.video->pix_fmt;
  d.picture->width = even_w;
  d.picture->height = even_h;
  if (av_frame_get_buffer(d.picture.get(), 0) < 0) {
    return fail("Not enough memory for the video");
  }
  std::filesystem::path part = d.path;
  part += ".part";
  error = avio_open(&d.format->pb, ("file:" + part.string()).c_str(), AVIO_FLAG_WRITE);
  if (error < 0) {
    return fail("Could not write " + path + " (" + av_error_text(error) + ")");
  }
  d.part = part;
  error = avformat_write_header(d.format, nullptr);
  if (error < 0) {
    return fail("Could not write " + path + " (" + av_error_text(error) + ")");
  }
  d.nv12.resize(size_t(even_w) * size_t(even_h) * 3 / 2);
  return made;
}

bool VideoWriter::frame(const uint8_t *rgba, const float *sound, size_t count, std::string *r_error)
{
  Data &d = *d_;
  video_nv12_from_rgba(rgba, d.width, d.height, d.even_w, d.even_h, d.nv12.data());
  int error = av_frame_make_writable(d.picture.get());
  if (error >= 0) {
    AVFrame &p = *d.picture;
    for (int y = 0; y < d.even_h; y++) {
      std::memcpy(p.data[0] + ptrdiff_t(y) * p.linesize[0], d.nv12.data() + size_t(y) * size_t(d.even_w), size_t(d.even_w));
    }
    for (int y = 0; y < d.even_h / 2; y++) {
      const uint8_t *uv = d.nv12.data() + size_t(d.even_h + y) * size_t(d.even_w);
      uint8_t *u = p.data[1] + ptrdiff_t(y) * p.linesize[1], *v = p.data[2] + ptrdiff_t(y) * p.linesize[2];
      for (int x = 0; x < d.even_w / 2; x++) {
        u[x] = uv[x * 2];
        v[x] = uv[x * 2 + 1];
      }
    }
    p.pts = d.frames++;
    error = d.encode(d.video.get(), d.video_stream, &p);
  }
  if (error >= 0 && d.audio && sound && count > 0) {
    for (size_t i = 0; i < count; i++) {
      d.waiting[0].push_back(std::clamp(sound[i * 2], -1.0f, 1.0f));
      d.waiting[1].push_back(std::clamp(sound[i * 2 + 1], -1.0f, 1.0f));
    }
    error = d.encode_sound(false);
  }
  if (error < 0) {
    *r_error = "Could not write the video (" + av_error_text(error) + ")";
    return false;
  }
  return true;
}

bool VideoWriter::finish(std::string *r_error)
{
  Data &d = *d_;
  int error = d.encode(d.video.get(), d.video_stream, nullptr);
  if (error >= 0 && d.audio) {
    error = d.encode_sound(true);
    if (error >= 0) {
      error = d.encode(d.audio.get(), d.audio_stream, nullptr);
    }
  }
  if (error >= 0) {
    error = av_write_trailer(d.format);
  }
  if (const int closed = avio_closep(&d.format->pb); error >= 0) {
    error = closed;
  }
  if (error < 0) {
    *r_error = "Could not finish the video (" + av_error_text(error) + ")";
    return false;
  }
  std::error_code ec;
  std::filesystem::rename(d.part, d.path, ec);
  if (ec) {
    *r_error = "Could not replace the file: " + ec.message();
    return false;
  }
  d.finished = true;
  return true;
}

}  // namespace oanim
