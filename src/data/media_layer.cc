#include "data/media_layer.hh"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <shared_mutex>

#include "core/log.hh"
#include "data/document.hh"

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

static const MediaClip *clip_covering(const Layer &layer, int frame)
{
  for (const MediaClip &c : layer.media.clips) {
    if (frame >= c.start && frame < c.start + c.length) {
      return &c;
    }
  }
  return nullptr;
}

/* The frame whose picture `frame` shows: itself, but the setup frame (0) shows frame 1's when no clip covers it. */
static int media_frame_shown(const Layer &layer, int frame)
{
  frame = frame_number(frame);
  return frame == 0 && !clip_covering(layer, 0) ? 1 : frame;
}

const MediaClip *media_clip_at(const Layer &layer, int frame)
{
  return clip_covering(layer, media_frame_shown(layer, frame));
}

MediaClip *media_clip_at(Layer &layer, int frame)
{
  return const_cast<MediaClip *>(media_clip_at(static_cast<const Layer &>(layer), frame));
}

std::string media_clip_file(const MediaClip &clip)
{
  return clip.packed.empty() ? clip.filepath : media_packed_path(clip.packed);
}

/* The videos' own rates by file, as they were last read since the app started: a file that goes missing meanwhile is
 * known by it. */
static std::shared_mutex g_rates_mutex;
static std::map<std::string, double> g_rates;

MediaInfo media_clip_info(const MediaClip &clip)
{
  const std::string file = media_clip_file(clip);
  const MediaInfo info = media_probe(file, clip.sequence);
  if (info.kind == MediaKind::Video && info.fps > 0.0) {
    {
      std::shared_lock lock(g_rates_mutex);
      if (const auto it = g_rates.find(file); it != g_rates.end() && it->second == info.fps) {
        return info;
      }
    }
    std::unique_lock lock(g_rates_mutex);
    g_rates[file] = info.fps;
  }
  return info;
}

double media_clip_own_rate(const MediaClip &clip)
{
  const MediaInfo info = media_clip_info(clip);
  if (info.kind != MediaKind::None) {
    return info.kind == MediaKind::Video ? info.fps : 0.0;
  }
  std::shared_lock lock(g_rates_mutex);
  const auto it = g_rates.find(media_clip_file(clip));
  return it != g_rates.end() ? it->second : clip.file_fps;
}

bool media_clip_missing(const MediaClip &clip)
{
  if (!clip.packed.empty()) {
    return !media_packed_has(clip.packed);
  }
  std::error_code ec;
  return !fs::is_regular_file(path_from_utf8(clip.filepath), ec);
}

/* Frames per second of a clip's file as it plays: the document's for real time (and for sequences,
 * a file per frame), the file's own frame by frame. */
static double clip_rate(const Document &doc, const MediaClip &clip, const MediaInfo &info)
{
  const double fps = info.kind == MediaKind::Video ? info.fps : info.kind == MediaKind::None ? media_clip_own_rate(clip) : 0.0;
  return clip.timing == MediaTiming::FrameByFrame && fps > 0.0 ? fps : double(doc.fps);
}

double media_clip_rate(const Document &doc, const MediaClip &clip)
{
  return clip_rate(doc, clip, media_clip_info(clip));
}

static double file_frames(const Document &doc, const MediaClip &clip, const MediaInfo &info)
{
  switch (info.kind) {
    case MediaKind::Sequence:
      return double(info.frame_count);
    case MediaKind::Video:
    case MediaKind::Audio:
      return info.duration * clip_rate(doc, clip, info);
    default:
      return 0.0;
  }
}

double media_clip_file_frames(const Document &doc, const MediaClip &clip)
{
  return file_frames(doc, clip, media_clip_info(clip));
}

double media_clip_in_frames(const Document &doc, const MediaClip &clip)
{
  return clip.in * clip_rate(doc, clip, media_clip_info(clip));
}

