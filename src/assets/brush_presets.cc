#include "assets/brush_presets.hh"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>

#include <nlohmann/json.hpp>

#include "core/app_files.hh"
#include "assets/asset_library.hh"
#include "assets/brushes.hh"
#include "assets/draw_presets.hh"
#include "core/log.hh"
#include "data/document.hh"
#include "io/oanim_file.hh"

namespace oanim {

namespace fs = std::filesystem;
using json = nlohmann::json;

static constexpr const char *PRESETS_DIR = "Brushes";
static constexpr const char *BRUSH_EXT = ".oabrush";

static fs::path path_from_utf8(const std::string &path)
{
  return fs::path(std::u8string(path.begin(), path.end()));
}

static std::string path_to_utf8(const fs::path &path)
{
  const std::u8string s = path.u8string();
  return std::string(s.begin(), s.end());
}

/* A name safe as a file name: characters Windows refuses become "_". */
static std::string file_safe(std::string name)
{
  for (char &c : name) {
    if (std::string("\\/:*?\"<>|").find(c) != std::string::npos) {
      c = '_';
    }
  }
  return name.empty() ? std::string("Preset") : name;
}

static std::vector<BrushPreset> &library()
{
  static std::vector<BrushPreset> presets;
  return presets;
}

std::string asset_library_presets_dir()
{
  const std::string shapes = asset_library_shapes_dir();
  if (shapes.empty()) {
    return {};
  }
  return path_to_utf8(path_from_utf8(shapes).parent_path() / PRESETS_DIR);
}

const std::vector<BrushPreset> &library_brush_presets()
{
  return library();
}

const BrushPreset *library_brush_preset_find(const std::string &name)
{
  for (const BrushPreset &p : library()) {
    if (p.name == name) {
      return &p;
    }
  }
  return nullptr;
}

/* The .oabrush files under `dir` (a library's Brushes, or the app's own), each in its folder's category. */
static void presets_scan(const std::string &dir, std::vector<BrushPreset> &found)
{
  std::error_code ec;
  if (!dir.empty() && fs::is_directory(path_from_utf8(dir), ec)) {
    const fs::path root = path_from_utf8(dir);
    for (const fs::directory_entry &e : fs::recursive_directory_iterator(root, ec)) {
      if (!e.is_regular_file(ec) || e.path().extension() != BRUSH_EXT) {
        continue;
      }
      std::ifstream in(e.path(), std::ios::binary);
      const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      /* Nothing in a brush lies deeper: what does is left out, not followed down. */
      const json j = json::parse(text, [](int depth, json::parse_event_t, json &) { return depth <= 64; }, false);
      if (!j.is_object()) {
        report(ReportType::Warning, "Can't read brush preset " + path_to_utf8(e.path()));
        continue;
      }
      BrushPreset p;
      const auto name = j.find("name");
      p.name = name != j.end() && name->is_string() ? name->get<std::string>() : text_readable(path_to_utf8(e.path().stem()));
      p.group = path_to_utf8(e.path().parent_path().lexically_relative(root));
      /* (A group in a group is Trees/Oak on every system.) */
#ifdef _WIN32
      std::replace(p.group.begin(), p.group.end(), '\\', '/');
#endif
      if (p.group == ".") {
        p.group.clear();
      }
      if (auto it = j.find("brush"); it != j.end() && it->is_object()) {
        brush_settings_from_json(it->dump(), &p.settings);
      }
      if (auto it = j.find("imported"); it != j.end() && it->is_object()) {
        p.imported = it->dump();
      }
      for (const auto &[key, value] : {std::pair{"author", &p.author}, std::pair{"licence", &p.licence}}) {
        if (auto it = j.find(key); it != j.end() && it->is_string()) {
          *value = it->get<std::string>();
        }
      }
      found.push_back(std::move(p));
    }
  }
}

std::vector<BrushPreset> brush_presets_in(const std::string &dir)
{
  std::vector<BrushPreset> found;
  presets_scan(dir, found);
  return found;
}

static fs::path category_order_file();
static json order_file_read();
static void presets_in_saved_order(std::vector<BrushPreset> &presets);

static void presets_sort(std::vector<BrushPreset> &presets)
{
  std::sort(presets.begin(), presets.end(), [](const BrushPreset &a, const BrushPreset &b) {
    return a.group != b.group ? a.group < b.group : a.name < b.name;
  });
}

void library_brush_presets_reload()
{
  std::vector<BrushPreset> found;
  presets_scan(asset_library_presets_dir(), found);
  presets_sort(found);
  /* Built in, first: a set of general brushes, on the Round tip the app draws. */
  std::vector<BrushPreset> all;
  /* The library's own version of an app brush shows in its place, if it is in the same group still. */
  const auto in_library = [&](const std::string &name, const std::string &group) {
    const auto own = std::find_if(found.begin(), found.end(), [&](const BrushPreset &f) { return f.name == name; });
    if (own == found.end()) {
      return std::any_of(all.begin(), all.end(), [&](const BrushPreset &p) { return p.name == name; });
    }
    if (own->group == group) {
      all.push_back(std::move(*own));
      found.erase(own);
    }
    return true;
  };
  for (const BrushFalloff falloff : {BrushFalloff::Constant, BrushFalloff::Smooth}) {
    BrushPreset p;
    p.name = falloff == BrushFalloff::Constant ? "Hard Round" : "Soft Round";
    if (in_library(p.name, "Basic")) {
      continue;
    }
    p.group = "Basic";
    p.builtin = true;
    p.settings.name = BRUSH_ROUND_TIP;
    p.settings.falloff = int(falloff);
    p.settings.spacing = 0.1f;
    brush_tip_order_set(p.settings, int(BrushTipOrder::InTurn));
    all.push_back(std::move(p));
  }
  /* Then the brushes that come with the app (data/brushes), unless the library has its own by that name. */
  std::vector<BrushPreset> shipped;
  presets_scan(builtin_presets_dir(), shipped);
  presets_sort(shipped);
  for (BrushPreset &p : shipped) {
    if (!in_library(p.name, p.group)) {
      p.builtin = true;
      all.push_back(std::move(p));
    }
  }
  all.insert(all.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
  presets_in_saved_order(all);
  library() = std::move(all);
}

std::string brush_preset_unique_name(const std::string &wanted, const std::function<bool(const std::string &)> &taken)
{
  const std::string base_wanted = wanted.empty() ? std::string("Preset") : wanted;
  if (!taken(base_wanted)) {
    return base_wanted;
  }
  std::string base = base_wanted;
  const size_t dot = base.rfind('.');
  if (dot != std::string::npos && dot + 4 == base.size() &&
      base.find_first_not_of("0123456789", dot + 1) == std::string::npos)
  {
    base = base.substr(0, dot);
  }
  for (int n = 1; n < 100000; n++) {
    char suffix[16];
    std::snprintf(suffix, sizeof(suffix), ".%03d", n);
    if (!taken(base + suffix)) {
      return base + suffix;
    }
  }
  return base;
}

std::string preset_file_new(const std::string &folder, const std::string &name, const std::string &ext)
{
  const fs::path dir = path_from_utf8(folder);
  const std::string stem = brush_preset_unique_name(file_safe(name), [&](const std::string &n) {
    std::error_code ec;
    return fs::exists(dir / path_from_utf8(n + ext), ec);
  });
  return path_to_utf8(dir / path_from_utf8(stem + ext));
}

/* Whether a preset file's preset is the one named `name`. */
static bool preset_file_is(const fs::path &file, const std::string &name)
{
  std::ifstream in(file, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const json j = json::parse(text, nullptr, false);
  if (!j.is_object()) {
    return false;
  }
  const auto said = j.find("name");
  return said != j.end() && said->is_string() ? *said == name : text_readable(path_to_utf8(file.stem())) == name;
}

std::string preset_file_named(const std::string &folder, const std::string &name, const std::string &ext, bool deep)
{
  std::error_code ec;
  const fs::path dir = path_from_utf8(folder);
  /* (The one it would have been given is nearly always it.) */
  const fs::path likely = dir / path_from_utf8(file_safe(name) + ext);
  if (fs::is_regular_file(likely, ec) && preset_file_is(likely, name)) {
    return path_to_utf8(likely);
  }
  for (const fs::directory_entry &e : fs::directory_iterator(dir, ec)) {
    if (e.is_regular_file(ec) && e.path().extension() == ext && preset_file_is(e.path(), name)) {
      return path_to_utf8(e.path());
    }
  }
  if (deep) {
    for (const fs::directory_entry &e : fs::recursive_directory_iterator(dir, ec)) {
      if (e.is_regular_file(ec) && e.path().extension() == ext && preset_file_is(e.path(), name)) {
        return path_to_utf8(e.path());
      }
    }
  }
  return {};
}

const BrushSettings *brush_preset_settings_find(Document &doc, const std::string &name)
{
  if (name.empty()) {
    return nullptr;
  }
  if (const BrushPreset *p = document_brush_preset_find(doc, name)) {
    return &p->settings;
  }
  if (const BrushPreset *p = library_brush_preset_find(name)) {
    return &p->settings;
  }
  return nullptr;
}

BrushPreset *document_brush_preset_find(Document &doc, const std::string &name)
{
  for (BrushPreset &p : doc.brush_presets) {
    if (p.name == name) {
      return &p;
    }
  }
  return nullptr;
}

static std::string trimmed(std::string name)
{
  while (!name.empty() && (name.back() == ' ' || name.back() == '.')) {
    name.pop_back();
  }
  while (!name.empty() && name.front() == ' ') {
    name.erase(name.begin());
  }
  return name;
}

void document_brush_groups_mend(Document &doc)
{
  for (BrushPreset &p : doc.brush_presets) {
    if (p.group.empty()) {
      p.group = BRUSH_PROJECT_GROUP_DEFAULT;
    }
    if (std::find(doc.brush_groups.begin(), doc.brush_groups.end(), p.group) == doc.brush_groups.end()) {
      doc.brush_groups.push_back(p.group);
    }
  }
}

std::string document_brush_group_add(Document &doc, const std::string &name, std::string *r_error)
{
  const std::string group = trimmed(name);
  if (group.empty()) {
    *r_error = "Name the group first";
    return {};
  }
  if (std::find(doc.brush_groups.begin(), doc.brush_groups.end(), group) != doc.brush_groups.end()) {
    *r_error = "The project has a group named " + group + " already";
    return {};
  }
  /* The panel lists Brushes for a project without groups: it stays when the first is made. */
  if (doc.brush_groups.empty() && group != BRUSH_PROJECT_GROUP_DEFAULT) {
    doc.brush_groups.push_back(BRUSH_PROJECT_GROUP_DEFAULT);
  }
  doc.brush_groups.push_back(group);
  return group;
}

bool document_brush_preset_move(Document &doc, const std::string &name, int index)
{
  const BrushPreset *preset = document_brush_preset_find(doc, name);
  if (!preset) {
    return false;
  }
  const std::string group = preset->group;
  std::vector<size_t> places;
  std::vector<BrushPreset> in_group;
  for (size_t i = 0; i < doc.brush_presets.size(); i++) {
    if (doc.brush_presets[i].group == group) {
      places.push_back(i);
      in_group.push_back(doc.brush_presets[i]);
    }
  }
  const auto from = std::find_if(in_group.begin(), in_group.end(), [&](const BrushPreset &p) { return p.name == name; });
  BrushPreset moved = std::move(*from);
  in_group.erase(from);
  in_group.insert(in_group.begin() + std::clamp(index, 0, int(in_group.size())), std::move(moved));
  for (size_t k = 0; k < places.size(); k++) {
    doc.brush_presets[places[k]] = std::move(in_group[k]);
  }
  return true;
}

bool document_brush_group_move(Document &doc, const std::string &name, int index)
{
  std::vector<std::string> &groups = doc.brush_groups;
  const auto at = std::find(groups.begin(), groups.end(), name);
  if (at == groups.end()) {
    return false;
  }
  groups.erase(at);
  groups.insert(groups.begin() + std::clamp(index, 0, int(groups.size())), name);
  return true;
}

BrushPreset &document_brush_preset_add(Document &doc, const std::string &name, const BrushSettings &settings,
                                       const std::string &group)
{
  BrushPreset p;
  p.name = brush_preset_unique_name(name, [&](const std::string &n) { return document_brush_preset_find(doc, n) != nullptr; });
  p.group = trimmed(group).empty() ? std::string(BRUSH_PROJECT_GROUP_DEFAULT) : trimmed(group);
  if (std::find(doc.brush_groups.begin(), doc.brush_groups.end(), p.group) == doc.brush_groups.end()) {
    doc.brush_groups.push_back(p.group);
  }
  p.settings = settings;
  /* A copy of the shape's images, so the file carries them. */
  if (!settings.name.empty()) {
    brush_shape_bytes(settings.name, p.shape_files, p.shape_data);
  }
  doc.brush_presets.push_back(std::move(p));
  return doc.brush_presets.back();
}

std::vector<std::string> library_brush_categories()
{
  std::vector<std::string> categories;
  for (const BrushPreset &p : library()) {
    if (!p.group.empty() && std::find(categories.begin(), categories.end(), p.group) == categories.end()) {
      categories.push_back(p.group);
    }
  }
  /* Folders with nothing in them yet count too. */
  const std::string dir = asset_library_presets_dir();
  std::error_code ec;
  if (!dir.empty()) {
    for (const fs::directory_entry &e : fs::directory_iterator(path_from_utf8(dir), ec)) {
      const std::string name = path_to_utf8(e.path().filename());
      if (e.is_directory(ec) && std::find(categories.begin(), categories.end(), name) == categories.end()) {
        categories.push_back(name);
      }
    }
  }
  std::sort(categories.begin(), categories.end());
  /* In the order they were dragged into, when they have been: groups.json's names first, then the rest by name. */
  std::vector<std::string> ordered;
  for (const std::string &name : library_brush_category_order()) {
    if (std::find(categories.begin(), categories.end(), name) != categories.end() &&
        std::find(ordered.begin(), ordered.end(), name) == ordered.end())
    {
      ordered.push_back(name);
    }
  }
  for (const std::string &name : categories) {
    if (std::find(ordered.begin(), ordered.end(), name) == ordered.end()) {
      ordered.push_back(name);
    }
  }
  return ordered;
}

static fs::path category_order_file()
{
  const std::string dir = asset_library_presets_dir();
  return dir.empty() ? fs::path() : path_from_utf8(dir) / "groups.json";
}

/* groups.json: {"order": the groups as dragged, "brushes": {group: its brushes as dragged}}; an empty object when
 * there's none. */
static json order_file_read()
{
  const fs::path file = category_order_file();
  std::error_code ec;
  if (file.empty() || !fs::exists(file, ec)) {
    return json::object();
  }
  std::ifstream in(file, std::ios::binary);
  json j = json::parse(in, nullptr, false);
  return j.is_object() ? j : json::object();
}

static bool order_file_write(const json &j, std::string *r_error)
{
  const fs::path file = category_order_file();
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  if (!file_replace(file, j.dump(2, ' ', false, json::error_handler_t::replace))) {
    *r_error = "Couldn't write " + path_to_utf8(file);
    return false;
  }
  return true;
}

static std::vector<std::string> names_of(const json &list)
{
  std::vector<std::string> names;
  if (list.is_array()) {
    for (const json &name : list) {
      if (name.is_string() && !name.get<std::string>().empty()) {
        names.push_back(name.get<std::string>());
      }
    }
  }
  return names;
}

std::vector<std::string> library_brush_category_order()
{
  const json j = order_file_read();
  return j.contains("order") ? names_of(j["order"]) : std::vector<std::string>();
}

/* Each group's brushes in the order they were dragged into (the rest after them, as they were), each group keeping
 * its places in the list. */
static void presets_in_saved_order(std::vector<BrushPreset> &presets)
{
  const json j = order_file_read();
  if (!j.contains("brushes") || !j["brushes"].is_object()) {
    return;
  }
  for (const auto &[group, list] : j["brushes"].items()) {
    const std::vector<std::string> names = names_of(list);
    std::vector<size_t> places;
    for (size_t i = 0; i < presets.size(); i++) {
      if (presets[i].group == group) {
        places.push_back(i);
      }
    }
    std::vector<BrushPreset> in_group;
    for (const size_t i : places) {
      in_group.push_back(std::move(presets[i]));
    }
    const auto rank = [&](const BrushPreset &p) {
      const auto at = std::find(names.begin(), names.end(), p.name);
      return at == names.end() ? names.size() : size_t(at - names.begin());
    };
    std::stable_sort(in_group.begin(), in_group.end(),
                     [&](const BrushPreset &a, const BrushPreset &b) { return rank(a) < rank(b); });
    for (size_t k = 0; k < places.size(); k++) {
      presets[places[k]] = std::move(in_group[k]);
    }
  }
}

bool library_brush_order_set(const std::string &group, const std::vector<std::string> &names, std::string *r_error)
{
  if (category_order_file().empty()) {
    *r_error = "Set up an asset library first (Edit > Preferences)";
    return false;
  }
  json j = order_file_read();
  if (!j.contains("brushes") || !j["brushes"].is_object()) {
    j["brushes"] = json::object();
  }
  j["brushes"][group] = names;
  return order_file_write(j, r_error);
}

bool library_brush_preset_move(const std::string &name, int index, std::string *r_error)
{
  if (category_order_file().empty()) {
    *r_error = "Set up an asset library first (Edit > Preferences)";
    return false;
  }
  const BrushPreset *preset = library_brush_preset_find(name);
  if (!preset) {
    *r_error = "The library has no brush named " + name;
    return false;
  }
  const std::string group = preset->group;
  std::vector<std::string> names;
  for (const BrushPreset &p : library()) {
    if (p.group == group && p.name != name) {
      names.push_back(p.name);
    }
  }
  names.insert(names.begin() + std::clamp(index, 0, int(names.size())), name);
  if (!library_brush_order_set(group, names, r_error)) {
    return false;
  }
  presets_in_saved_order(library());
  return true;
}

bool library_brush_category_move(const std::string &name, int index, std::string *r_error)
{
  const fs::path file = category_order_file();
  if (file.empty()) {
    *r_error = "Set up an asset library first (Edit > Preferences)";
    return false;
  }
  std::vector<std::string> order = library_brush_categories();
  const auto at = std::find(order.begin(), order.end(), name);
  if (at == order.end()) {
    *r_error = "The library has no group named " + name;
    return false;
  }
  order.erase(at);
  order.insert(order.begin() + std::clamp(index, 0, int(order.size())), name);
  json j = order_file_read();
  j["order"] = order;
  return order_file_write(j, r_error);
}

std::string library_brush_category_add(const std::string &name, std::string *r_error)
{
  const std::string dir_root = asset_library_presets_dir();
  if (dir_root.empty()) {
    *r_error = "Set up an asset library first (Edit > Preferences)";
    return {};
  }
  std::string category = trimmed(name);
  if (category.empty()) {
    *r_error = "Name the group first";
    return {};
  }
  category = file_safe(category);
  const std::vector<std::string> taken = library_brush_categories();
  if (std::find(taken.begin(), taken.end(), category) != taken.end()) {
    *r_error = "There's a group named " + category + " already";
    return {};
  }
  std::error_code ec;
  fs::create_directories(path_from_utf8(dir_root) / path_from_utf8(category), ec);
  if (ec) {
    *r_error = "Couldn't make the folder for " + category + ": " + ec.message();
    return {};
  }
  return category;
}

static bool shape_into_library(const BrushPreset &preset, BrushSettings &settings, bool *r_shape_copied, std::string *r_error);

/* A preset's file: its name and its brush, who made it, and an imported brush's source settings. */
std::string brush_preset_file_text(const BrushPreset &preset)
{
  json j = {{"version", 1},
            {"name", preset.name},
            {"brush", json::parse(brush_settings_to_json(preset.settings), nullptr, false)}};
  if (!preset.imported.empty()) {
    const json imported = json::parse(preset.imported, nullptr, false);
    if (imported.is_object()) {
      j["imported"] = imported;
    }
  }
  if (!preset.author.empty()) {
    j["author"] = preset.author;
  }
  if (!preset.licence.empty()) {
    j["licence"] = preset.licence;
  }
  return j.dump(1, '\t', false, json::error_handler_t::replace);
}

static bool preset_file_write(const fs::path &file, const BrushPreset &preset, std::string *r_error)
{
  if (!file_replace(file, brush_preset_file_text(preset))) {
    *r_error = "Couldn't write the preset into " + path_to_utf8(file.parent_path());
    return false;
  }
  return true;
}

std::string library_brush_preset_save(const BrushPreset &preset, const std::string &category_wanted,
                                      std::string *r_error, bool *r_shape_copied)
{
  const std::string dir_root = asset_library_presets_dir();
  const std::string brushes_dir = asset_library_shapes_dir();
  if (dir_root.empty() || brushes_dir.empty()) {
    *r_error = "Set up an asset library first (Edit > Preferences)";
    return {};
  }
  /* Library brushes always have a category: a folder of Brushes. */
  std::string category = category_wanted;
  while (!category.empty() && (category.back() == ' ' || category.back() == '.')) {
    category.pop_back();
  }
  /* (A folder in a folder is a group too, "Trees/Oak": one there already is itself.) */
  const std::vector<std::string> there = library_brush_categories();
  if (category.empty()) {
    category = BRUSH_CATEGORY_DEFAULT;
  }
  else if (std::find(there.begin(), there.end(), category) == there.end()) {
    category = file_safe(category);
  }
  const std::string dir = path_to_utf8(path_from_utf8(dir_root) / path_from_utf8(category));
  if (r_shape_copied) {
    *r_shape_copied = false;
  }
  std::error_code ec;
  fs::create_directories(path_from_utf8(dir), ec);
  BrushPreset saved = preset;
  saved.group.clear();
  saved.settings.preset.clear();
  if (!shape_into_library(preset, saved.settings, r_shape_copied, r_error)) {
    return {};
  }
  saved.name = brush_preset_unique_name(preset.name, [](const std::string &n) { return library_brush_preset_find(n) != nullptr; });
  if (!preset_file_write(path_from_utf8(preset_file_new(dir, saved.name, BRUSH_EXT)), saved, r_error)) {
    return {};
  }
  brushes_reload();
  return saved.name;
}

/* The file a library preset was read from: in its group's folder, else wherever it is. Empty when there's none. */
static fs::path preset_file_find(const BrushPreset &preset)
{
  const std::string dir = asset_library_presets_dir();
  if (dir.empty()) {
    return {};
  }
  const std::string group = path_to_utf8(path_from_utf8(dir) / path_from_utf8(preset.group));
  const std::string file = preset_file_named(group, preset.name, BRUSH_EXT);
  return path_from_utf8(file.empty() ? preset_file_named(dir, preset.name, BRUSH_EXT, true) : file);
}

std::string library_brush_preset_file(const BrushPreset &preset)
{
  return preset.builtin ? std::string() : path_to_utf8(preset_file_find(preset));
}

bool library_brush_preset_replace(const std::string &name, const BrushPreset &with, std::string *r_error,
                                  bool *r_shape_copied)
{
  if (r_shape_copied) {
    *r_shape_copied = false;
  }
  const std::string dir = asset_library_presets_dir();
  if (dir.empty() || asset_library_shapes_dir().empty()) {
    *r_error = "Set up an asset library first (Edit > Preferences)";
    return false;
  }
  const BrushPreset *old = library_brush_preset_find(name);
  if (!old) {
    *r_error = "There's no library preset \"" + name + "\"";
    return false;
  }
  /* A library preset's own file is written over. An app brush's file stays as it came: the library gets one
   * of its name in its group's folder, which wins over it (and deleting that brings the app's back). */
  fs::path file = old->builtin ? fs::path() : preset_file_find(*old);
  if (file.empty()) {
    file = path_from_utf8(preset_file_new(path_to_utf8(path_from_utf8(dir) / path_from_utf8(old->group)), name, BRUSH_EXT));
  }
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  BrushPreset saved = with;
  saved.name = name;
  saved.settings.preset.clear();
  if (!shape_into_library(with, saved.settings, r_shape_copied, r_error)) {
    return false;
  }
  if (!preset_file_write(file, saved, r_error)) {
    return false;
  }
  brushes_reload();
  return true;
}

/* The papers, and its brush layers' tips, an open file carries (assets/brush_carry.hh) and the library hasn't: copied in
 * too, or the brush would lose them with the file closed. */
static void carried_into_library(BrushSettings &settings, bool *r_copied)
{
  std::map<std::string, std::string> papers;
  const auto paper_in = [&](BrushSettings &s) {
    const Grain *own = grain_carried(s.grain_name);
    const auto in_library = [](const std::string &n) {
      return std::any_of(grains().begin(), grains().end(), [&](const Grain &g) { return g.name == n; });
    };
    if (!own || own->data.empty() || in_library(s.grain_name)) {
      return;
    }
    if (const auto it = papers.find(s.grain_name); it != papers.end()) {
      s.grain_name = it->second;
      return;
    }
    std::error_code ec;
    const fs::path dir = path_from_utf8(asset_library_grains_dir());
    fs::create_directories(dir, ec);
    const std::string name = file_safe(brush_preset_unique_name(s.grain_name, [&](const std::string &n) {
      return in_library(n) || fs::exists(dir / path_from_utf8(file_safe(n) + ".png"), ec);
    }));
    std::ofstream out(dir / path_from_utf8(name + ".png"), std::ios::binary | std::ios::trunc);
    out.write(own->data.data(), std::streamsize(own->data.size()));
    if (!out) {
      return;
    }
    papers[s.grain_name] = name;
    s.grain_name = name;
    if (r_copied) {
      *r_copied = true;
    }
  };
  paper_in(settings);
  for (BrushSettings &layer : settings.dual.tip) {
    paper_in(layer);
    std::vector<std::string> files, data;
    if (brush_carried(layer.name) && !brush_find_in_library(layer.name) && brush_shape_bytes(layer.name, files, data)) {
      layer.name = library_brush_shape_add(layer.name, files, data);
    }
  }
}

/* The shape: the library's own when it has the same images under that name; otherwise the copy
 * goes in, under a new name if that one is taken by other images. False when it can't be written. */
static bool shape_into_library(const BrushPreset &preset, BrushSettings &settings, bool *r_shape_copied, std::string *r_error)
{
  std::error_code ec;
  const std::string brushes_dir = asset_library_shapes_dir();
  if (!preset.settings.name.empty() && !preset.shape_data.empty()) {
    /* (A name a file can't have is there as the file could be named.) */
    const std::string safe = file_safe(preset.settings.name);
    bool same = false;
    for (const std::string &wanted : {preset.settings.name, safe}) {
      const Brush *existing = same ? nullptr : brush_find_in_library(wanted);
      std::vector<std::string> files, data;
      if (existing && brush_shape_bytes(existing->name, files, data) && data == preset.shape_data) {
        same = true;
        settings.name = wanted;
      }
    }
    if (!same) {
      const fs::path root = path_from_utf8(brushes_dir);
      /* (By the disk too: to Windows, "Rough" is the file "rough".) */
      const std::string shape = brush_preset_unique_name(safe, [&](const std::string &n) {
        return brush_find_in_library(n) || fs::exists(root / path_from_utf8(n), ec) ||
               fs::exists(root / path_from_utf8(n + ".png"), ec);
      });
      const bool one = preset.shape_data.size() == 1;
      const fs::path folder = one ? root : root / path_from_utf8(shape);
      fs::create_directories(folder, ec);
      std::vector<fs::path> written;
      bool ok = true;
      for (size_t i = 0; i < preset.shape_data.size() && ok; i++) {
        /* (Its name alone: one from a file somebody made could lead out of the folder.) */
        written.push_back(one ? folder / path_from_utf8(shape + ".png") :
                                folder / path_from_utf8(preset.shape_files[i]).filename());
        std::ofstream out(written.back(), std::ios::binary | std::ios::trunc);
        out.write(preset.shape_data[i].data(), std::streamsize(preset.shape_data[i].size()));
        out.close();
        ok = bool(out);
      }
      if (!ok) {
        for (const fs::path &file : written) {
          fs::remove(file, ec);
        }
        if (!one) {
          /* (Only while empty.) */
          fs::remove(folder, ec);
        }
        *r_error = "Couldn't write the brush's tip into " + brushes_dir;
        return false;
      }
      settings.name = shape;
      if (r_shape_copied) {
        *r_shape_copied = true;
      }
    }
  }
  carried_into_library(settings, r_shape_copied);
  return true;
}

std::string library_brush_shape_add(const std::string &name, const std::vector<std::string> &files,
                                    const std::vector<std::string> &data)
{
  BrushPreset preset;
  preset.settings.name = name;
  preset.shape_files = files;
  preset.shape_data = data;
  BrushSettings settings = preset.settings;
  std::string error;
  return shape_into_library(preset, settings, nullptr, &error) ? settings.name : std::string();
}

bool library_brush_preset_rename(const std::string &name, const std::string &to, const BrushPreset &with,
                                 std::string *r_error, bool *r_shape_copied)
{
  if (r_shape_copied) {
    *r_shape_copied = false;
  }
  const std::string dir = asset_library_presets_dir();
  if (dir.empty() || asset_library_shapes_dir().empty()) {
    *r_error = "Set up an asset library first (Edit > Preferences)";
    return false;
  }
  const BrushPreset *found = library_brush_preset_find(name);
  if (!found) {
    *r_error = "There's no library preset \"" + name + "\"";
    return false;
  }
  if (to.empty() || library_brush_preset_find(to)) {
    *r_error = to.empty() ? std::string("A brush needs a name") : "The library has a brush named " + to + " already";
    return false;
  }
  /* A copy: the reload moves what `found` points at. */
  const BrushPreset old = *found;
  int index = 0;
  for (const BrushPreset &p : library()) {
    if (p.name == name) {
      break;
    }
    index += p.group == old.group ? 1 : 0;
  }
  std::error_code ec;
  const fs::path was = old.builtin ? fs::path() : preset_file_find(old);
  const fs::path folder = was.empty() ? path_from_utf8(dir) / path_from_utf8(old.group) : was.parent_path();
  const fs::path file = folder / path_from_utf8(file_safe(to) + BRUSH_EXT);
  /* One file when only its case changes, on a disk that takes them for the same. */
  const bool same_file = !was.empty() && fs::exists(file, ec) && fs::equivalent(was, file, ec);
  if (!same_file && fs::exists(file, ec)) {
    *r_error = "The library has a file named " + path_to_utf8(file.filename()) + " already";
    return false;
  }
  fs::create_directories(folder, ec);
  BrushPreset saved = with;
  saved.name = to;
  saved.settings.preset.clear();
  if (!shape_into_library(with, saved.settings, r_shape_copied, r_error)) {
    return false;
  }
  if (!preset_file_write(same_file ? was : file, saved, r_error)) {
    return false;
  }
  if (same_file) {
    fs::rename(was, file, ec);
  }
  else if (!was.empty()) {
    fs::remove(was, ec);
  }
  brushes_reload();
  std::string unplaced;
  library_brush_preset_move(to, index + (old.builtin ? 1 : 0), &unplaced);
  return true;
}

bool library_brush_preset_remove(const std::string &name, std::string *r_error)
{
  const std::string dir = asset_library_presets_dir();
  if (dir.empty() || !library_brush_preset_find(name)) {
    *r_error = "There's no library preset \"" + name + "\"";
    return false;
  }
  if (library_brush_preset_find(name)->builtin) {
    *r_error = "\"" + name + "\" is built in";
    return false;
  }
  std::error_code ec;
  const fs::path file = preset_file_find(*library_brush_preset_find(name));
  if (file.empty() || !fs::remove(file, ec)) {
    *r_error = "Couldn't delete the preset's file";
    return false;
  }
  library_brush_presets_reload();
  /* Brushes are the Stroke Pen's pens. */
  draw_presets_reload();
  return true;
}

void brush_presets_register_shapes(const Document &doc)
{
  /* Called every frame: only redone when the presets' shapes change (names, image sizes and some of their bytes tell,
   * the last ones among them: a PNG's end holds a checksum of its picture). */
  static std::string last;
  std::string signature;
  for (const BrushPreset &p : doc.brush_presets) {
    signature += p.settings.name;
    signature += '';
    for (const std::string &d : p.shape_data) {
      signature += std::to_string(d.size()) + ",";
      for (size_t i = 0; i < d.size(); i += std::max<size_t>(d.size() / 32, 1)) {
        signature += d[i];
      }
      signature.append(d, d.size() - std::min<size_t>(d.size(), 32), std::string::npos);
    }
    signature += '';
  }
  if (signature == last) {
    return;
  }
  last = signature;
  std::vector<Brush> shapes;
  for (const BrushPreset &p : doc.brush_presets) {
    if (p.settings.name.empty() || p.shape_data.empty()) {
      continue;
    }
    const bool listed = std::any_of(shapes.begin(), shapes.end(), [&](const Brush &b) { return b.name == p.settings.name; });
    if (listed) {
      continue;
    }
    Brush b;
    b.name = p.settings.name;
    b.defaults = p.settings;
    b.data = p.shape_data;
    shapes.push_back(std::move(b));
  }
  brushes_set_packed(std::move(shapes));
}

}  // namespace oanim
