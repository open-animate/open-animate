#include "media/media.hh"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <future>
#include <map>
#include <mutex>
#include <thread>

#include <SDL3/SDL.h>

#include "media/media_decode.hh"

namespace oanim {

namespace fs = std::filesystem;

static fs::path path_from_utf8(const std::string &path)
{
  return fs::path(std::u8string(path.begin(), path.end()));
}

static std::string path_to_utf8(const fs::path &path)
{
  const std::u8string s = path.u8string();
  return std::string(s.begin(), s.end());
}

static std::atomic<uint64_t> g_generation{1};
static std::atomic<uint64_t> g_frame_serial{1};

uint64_t media_generation()
{
  return g_generation.load();
}

void media_init()
{
  media_decode_start();
}

/* ---------------------------------------------------------------------------------
 * Files
 */

static std::string lower_extension(const std::string &path)
{
  std::string ext = path_to_utf8(path_from_utf8(path).extension());
  for (char &c : ext) {
    c = char(std::tolower(static_cast<unsigned char>(c)));
  }
  return ext;
}

MediaKind media_kind_from_path(const std::string &path)
{
  static const char *const images[] = {".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tif", ".tiff", ".webp", ".heic",
                                       ".heif", ".jxr", ".ico", ".dds", ".avif"};
  static const char *const videos[] = {".mp4", ".m4v", ".mov", ".avi", ".wmv", ".mkv", ".webm", ".mpg", ".mpeg",
                                       ".mts", ".m2ts", ".3gp", ".asf"};
  static const char *const sounds[] = {".wav", ".mp3", ".m4a", ".aac", ".wma", ".flac", ".aif", ".aiff"};
  const std::string ext = lower_extension(path);
  for (const char *e : images) {
    if (ext == e) {
      return MediaKind::Image;
    }
  }
  for (const char *e : videos) {
    if (ext == e) {
      return MediaKind::Video;
    }
  }
  for (const char *e : sounds) {
    if (ext == e) {
      return MediaKind::Audio;
    }
  }
  return MediaKind::None;
}

/* "walk_0012.png" -> ("walk_", 12); false when the name doesn't end in digits (or in more than a number holds). */
static bool split_number(const fs::path &file, std::string *r_prefix, long long *r_number)
{
  const std::string stem = path_to_utf8(file.stem());
  size_t at = stem.size();
  while (at > 0 && stem[at - 1] >= '0' && stem[at - 1] <= '9') {
    at--;
  }
  if (at == stem.size() || stem.size() - at > 18) {
    return false;
  }
  *r_prefix = stem.substr(0, at);
  *r_number = std::stoll(stem.substr(at));
  return true;
}

std::vector<std::string> media_sequence_files(const std::string &path)
{
  const fs::path file = path_from_utf8(path);
  if (media_kind_from_path(path) != MediaKind::Image) {
    return {};
  }
  std::string prefix;
  long long first = 0;
  if (!split_number(file, &prefix, &first)) {
    return {};
  }
  const std::string ext = path_to_utf8(file.extension());
  std::vector<std::pair<long long, fs::path>> found;
  std::error_code ec;
  for (const fs::directory_entry &e : fs::directory_iterator(file.parent_path(), ec)) {
    std::string p;
    long long n = 0;
    if (!e.is_regular_file(ec) || SDL_strcasecmp(path_to_utf8(e.path().extension()).c_str(), ext.c_str()) != 0 ||
        !split_number(e.path(), &p, &n) || SDL_strcasecmp(p.c_str(), prefix.c_str()) != 0)
    {
      continue;
    }
    found.push_back({n, e.path()});
  }
  if (found.size() < 2) {
    return {};
  }
  std::sort(found.begin(), found.end());
  /* From the file given on (it may not be the first: dropping frame 10 starts there). */
  std::vector<std::string> files;
  for (const auto &[n, p] : found) {
    if (n >= first) {
      files.push_back(path_to_utf8(p));
    }
  }
  return files.size() >= 2 ? files : std::vector<std::string>();
}

/* ---------------------------------------------------------------------------------
 * Pictures
 */

void media_fit_size(int w, int h, int *r_w, int *r_h)
{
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

/* Shrinks a picture larger than MEDIA_MAX_SIZE to just fit (not by halves, which could leave a
 * picture a little over the limit at a quarter of its size): each new pixel is the average of the
 * part of the picture it covers, weighted by how much of each old pixel that is. */
static void fit_max_size(MediaFrame &f)
{
  int w = 0, h = 0;
  media_fit_size(f.width, f.height, &w, &h);
  if (w == f.width && h == f.height) {
    return;
  }
  /* Each new column's (and row's) span of old ones, with the share of the edge ones it covers. */
  struct Span {
    int first, last;
    float first_share, last_share;
  };
  const auto spans = [](int from, int to) {
    std::vector<Span> r(static_cast<size_t>(to));
    const double step = double(from) / double(to);
    for (int i = 0; i < to; i++) {
      const double a = i * step, b = (i + 1) * step;
      Span s;
      s.first = int(a);
      s.last = std::min(int(std::ceil(b)) - 1, from - 1);
      s.first_share = float(std::min(b, double(s.first + 1)) - a);
      s.last_share = s.last > s.first ? float(b - s.last) : s.first_share;
      r[size_t(i)] = s;
    }
    return r;
  };
  const std::vector<Span> xs = spans(f.width, w), ys = spans(f.height, h);
  const auto share = [](const Span &s, int k) {
    return k == s.first ? s.first_share : k == s.last ? s.last_share : 1.0f;
  };
  /* Columns first into a float row buffer, then rows. */
  std::vector<float> narrow(size_t(w) * f.height * 4);
  for (int y = 0; y < f.height; y++) {
    const uint8_t *row = &f.rgba[size_t(y) * f.width * 4];
    float *o = &narrow[size_t(y) * w * 4];
    for (int x = 0; x < w; x++) {
      const Span &s = xs[size_t(x)];
      float sum[4] = {0, 0, 0, 0}, total = 0.0f;
      for (int k = s.first; k <= s.last; k++) {
        const float wk = share(s, k);
        for (int c = 0; c < 4; c++) {
          sum[c] += row[k * 4 + c] * wk;
        }
        total += wk;
      }
      for (int c = 0; c < 4; c++) {
        o[x * 4 + c] = sum[c] / std::max(total, 1e-6f);
      }
    }
  }
  std::vector<uint8_t> out(size_t(w) * h * 4);
  for (int y = 0; y < h; y++) {
    const Span &s = ys[size_t(y)];
    uint8_t *o = &out[size_t(y) * w * 4];
    for (int x = 0; x < w; x++) {
      float sum[4] = {0, 0, 0, 0}, total = 0.0f;
      for (int k = s.first; k <= s.last; k++) {
        const float wk = share(s, k);
        const float *p = &narrow[(size_t(k) * w + x) * 4];
        for (int c = 0; c < 4; c++) {
          sum[c] += p[c] * wk;
        }
        total += wk;
      }
      for (int c = 0; c < 4; c++) {
        o[x * 4 + c] = uint8_t(std::clamp(sum[c] / std::max(total, 1e-6f) + 0.5f, 0.0f, 255.0f));
      }
    }
  }
  f.width = w;
  f.height = h;
  f.rgba = std::move(out);
}

/* Reads an image file (premultiplied RGBA, top row first), shrunk to fit. */
static bool image_read(const std::string &path, MediaFrame &r_frame, int *r_source_w, int *r_source_h,
                       std::string *r_error)
{
  if (!media_decode_image(path, r_frame, r_error)) {
    return false;
  }
  *r_source_w = r_frame.width;
  *r_source_h = r_frame.height;
  fit_max_size(r_frame);
  r_frame.serial = g_frame_serial++;
  return true;
}

/* A time as frames are kept by: whole ten-millionths of a second. */
static int64_t to_hns(double seconds)
{
  return int64_t(std::llround(seconds * 1e7));
}

/* ---------------------------------------------------------------------------------
 * Frame decoding (video and sequences), on a worker thread per source
 */

/* How much decoded picture a source keeps, and how far past an asked-for frame it decodes. */
static constexpr size_t CACHE_BYTES = size_t(768) << 20;
static constexpr int READ_AHEAD = 12;

class FrameDecoder {
 public:
  FrameDecoder(std::string path, std::vector<std::string> files, MediaInfo info)
      : path_(std::move(path)), files_(std::move(files)), info_(std::move(info))
  {
    thread_ = std::thread([this] { run(); });
  }
  ~FrameDecoder()
  {
    {
      std::lock_guard lock(m_);
      stop_ = true;
    }
    cv_.notify_all();
    thread_.join();
  }

  MediaFramePtr get(double t, bool wait, bool *r_exact)
  {
    std::unique_lock lock(m_);
    bool exact = false;
    MediaFramePtr f = find(t, &exact);
    if (!exact) {
      /* Asked again for what is already on its way (every redraw until it comes), or for what was
       * tried and couldn't be had: left alone. */
      if (t != want_) {
        want_ = t;
        want_serial_++;
      }
      cv_.notify_all();
      if (wait) {
        const uint64_t mine = want_serial_;
        done_cv_.wait(lock, [&] {
          f = find(t, &exact);
          return exact || failed_ || (done_serial_ >= mine && !busy_);
        });
      }
    }
    if (r_exact) {
      *r_exact = exact;
    }
    return f;
  }

 private:
  /* The frame showing at `t`: exact when t falls inside it (or past the end, on the last frame). */
  MediaFramePtr find(double t, bool *r_exact)
  {
    *r_exact = false;
    if (cache_.empty()) {
      return nullptr;
    }
    const int64_t at = to_hns(t);
    auto it = cache_.upper_bound(at);
    if (it == cache_.begin()) {
      return it->second;
    }
    --it;
    const MediaFrame &f = *it->second;
    const int64_t end = it->first + std::max<int64_t>(to_hns(f.duration), 1);
    if (at < end || (end_known_ && it->first == last_ts_)) {
      *r_exact = true;
    }
    else if (auto next = std::next(it); next != cache_.end() && next->first - at < at - end) {
      return next->second;
    }
    return it->second;
  }

  void store(MediaFrame &&frame)
  {
    const int64_t ts = to_hns(frame.time);
    frame.serial = g_frame_serial++;
    auto shared = std::make_shared<const MediaFrame>(std::move(frame));
    std::lock_guard lock(m_);
    if (auto old = cache_.find(ts); old != cache_.end()) {
      bytes_ -= old->second->rgba.size();
    }
    bytes_ += shared->rgba.size();
    cache_[ts] = std::move(shared);
    /* Over the budget: the frames furthest from what is wanted go. */
    const int64_t focus = to_hns(std::max(want_, 0.0));
    while (bytes_ > CACHE_BYTES && cache_.size() > 2) {
      auto first = cache_.begin(), last = std::prev(cache_.end());
      auto drop = std::llabs(first->first - focus) > std::llabs(last->first - focus) ? first : last;
      bytes_ -= drop->second->rgba.size();
      cache_.erase(drop);
    }
    g_generation++;
    done_cv_.notify_all();
  }

  /* The next thing to decode toward, or false to stop. */
  bool next_want(double *r_t, uint64_t *r_serial)
  {
    std::unique_lock lock(m_);
    cv_.wait(lock, [&] { return stop_ || want_serial_ != handled_serial_; });
    if (stop_) {
      return false;
    }
    *r_t = want_;
    *r_serial = want_serial_;
    handled_serial_ = want_serial_;
    busy_ = true;
    return true;
  }

  void finish(uint64_t serial)
  {
    std::lock_guard lock(m_);
    busy_ = false;
    done_serial_ = std::max(done_serial_, serial);
    done_cv_.notify_all();
  }

  bool superseded(uint64_t serial)
  {
    std::lock_guard lock(m_);
    return stop_ || want_serial_ != serial;
  }

  bool cached_exact(double t)
  {
    std::lock_guard lock(m_);
    bool exact = false;
    find(t, &exact);
    return exact;
  }

  void run()
  {
    if (!files_.empty()) {
      run_sequence();
    }
    else {
      run_video();
    }
  }

  void run_sequence()
  {
    double t = 0.0;
    uint64_t serial = 0;
    while (next_want(&t, &serial)) {
      const int first = std::clamp(int(std::floor(t * MEDIA_SEQUENCE_RATE + 1e-6)), 0, int(files_.size()) - 1);
      for (int i = first; i < std::min(first + READ_AHEAD, int(files_.size())); i++) {
        if (i > first && superseded(serial)) {
          break;
        }
        const double at = double(i) / MEDIA_SEQUENCE_RATE;
        if (cached_exact(at)) {
          continue;
        }
        MediaFrame f;
        int sw = 0, sh = 0;
        std::string error;
        if (!image_read(files_[size_t(i)], f, &sw, &sh, &error)) {
          /* A missing or broken file in the run: the frame before it stays. */
          continue;
        }
        f.time = at;
        f.duration = 1.0 / MEDIA_SEQUENCE_RATE;
        store(std::move(f));
      }
      {
        std::lock_guard lock(m_);
        end_known_ = true;
        last_ts_ = to_hns(double(files_.size() - 1) / MEDIA_SEQUENCE_RATE);
      }
      finish(serial);
    }
  }

  void run_video()
  {
    const std::unique_ptr<VideoReader> reader = VideoReader::open(path_);
    if (!reader) {
      std::lock_guard lock(m_);
      failed_ = true;
      done_cv_.notify_all();
      return;
    }
    const double frame_time = reader->fps() > 0.0 ? 1.0 / reader->fps() : 1.0 / 30.0;
    /* Where the reader is: the time of the last frame it gave (-1: just seeked or opened). */
    double position = -1.0;
    bool at_end = false;
    double t = 0.0;
    uint64_t serial = 0;
    while (next_want(&t, &serial)) {
      /* Read on from where the reader is when the frame is a little ahead; otherwise seek (to the
       * keyframe before it) and decode forward. */
      const bool forward = position >= 0.0 && t >= position && t - position < 1.0 && !at_end;
      if (!forward) {
        reader->seek(std::max(t - frame_time * 0.5, 0.0));
        position = -1.0;
        at_end = false;
      }
      int ahead = 0;
      bool reached = false;
      while (!at_end && ahead < READ_AHEAD) {
        if (superseded(serial) && reached) {
          break;
        }
        MediaFrame f;
        bool broken = false;
        if (!reader->next(&f.time, &f.duration, &broken)) {
          at_end = true;
          if (!broken) {
            std::lock_guard lock(m_);
            end_known_ = true;
            last_ts_ = cache_.empty() ? 0 : std::prev(cache_.end())->first;
          }
          break;
        }
        if (f.duration <= 0.0) {
          f.duration = frame_time;
        }
        position = f.time;
        /* Frames well before the one wanted (from the keyframe on) are only passed through. */
        if (f.time + f.duration < t - frame_time * 3.0) {
          continue;
        }
        if (reader->picture(f)) {
          fit_max_size(f);
          store(std::move(f));
        }
        if (position + f.duration > t) {
          reached = true;
          ahead++;
        }
      }
      finish(serial);
    }
  }

  std::string path_;
  std::vector<std::string> files_;
  MediaInfo info_;
  std::mutex m_;
  std::condition_variable cv_, done_cv_;
  std::map<int64_t, MediaFramePtr> cache_;
  size_t bytes_ = 0;
  double want_ = -1.0;
  uint64_t want_serial_ = 0, handled_serial_ = 0, done_serial_ = 0;
  bool busy_ = false;
  bool stop_ = false;
  bool failed_ = false;
  /* The last frame is known (the stream ended there): past it, it holds. */
  bool end_known_ = false;
  int64_t last_ts_ = 0;
  std::thread thread_;
};

/* ---------------------------------------------------------------------------------
 * Sound
 */

/* Decodes a file's first audio stream whole, to MEDIA_AUDIO_RATE stereo. */
static MediaSoundPtr sound_decode(const std::string &path)
{
  std::vector<float> native;
  int channels = 0, rate = 0;
  if (!media_decode_sound(path, &native, &channels, &rate) || channels < 1 || rate < 1) {
    return nullptr;
  }
  const size_t native_frames = native.size() / size_t(channels);
  auto sound = std::make_shared<MediaSound>();
  /* Stereo at the mixing rate: mono goes to both sides, more than two channels keep the first two;
   * the rate changes by straight lines between samples (plenty for a reference track). */
  const double step = double(rate) / double(MEDIA_AUDIO_RATE);
  const size_t frames = native_frames == 0 ? 0 : size_t(double(native_frames) / step);
  sound->samples.resize(frames * 2);
  for (size_t i = 0; i < frames; i++) {
    const double at = double(i) * step;
    const size_t a = std::min(size_t(at), native_frames - 1), b = std::min(a + 1, native_frames - 1);
    const float u = float(at - double(a));
    for (int c = 0; c < 2; c++) {
      const int src = std::min(c, channels - 1);
      const float va = native[a * channels + src], vb = native[b * channels + src];
      sound->samples[i * 2 + c] = va + (vb - va) * u;
    }
  }
  const size_t per_peak = size_t(MEDIA_AUDIO_RATE * MEDIA_PEAK_SECONDS);
  sound->peaks.resize((frames + per_peak - 1) / per_peak);
  for (size_t p = 0; p < sound->peaks.size(); p++) {
    float peak = 0.0f;
    for (size_t i = p * per_peak; i < std::min(frames, (p + 1) * per_peak); i++) {
      peak = std::max({peak, std::fabs(sound->samples[i * 2]), std::fabs(sound->samples[i * 2 + 1])});
    }
    sound->peaks[p] = std::min(peak, 1.0f);
  }
  return sound;
}

/* ---------------------------------------------------------------------------------
 * Sources
 */

struct Source {
  std::string path;
  bool sequence = false;
  MediaInfo info;
  /* No file there when it was looked for. */
  bool was_missing = false;
  /* Still being written when it was looked at, or it couldn't be read: its size and time then, to see it go on. */
  bool unsettled = false;
  uintmax_t size = 0;
  fs::file_time_type written;
  std::vector<std::string> files;
  /* A still image, decoded on first use. */
  bool image_read = false;
  MediaFramePtr image;
  std::unique_ptr<FrameDecoder> decoder;
  /* Sound: decoded once, on a thread of its own (dropping the source waits for it). */
  std::shared_future<MediaSoundPtr> sound;
  /* The timeline's filmstrip, likewise. */
  std::shared_future<MediaThumbsPtr> thumbs;
};

static std::mutex g_sources_mutex;
static std::map<std::string, std::shared_ptr<Source>> &sources()
{
  static std::map<std::string, std::shared_ptr<Source>> map;
  return map;
}

static std::string source_key(const std::string &path, bool sequence)
{
  return (sequence ? "seq:" : "one:") + path;
}

static MediaInfo probe_file(const std::string &path, bool sequence, std::vector<std::string> *r_files)
{
  MediaInfo info;
  const MediaKind kind = media_kind_from_path(path);
  std::error_code ec;
  if (!fs::is_regular_file(path_from_utf8(path), ec)) {
    info.error = "The file is missing";
    return info;
  }
  if (kind == MediaKind::Image) {
    MediaFrame f;
    if (!image_read(path, f, &info.source_width, &info.source_height, &info.error)) {
      return info;
    }
    info.width = f.width;
    info.height = f.height;
    info.kind = MediaKind::Image;
    if (sequence) {
      *r_files = media_sequence_files(path);
      if (r_files->empty()) {
        r_files->push_back(path);
      }
      info.kind = MediaKind::Sequence;
      info.frame_count = int(r_files->size());
      info.duration = double(info.frame_count) / MEDIA_SEQUENCE_RATE;
    }
    return info;
  }
  if (kind == MediaKind::None) {
    info.error = "Not an image, video or sound file Open Animate reads";
    return info;
  }
  MediaStreams streams;
  if (!media_decode_streams(path, &streams, &info.error)) {
    return info;
  }
  info.duration = streams.duration;
  info.has_audio = streams.audio;
  if (streams.video) {
    const std::unique_ptr<VideoReader> reader = VideoReader::open(path);
    if (!reader) {
      info.error = "This video can't be decoded (its codec isn't installed)";
      return info;
    }
    info.kind = MediaKind::Video;
    info.source_width = reader->width();
    info.source_height = reader->height();
    /* The size it will be decoded at. */
    media_fit_size(info.source_width, info.source_height, &info.width, &info.height);
    info.fps = reader->fps() > 0.0 ? reader->fps() : 30.0;
    info.frame_count = std::max(1, int(std::lround(info.duration * info.fps)));
    return info;
  }
  if (info.has_audio) {
    info.kind = MediaKind::Audio;
    return info;
  }
  info.error = "The file has no picture or sound that can be read";
  return info;
}

/* Whether a file looked at while it was still being written (a big one copied back slowly, a render) has grown since. One that
 * can't be read is taken for such; any other is done with once nothing has been written to it for some seconds. */
static bool file_went_on(Source &source)
{
  if (!source.unsettled) {
    return false;
  }
  std::error_code ec;
  const fs::path file = path_from_utf8(source.path);
  const auto size = fs::file_size(file, ec);
  const auto written = ec ? source.written : fs::last_write_time(file, ec);
  if (ec) {
    return false;
  }
  if (size != source.size || written != source.written) {
    return true;
  }
  const bool read = source.info.error.empty() && (source.info.kind != MediaKind::Image || !source.image_read || source.image);
  source.unsettled = !read || fs::file_time_type::clock::now() - written < std::chrono::seconds(3);
  return false;
}

static std::shared_ptr<Source> source_get(const std::string &path, bool sequence)
{
  std::shared_ptr<Source> gone;
  {
    std::lock_guard lock(g_sources_mutex);
    if (auto it = sources().find(source_key(path, sequence)); it != sources().end()) {
      std::error_code ec;
      if (!(it->second->was_missing ? fs::is_regular_file(path_from_utf8(path), ec) : file_went_on(*it->second))) {
        return it->second;
      }
      /* Put back since it was looked for, or looked at while it was still being written. */
      gone = std::move(it->second);
      sources().erase(it);
      g_generation++;
    }
  }
  auto s = std::make_shared<Source>();
  s->path = path;
  s->sequence = sequence;
  std::error_code ec;
  s->was_missing = !fs::is_regular_file(path_from_utf8(path), ec);
  s->size = fs::file_size(path_from_utf8(path), ec);
  s->written = fs::last_write_time(path_from_utf8(path), ec);
  s->unsettled = !s->was_missing;
  s->info = probe_file(path, sequence, &s->files);
  std::lock_guard lock(g_sources_mutex);
  auto [it, added] = sources().emplace(source_key(path, sequence), s);
  return it->second;
}

MediaInfo media_probe(const std::string &path, bool sequence)
{
  return source_get(path, sequence)->info;
}

MediaFramePtr media_frame(const std::string &path, bool sequence, double seconds, bool wait, bool *r_exact)
{
  if (r_exact) {
    *r_exact = false;
  }
  std::shared_ptr<Source> s = source_get(path, sequence);
  switch (s->info.kind) {
    case MediaKind::Image: {
      std::lock_guard lock(g_sources_mutex);
      if (!s->image_read) {
        s->image_read = true;
        MediaFrame f;
        int w = 0, h = 0;
        std::string error;
        if (image_read(path, f, &w, &h, &error)) {
          s->image = std::make_shared<const MediaFrame>(std::move(f));
        }
      }
      if (r_exact) {
        *r_exact = s->image != nullptr;
      }
      return s->image;
    }
    case MediaKind::Sequence:
    case MediaKind::Video: {
      FrameDecoder *decoder = nullptr;
      {
        std::lock_guard lock(g_sources_mutex);
        if (!s->decoder) {
          s->decoder = std::make_unique<FrameDecoder>(path, s->info.kind == MediaKind::Sequence ? s->files
                                                                                               : std::vector<std::string>(),
                                                      s->info);
        }
        decoder = s->decoder.get();
      }
      return decoder->get(std::max(seconds, 0.0), wait, r_exact);
    }
    default:
      return nullptr;
  }
}

MediaSoundPtr media_sound(const std::string &path, bool wait)
{
  std::shared_ptr<Source> s = source_get(path, false);
  if (!s->info.has_audio) {
    return nullptr;
  }
  std::shared_future<MediaSoundPtr> sound;
  {
    std::lock_guard lock(g_sources_mutex);
    if (!s->sound.valid()) {
      s->sound = std::async(std::launch::async, [path] {
                   MediaSoundPtr decoded = sound_decode(path);
                   g_generation++;
                   return decoded;
                 }).share();
    }
    sound = s->sound;
  }
  if (!wait && sound.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
    return nullptr;
  }
  return sound.get();
}

/* Shrinks a picture to MEDIA_THUMB_HEIGHT tall (nearest pixel: they are small). */
static MediaFramePtr thumb_of(const MediaFrame &f, double time)
{
  auto t = std::make_shared<MediaFrame>();
  t->height = std::min(MEDIA_THUMB_HEIGHT, std::max(f.height, 1));
  t->width = std::max(1, int(std::lround(double(f.width) * t->height / std::max(f.height, 1))));
  t->rgba.resize(size_t(t->width) * t->height * 4);
  for (int y = 0; y < t->height; y++) {
    const int sy = std::min(f.height - 1, int((y + 0.5) * f.height / t->height));
    for (int x = 0; x < t->width; x++) {
      const int sx = std::min(f.width - 1, int((x + 0.5) * f.width / t->width));
      std::copy_n(&f.rgba[(size_t(sy) * f.width + sx) * 4], 4, &t->rgba[(size_t(y) * t->width + x) * 4]);
    }
  }
  t->time = time;
  t->serial = g_frame_serial++;
  return t;
}

static MediaThumbsPtr thumbs_make(const std::string &path, const MediaInfo &info, const std::vector<std::string> &files)
{
  auto strip = std::make_shared<MediaThumbs>();
  /* At most 120 pictures, at most one every half second. */
  if (info.kind == MediaKind::Image) {
    MediaFrame f;
    int w = 0, h = 0;
    std::string error;
    if (image_read(path, f, &w, &h, &error)) {
      strip->frames.push_back(thumb_of(f, 0.0));
    }
    return strip;
  }
  if (info.kind == MediaKind::Sequence) {
    const int step = std::max(1, int(files.size()) / 120);
    strip->interval = double(step) / MEDIA_SEQUENCE_RATE;
    for (size_t i = 0; i < files.size(); i += size_t(step)) {
      MediaFrame f;
      int w = 0, h = 0;
      std::string error;
      if (image_read(files[i], f, &w, &h, &error)) {
        strip->frames.push_back(thumb_of(f, double(i) / MEDIA_SEQUENCE_RATE));
      }
    }
    return strip;
  }
  const std::unique_ptr<VideoReader> reader = VideoReader::open(path);
  if (!reader || info.duration <= 0.0) {
    return strip;
  }
  strip->interval = std::max(0.5, info.duration / 120.0);
  for (double t = 0.0; t < info.duration; t += strip->interval) {
    reader->seek(t);
    /* Decode forward to the frame at t (from the keyframe the seek went to). */
    double at = 0.0, duration = 0.0;
    bool broken = false;
    for (int tries = 0; tries < 600 && reader->next(&at, &duration, &broken); tries++) {
      if (at + duration <= t) {
        continue;
      }
      MediaFrame f;
      if (reader->picture(f)) {
        fit_max_size(f);
        strip->frames.push_back(thumb_of(f, t));
      }
      break;
    }
  }
  return strip;
}

MediaThumbsPtr media_thumbnails(const std::string &path, bool sequence)
{
  std::shared_ptr<Source> s = source_get(path, sequence);
  if (s->info.kind == MediaKind::None || s->info.kind == MediaKind::Audio) {
    return nullptr;
  }
  std::shared_future<MediaThumbsPtr> thumbs;
  {
    std::lock_guard lock(g_sources_mutex);
    if (!s->thumbs.valid()) {
      s->thumbs = std::async(std::launch::async, [path, info = s->info, files = s->files] {
                    MediaThumbsPtr made = thumbs_make(path, info, files);
                    g_generation++;
                    return made;
                  }).share();
    }
    thumbs = s->thumbs;
  }
  return thumbs.wait_for(std::chrono::seconds(0)) == std::future_status::ready ? thumbs.get() : nullptr;
}

void media_reload(const std::string &path)
{
  std::vector<std::shared_ptr<Source>> dropped;
  {
    std::lock_guard lock(g_sources_mutex);
    for (const bool sequence : {false, true}) {
      if (auto it = sources().find(source_key(path, sequence)); it != sources().end()) {
        dropped.push_back(std::move(it->second));
        sources().erase(it);
      }
    }
  }
  /* Their threads finish here, outside the lock (a sound thread takes it to finish). */
  dropped.clear();
  g_generation++;
}

void media_shutdown()
{
  std::map<std::string, std::shared_ptr<Source>> all;
  {
    std::lock_guard lock(g_sources_mutex);
    all.swap(sources());
  }
  all.clear();
  media_decode_stop();
}

}  // namespace oanim
