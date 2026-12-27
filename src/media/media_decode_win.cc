/* Reading media with Windows' own decoders (media/media_decode.hh): WIC for images, Media Foundation for video and
 * sound. */

#include "media/media_decode.hh"

#include <windows.h>

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <utility>

namespace oanim {

using Microsoft::WRL::ComPtr;

static std::wstring widen(const std::string &s)
{
  if (s.empty()) {
    return {};
  }
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
  return w;
}

/* COM on the calling thread, once. Worker threads take the multithreaded model; the main thread is
 * single-threaded (media_decode_start), as OLE needs: SDL's OleInitialize fails on a multithreaded thread and
 * falls back to drops that carry no position. */
static thread_local bool g_com_done = false;

static void com_thread()
{
  if (!g_com_done) {
    g_com_done = true;
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    (void)hr;
  }
}

static bool g_mf_started = false;

void media_decode_start()
{
  if (!g_com_done) {
    g_com_done = true;
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    (void)hr;
  }
  g_mf_started = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_FULL));
}

void media_decode_stop()
{
  if (g_mf_started) {
    MFShutdown();
    g_mf_started = false;
  }
}

/* Reads an image file with WIC (premultiplied RGBA, top row first). */
bool media_decode_image(const std::string &path, MediaFrame &r_frame, std::string *r_error)
{
  com_thread();
  ComPtr<IWICImagingFactory> factory;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
    *r_error = "Windows Imaging isn't available";
    return false;
  }
  ComPtr<IWICBitmapDecoder> decoder;
  if (FAILED(factory->CreateDecoderFromFilename(widen(path).c_str(), nullptr, GENERIC_READ,
                                                WICDecodeMetadataCacheOnDemand, &decoder)))
  {
    *r_error = std::filesystem::exists(std::filesystem::path(widen(path))) ? "Windows can't read this image" : "The file is missing";
    return false;
  }
  ComPtr<IWICBitmapFrameDecode> frame;
  if (FAILED(decoder->GetFrame(0, &frame))) {
    *r_error = "The image has no picture in it";
    return false;
  }
  UINT w = 0, h = 0;
  frame->GetSize(&w, &h);
  ComPtr<IWICBitmapSource> converted;
  if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPRGBA, frame.Get(), &converted)) || w == 0 || h == 0) {
    *r_error = "Windows can't convert this image";
    return false;
  }
  r_frame.width = int(w);
  r_frame.height = int(h);
  r_frame.rgba.resize(size_t(w) * h * 4);
  if (FAILED(converted->CopyPixels(nullptr, w * 4, UINT(r_frame.rgba.size()), r_frame.rgba.data()))) {
    *r_error = "Windows can't read this image's pixels";
    return false;
  }
  return true;
}

static int64_t to_hns(double seconds)
{
  return int64_t(std::llround(seconds * 1e7));
}

static double from_hns(int64_t hns)
{
  return double(hns) * 1e-7;
}

/* How much later than their streams' own times an MP4's first picture and sound streams play, by its edit lists: Media
 * Foundation reads no edit list, so a picture coded with frames out of order came its reordering late, and a sound that
 * waits before it starts didn't wait. 0 for any other file. */
struct StreamStarts {
  double video = 0.0, audio = 0.0;
};

namespace {

/* Big-endian numbers and boxes of an MP4's header, read within what there is. */
struct Boxes {
  const uint8_t *data = nullptr;
  size_t size = 0;

  uint64_t number(size_t at, int bytes) const
  {
    uint64_t v = 0;
    for (int i = 0; i < bytes; i++) {
      v = v << 8 | (at + size_t(i) < size ? data[at + size_t(i)] : 0);
    }
    return v;
  }
  /* What is inside each box of `type`, `run` told of one after another till it says stop (false). */
  template<typename Run> void each(const char *type, Run &&run) const
  {
    for (size_t at = 0; at + 8 <= size;) {
      uint64_t length = number(at, 4);
      size_t head = 8;
      if (length == 1) {
        length = number(at + 8, 8);
        head = 16;
      }
      if (length == 0 || length > size - at) {
        length = size - at;
      }
      if (length < head) {
        return;
      }
      if (std::memcmp(data + at + 4, type, 4) == 0 && !run(Boxes{data + at + head, size_t(length) - head})) {
        return;
      }
      at += size_t(length);
    }
  }
  Boxes first(const char *type) const
  {
    Boxes found;
    each(type, [&](const Boxes &b) {
      found = b;
      return false;
    });
    return found;
  }
};

}  // namespace

