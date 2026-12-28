#include "assets/brush_pack.hh"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>

#include <miniz.h>
#include <nlohmann/json.hpp>

#include "assets/asset_library.hh"
#include "assets/brush_import.hh"
#include "assets/brush_presets.hh"
#include "assets/brushes.hh"
#include "core/app_files.hh"
#include "data/document.hh"
#include "data/material.hh"
#include "io/oanim_file.hh"

namespace oanim {

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

constexpr const char *PACK_FORMAT = "Open Animate brushes";
constexpr const char *PACK_ENTRY = "pack.json";
constexpr const char *PROJECT_ENTRY = "document.json";

/* What a file may hold: far past any real one, and short of what would fill the memory or the disk. */
constexpr uint64_t FILE_MOST = uint64_t(1) << 30;
constexpr uint64_t UNPACKED_MOST = uint64_t(1) << 30;
constexpr uint64_t SETTINGS_MOST = uint64_t(64) << 20;
constexpr uint64_t PICTURE_MOST = uint64_t(64) << 20;
constexpr size_t BRUSHES_MOST = 5000;
constexpr size_t PICTURES_MOST = 20000;
constexpr uint32_t PICTURE_SIDE_MOST = 8192;
constexpr int JSON_DEPTH_MOST = 64;

fs::path path_from_utf8(const std::string &path)
{
  return fs::path(std::u8string(path.begin(), path.end()));
}

std::string path_to_utf8(const fs::path &path)
{
  const std::u8string s = path.u8string();
  return std::string(s.begin(), s.end());
}

std::string lower(std::string s)
{
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return s;
}

std::string extension_of(const std::string &path)
{
  const std::string ext = lower(path_to_utf8(path_from_utf8(path).extension()));
  return ext.empty() ? ext : ext.substr(1);
}

bool file_read(const fs::path &file, uint64_t most, std::string *r_bytes)
{
  std::error_code ec;
  const uint64_t size = fs::file_size(file, ec);
  if (ec || size > most) {
    return false;
  }
  std::ifstream in(file, std::ios::binary);
  if (!in) {
    return false;
  }
  r_bytes->resize(size_t(size));
  in.read(r_bytes->data(), std::streamsize(size));
  return in.gcount() == std::streamsize(size);
}

/* A PNG, and not one that would unpack to more than a tip could ever be. */
bool picture_ok(const std::string &bytes)
{
  static const unsigned char SIGN[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  if (bytes.size() < 33 || !std::equal(SIGN, SIGN + 8, reinterpret_cast<const unsigned char *>(bytes.data()))) {
    return false;
  }
  const auto number = [&](size_t at) {
    uint32_t v = 0;
    for (size_t i = 0; i < 4; i++) {
      v = (v << 8) | uint8_t(bytes[at + i]);
    }
    return v;
  };
  const uint32_t w = number(16), h = number(20);
  return w > 0 && h > 0 && w <= PICTURE_SIDE_MOST && h <= PICTURE_SIDE_MOST;
}

/* The end of the JSON value that starts at `at` (one past its last bracket; 0 when it has none), and how deep it
 * nests. */
size_t json_end(const std::string &text, size_t at, int *r_depth)
{
  int depth = 0;
  bool in_string = false;
  *r_depth = 0;
  for (size_t i = at; i < text.size(); i++) {
    const char c = text[i];
    if (in_string) {
      if (c == '\\') {
        i++;
      }
      else if (c == '"') {
        in_string = false;
      }
    }
    else if (c == '"') {
      in_string = true;
    }
    else if (c == '[' || c == '{') {
      *r_depth = std::max(*r_depth, ++depth);
    }
    else if ((c == ']' || c == '}') && --depth <= 0) {
      return i + 1;
    }
  }
  return 0;
}

/* Parsed, or nothing when it's damaged or nested past anything a brush has (read, that would use the stack up). */
json json_read(const std::string &text)
{
  int depth = 0;
  const size_t start = text.find_first_of("[{");
  if (start == std::string::npos || json_end(text, start, &depth) == 0 || depth > JSON_DEPTH_MOST) {
    return json();
  }
  return json::parse(text, nullptr, false);
}

std::string text_of(const json &j, const char *key)
{
  const auto it = j.find(key);
  return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

const json &list_of(const json &j, const char *key)
{
  static const json none = json::array();
  const auto it = j.find(key);
  return it != j.end() && it->is_array() ? *it : none;
}

/* A zip read from its file an entry at a time, each counted as it unpacks (a project can be huge: only what's asked for
 * is read). */
class ZipReader {
 public:
  ~ZipReader()
  {
    if (open_) {
      mz_zip_reader_end(&zip_);
    }
  }

  bool open(const std::string &path)
  {
    std::error_code ec;
    const uint64_t size = fs::file_size(path_from_utf8(path), ec);
    in_.open(path_from_utf8(path), std::ios::binary);
    if (ec || !in_) {
      return false;
    }
    zip_.m_pRead = file_take;
    zip_.m_pIO_opaque = this;
    open_ = mz_zip_reader_init(&zip_, size, 0) != 0;
    return open_;
  }

  /* False when it isn't there, is damaged or is bigger than `most`. */
  bool read(const std::string &entry, uint64_t most, std::string *r_bytes)
  {
    r_bytes->clear();
    const int index = mz_zip_reader_locate_file(&zip_, entry.c_str(), nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE);
    if (index < 0) {
      return false;
    }
    Sink sink{r_bytes, std::min(most, left_)};
    const bool ok = mz_zip_reader_extract_to_callback(&zip_, mz_uint(index), take, &sink, 0) != 0;
    /* A damaged one's counted too. */
    left_ -= r_bytes->size();
    if (!ok) {
      r_bytes->clear();
    }
    return ok;
  }

 private:
  struct Sink {
    std::string *out;
    uint64_t most;
  };

  static size_t take(void *user, mz_uint64 /*offset*/, const void *data, size_t size)
  {
    Sink &sink = *static_cast<Sink *>(user);
    if (sink.out->size() + size > sink.most) {
      return 0;
    }
    sink.out->append(static_cast<const char *>(data), size);
    return size;
  }

  static size_t file_take(void *user, mz_uint64 offset, void *data, size_t size)
  {
    std::ifstream &in = static_cast<ZipReader *>(user)->in_;
    in.clear();
    in.seekg(std::streamoff(offset));
    in.read(static_cast<char *>(data), std::streamsize(size));
    return size_t(in.gcount());
  }

  std::ifstream in_;
  mz_zip_archive zip_{};
  bool open_ = false;
  uint64_t left_ = UNPACKED_MOST;
};

bool tip_drawn(const std::string &name)
{
  return !name.empty() && name != BRUSH_ROUND_TIP;
}

/* The brush and each of its brush layers: everything with a tip and a paper. */
template<typename Settings, typename Fn> void settings_each(Settings &b, const Fn &fn)
{
  fn(b);
  for (auto &layer : b.dual.tip) {
    fn(layer);
  }
}

bool pictures_same(const std::vector<BrushPicture> &a, const std::vector<BrushPicture> &b)
{
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(),
                    [](const BrushPicture &x, const BrushPicture &y) { return x == y || (x && y && *x == *y); });
}

template<typename List> auto named(List &list, const std::string &name)
{
  return std::find_if(list.begin(), list.end(), [&](const auto &item) { return item.name == name; });
}

/* Lists a tip under its name, or under a numbered one when other pictures have it; the name it is under. */
std::string tip_add(BrushPack &pack, const std::string &name, std::vector<BrushPicture> pictures)
{
  for (const PackTip &t : pack.tips) {
    if ((t.name == name || t.name.starts_with(name + ".")) && pictures_same(t.pictures, pictures)) {
      return t.name;
    }
  }
  const std::string under =
      brush_preset_unique_name(name, [&](const std::string &n) { return named(pack.tips, n) != pack.tips.end(); });
  pack.tips.push_back({under, std::move(pictures)});
  return under;
}

std::string paper_add(BrushPack &pack, const std::string &name, BrushPicture picture)
{
  for (const PackPaper &p : pack.papers) {
    if ((p.name == name || p.name.starts_with(name + ".")) && pictures_same({p.picture}, {picture})) {
      return p.name;
    }
  }
  const std::string under =
      brush_preset_unique_name(name, [&](const std::string &n) { return named(pack.papers, n) != pack.papers.end(); });
  pack.papers.push_back({under, std::move(picture)});
  return under;
}

BrushPicture picture_made(std::string bytes)
{
  return std::make_shared<const std::string>(std::move(bytes));
}

std::vector<BrushPicture> pictures_of(const std::vector<std::string> &data)
{
  std::vector<BrushPicture> pictures;
  for (const std::string &d : data) {
    pictures.push_back(picture_made(d));
  }
  return pictures;
}

/* The brush read and everything in its range. */
bool settings_read(const json &brush, BrushSettings *r_settings)
{
  try {
    if (!brush.is_object() || !brush_settings_from_json(brush.dump(), r_settings)) {
      return false;
    }
  }
  catch (const std::exception &) {
    return false;
  }
  settings_each(*r_settings, [](BrushSettings &b) {
    brush_settings_clamp(b);
    b.preset.clear();
  });
  return true;
}

void newer_note(const json &brush, BrushPack &pack)
{
  const auto it = brush.find("engine");
  if (pack.notes.empty() && it != brush.end() && it->is_number_integer() && it->get<int64_t>() > brush_engine_newest()) {
    pack.notes.push_back(pack.name + " was made with a newer Open Animate, so its brushes may draw differently here");
  }
}

bool pack_file_read(const std::string &path, BrushPack &pack, std::string *r_error)
{
  ZipReader zip;
  std::string text;
  if (!zip.open(path) || !zip.read(PACK_ENTRY, SETTINGS_MOST, &text)) {
    *r_error = "it isn't a brush pack, or it's damaged";
    return false;
  }
  const json j = json_read(text);
  if (!j.is_object() || text_of(j, "format") != PACK_FORMAT) {
    *r_error = "it isn't a brush pack, or it's damaged";
    return false;
  }
  const auto version = j.find("version");
  if (version == j.end() || !version->is_number_integer() || version->get<int64_t>() > BRUSH_PACK_VERSION) {
    *r_error = "it needs a newer Open Animate";
    return false;
  }
  pack.kind = BrushPackKind::Pack;
  pack.name = brush_name_clean(text_of(j, "name"), pack.name.c_str());
  pack.author = brush_name_clean(text_of(j, "author"), "");
  pack.licence = brush_name_clean(text_of(j, "licence"), "");
  /* Each picture once, however many tips name it. */
  std::map<std::string, BrushPicture> pictures;
  const auto picture = [&](const json &entry) -> BrushPicture {
    if (!entry.is_string()) {
      return nullptr;
    }
    const std::string name = entry.get<std::string>();
    if (auto it = pictures.find(name); it != pictures.end()) {
      return it->second;
    }
    std::string bytes;
    BrushPicture p;
    if (pictures.size() < PICTURES_MOST && zip.read(name, PICTURE_MOST, &bytes) && picture_ok(bytes)) {
      p = picture_made(std::move(bytes));
    }
    pictures[name] = p;
    return p;
  };
  size_t stamps = 0;
  for (const json &tj : list_of(j, "tips")) {
    PackTip tip;
    if (!tj.is_object()) {
      continue;
    }
    tip.name = text_of(tj, "name");
    for (const json &f : list_of(tj, "files")) {
      if (stamps >= PICTURES_MOST) {
        break;
      }
      if (BrushPicture p = picture(f)) {
        tip.pictures.push_back(std::move(p));
        stamps++;
      }
    }
    if (tip_drawn(tip.name) && !tip.pictures.empty() && named(pack.tips, tip.name) == pack.tips.end()) {
      pack.tips.push_back(std::move(tip));
    }
  }
  for (const json &pj : list_of(j, "papers")) {
    if (!pj.is_object() || pack.papers.size() >= PICTURES_MOST) {
      continue;
    }
    const std::string name = text_of(pj, "name");
    const auto file = pj.find("file");
    BrushPicture p = file != pj.end() ? picture(*file) : nullptr;
    if (p && !name.empty() && named(pack.papers, name) == pack.papers.end()) {
      pack.papers.push_back({name, std::move(p)});
    }
  }
  for (const json &bj : list_of(j, "brushes")) {
    if (!bj.is_object() || pack.brushes.size() >= BRUSHES_MOST) {
      continue;
    }
    PackBrush b;
    const auto settings = bj.find("brush");
    if (settings == bj.end() || !settings_read(*settings, &b.settings)) {
      continue;
    }
    newer_note(*settings, pack);
    b.name = brush_name_clean(text_of(bj, "name"), "Brush");
    b.author = brush_name_clean(text_of(bj, "author"), "");
    b.licence = brush_name_clean(text_of(bj, "licence"), "");
    pack.brushes.push_back(std::move(b));
  }
  if (pack.brushes.empty()) {
    *r_error = "it has no brushes in it";
    return false;
  }
  return true;
}

/* One brush's own file. Its tips and papers are in folders beside it when it lies in a library; else they have to be in
 * this one's. */
bool brush_file_read(const std::string &path, BrushPack &pack, std::string *r_error)
{
  std::string text;
  if (!file_read(path_from_utf8(path), SETTINGS_MOST, &text)) {
    *r_error = "it can't be opened";
    return false;
  }
  const json j = json_read(text);
  PackBrush b;
  if (!j.is_object() || !j.contains("brush") || !settings_read(j["brush"], &b.settings)) {
    *r_error = "it isn't a brush, or it's damaged";
    return false;
  }
  pack.kind = BrushPackKind::Brush;
  b.name = brush_name_clean(text_of(j, "name"), pack.name.c_str());
  b.author = brush_name_clean(text_of(j, "author"), "");
  b.licence = brush_name_clean(text_of(j, "licence"), "");
  if (const auto it = j.find("imported"); it != j.end() && it->is_object()) {
    b.imported = it->dump();
  }
  pack.name = b.name;
  newer_note(j["brush"], pack);
  const fs::path root = path_from_utf8(path).parent_path().parent_path().parent_path();
  std::vector<Brush> beside;
  brushes_scan(path_to_utf8(root / "Brush Shapes"), beside);
  settings_each(b.settings, [&](BrushSettings &s) {
    if (tip_drawn(s.name)) {
      const auto at = named(beside, s.name);
      std::vector<BrushPicture> pictures;
      for (size_t i = 0; at != beside.end() && i < at->files.size() && i < PICTURES_MOST; i++) {
        std::string bytes;
        if (file_read(path_from_utf8(at->files[i]), PICTURE_MOST, &bytes) && picture_ok(bytes)) {
          pictures.push_back(picture_made(std::move(bytes)));
        }
      }
      if (!pictures.empty()) {
        s.name = tip_add(pack, s.name, std::move(pictures));
      }
      else if (!brush_find_in_library(s.name)) {
        pack.notes.push_back(b.name + " came without its tip: ask for it as a pack (Export in the brush's right-click menu)");
      }
    }
    if (!s.grain_name.empty() && s.grain_name == brush_name_for_file(s.grain_name, "")) {
      std::string bytes;
      if (file_read(root / "Grains" / path_from_utf8(s.grain_name + ".png"), PICTURE_MOST, &bytes) && picture_ok(bytes)) {
        s.grain_name = paper_add(pack, s.grain_name, picture_made(std::move(bytes)));
      }
    }
  });
  pack.brushes.push_back(std::move(b));
  return true;
}

/* The array under `"key":` in `text`, found without reading the rest (a project's document can be huge). */
std::string json_array_find(const std::string &text, const std::string &key)
{
  const std::string quoted = "\"" + key + "\"";
  const auto skip = [&](size_t i) {
    while (i < text.size() && std::isspace(uint8_t(text[i]))) {
      i++;
    }
    return i;
  };
  for (size_t at = text.find(quoted); at != std::string::npos; at = text.find(quoted, at + 1)) {
    size_t i = skip(at + quoted.size());
    if (i >= text.size() || text[i] != ':') {
      continue;
    }
    i = skip(i + 1);
    if (i >= text.size() || text[i] != '[') {
      continue;
    }
    int depth = 0;
    const size_t end = json_end(text, i, &depth);
    return end > 0 && depth <= JSON_DEPTH_MOST ? text.substr(i, end - i) : std::string();
  }
  return {};
}

bool project_file_read(const std::string &path, BrushPack &pack, std::string *r_error)
{
  ZipReader zip;
  std::string text;
  if (!zip.open(path) || !zip.read(PROJECT_ENTRY, UNPACKED_MOST, &text)) {
    *r_error = "it isn't an Open Animate project, or it's damaged";
    return false;
  }
  pack.kind = BrushPackKind::Project;
  const std::vector<BrushPreset> presets = brush_presets_from_json(json_array_find(text, "brush_presets"));
  for (size_t i = 0; i < presets.size() && i < BRUSHES_MOST; i++) {
    const BrushPreset &p = presets[i];
    if (p.name.empty()) {
      continue;
    }
    PackBrush b;
    b.name = brush_name_clean(p.name, "Brush");
    b.author = brush_name_clean(p.author, "");
    b.licence = brush_name_clean(p.licence, "");
    b.settings = p.settings;
    b.settings.preset.clear();
    std::vector<BrushPicture> pictures;
    for (const std::string &file : p.shape_files) {
      std::string bytes;
      if (pictures.size() < PICTURES_MOST &&
          zip.read("brush_shapes/" + std::to_string(i) + "/" + file, PICTURE_MOST, &bytes) && picture_ok(bytes))
      {
        pictures.push_back(picture_made(std::move(bytes)));
      }
    }
    if (tip_drawn(b.settings.name) && !pictures.empty()) {
      b.settings.name = tip_add(pack, b.settings.name, std::move(pictures));
    }
    /* A project keeps its brushes' first tips alone. */
    bool tips = true, papers = true;
    settings_each(b.settings, [&](const BrushSettings &s) {
      tips &= !tip_drawn(s.name) || named(pack.tips, s.name) != pack.tips.end() || brush_find_in_library(s.name) != nullptr;
      papers &= s.grain_name.empty() || named(grains(), s.grain_name) != grains().end();
    });
    if (!tips || !papers) {
      pack.notes.push_back(b.name + " came without " +
                           (tips ? "its paper" : papers ? "all its tips" : "all its tips and its paper") +
                           ": ask for it as a pack (Export in the brush's right-click menu)");
    }
    pack.brushes.push_back(std::move(b));
  }
  return true;
}

/* Another program's file, through its importer. */
bool other_file_read(const BrushImporter &importer, const std::string &path, BrushPack &pack, std::string *r_error)
{
  BrushImportResult result = importer.read(path);
  if (!result.error.empty()) {
    *r_error = result.error;
    return false;
  }
  pack.kind = BrushPackKind::Other;
  /* What may be done with another program's brushes isn't known. */
  pack.licence = BRUSH_LICENCE_OWN;
  pack.notes = std::move(result.notes);
  pack.pressure_curve = std::move(result.pressure_curve);
  for (ImportedBrush &ib : result.brushes) {
    PackBrush b;
    b.name = brush_name_clean(ib.name, "Brush");
    b.group = ib.category;
    b.imported = ib.imported_json;
    brush_settings_from_json(ib.settings_json, &b.settings);
    if (tip_drawn(b.settings.name) && !ib.shape_data.empty()) {
      b.settings.name = tip_add(pack, b.settings.name, pictures_of(ib.shape_data));
    }
    if (!ib.dual_shape_data.empty() && !b.settings.dual.tip.empty()) {
      BrushSettings &tip = b.settings.dual.tip[0];
      tip.name = tip_add(pack, tip.name, pictures_of(ib.dual_shape_data));
    }
    for (const ImportedGrain &g : ib.grains) {
      const std::string under = paper_add(pack, g.name, picture_made(g.png));
      settings_each(b.settings, [&](BrushSettings &s) {
        if (s.grain_name == g.name) {
          s.grain_name = under;
        }
      });
    }
    pack.brushes.push_back(std::move(b));
  }
  if (pack.brushes.empty()) {
    *r_error = "it has no brushes in it";
    return false;
  }
  return true;
}

/* The library's tip with just these pictures ("" when none has them). Sizes first, so few are read whole. */
std::string library_tip_with(const std::vector<BrushPicture> &pictures)
{
  for (const Brush &b : brushes()) {
    if (b.files.empty() || b.files.size() != pictures.size()) {
      continue;
    }
    bool same = true;
    for (size_t i = 0; i < pictures.size() && same; i++) {
      std::error_code ec;
      same = fs::file_size(path_from_utf8(b.files[i]), ec) == pictures[i]->size() && !ec;
    }
    for (size_t i = 0; i < pictures.size() && same; i++) {
      std::string bytes;
      same = file_read(path_from_utf8(b.files[i]), PICTURE_MOST, &bytes) && bytes == *pictures[i];
    }
    if (same) {
      return b.name;
    }
  }
  return {};
}

std::string library_paper_with(const BrushPicture &picture)
{
  for (const Grain &g : grains()) {
    std::error_code ec;
    std::string bytes;
    if (fs::file_size(path_from_utf8(g.file), ec) == picture->size() && !ec &&
        file_read(path_from_utf8(g.file), PICTURE_MOST, &bytes) && bytes == *picture)
    {
      return g.name;
    }
  }
  return {};
}

/* Writes an import's files, remembering how to take them back. A new one is written whole where it goes; one that takes
 * another's place waits beside it until all the rest are written (finish), so an import that fails for want of room never
 * needs any to put an old one back. */
class Writer {
 public:
  explicit Writer(BrushImportDone &done) : done_(done) {}
  ~Writer()
  {
    for (const Waiting &w : waiting_) {
      std::error_code ec;
      fs::remove(w.temp, ec);
    }
  }

  bool folder(const fs::path &dir)
  {
    std::error_code ec;
    if (fs::is_directory(dir, ec)) {
      return true;
    }
    fs::create_directories(dir, ec);
    if (!fs::is_directory(dir, ec)) {
      return false;
    }
    done_.folders.push_back(path_to_utf8(dir));
    return true;
  }

  bool file(const fs::path &path, const std::string &bytes, const std::string &picture_of = {}, bool paper = false)
  {
    BrushImportDone::File f;
    f.path = path_to_utf8(path);
    f.written = bytes;
    f.picture_of = picture_of;
    f.paper = paper;
    std::error_code ec;
    f.was_there = fs::exists(path, ec);
    if (f.was_there && !file_read(path, FILE_MOST, &f.before)) {
      return false;
    }
    if (f.was_there) {
      /* A link stays one: what it leads to is replaced. */
      const fs::path linked = fs::is_symlink(path, ec) ? fs::canonical(path, ec) : fs::path();
      const fs::path target = linked.empty() ? path : linked;
      fs::path temp = target;
      temp += "@";
      waiting_.push_back({temp, target, std::move(f)});
      std::ofstream out(temp, std::ios::binary | std::ios::trunc);
      out.write(bytes.data(), std::streamsize(bytes.size()));
      out.close();
      return bool(out);
    }
    if (!file_replace(path, bytes)) {
      return false;
    }
    done_.files.push_back(std::move(f));
    return true;
  }

  /* The files that take others' places put there: false as soon as one can't be. */
  bool finish()
  {
    while (!waiting_.empty()) {
      Waiting &w = waiting_.front();
      std::error_code ec;
      fs::rename(w.temp, w.target, ec);
      if (ec) {
        return false;
      }
      done_.files.push_back(std::move(w.file));
      waiting_.erase(waiting_.begin());
    }
    return true;
  }

 private:
  struct Waiting {
    fs::path temp, target;
    BrushImportDone::File file;
  };
  BrushImportDone &done_;
  std::vector<Waiting> waiting_;
};

void file_take_back(const BrushImportDone::File &f)
{
  std::error_code ec;
  if (!f.was_there) {
    fs::remove(path_from_utf8(f.path), ec);
    return;
  }
  file_replace(path_from_utf8(f.path), f.before);
}

void folders_take_back(const BrushImportDone &done)
{
  /* Only while empty: fs::remove leaves one with anything in it. */
  for (auto it = done.folders.rbegin(); it != done.folders.rend(); ++it) {
    std::error_code ec;
    fs::remove(path_from_utf8(*it), ec);
  }
}

/* Guests' names carry which pack they're of, so a preview never shows the last one's. */
int g_guest_serial = 0;

std::string guest_name(const std::string &name)
{
  return std::string(1, BRUSH_GUEST) + std::to_string(g_guest_serial) + "/" + name;
}

}  // namespace

std::string brush_licence_name(const std::string &licence)
{
  return licence == BRUSH_LICENCE_FREE  ? "Free to use"
         : licence == BRUSH_LICENCE_BY  ? "Credit me (CC BY)"
         : licence == BRUSH_LICENCE_OWN ? "Personal use only"
                                        : licence;
}

std::string brush_licence_meaning(const std::string &licence)
{
  return licence == BRUSH_LICENCE_FREE  ? "Anyone can use and share them."
         : licence == BRUSH_LICENCE_BY  ? "Anyone can use and share them if they name you."
         : licence == BRUSH_LICENCE_OWN ? "People can draw with them, but not pass them on."
                                        : "";
}

bool brush_picture_ok(const std::string &bytes)
{
  return picture_ok(bytes);
}

std::string brush_licence_of(const BrushPreset &preset)
{
  return !preset.licence.empty() ? preset.licence
         : preset.imported.empty() ? std::string()
                                   : std::string(BRUSH_LICENCE_OWN);
}

bool brush_is_theirs(const std::string &author, const std::string &licence)
{
  return author.empty() ? !licence.empty() : author != preferences().brush_author;
}

std::string brush_name_clean(const std::string &name, const char *fallback)
{
  std::string clean;
  for (const char c : name) {
    if (uint8_t(c) >= 0x20 && uint8_t(c) != 0x7f) {
      clean += c;
    }
  }
  if (clean.size() > 80) {
    /* Not through the middle of a letter. */
    size_t end = 80;
    while (end > 0 && (uint8_t(clean[end]) & 0xc0) == 0x80) {
      end--;
    }
    clean.resize(end);
  }
  const size_t first = clean.find_first_not_of(' ');
  return first == std::string::npos ? std::string(fallback) : clean.substr(first, clean.find_last_not_of(' ') + 1 - first);
}

std::string brush_name_for_file(const std::string &name, const char *fallback)
{
  std::string safe = brush_name_clean(name, "");
  for (char &c : safe) {
    if (std::string("\\/:*?\"<>|").find(c) != std::string::npos) {
      c = '_';
    }
  }
  /* Windows drops them from the end, so ".." is nothing. */
  while (!safe.empty() && (safe.back() == '.' || safe.back() == ' ')) {
    safe.pop_back();
  }
  if (safe.empty()) {
    return fallback;
  }
  /* Names Windows keeps for devices, whatever follows their dot. */
  const std::string stem = lower(safe.substr(0, safe.find('.')));
  const bool numbered = stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) &&
                        std::isdigit(uint8_t(stem[3]));
  if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" || numbered) {
    safe.insert(0, "_");
  }
  return safe;
}

