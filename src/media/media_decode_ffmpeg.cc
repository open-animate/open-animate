/* Reading media with FFmpeg's libraries, on Linux (media/media_decode.hh). */

#include "media/media_decode.hh"

#include <algorithm>
#include <cmath>
#include <filesystem>

#include "media/ffmpeg.hh"

namespace oanim {

namespace {

struct InputClose {
  void operator()(AVFormatContext *f) const { avformat_close_input(&f); }
};
using InputPtr = std::unique_ptr<AVFormatContext, InputClose>;

/* A file opened: only itself, whatever it names inside (a playlist's other files or links), and its name as it is (no
 * numbered pattern, no "scheme:" read into it). */
InputPtr input_open(const std::string &path, int *r_error = nullptr)
{
  AVDictionary *options = nullptr;
  av_dict_set(&options, "protocol_whitelist", "file", 0);
  av_dict_set(&options, "pattern_type", "none", 0);
  AVFormatContext *format = nullptr;
  int error = avformat_open_input(&format, ("file:" + path).c_str(), nullptr, &options);
  av_dict_free(&options);
  InputPtr input(error < 0 ? nullptr : format);
  if (input) {
    error = avformat_find_stream_info(input.get(), nullptr);
    if (error < 0) {
      input.reset();
    }
  }
  if (r_error) {
    *r_error = error;
  }
  return input;
}

/* The first stream of a kind; a sound file's cover picture isn't a video. -1: none. */
int stream_first(const AVFormatContext &input, AVMediaType kind)
{
  for (unsigned i = 0; i < input.nb_streams; i++) {
    const AVStream &s = *input.streams[i];
    if (s.codecpar->codec_type == kind && !(s.disposition & AV_DISPOSITION_ATTACHED_PIC)) {
      return int(i);
    }
  }
  return -1;
}

AvPtr<AVCodecContext> decoder_open(const AVStream &stream)
{
  const AVCodec *codec = avcodec_find_decoder(stream.codecpar->codec_id);
  AvPtr<AVCodecContext> decoder(codec ? avcodec_alloc_context3(codec) : nullptr);
  if (!decoder || avcodec_parameters_to_context(decoder.get(), stream.codecpar) < 0) {
    return nullptr;
  }
  decoder->pkt_timebase = stream.time_base;
  decoder->thread_count = 0;
  return avcodec_open2(decoder.get(), codec, nullptr) < 0 ? nullptr : std::move(decoder);
}

/* The next frame of one stream, fed from the file. `*drained`: the file's end has been passed to the decoder. 0, or
 * FFmpeg's error (AVERROR_EOF at the end). */
int frame_next(AVFormatContext *input, AVCodecContext *decoder, int stream, AVPacket *packet, AVFrame *frame, bool *drained)
{
  while (true) {
    const int got = avcodec_receive_frame(decoder, frame);
    if (got != AVERROR(EAGAIN)) {
      return got;
    }
    if (*drained) {
      return AVERROR_EOF;
    }
    const int read = av_read_frame(input, packet);
    if (read < 0) {
      *drained = true;
      avcodec_send_packet(decoder, nullptr);
      continue;
    }
    if (packet->stream_index == stream) {
      /* A broken packet is passed over, as a player does. */
      avcodec_send_packet(decoder, packet);
    }
    av_packet_unref(packet);
  }
}

/* A decoded frame as premultiplied RGBA. `scaler` is kept for the frames after it, remade when they change. */
bool frame_to_rgba(const AVFrame &frame, AvPtr<SwsContext> &scaler, MediaFrame &r)
{
  const auto format = AVPixelFormat(frame.format);
  scaler.reset(sws_getCachedContext(scaler.release(), frame.width, frame.height, format, frame.width, frame.height,
                                    AV_PIX_FMT_RGBA, SWS_BILINEAR | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT, nullptr, nullptr,
                                    nullptr));
  if (!scaler || frame.width <= 0 || frame.height <= 0) {
    return false;
  }
  /* The matrix the file names; where it names none, as players take it: high definition is BT.709. */
  const int space = frame.colorspace != AVCOL_SPC_UNSPECIFIED && frame.colorspace != AVCOL_SPC_RGB ? int(frame.colorspace)
                    : frame.height >= 720 && frame.color_range != AVCOL_RANGE_JPEG                 ? int(SWS_CS_ITU709)
                                                                                                   : int(SWS_CS_ITU601);
  const int *matrix = sws_getCoefficients(space);
  const bool old_full = format == AV_PIX_FMT_YUVJ420P || format == AV_PIX_FMT_YUVJ422P || format == AV_PIX_FMT_YUVJ444P ||
                        format == AV_PIX_FMT_YUVJ440P || format == AV_PIX_FMT_YUVJ411P;
  sws_setColorspaceDetails(scaler.get(), matrix, old_full || frame.color_range == AVCOL_RANGE_JPEG, matrix, 1, 0, 1 << 16,
                           1 << 16);
  r.width = frame.width;
  r.height = frame.height;
  /* Rows with room at their ends: the scaler's fast paths write a little past a narrow one. */
  const int stride = FFALIGN(frame.width * 4, 64);
  std::vector<uint8_t> rows(size_t(stride) * size_t(frame.height) + 64);
  uint8_t *to[4] = {rows.data(), nullptr, nullptr, nullptr};
  const int strides[4] = {stride, 0, 0, 0};
  if (sws_scale(scaler.get(), frame.data, frame.linesize, 0, frame.height, to, strides) <= 0) {
    return false;
  }
  r.rgba.resize(size_t(r.width) * size_t(r.height) * 4);
  for (int y = 0; y < r.height; y++) {
    const uint8_t *from = rows.data() + size_t(y) * size_t(stride);
    uint8_t *out = r.rgba.data() + size_t(y) * size_t(r.width) * 4;
    for (int x = 0; x < r.width * 4; x += 4) {
      const int a = from[x + 3];
      for (int c = 0; c < 3; c++) {
        out[x + c] = a == 255 ? from[x + c] : uint8_t((from[x + c] * a + 127) / 255);
      }
      out[x + 3] = uint8_t(a);
    }
  }
  return true;
}

double seconds_of(int64_t time, AVRational base)
{
  return time == AV_NOPTS_VALUE ? 0.0 : double(time) * av_q2d(base);
}

/* How much later than the file (where its picture's time begins too) a sound stream starts, going by its first decoded
 * frame. A stream that starts the file itself, as one does whose encoder puts a little silence before 0, isn't late,
 * nor is a sound file's own. */
double sound_late(const AVFormatContext &input, const AVStream &sound, const AVFrame &first)
{
  if (stream_first(input, AVMEDIA_TYPE_VIDEO) < 0 || input.start_time == AV_NOPTS_VALUE ||
      sound.start_time == AV_NOPTS_VALUE || first.best_effort_timestamp == AV_NOPTS_VALUE)
  {
    return 0.0;
  }
  const double start = double(input.start_time) / AV_TIME_BASE;
  /* (The two starts are kept in units of their own.) */
  if (seconds_of(sound.start_time, sound.time_base) - start < 1e-3) {
    return 0.0;
  }
  const double late = seconds_of(first.best_effort_timestamp, sound.time_base) - start;
  return late > 0.0 && late < SOUND_LATE_MOST ? late : 0.0;
}

class VideoReaderFfmpeg : public VideoReader {
 public:
  InputPtr input;
  AvPtr<AVCodecContext> decoder;
  AvPtr<AVPacket> packet{av_packet_alloc()};
  AvPtr<AVFrame> frame{av_frame_alloc()};
  AvPtr<SwsContext> scaler;
  int stream = -1;
  bool drained = false;
  /* Where the file's own time begins: 0 here. */
  double start = 0.0;

