#pragma once

/* Brush importers: readers of other programs' brush files, written in Python (each registers itself at startup with
 * the file kinds it reads, `_oanim.brush_importer_register`), and saving what they read into the asset library.
 *
 * An importer turns a file into brushes: each one's settings, its tip images and the grains it prints through, and
 * the source file's own settings as it read them (kept with the preset, BrushPreset::imported). The app knows
 * nothing of the file kinds: File > Import > Brushes... offers whatever importers there are. */

#include <functional>
#include <string>
#include <vector>

namespace oanim {

struct ImportedGrain {
  std::string name;
  /* The picture as PNG bytes, read as grains are (dark is where paint doesn't take). */
  std::string png;
};

struct ImportedBrush {
  std::string name;
  /* The category it goes into when the import names none (the group it had in the file). */
  std::string category;
  /* Its settings as a preset's "brush" object (JSON), its shape named by "name". */
  std::string settings_json;
  /* Its tip images (file names and PNG bytes), in order; none: the Round tip. */
  std::vector<std::string> shape_files;
  std::vector<std::string> shape_data;
  /* The dual tip's pictures, when it has its own (saved as a Brush Shape of their own, its name the dual tip's). */
  std::vector<std::string> dual_shape_files;
  std::vector<std::string> dual_shape_data;
  /* Grains it uses: saved into the library's Grains first (a taken name with other pixels gets a number, and the
   * brush follows it). */
  std::vector<ImportedGrain> grains;
  /* The source file's settings (JSON), kept with the preset. */
  std::string imported_json;
};

struct BrushImportResult {
  std::vector<ImportedBrush> brushes;
  /* What didn't come across, for the Info editor. */
  std::vector<std::string> notes;
  /* Empty when the file was read. */
  std::string error;
  /* A pen pressure curve the file brings ([x, y, in x, in y, out x, out y, aligned] points; none: empty): it goes
   * into Preferences for Traced brushes. */
  std::vector<std::vector<double>> pressure_curve;
};

struct BrushImporter {
  /* What the file dialog calls these files. */
  std::string label;
  /* Lower case, without the dot ("abc"). */
  std::vector<std::string> extensions;
  std::function<BrushImportResult(const std::string &path)> read;
};

/* Adds an importer (one already registered for a label is replaced). */
void brush_importer_add(BrushImporter importer);
const std::vector<BrushImporter> &brush_importers();
/* Forgets every importer: Python's are released before its interpreter shuts down. */
void brush_importers_clear();
/* The importer that reads `path` (by its extension), or null. */
const BrushImporter *brush_importer_for(const std::string &path);

/* Saves what an importer read into the asset library: grains, then each brush as a preset in `category` (empty:
 * each brush's own, else the default one), its shape copied into Brush Shapes. Returns the names the presets were
 * saved under; `r_error` set when the library can't take them (none set up). */
std::vector<std::string> brush_import_save(const BrushImportResult &result, const std::string &category,
                                           std::string *r_error);

}  // namespace oanim