bool brush_file_is(const std::string &path)
{
  const std::string ext = extension_of(path);
  return ext == BRUSH_PACK_EXT || ext == BRUSH_FILE_EXT || ext == "oanim" || brush_importer_for(path) != nullptr;
}

std::string brush_file_pattern()
{
  std::string pattern = std::string(BRUSH_PACK_EXT) + ";" + BRUSH_FILE_EXT + ";oanim";
  for (const BrushImporter &i : brush_importers()) {
    for (const std::string &ext : i.extensions) {
      pattern += ";" + ext;
    }
  }
  return pattern;
}

bool brush_pack_read(const std::string &path, BrushPack &r_pack, std::string *r_error)
{
  BrushPack pack;
  pack.name = brush_name_clean(path_to_utf8(path_from_utf8(path).stem()), "Brushes");
  const std::string ext = extension_of(path);
  std::string error = "it's no kind of brush file";
  bool ok = false;
  if (ext == BRUSH_PACK_EXT) {
    ok = pack_file_read(path, pack, &error);
  }
  else if (ext == BRUSH_FILE_EXT) {
    ok = brush_file_read(path, pack, &error);
  }
  else if (ext == "oanim") {
    ok = project_file_read(path, pack, &error);
  }
  else if (const BrushImporter *importer = brush_importer_for(path)) {
    ok = other_file_read(*importer, path, pack, &error);
  }
  if (!ok) {
    *r_error = "Can't read " + path_to_utf8(path_from_utf8(path).filename()) + ": " + error;
    return false;
  }
  for (PackBrush &b : pack.brushes) {
    /* One with a maker of its own keeps it whole: the pack's licence isn't theirs. */
    if (b.author.empty() && b.licence.empty()) {
      b.author = pack.author;
      b.licence = pack.licence;
    }
    settings_each(b.settings, [&](BrushSettings &s) {
      /* Named after one that isn't here: never as a guest. */
      if (named(pack.tips, s.name) == pack.tips.end()) {
        s.name = brush_name_clean(s.name, "");
      }
      if (named(pack.papers, s.grain_name) == pack.papers.end()) {
        s.grain_name = brush_name_clean(s.grain_name, "");
      }
    });
  }
  r_pack = std::move(pack);
  return true;
}

