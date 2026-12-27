#pragma once

/* brush.export, brush.import_open and brush.import_undo, and what the import window runs (assets/brush_pack.hh). */

#include <string>
#include <vector>

#include "assets/brush_pack.hh"

namespace oanim {

struct Context;

void brush_pack_operators_register();

/* Copies a pack's brushes into the library and says so, with an Undo at the report's end. False (reported) when it
 * can't. */
bool brushes_import(Context &C, const BrushPack &pack, const std::vector<BrushImportItem> &items,
                    const std::string &group);
/* Reads a file and imports the brushes the library hasn't got, without asking: a name in use numbered, or written over
 * with `replace`. */
bool brushes_import_all(Context &C, const std::string &path, const std::string &group, bool replace);
/* Preferences' pen pressure curve from the one that came with another program's brushes ({x, y, in x, in y, out x,
 * out y, aligned} each point); nothing when there's none. */
void brush_pressure_curve_take(const std::vector<std::vector<double>> &points);

}  // namespace oanim