double media_clip_seconds(const Document &doc, const MediaClip &clip, double frame)
{
  const MediaInfo info = media_clip_info(clip);
  if (info.kind == MediaKind::Image || info.kind == MediaKind::None) {
    return 0.0;
  }
  const double rate = clip_rate(doc, clip, info);
  const double total = file_frames(doc, clip, info);
  const double in = clip.in * rate;
  const double rel = frame - double(clip.start);
  double at = in + rel;
  if (at < 0.0) {
    return -1.0;
  }
  if (total > 0.0 && at >= total - 1e-6) {
    switch (clip.end) {
      case MediaEnd::Hold:
        if (info.kind != MediaKind::Sequence) {
          /* The very last picture of the file. */
          return std::max(info.duration - 1e-3, 0.0);
        }
        at = std::max(total - 1.0, 0.0);
        break;
      case MediaEnd::Loop: {
        const double loop = clip.loop_in >= 0.0 ? std::min(clip.loop_in * rate, in) : in;
        const double span = std::max(total - loop, 1.0);
        at = loop + std::fmod(std::max(at - loop, 0.0), span);
        break;
      }
      case MediaEnd::Hide:
        return -1.0;
    }
  }
  if (info.kind == MediaKind::Sequence) {
    return std::floor(at + 1e-6) / MEDIA_SEQUENCE_RATE;
  }
  return at / rate;
}

double media_clip_loop_from(const MediaClip &clip)
{
  return clip.loop_in >= 0.0 ? std::min(clip.loop_in, clip.in) : clip.in;
}

double media_clip_sound_at(const Document &doc, const MediaClip &clip, const MediaInfo &info, double length,
                           double seconds)
{
  const double fps = std::max(double(doc.fps), 1.0);
  /* Frame by frame plays the sound at the speed the frames go (a 30 fps video at 24: slower). */
  const bool by_frame = clip.timing == MediaTiming::FrameByFrame && info.kind == MediaKind::Video && info.fps > 0.0;
  double at = clip.in + seconds * (by_frame ? fps / info.fps : 1.0);
  /* A video goes round with its picture (media_clip_seconds), whether its sound ends before that or goes on past it. */
  const bool with_picture = info.kind == MediaKind::Video && info.duration > 0.0;
  const double end = with_picture ? info.duration : length;
  if (at >= end && clip.end == MediaEnd::Loop) {
    /* From where the picture goes round from: a clip cut from a looping one plays on as it did. */
    const double from = media_clip_loop_from(clip);
    const double span = with_picture ? std::max(end - from, 1.0 / (by_frame ? info.fps : fps)) : end - from;
    if (span > 0.0) {
      at = from + std::fmod(at - from, span);
    }
  }
  return at < 0.0 || at >= length ? -1.0 : at;
}

void media_clips_deselect(Document &doc)
{
  for (Layer *layer : media_layers(doc)) {
    for (MediaClip &clip : layer->media.clips) {
      clip.selected = false;
    }
  }
}

void media_clip_in_cut(const Document &doc, MediaClip &clip, double frames)
{
  const MediaInfo info = media_clip_info(clip);
  const double rate = clip_rate(doc, clip, info), total = file_frames(doc, clip, info);
  double in = std::max(clip.in * rate + frames, 0.0);
  if (clip.end == MediaEnd::Loop && info.kind == MediaKind::None) {
    /* Missing, so not known where it goes round: where from is kept, for when it is found. */
    const double loop = std::min(media_clip_loop_from(clip), in / rate);
    clip.loop_in = std::abs(in / rate - loop) < 1e-9 ? -1.0 : loop;
  }
  if (clip.end == MediaEnd::Loop && total > 0.0) {
    const double loop = std::min(clip.loop_in >= 0.0 ? clip.loop_in : clip.in, in / rate);
    if (in >= total - 1e-6) {
      in = loop * rate + std::fmod(in - loop * rate, std::max(total - loop * rate, 1.0));
    }
    clip.loop_in = std::abs(in / rate - loop) < 1e-9 ? -1.0 : loop;
  }
  clip.in = in / rate;
}