std::string brush_pack_group(const BrushPack &pack, const PackBrush &brush)
{
  if (!brush.group.empty()) {
    return brush.group;
  }
  const bool own_group = pack.kind == BrushPackKind::Pack || pack.kind == BrushPackKind::Project;
  return own_group && pack.brushes.size() > 1 ? pack.name : std::string(BRUSH_CATEGORY_DEFAULT);
}

void brush_pack_merge(BrushPack &into, BrushPack from)
{
  for (PackBrush &b : into.brushes) {
    b.group = brush_pack_group(into, b);
  }
  for (PackBrush &b : from.brushes) {
    b.group = brush_pack_group(from, b);
    settings_each(b.settings, [&](BrushSettings &s) {
      if (const auto t = named(from.tips, s.name); t != from.tips.end()) {
        s.name = tip_add(into, t->name, t->pictures);
      }
      if (const auto p = named(from.papers, s.grain_name); p != from.papers.end()) {
        s.grain_name = paper_add(into, p->name, p->picture);
      }
    });
  }
  std::move(from.brushes.begin(), from.brushes.end(), std::back_inserter(into.brushes));
  into.notes.insert(into.notes.end(), from.notes.begin(), from.notes.end());
  into.author = into.author == from.author ? into.author : std::string();
  into.licence = into.licence == from.licence ? into.licence : std::string();
  if (into.pressure_curve.empty()) {
    into.pressure_curve = std::move(from.pressure_curve);
  }
}