/* The units a second of a movie's or a track's header (mvhd, mdhd). */
static double boxes_timescale(const Boxes &header)
{
  return double(header.number(header.number(0, 1) == 1 ? 20 : 12, 4));
}

static StreamStarts stream_starts(const std::string &path)
{
  std::ifstream in(std::filesystem::path(widen(path)), std::ios::binary);
  in.seekg(0, std::ios::end);
  const uint64_t end = in ? uint64_t(in.tellg()) : 0;
  std::vector<uint8_t> movie;
  for (uint64_t at = 0; at + 8 <= end;) {
    uint8_t head[16] = {};
    in.clear();
    in.seekg(std::streamoff(at));
    in.read(reinterpret_cast<char *>(head), 16);
    const Boxes h{head, sizeof(head)};
    if (at == 0 && std::memcmp(head + 4, "ftyp", 4) != 0) {
      return {};
    }
    uint64_t length = h.number(0, 4), skip = 8;
    if (length == 1) {
      length = h.number(8, 8);
      skip = 16;
    }
    if (length == 0 || length > end - at) {
      length = end - at;
    }
    if (length < skip) {
      return {};
    }
    if (std::memcmp(head + 4, "moov", 4) == 0) {
      /* (Longer than any header is: a broken file.) */
      if (length > (uint64_t(1) << 28)) {
        return {};
      }
      movie.resize(size_t(length - skip));
      in.clear();
      in.seekg(std::streamoff(at + skip));
      in.read(reinterpret_cast<char *>(movie.data()), std::streamsize(movie.size()));
      break;
    }
    at += length;
  }
  StreamStarts starts;
  bool have_video = false, have_audio = false;
  const Boxes moov{movie.data(), movie.size()};
  const double movie_scale = boxes_timescale(moov.first("mvhd"));
  moov.each("trak", [&](const Boxes &track) {
    const Boxes media = track.first("mdia");
    const uint64_t kind = media.first("hdlr").number(8, 4);
    const bool video = kind == 0x76696465 /* vide */, audio = kind == 0x736f756e /* soun */;
    if ((video && have_video) || (audio && have_audio) || (!video && !audio)) {
      return true;
    }
    (video ? have_video : have_audio) = true;
    const Boxes edits = track.first("edts").first("elst");
    const double scale = boxes_timescale(media.first("mdhd"));
    const bool wide = edits.number(0, 1) == 1;
    const size_t row = wide ? 20 : 12;
    double late = 0.0;
    for (size_t at = 8; movie_scale > 0.0 && scale > 0.0 && at + row <= edits.size; at += row) {
      const uint64_t length = edits.number(at, wide ? 8 : 4);
      const int64_t from = wide ? int64_t(edits.number(at + 8, 8)) : int64_t(int32_t(edits.number(at + 4, 4)));
      if (from >= 0) {
        late -= double(from) / scale;
        (video ? starts.video : starts.audio) = std::fabs(late) < SOUND_LATE_MOST ? late : 0.0;
        break;
      }
      /* Nothing plays that long first. */
      late += double(length) / movie_scale;
    }
    return true;
  });
  return starts;
}

/* A reader for a file's first video stream, giving RGB32. */
static ComPtr<IMFSourceReader> video_reader(const std::string &path)
{
  com_thread();
  if (!g_mf_started) {
    return nullptr;
  }
  ComPtr<IMFAttributes> attrs;
  MFCreateAttributes(&attrs, 2);
  attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
  ComPtr<IMFSourceReader> reader;
  if (FAILED(MFCreateSourceReaderFromURL(widen(path).c_str(), attrs.Get(), &reader))) {
    return nullptr;
  }
  reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
  if (FAILED(reader->SetStreamSelection(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE))) {
    return nullptr;
  }
  ComPtr<IMFMediaType> type;
  MFCreateMediaType(&type);
  type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
  if (FAILED(reader->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, type.Get()))) {
    return nullptr;
  }
  return reader;
}