void media_fps_changed(Document &doc, float old_fps)
{
  if (old_fps <= 0.0f || old_fps == doc.fps) {
    return;
  }
  const double by = double(old_fps) / double(doc.fps);
  const auto walk = [&](auto &&self, std::vector<Layer> &layers) -> void {
    for (Layer &layer : layers) {
      for (MediaClip &c : layer.media.clips) {
        if (c.sequence) {
          c.in *= by;
          c.loop_in *= c.loop_in > 0.0 ? by : 1.0;
        }
      }
      self(self, layer.children);
    }
  };
  walk(walk, doc.layers);
}

MediaShown media_shown_at(const Document &doc, const Layer &layer, int frame)
{
  const MediaClip *clip = media_clip_at(layer, frame);
  if (!clip) {
    return {};
  }
  const double seconds = media_clip_seconds(doc, *clip, double(media_frame_shown(layer, frame)));
  if (seconds < 0.0) {
    return {};
  }
  return {clip, seconds};
}

MediaClip media_clip_new(const Document &doc, Layer &layer, const std::string &path, bool sequence, int start)
{
  MediaClip clip;
  clip.id = layer.media.next_clip_id++;
  clip.filepath = path;
  clip.sequence = sequence;
  clip.start = media_clip_start_held(start);
  clip.timing = sequence ? MediaTiming::FrameByFrame : MediaTiming::RealTime;
  const MediaInfo info = media_clip_info(clip);
  clip.file_fps = info.kind == MediaKind::Video ? info.fps : 0.0;
  const double frames = file_frames(doc, clip, info);
  clip.length = frames > 0.0 ? std::max(1, int(std::ceil(frames - 1e-6))) : std::max(doc.frame_end - clip.start + 1, 1);
  return clip;
}

bool media_clip_preview(const Document &doc, const std::string &path, int start, MediaClip *r_clip, MediaInfo *r_info)
{
  if (media_kind_from_path(path) == MediaKind::None) {
    return false;
  }
  static std::map<std::string, bool> sequences;
  auto it = sequences.find(path);
  if (it == sequences.end()) {
    it = sequences.emplace(path, !media_sequence_files(path).empty()).first;
  }
  *r_info = media_probe(path, it->second);
  if (!r_info->ok()) {
    return false;
  }
  Layer scratch;
  *r_clip = media_clip_new(doc, scratch, path, it->second, start);
  return true;
}

void media_clips_tidy(const Document &doc, Layer &layer, uint64_t keep)
{
  std::vector<MediaClip> &clips = layer.media.clips;
  for (MediaClip &c : clips) {
    c.start = media_clip_start_held(c.start);
    c.length = std::max(c.length, 1);
  }
  const auto winner = std::find_if(clips.begin(), clips.end(), [&](const MediaClip &c) { return c.id == keep; });
  if (winner != clips.end()) {
    const MediaClip k = *winner;
    const int ks = k.start, ke = k.start + k.length;
    std::vector<MediaClip> out;
    for (const MediaClip &o : clips) {
      const int os = o.start, oe = o.start + o.length;
      if (o.id == k.id || oe <= ks || os >= ke) {
        out.push_back(o);
        continue;
      }
      /* Overwritten: what is left of it before the winner and after it. */
      if (os < ks) {
        MediaClip left = o;
        left.length = ks - os;
        out.push_back(left);
      }
      if (oe > ke) {
        MediaClip right = o;
        if (os < ks) {
          right.id = layer.media.next_clip_id++;
        }
        right.start = ke;
        right.length = oe - ke;
        media_clip_in_cut(doc, right, double(ke - os));
        out.push_back(right);
      }
    }
    clips = std::move(out);
  }
  std::stable_sort(clips.begin(), clips.end(), [](const MediaClip &a, const MediaClip &b) { return a.start < b.start; });
  /* Any overlap left (from a file, or two moved at once): the later one starts where the earlier ends. */
  for (size_t i = 1; i < clips.size(); i++) {
    const int end = clips[i - 1].start + clips[i - 1].length;
    if (clips[i].start < end) {
      const int cut = end - clips[i].start;
      media_clip_in_cut(doc, clips[i], double(cut));
      clips[i].start = end;
      clips[i].length -= cut;
    }
  }
  clips.erase(std::remove_if(clips.begin(), clips.end(), [](const MediaClip &c) { return c.length < 1; }), clips.end());
}