BrushPack brush_pack_make(const std::vector<BrushPreset> &presets, const std::string &name, const std::string &author,
                          const std::string &licence)
{
  BrushPack pack;
  pack.name = brush_name_clean(name, "Brushes");
  pack.author = brush_name_clean(author, "");
  pack.licence = licence;
  /* Read once, however many brushes draw with it. */
  std::map<std::string, std::vector<BrushPicture>> tips;
  for (const BrushPreset &p : presets) {
    PackBrush b;
    b.name = p.name;
    const std::string own = brush_licence_of(p);
    if (brush_is_theirs(p.author, own)) {
      b.author = p.author;
      b.licence = own;
    }
    b.settings = p.settings;
    b.settings.preset.clear();
    bool base = true;
    settings_each(b.settings, [&](BrushSettings &s) {
      if (tip_drawn(s.name)) {
        std::vector<BrushPicture> pictures;
        if (base && !p.shape_data.empty()) {
          pictures = pictures_of(p.shape_data);
        }
        else if (auto it = tips.find(s.name); it != tips.end()) {
          pictures = it->second;
        }
        else {
          std::vector<std::string> files, data;
          brush_shape_bytes(s.name, files, data);
          pictures = tips[s.name] = pictures_of(data);
        }
        if (pictures.empty()) {
          pack.notes.push_back(p.name + " went without its tip, " + s.name + ": it isn't in the asset library");
        }
        else {
          s.name = tip_add(pack, s.name, std::move(pictures));
        }
      }
      if (!s.grain_name.empty()) {
        /* (The library's, or one the open file carries.) */
        std::string bytes;
        if (grain_bytes(s.grain_name, bytes)) {
          s.grain_name = paper_add(pack, s.grain_name, picture_made(std::move(bytes)));
        }
      }
      base = false;
    });
    pack.brushes.push_back(std::move(b));
  }
  return pack;
}