/* The decoded picture's layout: its size, the part shown (the display aperture: a 1080p video is
 * often decoded 1088 tall) and its row stride (negative: bottom-up). */
struct VideoLayout {
  int width = 0, height = 0;
  int crop_x = 0, crop_y = 0, crop_w = 0, crop_h = 0;
  LONG stride = 0;
  double fps = 0.0;
};

static bool video_layout(IMFSourceReader *reader, VideoLayout &r)
{
  ComPtr<IMFMediaType> type;
  if (FAILED(reader->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &type))) {
    return false;
  }
  UINT32 w = 0, h = 0;
  MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &w, &h);
  r.width = int(w);
  r.height = int(h);
  r.crop_w = r.width;
  r.crop_h = r.height;
  MFVideoArea area{};
  if (SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8 *>(&area), sizeof(area), nullptr))) {
    r.crop_x = area.OffsetX.value;
    r.crop_y = area.OffsetY.value;
    r.crop_w = std::clamp(int(area.Area.cx), 1, r.width - r.crop_x);
    r.crop_h = std::clamp(int(area.Area.cy), 1, r.height - r.crop_y);
  }
  UINT32 stride = 0;
  if (SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride))) {
    r.stride = LONG(int32_t(stride));
  }
  else {
    MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1, w, &r.stride);
  }
  UINT32 num = 0, den = 0;
  if (SUCCEEDED(MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &num, &den)) && den != 0) {
    r.fps = double(num) / double(den);
  }
  return r.width > 0 && r.height > 0;
}

static double reader_duration(IMFSourceReader *reader)
{
  PROPVARIANT var;
  PropVariantInit(&var);
  double seconds = 0.0;
  if (SUCCEEDED(reader->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &var))) {
    seconds = from_hns(int64_t(var.uhVal.QuadPart));
  }
  PropVariantClear(&var);
  return seconds;
}

/* A decoded sample as a picture (BGRX rows to premultiplied RGBA, the display aperture only). */
static bool sample_to_frame(IMFSample *sample, const VideoLayout &l, MediaFrame &r)
{
  ComPtr<IMFMediaBuffer> buffer;
  if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) {
    return false;
  }
  BYTE *data = nullptr;
  LONG pitch = l.stride;
  ComPtr<IMF2DBuffer> buffer2d;
  bool locked2d = false;
  DWORD length = 0;
  if (SUCCEEDED(buffer.As(&buffer2d)) && SUCCEEDED(buffer2d->Lock2D(&data, &pitch))) {
    locked2d = true;
  }
  else if (FAILED(buffer->Lock(&data, nullptr, &length))) {
    return false;
  }
  else if (pitch < 0) {
    /* A bottom-up buffer from Lock(): its first row is at the end. */
    data += size_t(l.height - 1) * size_t(-pitch);
  }
  r.width = l.crop_w;
  r.height = l.crop_h;
  r.rgba.resize(size_t(r.width) * r.height * 4);
  for (int y = 0; y < r.height; y++) {
    const BYTE *row = data + ptrdiff_t(y + l.crop_y) * pitch + ptrdiff_t(l.crop_x) * 4;
    uint8_t *out = &r.rgba[size_t(y) * r.width * 4];
    for (int x = 0; x < r.width; x++) {
      out[x * 4 + 0] = row[x * 4 + 2];
      out[x * 4 + 1] = row[x * 4 + 1];
      out[x * 4 + 2] = row[x * 4 + 0];
      out[x * 4 + 3] = 255;
    }
  }
  if (locked2d) {
    buffer2d->Unlock2D();
  }
  else {
    buffer->Unlock();
  }
  return true;
}

namespace {

class VideoReaderWin : public VideoReader {
 public:
  ComPtr<IMFSourceReader> reader;
  VideoLayout layout;
  ComPtr<IMFSample> sample;
  double late = 0.0;  // how much later than its own times it plays (StreamStarts)

  int width() const override { return layout.crop_w; }
  int height() const override { return layout.crop_h; }
  double fps() const override { return layout.fps; }

  void seek(double seconds) override
  {
    com_thread();
    PROPVARIANT var;
    InitPropVariantFromInt64(std::max(to_hns(seconds - late), int64_t(0)), &var);
    reader->SetCurrentPosition(GUID_NULL, var);
    PropVariantClear(&var);
  }