  const AVStream &video() const { return *input->streams[stream]; }
  int width() const override { return decoder->width; }
  int height() const override { return decoder->height; }

  double fps() const override
  {
    const AVRational rate = av_guess_frame_rate(input.get(), input->streams[stream], nullptr);
    return rate.num > 0 && rate.den > 0 ? av_q2d(rate) : 0.0;
  }

  void seek(double seconds) override
  {
    const int64_t to = int64_t(std::llround((seconds + start) / av_q2d(video().time_base)));
    if (av_seek_frame(input.get(), stream, to, AVSEEK_FLAG_BACKWARD) < 0) {
      /* Before its first keyframe, or a file that can't be searched: from the beginning. */
      av_seek_frame(input.get(), stream, 0, AVSEEK_FLAG_BACKWARD | AVSEEK_FLAG_ANY);
    }
    avcodec_flush_buffers(decoder.get());
    drained = false;
  }

  bool next(double *r_time, double *r_duration, bool *r_failed) override
  {
    const int got = frame_next(input.get(), decoder.get(), stream, packet.get(), frame.get(), &drained);
    *r_failed = got < 0 && got != AVERROR_EOF;
    if (got < 0) {
      return false;
    }
    *r_time = seconds_of(frame->best_effort_timestamp, video().time_base) - start;
    *r_duration = seconds_of(frame->duration, video().time_base);
    return true;
  }

