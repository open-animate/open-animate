#include "media/video_write.hh"

#include <windows.h>

#include <codecapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

#include "media/media.hh"
#include "media/video_write_shared.hh"

namespace oanim {

using Microsoft::WRL::ComPtr;

namespace {

constexpr LONGLONG TICKS = 10000000; /* Media Foundation's time, in a second. */

std::filesystem::path path_of(const std::string &path)
{
  return std::filesystem::path(std::u8string(path.begin(), path.end()));
}

ComPtr<IMFSample> sample_of(const void *bytes, size_t size, LONGLONG time, LONGLONG duration)
{
  ComPtr<IMFMediaBuffer> buffer;
  ComPtr<IMFSample> sample;
  BYTE *data = nullptr;
  if (FAILED(MFCreateMemoryBuffer(DWORD(size), &buffer)) || FAILED(buffer->Lock(&data, nullptr, nullptr))) {
    return nullptr;
  }
  std::memcpy(data, bytes, size);
  buffer->Unlock();
  buffer->SetCurrentLength(DWORD(size));
  if (FAILED(MFCreateSample(&sample)) || FAILED(sample->AddBuffer(buffer.Get()))) {
    return nullptr;
  }
  sample->SetSampleTime(time);
  sample->SetSampleDuration(duration);
  return sample;
}

std::string with_code(const std::string &what, HRESULT hr)
{
  char code[24];
  std::snprintf(code, sizeof(code), " (0x%08lX)", static_cast<unsigned long>(hr));
  return what + code;
}

}  // namespace

struct VideoWriter::Data {
  std::filesystem::path path, part;
  ComPtr<IMFSinkWriter> writer;
  DWORD video = 0, audio = 0;
  bool has_sound = false, finished = false;
  int width = 0, height = 0, even_w = 0, even_h = 0;
  double fps = 24.0;
  LONGLONG frames = 0, sound_at = 0;
  std::vector<uint8_t> nv12;
  std::vector<int16_t> pcm;
};

VideoWriter::VideoWriter() : d_(std::make_unique<Data>()) {}

VideoWriter::~VideoWriter()
{
  d_->writer.Reset();
  if (!d_->finished && !d_->part.empty()) {
    std::error_code ec;
    std::filesystem::remove(d_->part, ec);
  }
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
  /* A file open elsewhere couldn't be replaced at the end: said now, not after the whole render. */
  const HANDLE there =
      CreateFileW(path_of(path).c_str(), GENERIC_WRITE | DELETE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  if (there != INVALID_HANDLE_VALUE) {
    CloseHandle(there);
  }
  else if (const DWORD why = GetLastError(); why == ERROR_SHARING_VIOLATION || why == ERROR_ACCESS_DENIED) {
    return fail("The file can't be replaced: it may be open in another app");
  }
  std::unique_ptr<VideoWriter> made(new VideoWriter());
  Data &d = *made->d_;
  d.path = path_of(path);
  d.width = width;
  d.height = height;
  d.even_w = even_w;
  d.even_h = even_h;
  d.fps = std::max(fps, 1.0);
  d.has_sound = sound;

  ComPtr<IMFAttributes> attrs;
  MFCreateAttributes(&attrs, 1);
  /* The part file's name doesn't say what it holds. */
  attrs->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
  std::filesystem::path part = d.path;
  part += ".part";
  HRESULT hr = MFCreateSinkWriterFromURL(part.c_str(), nullptr, attrs.Get(), &d.writer);
  if (FAILED(hr)) {
    return fail(with_code("Could not write " + path, hr));
  }
  d.part = part;
  UINT32 num = 24, den = 1;
  video_rate_ratio(d.fps, &num, &den);
  /* Both ends of the encoder: what it makes and what it is given. */
  const auto video_type = [&](const GUID &format) {
    ComPtr<IMFMediaType> type;
    MFCreateMediaType(&type);
    type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    type->SetGUID(MF_MT_SUBTYPE, format);
    type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
    type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
    type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
    type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
    MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, UINT32(even_w), UINT32(even_h));
    MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, num, den);
    MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    return type;
  };
  const ComPtr<IMFMediaType> coded = video_type(MFVideoFormat_H264);
  coded->SetUINT32(MF_MT_AVG_BITRATE, UINT32(video_bits(even_w, even_h, d.fps)));
  coded->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
  hr = d.writer->AddStream(coded.Get(), &d.video);
  if (SUCCEEDED(hr)) {
    /* No frames made from later ones: the file would start a frame late to make room for them, behind its sound. */
    ComPtr<IMFAttributes> encoder;
    MFCreateAttributes(&encoder, 1);
    encoder->SetUINT32(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
    hr = d.writer->SetInputMediaType(d.video, video_type(MFVideoFormat_NV12).Get(), encoder.Get());
  }
  if (SUCCEEDED(hr) && sound) {
    const auto audio_type = [](const GUID &format) {
      ComPtr<IMFMediaType> type;
      MFCreateMediaType(&type);
      type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
      type->SetGUID(MF_MT_SUBTYPE, format);
      type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
      type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, MEDIA_AUDIO_RATE);
      type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
      return type;
    };
    const ComPtr<IMFMediaType> aac = audio_type(MFAudioFormat_AAC), pcm = audio_type(MFAudioFormat_PCM);
    aac->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);
    pcm->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
    pcm->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, MEDIA_AUDIO_RATE * 4);
    hr = d.writer->AddStream(aac.Get(), &d.audio);
    if (SUCCEEDED(hr)) {
      hr = d.writer->SetInputMediaType(d.audio, pcm.Get(), nullptr);
    }
  }
  if (SUCCEEDED(hr)) {
    hr = d.writer->BeginWriting();
  }
  if (FAILED(hr)) {
    return fail(with_code("Windows' video encoder could not start", hr));
  }
  d.nv12.resize(size_t(even_w) * even_h * 3 / 2);
  return made;
}