bool brush_pack_write(const BrushPack &pack, const std::string &path, std::string *r_error)
{
  std::map<std::string, std::string> entries;
  std::vector<const std::string *> pictures;
  const auto entry_of = [&](const BrushPicture &p) {
    const auto [it, added] = entries.try_emplace(*p, "pictures/" + std::to_string(pictures.size() + 1) + ".png");
    if (added) {
      pictures.push_back(&it->first);
    }
    return it->second;
  };
  json j = {{"format", PACK_FORMAT}, {"version", BRUSH_PACK_VERSION}, {"name", pack.name}};
  const auto credit = [](json &to, const std::string &author, const std::string &licence) {
    if (!author.empty()) {
      to["author"] = author;
    }
    if (!licence.empty()) {
      to["licence"] = licence;
    }
  };
  credit(j, pack.author, pack.licence);
  j["brushes"] = json::array();
  for (const PackBrush &b : pack.brushes) {
    json bj = {{"name", b.name}, {"brush", json::parse(brush_settings_to_json(b.settings), nullptr, false)}};
    credit(bj, b.author, b.licence);
    j["brushes"].push_back(std::move(bj));
  }
  j["tips"] = json::array();
  for (const PackTip &t : pack.tips) {
    json files = json::array();
    for (const BrushPicture &p : t.pictures) {
      files.push_back(entry_of(p));
    }
    j["tips"].push_back({{"name", t.name}, {"files", files}});
  }
  j["papers"] = json::array();
  for (const PackPaper &p : pack.papers) {
    j["papers"].push_back({{"name", p.name}, {"file", entry_of(p.picture)}});
  }
  const std::string text = j.dump(1, '\t', false, json::error_handler_t::replace);

  /* Built in memory: miniz's file functions can't open non-ASCII Windows paths. */
  mz_zip_archive zip{};
  void *data = nullptr;
  size_t size = 0;
  bool built = mz_zip_writer_init_heap(&zip, 0, 0) != 0;
  built = built && mz_zip_writer_add_mem(&zip, PACK_ENTRY, text.data(), text.size(), mz_uint(MZ_BEST_COMPRESSION));
  for (size_t i = 0; i < pictures.size() && built; i++) {
    /* Compressed already: stored, so they come out byte for byte. */
    built = mz_zip_writer_add_mem(&zip, ("pictures/" + std::to_string(i + 1) + ".png").c_str(), pictures[i]->data(),
                                  pictures[i]->size(), mz_uint(MZ_NO_COMPRESSION));
  }
  built = built && mz_zip_writer_finalize_heap_archive(&zip, &data, &size);
  const fs::path target = path_from_utf8(path);
  fs::path temp = target;
  temp += u8"@";
  std::error_code ec;
  bool written = false;
  if (built) {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(static_cast<const char *>(data), std::streamsize(size));
    out.close();
    written = bool(out);
  }
  mz_zip_writer_end(&zip);
  mz_free(data);
  if (written) {
    fs::rename(temp, target, ec);
    written = !ec;
  }
  if (!written) {
    fs::remove(temp, ec);
    *r_error = "Can't write " + path;
  }
  return written;
}