  bool picture(MediaFrame &r_frame) override { return frame_to_rgba(*frame, scaler, r_frame); }
};

}  // namespace

void media_decode_start()
{
  /* What FFmpeg finds odd in a file is the app's to say. */
  av_log_set_level(AV_LOG_QUIET);
}

void media_decode_stop() {}

bool media_decode_image(const std::string &path, MediaFrame &r_frame, std::string *r_error)
{
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    *r_error = "The file is missing";
    return false;
  }
  const InputPtr input = input_open(path);
  int stream = input ? stream_first(*input, AVMEDIA_TYPE_VIDEO) : -1;
  if (stream < 0) {
    *r_error = "This image can't be read";
    return false;
  }
  /* A format with several pictures (an icon's sizes) has a stream of each: the first, as elsewhere. */
  const AvPtr<AVCodecContext> decoder = decoder_open(*input->streams[stream]);
  if (!decoder) {
    *r_error = "This image can't be read (its codec isn't installed)";
    return false;
  }
  const AvPtr<AVPacket> packet(av_packet_alloc());
  const AvPtr<AVFrame> frame(av_frame_alloc());
  AvPtr<SwsContext> scaler;
  bool drained = false;
  if (frame_next(input.get(), decoder.get(), stream, packet.get(), frame.get(), &drained) < 0) {
    *r_error = "The image has no picture in it";
    return false;
  }
  if (!frame_to_rgba(*frame, scaler, r_frame)) {
    *r_error = "This image's pixels can't be read";
    return false;
  }
  return true;
}

std::unique_ptr<VideoReader> VideoReader::open(const std::string &path)
{
  auto made = std::make_unique<VideoReaderFfmpeg>();
  made->input = input_open(path);
  made->stream = made->input ? stream_first(*made->input, AVMEDIA_TYPE_VIDEO) : -1;
  if (made->stream < 0) {
    return nullptr;
  }
  made->decoder = decoder_open(made->video());
  if (!made->decoder || made->decoder->width <= 0 || made->decoder->height <= 0) {
    return nullptr;
  }
  /* The other streams' packets aren't read at all. */
  for (unsigned i = 0; i < made->input->nb_streams; i++) {
    made->input->streams[i]->discard = int(i) == made->stream ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
  }
  if (made->input->start_time != AV_NOPTS_VALUE) {
    made->start = double(made->input->start_time) / AV_TIME_BASE;
  }
  return made;
}

bool media_decode_streams(const std::string &path, MediaStreams *r_streams, std::string *r_error)
{
  int error = 0;
  const InputPtr input = input_open(path, &error);
  if (!input) {
    *r_error = "FFmpeg can't play this file (" + av_error_text(error) + ")";
    return false;
  }
  r_streams->video = stream_first(*input, AVMEDIA_TYPE_VIDEO) >= 0;
  r_streams->audio = stream_first(*input, AVMEDIA_TYPE_AUDIO) >= 0;
  r_streams->duration = input->duration > 0 ? double(input->duration) / AV_TIME_BASE : 0.0;
  return true;
}

bool media_decode_sound(const std::string &path, std::vector<float> *r_samples, int *r_channels, int *r_rate)
{
  const InputPtr input = input_open(path);
  const int stream = input ? stream_first(*input, AVMEDIA_TYPE_AUDIO) : -1;
  if (stream < 0) {
    return false;
  }
  const AvPtr<AVCodecContext> decoder = decoder_open(*input->streams[stream]);
  if (!decoder) {
    return false;
  }
  r_samples->clear();
  *r_channels = *r_rate = 0;
  const AvPtr<AVPacket> packet(av_packet_alloc());
  const AvPtr<AVFrame> frame(av_frame_alloc());
  /* Only the samples' form changes here, to interleaved floats; media.cc does the rest. */
  AvPtr<SwrContext> convert;
  bool drained = false;
  while (frame_next(input.get(), decoder.get(), stream, packet.get(), frame.get(), &drained) >= 0) {
    const int channels = frame->ch_layout.nb_channels;
    if (!convert) {
      SwrContext *made = nullptr;
      if (channels < 1 || frame->sample_rate < 1 ||
          swr_alloc_set_opts2(&made, &frame->ch_layout, AV_SAMPLE_FMT_FLT, frame->sample_rate, &frame->ch_layout,
                              AVSampleFormat(frame->format), frame->sample_rate, 0, nullptr) < 0 ||
          swr_init(made) < 0)
      {
        swr_free(&made);
        return false;
      }
      convert.reset(made);
      *r_channels = channels;
      *r_rate = frame->sample_rate;
      const double late = sound_late(*input, *input->streams[stream], *frame);
      r_samples->assign(size_t(std::llround(late * *r_rate)) * size_t(channels), 0.0f);
    }
    if (channels != *r_channels || frame->sample_rate != *r_rate) {
      /* A stream that changes halfway: what came before it is what there is. */
      break;
    }
    const size_t had = r_samples->size();
    r_samples->resize(had + size_t(frame->nb_samples) * size_t(channels));
    uint8_t *out = reinterpret_cast<uint8_t *>(r_samples->data() + had);
    const int made = swr_convert(convert.get(), &out, frame->nb_samples,
                                 const_cast<const uint8_t **>(frame->extended_data), frame->nb_samples);
    r_samples->resize(had + size_t(std::max(made, 0)) * size_t(channels));
  }
  return *r_channels > 0;
}

}  // namespace oanim
