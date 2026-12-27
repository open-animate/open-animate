#include "assets/brush_carry.hh"

#include <algorithm>
#include <map>
#include <set>

#include "assets/asset_library.hh"
#include "assets/brush_pack.hh"
#include "assets/brush_presets.hh"
#include "assets/brushes.hh"
#include "data/document.hh"
#include "data/material.hh"

namespace oanim {

namespace {

struct Credit {
  std::string author, licence;
};

/* Whose the carried ones are, by kind and name. */
std::map<std::pair<bool, std::string>, Credit> &credits()
{
  static std::map<std::pair<bool, std::string>, Credit> map;
  return map;
}

bool picture_named(const std::string &name)
{
  return !name.empty() && name != BRUSH_ROUND_TIP && name[0] != BRUSH_GUEST;
}

/* A brush and each of its brush layers: everything with a tip and a paper. */
template<typename Settings, typename Fn> void settings_each(Settings &b, const Fn &fn)
{
  fn(b);
  for (auto &layer : b.dual.tip) {
    fn(layer);
  }
}

template<typename Fn> void document_brushes_each(Document &doc, const Fn &fn)
{
  document_for_each_shape(doc, [&](Layer &, Shape &shape) { settings_each(shape.style.brush, fn); });
  for (Material &m : doc.materials) {
    settings_each(m.style.brush, fn);
  }
  for (BrushPreset &p : doc.brush_presets) {
    settings_each(p.settings, fn);
  }
}

/* A picture's bytes as they are now ({}: there's none by that name, or it can't be read). */
std::vector<std::string> bytes_of(bool paper, const std::string &name)
{
  std::vector<std::string> files, data;
  if (paper) {
    std::string bytes;
    if (grain_bytes(name, bytes)) {
      data.push_back(std::move(bytes));
    }
  }
  else if (!brush_shape_bytes(name, files, data)) {
    data.clear();
  }
  return data;
}

/* The same, read once until the library is read again: autosaves ask for them every few minutes. */
const std::vector<std::shared_ptr<const std::string>> &bytes_kept(bool paper, const std::string &name)
{
  static std::map<std::pair<bool, std::string>, std::vector<std::shared_ptr<const std::string>>> kept;
  static uint64_t generation = 0;
  if (generation != brushes_generation()) {
    kept.clear();
    generation = brushes_generation();
  }
  const auto [it, fresh] = kept.try_emplace({paper, name});
  if (fresh) {
    for (std::string &bytes : bytes_of(paper, name)) {
      it->second.push_back(std::make_shared<const std::string>(std::move(bytes)));
    }
  }
  return it->second;
}

/* Whether it is one that comes with the app: free for everybody, whichever brush draws with it. */
bool of_the_app(bool paper, const std::string &name)
{
  std::string file;
  if (paper) {
    for (const Grain &g : grains()) {
      file = g.name == name ? g.file : file;
    }
  }
  else if (const Brush *b = brush_find_in_library(name); b && !b->files.empty()) {
    file = b->files.front();
  }
  const std::string dir = paper ? builtin_grains_dir() : builtin_shapes_dir();
  return !dir.empty() && file.compare(0, dir.size(), dir) == 0;
}

bool same_bytes(const std::vector<std::string> &a, const std::vector<std::shared_ptr<const std::string>> &b)
{
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const std::string &x, const auto &y) { return x == *y; });
}

}  // namespace