void brush_pack_guests_set(const BrushPack &pack)
{
  g_guest_serial++;
  std::vector<Brush> tips;
  for (const PackTip &t : pack.tips) {
    Brush b;
    b.name = guest_name(t.name);
    b.defaults.name = b.name;
    for (const BrushPicture &p : t.pictures) {
      b.data.push_back(*p);
    }
    tips.push_back(std::move(b));
  }
  std::vector<Grain> papers;
  for (const PackPaper &p : pack.papers) {
    Grain g;
    g.name = guest_name(p.name);
    g.data = *p.picture;
    papers.push_back(std::move(g));
  }
  brushes_set_guests(std::move(tips), std::move(papers));
}

BrushSettings brush_pack_guest_settings(const BrushPack &pack, const BrushSettings &settings)
{
  BrushSettings b = settings;
  settings_each(b, [&](BrushSettings &s) {
    if (named(pack.tips, s.name) != pack.tips.end()) {
      s.name = guest_name(s.name);
    }
    if (named(pack.papers, s.grain_name) != pack.papers.end()) {
      s.grain_name = guest_name(s.grain_name);
    }
  });
  return b;
}

PackMatch brush_pack_match(const BrushPack &pack, const PackBrush &brush, std::string *r_where)
{
  /* Everything but what its tips and papers are called, as it would be saved. */
  const auto plain = [](BrushSettings b) {
    b.preset.clear();
    settings_each(b, [](BrushSettings &s) {
      brush_settings_clamp(s);
      s.name = tip_drawn(s.name) ? "tip" : s.name;
      s.grain_name = s.grain_name.empty() ? "" : "paper";
    });
    return brush_settings_to_json(b);
  };
  const std::string wanted = plain(brush.settings);
  std::vector<const BrushSettings *> wants;
  settings_each(brush.settings, [&](const BrushSettings &s) { wants.push_back(&s); });
  r_where->clear();
  for (const BrushPreset &p : library_brush_presets()) {
    if ((!r_where->empty() && p.name != brush.name) || plain(p.settings) != wanted) {
      continue;
    }
    size_t i = 0;
    bool same = p.settings.dual.tip.size() + 1 == wants.size();
    settings_each(p.settings, [&](const BrushSettings &s) {
      if (!same) {
        return;
      }
      const BrushSettings &w = *wants[i++];
      if (const auto tip = named(pack.tips, w.name); tip != pack.tips.end()) {
        std::vector<std::string> files, data;
        same = brush_shape_bytes(s.name, files, data) && pictures_same(pictures_of(data), tip->pictures);
      }
      else {
        same = s.name == w.name;
      }
      if (const auto paper = named(pack.papers, w.grain_name); same && paper != pack.papers.end()) {
        const auto g = named(grains(), s.grain_name);
        std::string bytes;
        same = g != grains().end() && file_read(path_from_utf8(g->file), PICTURE_MOST, &bytes) && bytes == *paper->picture;
      }
      else {
        same = same && s.grain_name == w.grain_name;
      }
    });
    if (same) {
      *r_where = p.name;
      if (p.name == brush.name) {
        break;
      }
    }
  }
  if (!r_where->empty()) {
    return PackMatch::Same;
  }
  if (const BrushPreset *p = library_brush_preset_find(brush.name)) {
    *r_where = p->group;
    return PackMatch::NameUsed;
  }
  return PackMatch::New;
}