bool VideoWriter::frame(const uint8_t *rgba, const float *sound, size_t count, std::string *r_error)
{
  Data &d = *d_;
  video_nv12_from_rgba(rgba, d.width, d.height, d.even_w, d.even_h, d.nv12.data());
  const auto at = [&](LONGLONG frame) { return LONGLONG(std::llround(double(frame) / d.fps * double(TICKS))); };
  const LONGLONG time = at(d.frames), next = at(d.frames + 1);
  const ComPtr<IMFSample> picture = sample_of(d.nv12.data(), d.nv12.size(), time, next - time);
  HRESULT hr = picture ? d.writer->WriteSample(d.video, picture.Get()) : E_OUTOFMEMORY;
  d.frames++;
  if (SUCCEEDED(hr) && d.has_sound && sound && count > 0) {
    d.pcm.resize(count * 2);
    for (size_t i = 0; i < count * 2; i++) {
      d.pcm[i] = int16_t(std::lround(std::clamp(sound[i], -1.0f, 1.0f) * 32767.0f));
    }
    const LONGLONG from = d.sound_at * TICKS / MEDIA_AUDIO_RATE;
    d.sound_at += LONGLONG(count);
    const ComPtr<IMFSample> heard =
        sample_of(d.pcm.data(), count * 4, from, d.sound_at * TICKS / MEDIA_AUDIO_RATE - from);
    hr = heard ? d.writer->WriteSample(d.audio, heard.Get()) : E_OUTOFMEMORY;
  }
  if (FAILED(hr)) {
    *r_error = with_code("Could not write the video", hr);
    return false;
  }
  return true;
}

bool VideoWriter::finish(std::string *r_error)
{
  Data &d = *d_;
  const HRESULT hr = d.writer->Finalize();
  d.writer.Reset();
  if (FAILED(hr)) {
    *r_error = with_code("Could not finish the video", hr);
    return false;
  }
  std::error_code ec;
  std::filesystem::rename(d.part, d.path, ec);
  if (ec) {
    *r_error = "Could not replace the file: it may be open in another app";
    return false;
  }
  d.finished = true;
  return true;
}

}  // namespace oanim