  bool next(double *r_time, double *r_duration, bool *r_failed) override
  {
    com_thread();
    *r_failed = false;
    while (true) {
      DWORD stream = 0, flags = 0;
      LONGLONG ts = 0;
      sample.Reset();
      if (FAILED(reader->ReadSample(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, &stream, &flags, &ts, &sample))) {
        *r_failed = true;
        return false;
      }
      if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
        return false;
      }
      if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
        video_layout(reader.Get(), layout);
      }
      if (sample) {
        LONGLONG duration = 0;
        sample->GetSampleDuration(&duration);
        *r_time = from_hns(ts) + late;
        *r_duration = duration > 0 ? from_hns(duration) : 0.0;
        return true;
      }
    }
  }

  bool picture(MediaFrame &r_frame) override { return sample && sample_to_frame(sample.Get(), layout, r_frame); }
};

}  // namespace

std::unique_ptr<VideoReader> VideoReader::open(const std::string &path)
{
  auto made = std::make_unique<VideoReaderWin>();
  made->reader = video_reader(path);
  if (!made->reader || !video_layout(made->reader.Get(), made->layout)) {
    return nullptr;
  }
  made->late = stream_starts(path).video;
  return made;
}

bool media_decode_streams(const std::string &path, MediaStreams *r_streams, std::string *r_error)
{
  if (!g_mf_started) {
    *r_error = "Windows Media Foundation isn't available";
    return false;
  }
  com_thread();
  ComPtr<IMFSourceReader> reader;
  if (FAILED(MFCreateSourceReaderFromURL(widen(path).c_str(), nullptr, &reader))) {
    *r_error = "Windows can't play this file (its format or codec isn't installed)";
    return false;
  }
  r_streams->duration = reader_duration(reader.Get());
  ComPtr<IMFMediaType> audio, video;
  r_streams->audio = SUCCEEDED(reader->GetNativeMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, &audio));
  r_streams->video = SUCCEEDED(reader->GetNativeMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, &video));
  return true;
}

bool media_decode_sound(const std::string &path, std::vector<float> *r_samples, int *r_channels, int *r_rate)
{
  com_thread();
  if (!g_mf_started) {
    return false;
  }
  ComPtr<IMFSourceReader> reader;
  if (FAILED(MFCreateSourceReaderFromURL(widen(path).c_str(), nullptr, &reader))) {
    return false;
  }
  reader->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
  if (FAILED(reader->SetStreamSelection(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE))) {
    return false;
  }
  ComPtr<IMFMediaType> want;
  MFCreateMediaType(&want);
  want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
  want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
  if (FAILED(reader->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, want.Get()))) {
    return false;
  }
  ComPtr<IMFMediaType> type;
  reader->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &type);
  *r_channels = int(MFGetAttributeUINT32(type.Get(), MF_MT_AUDIO_NUM_CHANNELS, 2));
  *r_rate = int(MFGetAttributeUINT32(type.Get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, MEDIA_AUDIO_RATE));
  r_samples->clear();
  ComPtr<IMFMediaType> video;
  const bool has_video = SUCCEEDED(reader->GetNativeMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, &video));
  bool first = true;
  while (true) {
    DWORD stream = 0, flags = 0;
    LONGLONG ts = 0;
    ComPtr<IMFSample> sample;
    if (FAILED(reader->ReadSample(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, &stream, &flags, &ts, &sample)) ||
        (flags & MF_SOURCE_READERF_ENDOFSTREAM))
    {
      break;
    }
    if (!sample) {
      continue;
    }
    if (std::exchange(first, false) && has_video) {
      const double late = from_hns(ts) + stream_starts(path).audio;
      if (late > 1e-3 && late < SOUND_LATE_MOST) {
        /* It starts later than the picture: as much silence first. */
        r_samples->assign(size_t(std::llround(late * double(*r_rate))) * size_t(*r_channels), 0.0f);
      }
    }
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) {
      continue;
    }
    BYTE *data = nullptr;
    DWORD length = 0;
    if (SUCCEEDED(buffer->Lock(&data, nullptr, &length))) {
      const float *f = reinterpret_cast<const float *>(data);
      r_samples->insert(r_samples->end(), f, f + length / sizeof(float));
      buffer->Unlock();
    }
  }
  return true;
}

}  // namespace oanim