std::vector<CarriedPictures> brush_pictures_used(Document &doc)
{
  std::set<std::pair<bool, std::string>> used;
  document_brushes_each(doc, [&](const BrushSettings &s) {
    if (picture_named(s.name)) {
      used.insert({false, s.name});
    }
    if (picture_named(s.grain_name)) {
      used.insert({true, s.grain_name});
    }
  });
  if (used.empty()) {
    return {};
  }
  /* Whose they are: the brushes' they came with, a personal one's first. */
  std::map<std::pair<bool, std::string>, Credit> whose = credits();
  const auto credit = [&](const BrushPreset &p) {
    const std::string licence = brush_licence_of(p);
    if (p.builtin || !brush_is_theirs(p.author, licence)) {
      return;
    }
    settings_each(p.settings, [&](const BrushSettings &s) {
      for (const auto &key : {std::pair(false, s.name), std::pair(true, s.grain_name)}) {
        if (used.contains(key) && whose[key].licence != BRUSH_LICENCE_OWN) {
          whose[key] = {p.author, licence};
        }
      }
    });
  };
  for (const BrushPreset &p : library_brush_presets()) {
    credit(p);
  }
  for (const BrushPreset &p : doc.brush_presets) {
    credit(p);
  }
  std::vector<CarriedPictures> list;
  for (const auto &key : used) {
    CarriedPictures c;
    c.paper = key.first;
    c.name = key.second;
    c.pictures = bytes_kept(c.paper, c.name);
    if (c.pictures.empty()) {
      continue;
    }
    if (const auto it = whose.find(key); it != whose.end() && !of_the_app(c.paper, c.name)) {
      c.author = it->second.author;
      c.licence = it->second.licence;
    }
    list.push_back(std::move(c));
  }
  return list;
}

bool brush_pictures_personal(const CarriedPictures &c)
{
  return c.licence == BRUSH_LICENCE_OWN;
}

void brush_pictures_take(Document &doc, const std::vector<CarriedPictures> &carried)
{
  if (carried.empty()) {
    return;
  }
  /* The presets' own copies are the same pictures: found first, a copy that had fallen behind would win. */
  for (BrushPreset &p : doc.brush_presets) {
    for (const CarriedPictures &c : carried) {
      if (!c.paper && c.name == p.settings.name && picture_named(c.name)) {
        p.shape_files.clear();
        p.shape_data.clear();
        for (const auto &picture : c.pictures) {
          p.shape_files.push_back(std::to_string(p.shape_files.size() + 1) + ".png");
          p.shape_data.push_back(*picture);
        }
      }
    }
  }
  brush_presets_register_shapes(doc);
  std::map<std::pair<bool, std::string>, std::string> renamed;
  for (const CarriedPictures &c : carried) {
    if (!picture_named(c.name) || c.pictures.empty() || renamed.contains({c.paper, c.name})) {
      continue;
    }
    const std::string name = brush_preset_unique_name(c.name, [&](const std::string &n) {
      const std::vector<std::string> there = bytes_of(c.paper, n);
      return !there.empty() && !same_bytes(there, c.pictures);
    });
    renamed[{c.paper, c.name}] = name;
    if (!c.author.empty() || !c.licence.empty()) {
      credits()[{c.paper, name}] = {c.author, c.licence};
    }
    if (c.paper) {
      Grain g;
      g.name = name;
      g.data = *c.pictures.front();
      grain_carry(std::move(g));
    }
    else {
      Brush b;
      b.name = name;
      b.defaults.name = name;
      for (const auto &picture : c.pictures) {
        b.data.push_back(*picture);
      }
      brush_carry(std::move(b));
    }
  }
  if (std::all_of(renamed.begin(), renamed.end(), [](const auto &r) { return r.first.second == r.second; })) {
    return;
  }
  document_brushes_each(doc, [&](BrushSettings &s) {
    if (const auto it = renamed.find({false, s.name}); it != renamed.end()) {
      s.name = it->second;
    }
    if (const auto it = renamed.find({true, s.grain_name}); it != renamed.end()) {
      s.grain_name = it->second;
    }
  });
  brush_presets_register_shapes(doc);
}

bool brush_carried_credit(const std::string &tip, std::string *r_author, std::string *r_licence)
{
  const auto it = credits().find({false, tip});
  if (it == credits().end()) {
    return false;
  }
  *r_author = it->second.author;
  *r_licence = it->second.licence;
  return true;
}

}  // namespace oanim