bool media_layer_range(const Layer &layer, int *r_first, int *r_last)
{
  if (layer.media.clips.empty()) {
    return false;
  }
  *r_first = layer.media.clips.front().start;
  *r_last = layer.media.clips.back().start + layer.media.clips.back().length - 1;
  return true;
}

static int clip_end(const MediaClip &c)
{
  return c.start + c.length;
}

void media_clip_drag_bounds(const std::vector<MediaClip> &clips, uint64_t id, MediaDragKind kind, bool magnet,
                            int *r_lowest_start, int *r_highest_end)
{
  *r_lowest_start = MEDIA_CLIP_EARLIEST;
  *r_highest_end = INT32_MAX / 2;
  const auto self = std::find_if(clips.begin(), clips.end(), [&](const MediaClip &c) { return c.id == id; });
  if (self == clips.end() || kind == MediaDragKind::Move) {
    return;
  }
  for (const MediaClip &c : clips) {
    if (c.id == id) {
      continue;
    }
    if (c.start < self->start) {
      /* Before it: without the magnet its end is a wall; with it, the clip before gives way down to a
       * frame of its own. */
      *r_lowest_start = std::max(*r_lowest_start, magnet ? c.start + 1 : clip_end(c));
    }
    else if (!magnet) {
      *r_highest_end = std::min(*r_highest_end, c.start);
    }
  }
}

bool media_clips_drag(const std::vector<MediaClip> &before, const MediaClip &dragged, MediaDragKind kind, bool magnet,
                      std::vector<MediaClip> &r_clips)
{
  r_clips = before;
  std::stable_sort(r_clips.begin(), r_clips.end(), [](const MediaClip &a, const MediaClip &b) { return a.start < b.start; });
  const auto at = std::find_if(r_clips.begin(), r_clips.end(), [&](const MediaClip &c) { return c.id == dragged.id; });
  if (at == r_clips.end()) {
    return false;
  }
  const MediaClip was = *at;
  *at = dragged;
  const int ns = dragged.start, ne = clip_end(dragged);
  if (!magnet) {
    for (const MediaClip &c : r_clips) {
      if (c.id != dragged.id && c.start < ne && clip_end(c) > ns) {
        return false;
      }
    }
    return true;
  }
  /* The others in time order, as they were. */
  std::vector<MediaClip *> others;
  for (MediaClip &c : r_clips) {
    if (c.id != dragged.id) {
      others.push_back(&c);
    }
  }
  if (kind == MediaDragKind::TrimEnd) {
    /* The clips stuck to its end (no gap, one after another) move with it... */
    const int delta = ne - clip_end(was);
    int stuck_end = clip_end(was);
    for (MediaClip *c : others) {
      if (c->start < was.start) {
        continue;
      }
      if (c->start != stuck_end) {
        break;
      }
      stuck_end = clip_end(*c);
      c->start += delta;
    }
  }
  else if (kind == MediaDragKind::TrimStart) {
    /* ...and the clip before its start stays against it (or gives way). */
    for (auto it = others.rbegin(); it != others.rend(); ++it) {
      MediaClip &c = **it;
      if (c.start >= was.start) {
        continue;
      }
      if (clip_end(c) == was.start || clip_end(c) > ns) {
        c.length = std::max(ns - c.start, 1);
      }
      break;
    }
    return true;
  }
  /* What it now runs into is pushed along, one after another. */
  int cursor = ne;
  for (MediaClip *c : others) {
    if (clip_end(*c) <= ns) {
      continue; /* Wholly before it: left alone. */
    }
    if (c->start < cursor) {
      c->start = cursor;
    }
    cursor = clip_end(*c);
  }
  std::stable_sort(r_clips.begin(), r_clips.end(), [](const MediaClip &a, const MediaClip &b) { return a.start < b.start; });
  return true;
}