bool brush_pack_import(const BrushPack &pack, const std::vector<BrushImportItem> &items, const std::string &group,
                       BrushImportDone &r_done, std::string *r_error)
{
  r_done = {};
  if (asset_library_presets_dir().empty() || asset_library_shapes_dir().empty()) {
    *r_error = "Set up an asset library first (Edit > Preferences)";
    return false;
  }
  const fs::path presets_dir = path_from_utf8(asset_library_presets_dir());
  const fs::path tips_dir = path_from_utf8(asset_library_shapes_dir());
  const fs::path papers_dir = path_from_utf8(asset_library_grains_dir());
  r_done.library = asset_library_presets_dir();
  Writer write(r_done);
  std::error_code ec;
  bool ok = true;

  /* Each tip and paper the first time a brush brings it, by its name in the pack. */
  std::map<std::string, std::string> tips, papers;
  const auto tip_in = [&](const PackTip &tip) -> std::string {
    if (const std::string there = library_tip_with(tip.pictures); !there.empty()) {
      return there;
    }
    const std::string name = brush_preset_unique_name(brush_name_for_file(tip.name, "Tip"), [&](const std::string &n) {
      if (n == BRUSH_ROUND_TIP || brush_find_in_library(n) || fs::exists(tips_dir / path_from_utf8(n), ec) ||
          fs::exists(tips_dir / path_from_utf8(n + ".png"), ec))
      {
        return true;
      }
      /* The open project's own tip of that name with other pictures: the library's would be drawn in its place. */
      std::vector<std::string> files, data;
      return brush_shape_bytes(n, files, data) && !pictures_same(pictures_of(data), tip.pictures);
    });
    ok = ok && write.folder(tips_dir);
    if (tip.pictures.size() == 1) {
      ok = ok && write.file(tips_dir / path_from_utf8(name + ".png"), *tip.pictures[0], name);
      return name;
    }
    const fs::path folder = tips_dir / path_from_utf8(name);
    ok = ok && write.folder(folder);
    for (size_t i = 0; i < tip.pictures.size() && ok; i++) {
      ok = write.file(folder / (std::to_string(i + 1) + ".png"), *tip.pictures[i], name);
    }
    return name;
  };
  const auto paper_in = [&](const PackPaper &paper) -> std::string {
    if (const std::string there = library_paper_with(paper.picture); !there.empty()) {
      return there;
    }
    const std::string name = brush_preset_unique_name(brush_name_for_file(paper.name, "Paper"), [&](const std::string &n) {
      if (named(grains(), n) != grains().end() || fs::exists(papers_dir / path_from_utf8(n + ".png"), ec)) {
        return true;
      }
      /* The open file's own, as for a tip. */
      const Grain *own = grain_carried(n);
      return own && own->data != *paper.picture;
    });
    ok = ok && write.folder(papers_dir) &&
         write.file(papers_dir / path_from_utf8(name + ".png"), *paper.picture, name, true);
    return name;
  };

  std::set<std::string> taken, replaced;
  for (const BrushPreset &p : library_brush_presets()) {
    taken.insert(p.name);
  }
  const std::vector<std::string> groups = library_brush_categories();
  std::vector<std::pair<std::string, std::vector<std::string>>> into;
  for (const BrushImportItem &item : items) {
    if (!ok || item.brush >= pack.brushes.size()) {
      continue;
    }
    const PackBrush &brush = pack.brushes[item.brush];
    BrushPreset preset;
    preset.name = brush.name;
    preset.settings = brush.settings;
    preset.imported = brush.imported;
    preset.author = brush.author;
    preset.licence = brush.licence;
    settings_each(preset.settings, [&](BrushSettings &s) {
      if (const auto t = named(pack.tips, s.name); t != pack.tips.end() && ok) {
        if (!tips.contains(t->name)) {
          tips[t->name] = tip_in(*t);
        }
        s.name = tips[t->name];
      }
      if (const auto p = named(pack.papers, s.grain_name); p != pack.papers.end() && ok) {
        if (!papers.contains(p->name)) {
          papers[p->name] = paper_in(*p);
        }
        s.grain_name = papers[p->name];
      }
    });
    /* (The pack's second brush of one name goes beside the first, not over it.) */
    const BrushPreset *old = item.replace && replaced.insert(brush.name).second ? library_brush_preset_find(brush.name) : nullptr;
    std::string to = old ? old->group : group.empty() ? brush_pack_group(pack, brush) : group;
    /* (A folder in a folder is a group too, "Trees/Oak": one there already is itself.) */
    if (!old && std::find(groups.begin(), groups.end(), to) == groups.end()) {
      to = brush_name_for_file(to, BRUSH_CATEGORY_DEFAULT);
    }
    /* "pens" is the folder Pens to Windows. */
    for (const std::string &g : groups) {
      if (lower(g) == lower(to)) {
        to = g;
        break;
      }
    }
    const fs::path dir = presets_dir / path_from_utf8(to);
    fs::path file = old ? path_from_utf8(library_brush_preset_file(*old)) : fs::path();
    if (!old) {
      preset.name = brush_preset_unique_name(brush.name, [&](const std::string &n) { return taken.contains(n); });
    }
    if (file.empty()) {
      /* A file of its own, whatever else comes to the same name on a disk. */
      const std::string stem = brush_preset_unique_name(brush_name_for_file(preset.name, "Brush"), [&](const std::string &n) {
        return fs::exists(dir / path_from_utf8(n + ".oabrush"), ec);
      });
      file = dir / path_from_utf8(stem + ".oabrush");
    }
    taken.insert(preset.name);
    ok = ok && write.folder(dir) && write.file(file, brush_preset_file_text(preset));
    r_done.names.push_back(preset.name);
    const auto at = std::find_if(into.begin(), into.end(), [&](const auto &i) { return i.first == to; });
    if (at == into.end()) {
      into.push_back({to, {preset.name}});
    }
    else {
      at->second.push_back(preset.name);
    }
  }
  ok = ok && write.finish();
  if (!ok) {
    for (auto it = r_done.files.rbegin(); it != r_done.files.rend(); ++it) {
      file_take_back(*it);
    }
    folders_take_back(r_done);
    r_done = {};
    *r_error = "Can't write into the asset library, so nothing was imported";
    return false;
  }
  for (const auto &[name, names] : into) {
    r_done.groups.push_back(name);
    /* A group made for them keeps the order they came in. */
    if (std::find(groups.begin(), groups.end(), name) == groups.end()) {
      std::string error;
      library_brush_order_set(name, names, &error);
    }
  }
  brushes_reload();
  return true;
}

