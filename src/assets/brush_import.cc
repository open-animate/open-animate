#include "assets/brush_import.hh"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "assets/asset_library.hh"
#include "assets/brush_presets.hh"
#include "assets/brushes.hh"
#include "data/vector.hh"
#include "io/oanim_file.hh"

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

/* Characters Windows refuses in a file name become "_". */
static std::string file_safe(std::string name)
{
  for (char &c : name) {
    if (std::string("\\/:*?\"<>|").find(c) != std::string::npos) {
      c = '_';
    }
  }
  return name.empty() ? std::string("Grain") : name;
}

static std::vector<BrushImporter> &importers()
{
  static std::vector<BrushImporter> list;
  return list;
}

void brush_importer_add(BrushImporter importer)
{
  std::vector<BrushImporter> &list = importers();
  std::erase_if(list, [&](const BrushImporter &i) { return i.label == importer.label; });
  list.push_back(std::move(importer));
}

void brush_importers_clear()
{
  importers().clear();
}

const std::vector<BrushImporter> &brush_importers()
{
  return importers();
}

const BrushImporter *brush_importer_for(const std::string &path)
{
  std::string ext = path_to_utf8(path_from_utf8(path).extension());
  if (!ext.empty() && ext[0] == '.') {
    ext.erase(0, 1);
  }
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  for (const BrushImporter &i : importers()) {
    if (std::find(i.extensions.begin(), i.extensions.end(), ext) != i.extensions.end()) {
      return &i;
    }
  }
  return nullptr;
}

static std::string file_bytes(const fs::path &file)
{
  std::ifstream in(file, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

/* Saves a grain into the library's Grains under its name, or the same picture's name already there; a taken name
 * with other pixels gets a number. Returns the name it is under, or "" when it can't be written. */
static std::string grain_save(const ImportedGrain &grain, const fs::path &dir)
{
  std::error_code ec;
  fs::create_directories(dir, ec);
  const std::string base = file_safe(grain.name);
  for (int n = 0; n < 100000; n++) {
    char suffix[16] = "";
    if (n > 0) {
      std::snprintf(suffix, sizeof(suffix), ".%03d", n);
    }
    const std::string name = base + suffix;
    const fs::path file = dir / path_from_utf8(name + ".png");
    if (fs::exists(file, ec)) {
      if (file_bytes(file) == grain.png) {
        return name;
      }
      continue;
    }
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(grain.png.data(), std::streamsize(grain.png.size()));
    return out ? name : std::string();
  }
  return {};
}

std::vector<std::string> brush_import_save(const BrushImportResult &result, const std::string &category,
                                           std::string *r_error)
{
  std::vector<std::string> saved;
  const std::string grains_dir = asset_library_grains_dir();
  if (grains_dir.empty() || asset_library_presets_dir().empty()) {
    *r_error = "Set up an asset library first (Edit > Preferences)";
    return saved;
  }
  bool grains_added = false;
  for (const ImportedBrush &brush : result.brushes) {
    BrushPreset preset;
    preset.name = brush.name;
    brush_settings_from_json(brush.settings_json, &preset.settings);
    preset.shape_files = brush.shape_files;
    preset.shape_data = brush.shape_data;
    preset.imported = brush.imported_json;
    if (!brush.dual_shape_data.empty() && !preset.settings.dual.tip.empty()) {
      BrushSettings &tip = preset.settings.dual.tip[0];
      tip.name = library_brush_shape_add(tip.name, brush.dual_shape_files, brush.dual_shape_data);
      if (tip.name.empty()) {
        *r_error = "Couldn't write the second tip of " + brush.name + " into " + asset_library_shapes_dir();
        return saved;
      }
    }
    for (const ImportedGrain &grain : brush.grains) {
      const std::string name = grain_save(grain, path_from_utf8(grains_dir));
      if (name.empty()) {
        *r_error = "Couldn't write the grain " + grain.name + " into " + grains_dir;
        return saved;
      }
      grains_added = true;
      if (preset.settings.grain_name == grain.name) {
        preset.settings.grain_name = name;
      }
    }
    if (grains_added) {
      grains_reload();
    }
    std::string error;
    const std::string name = library_brush_preset_save(preset, category.empty() ? brush.category : category, &error);
    if (name.empty()) {
      *r_error = error;
      return saved;
    }
    saved.push_back(name);
  }
  return saved;
}

}  // namespace oanim