void media_quad(const Document &doc, const Layer &layer, int width, int height, float2 r_corners[4])
{
  /* The camera's frame at zoom 1: 2 units tall, as wide as the document's shape (data/camera.hh). */
  const float aspect = float(std::max(doc.width, 1)) / float(std::max(doc.height, 1));
  const float picture = float(std::max(width, 1)) / float(std::max(height, 1));
  float hw = aspect, hh = 1.0f;
  switch (layer.media.fit) {
    case MediaFit::Fit:
      (picture > aspect ? hh : hw) = picture > aspect ? aspect / picture : picture;
      break;
    case MediaFit::Fill:
      (picture > aspect ? hw : hh) = picture > aspect ? picture : aspect / picture;
      break;
    case MediaFit::Stretch:
      break;
    case MediaFit::Original: {
      const float pixel = 2.0f / float(std::max(doc.height, 1));
      hw = float(width) * pixel * 0.5f;
      hh = float(height) * pixel * 0.5f;
      break;
    }
  }
  r_corners[0] = {-hw, -hh};
  r_corners[1] = {hw, -hh};
  r_corners[2] = {hw, hh};
  r_corners[3] = {-hw, hh};
}

/* ---------------------------------------------------------------------------------
 * Packed files
 */

struct PackedFile {
  std::string name;
  std::shared_ptr<const std::string> bytes;
  std::string path;
  /* When the copy at `path` was last looked for (steady clock, milliseconds). */
  std::shared_ptr<std::atomic<int64_t>> seen = std::make_shared<std::atomic<int64_t>>(INT64_MIN / 2);
};

static std::map<std::string, PackedFile> &packed()
{
  static std::map<std::string, PackedFile> map;
  return map;
}

static std::string content_id(const std::string &bytes)
{
  uint64_t h = 1469598103934665603ull;
  for (const char c : bytes) {
    h = (h ^ uint8_t(c)) * 1099511628211ull;
  }
  char text[48];
  std::snprintf(text, sizeof(text), "%016llx%08llx", static_cast<unsigned long long>(h),
                static_cast<unsigned long long>(bytes.size() & 0xffffffffull));
  return text;
}

std::string media_pack_file(const std::string &path, std::string *r_error)
{
  std::ifstream in(path_from_utf8(path), std::ios::binary);
  if (!in) {
    *r_error = "Can't read " + path;
    return {};
  }
  std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const std::string id = content_id(bytes);
  media_packed_add(id, path_to_utf8(path_from_utf8(path).filename()), std::move(bytes));
  return id;
}

void media_packed_add(const std::string &id, const std::string &name, std::string bytes)
{
  if (packed().count(id)) {
    return;
  }
  /* Its name alone, whatever folders a project file says it is in: it is written beside others by it. */
  const std::string own = path_to_utf8(path_from_utf8(name).filename());
  packed()[id] = {own.empty() || own == "." || own == ".." ? std::string("media") : own, std::make_shared<const std::string>(std::move(bytes)), {}};
}

bool media_packed_has(const std::string &id)
{
  return packed().count(id) > 0;
}

const std::string *media_packed_bytes(const std::string &id)
{
  auto it = packed().find(id);
  return it == packed().end() ? nullptr : it->second.bytes.get();
}

std::shared_ptr<const std::string> media_packed_shared(const std::string &id)
{
  auto it = packed().find(id);
  return it == packed().end() ? nullptr : it->second.bytes;
}

std::string media_packed_name(const std::string &id)
{
  auto it = packed().find(id);
  return it == packed().end() ? std::string() : it->second.name;
}