void brush_pack_import_undo(const BrushImportDone &done, Document &doc, const std::vector<BrushSettings> &also)
{
  const auto still = [](const BrushImportDone::File &f) {
    std::string now;
    return file_read(path_from_utf8(f.path), FILE_MOST, &now) && now == f.written;
  };
  for (auto it = done.files.rbegin(); it != done.files.rend(); ++it) {
    if (it->picture_of.empty() && still(*it)) {
      file_take_back(*it);
    }
  }
  library_brush_presets_reload();
  /* Then the pictures nothing draws with any more. */
  std::set<std::string> tips, papers;
  const auto used = [&](const BrushSettings &b) {
    settings_each(b, [&](const BrushSettings &s) {
      tips.insert(s.name);
      papers.insert(s.grain_name);
    });
  };
  for (const BrushPreset &p : library_brush_presets()) {
    used(p.settings);
  }
  if (done.library != asset_library_presets_dir()) {
    /* Another library is in use now: the brushes of the one the pictures are in count too. */
    for (const BrushPreset &p : brush_presets_in(done.library)) {
      used(p.settings);
    }
  }
  for (const BrushPreset &p : doc.brush_presets) {
    used(p.settings);
  }
  for (const Material &m : doc.materials) {
    used(m.style.brush);
  }
  for (const BrushSettings &b : also) {
    used(b);
  }
  document_for_each_shape(doc, [&](Layer &, Shape &shape) { used(shape.style.brush); });
  for (auto it = done.files.rbegin(); it != done.files.rend(); ++it) {
    if (!it->picture_of.empty() && !(it->paper ? papers : tips).contains(it->picture_of) && still(*it)) {
      file_take_back(*it);
    }
  }
  folders_take_back(done);
  brushes_reload();
}

}  // namespace oanim