/* The packed `bytes` at `file`, unless they are there: whether they are now. */
static bool packed_write(const fs::path &file, const std::string &bytes, bool *r_written = nullptr)
{
  std::error_code ec;
  const auto whole = [&] { return fs::is_regular_file(file, ec) && fs::file_size(file, ec) == bytes.size(); };
  if (!whole()) {
    fs::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), std::streamsize(bytes.size()));
    if (r_written) {
      *r_written = true;
    }
  }
  return whole();
}

void media_packed_look_again()
{
  for (const auto &[id, p] : packed()) {
    p.seen->store(INT64_MIN / 2);
  }
}

std::string media_packed_path(const std::string &id)
{
  auto it = packed().find(id);
  if (it == packed().end()) {
    return {};
  }
  PackedFile &p = it->second;
  const int64_t now =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  /* The system cleans its temp folder now and then while the app stays open: gone, the copy is written again. (Asked for on
   * every redraw, so looked for once a second, and from several threads, of which one looks.) */
  if (int64_t seen = p.seen->load(); !p.path.empty() && now - seen >= 1000 && p.seen->compare_exchange_strong(seen, now)) {
    bool written = false;
    const bool there = packed_write(path_from_utf8(p.path), *p.bytes, &written);
    if (!there) {
      /* (Another user has the folder now: the next one, below.) */
      p.path.clear();
    }
    else if (written) {
      /* (Read while it was gone, it was taken for a file that isn't there.) */
      media_reload(p.path);
    }
  }
  if (p.path.empty()) {
    p.seen->store(now);
    std::error_code ec;
    const fs::path temp = fs::temp_directory_path(ec);
    /* A temp folder shared by a computer's users: the first one's folder can't be written by the next, who gets one more. */
    bool there = false;
    for (int n = 1; n <= 9 && !there; n++) {
      const fs::path folder = temp / (n == 1 ? std::string("OpenAnimate") : "OpenAnimate_" + std::to_string(n)) / "packed" / id;
      const fs::path file = folder / path_from_utf8(p.name);
      there = packed_write(file, *p.bytes);
      if (there || n == 1) {
        p.path = path_to_utf8(file);
      }
    }
    if (!there) {
      report(ReportType::Error, "Can't show the packed " + p.name + ": no room or no right to write in " + path_to_utf8(temp));
    }
  }
  return p.path;
}

static void layers_walk(std::vector<Layer> &layers, std::vector<Layer *> &out)
{
  for (Layer &l : layers) {
    if (l.is_media()) {
      out.push_back(&l);
    }
    layers_walk(l.children, out);
  }
}

std::vector<Layer *> media_layers(Document &doc)
{
  std::vector<Layer *> out;
  layers_walk(doc.layers, out);
  return out;
}

std::vector<std::string> media_packed_used(const Document &doc)
{
  std::vector<std::string> ids;
  for (const Layer *l : media_layers(const_cast<Document &>(doc))) {
    for (const MediaClip &c : l->media.clips) {
      if (!c.packed.empty() && std::find(ids.begin(), ids.end(), c.packed) == ids.end()) {
        ids.push_back(c.packed);
      }
    }
  }
  return ids;
}

int media_missing_count(const Document &doc)
{
  int missing = 0;
  for (const Layer *l : media_layers(const_cast<Document &>(doc))) {
    for (const MediaClip &c : l->media.clips) {
      missing += media_clip_missing(c) ? 1 : 0;
    }
  }
  return missing;
}

int media_relink_moved(Document &doc, const std::string &was, const std::string &now)
{
  /* The folders that moved: what is left of both once the names they end with alike are taken off. */
  fs::path old_root = path_from_utf8(was), new_root = path_from_utf8(now);
  const fs::path folder = new_root.parent_path();
  bool moved = false;
  while (old_root.has_relative_path() && new_root.has_relative_path() && old_root.filename() == new_root.filename()) {
    old_root = old_root.parent_path();
    new_root = new_root.parent_path();
    moved = true;
  }
  /* Which missing file each file found was taken for: another of the same name from another folder is another file. */
  std::map<std::string, std::string> taken = {{path_to_utf8(path_from_utf8(now)), was}};
  /* The files clips show already, and the folders each name is missing from. */
  std::set<fs::path> shown;
  std::map<fs::path, std::set<fs::path>> missing_from;
  for (const Layer *l : media_layers(doc)) {
    for (const MediaClip &c : l->media.clips) {
      const fs::path file = path_from_utf8(c.filepath);
      if (media_clip_missing(c)) {
        missing_from[file.filename()].insert(file.parent_path());
      }
      else if (c.packed.empty()) {
        shown.insert(file.lexically_normal());
      }
    }
  }
  const fs::path old_folder = path_from_utf8(was).parent_path();
  int found = 0;
  for (Layer *l : media_layers(doc)) {
    for (MediaClip &c : l->media.clips) {
      if (!media_clip_missing(c)) {
        continue;
      }
      const fs::path old = path_from_utf8(c.filepath);
      const fs::path within = moved ? old.lexically_relative(old_root) : fs::path();
      const bool under = !within.empty() && *within.begin() != "..";
      /* Just beside the file found: of several of that name the one that lay beside it before, and never another clip's. */
      const fs::path near = folder / old.filename();
      const bool beside = !shown.contains(near.lexically_normal()) &&
                          (old.parent_path() == old_folder || missing_from[old.filename()].size() < 2);
      for (const fs::path &candidate : {under ? new_root / within : fs::path(), beside ? near : fs::path()}) {
        std::error_code ec;
        const std::string file = path_to_utf8(candidate);
        if (file.empty() || !fs::is_regular_file(candidate, ec) || taken.emplace(file, c.filepath).first->second != c.filepath) {
          continue;
        }
        c.filepath = file;
        found++;
        break;
      }
    }
  }
  return found;
}

/* ---------------------------------------------------------------------------------
 * Sound
 */

bool media_has_sound(const Document &doc)
{
  bool any = false;
  for (const Layer *l : media_layers(const_cast<Document &>(doc))) {
    if (l->media.muted) {
      continue;
    }
    for (const MediaClip &c : l->media.clips) {
      if (!media_clip_missing(c) && media_clip_info(c).has_audio) {
        /* Asking starts its decoding, so it is ready by the time it plays. */
        media_sound(media_clip_file(c));
        any = true;
      }
    }
  }
  return any;
}

bool media_mix(const Document &doc, double doc_seconds, size_t frames, float *out)
{
  bool any = false;
  const double fps = std::max(double(doc.fps), 1.0);
  const double rate = double(MEDIA_AUDIO_RATE);
  for (const Layer *l : media_layers(const_cast<Document &>(doc))) {
    if (l->media.muted || l->media.volume <= 0.0f) {
      continue;
    }
    for (const MediaClip &c : l->media.clips) {
      const double clip_start = double(c.start) / fps, clip_end = double(c.start + c.length) / fps;
      if (clip_end <= doc_seconds || clip_start >= doc_seconds + double(frames) / rate) {
        continue;
      }
      const MediaInfo info = media_clip_info(c);
      if (!info.has_audio) {
        continue;
      }
      const MediaSoundPtr sound = media_sound(media_clip_file(c));
      if (!sound || sound->frames() == 0) {
        continue;
      }
      const double length = double(sound->frames()) / rate;
      const float gain = l->media.volume;
      for (size_t i = 0; i < frames; i++) {
        const double t = doc_seconds + double(i) / rate;
        if (t < clip_start || t >= clip_end) {
          continue;
        }
        const double src = media_clip_sound_at(doc, c, info, length, t - clip_start);
        if (src < 0.0) {
          continue;
        }
        const double at = src * rate;
        const size_t a = std::min(size_t(at), sound->frames() - 1), b = std::min(a + 1, sound->frames() - 1);
        const float u = float(at - double(a));
        for (int ch = 0; ch < 2; ch++) {
          const float va = sound->samples[a * 2 + ch], vb = sound->samples[b * 2 + ch];
          out[i * 2 + ch] += (va + (vb - va) * u) * gain;
        }
        any = true;
      }
    }
  }
  return any;
}

}  // namespace oanim
