#pragma once

/* Brush presets: a brush shape (the stamp images, assets/brushes.hh) with every brush setting,
 * saved by name, kept apart from the brush tips themselves.
 *
 * - Library presets live in the asset library, <library>/Brushes/<Category>/<Name>.oabrush (JSON), for every
 *   project.
 * - File presets (Document::brush_presets) live in the project and are saved with it, each with a
 *   copy of its shape's images, so a file always carries what its presets need (the copies stand in
 *   for a shape the library doesn't have).
 *
 * Loading a preset copies its settings in: nothing stays linked, so
 * deleting a preset never changes what used it. Names never clash: a taken name gets a number
 * ("Ink.001"), and a shape copied into the library under a taken name with other images too. */

#include <functional>
#include <string>
#include <vector>

#include "data/vector.hh"

namespace oanim {

struct Document;

/* The library's presets, sorted by name (read with brushes_reload). */
const std::vector<BrushPreset> &library_brush_presets();
const BrushPreset *library_brush_preset_find(const std::string &name);
/* Rereads <library>/Brushes. */
void library_brush_presets_reload();
/* The brushes in `dir`, a library's Brushes folder, whether or not it is the library in use. */
std::vector<BrushPreset> brush_presets_in(const std::string &dir);
/* <library>/Brushes, or "" without a library. */
std::string asset_library_presets_dir();

/* A new file preset from `settings`, named `name` (made unique in the file), with a copy of its
 * shape's images, in project group `group` (made when new; "" the default). Returns it. */
BrushPreset &document_brush_preset_add(Document &doc, const std::string &name, const BrushSettings &settings,
                                       const std::string &group = "");
/* The project group a preset goes in when none is named. */
inline constexpr const char *BRUSH_PROJECT_GROUP_DEFAULT = "Brushes";
/* Every file preset in a group (one without, the default) and every group listed (Document::brush_groups). */
void document_brush_groups_mend(Document &doc);
/* Makes an empty project group named `name` (trimmed). Returns the name, or "" with `r_error` (no name, or taken). */
std::string document_brush_group_add(Document &doc, const std::string &name, std::string *r_error);
/* Moves the project's group `name` to `index` among its groups. False when it has none of that name. */
bool document_brush_group_move(Document &doc, const std::string &name, int index);
/* Moves the project's brush `name` to `index` among its group's brushes. False when it has none of that name. */
bool document_brush_preset_move(Document &doc, const std::string &name, int index);
BrushPreset *document_brush_preset_find(Document &doc, const std::string &name);
/* A brush's saved settings by preset name: the project's, else the library's (the app's own included); null for
 * none. What Layer Color's Reset goes back to. */
const BrushSettings *brush_preset_settings_find(Document &doc, const std::string &name);
/* "Ink", or "Ink.001"... when `taken` says the name is used. */
std::string brush_preset_unique_name(const std::string &wanted, const std::function<bool(const std::string &)> &taken);

/* A file for a new preset named `name` in `folder`: no other's, though two names can come to one file ("A/B" and "A_B"). */
std::string preset_file_new(const std::string &folder, const std::string &name, const std::string &ext);
/* The preset file in `folder` whose preset is named `name` (by what is in it, else by its own name); `deep`, or in a folder of
 * it, when none there is. "" for none. */
std::string preset_file_named(const std::string &folder, const std::string &name, const std::string &ext, bool deep = false);

/* Copies a tip's pictures (file names and PNG bytes) into the library's Brush Shapes as `name`, under a new name when
 * other pictures have it, unless these are there already; the name they have there, "" when they can't be written. */
std::string library_brush_shape_add(const std::string &name, const std::vector<std::string> &files,
                                    const std::vector<std::string> &data);

/* Where a brush saved to the library goes when no category is named. */
inline constexpr const char *BRUSH_CATEGORY_DEFAULT = "My Brushes";
/* The library's categories (its folders of brushes, the app's groups included): in the order the brush panel's groups
 * were dragged into (the library's Brushes/groups.json), then any others by name. */
std::vector<std::string> library_brush_categories();
/* groups.json's order of the groups as saved (names that may have gone since). */
std::vector<std::string> library_brush_category_order();
/* Moves category `name` to `index` in the order (writing groups.json). False with `r_error` without a library or such a
 * group. */
bool library_brush_category_move(const std::string &name, int index, std::string *r_error);
/* Moves library brush `name` to `index` among its group's brushes (kept in groups.json, as the groups' order). False
 * with `r_error` without a library or such a brush. */
bool library_brush_preset_move(const std::string &name, int index, std::string *r_error);
/* Puts group `group`'s brushes in the order of `names` from the next reload on. */
bool library_brush_order_set(const std::string &group, const std::vector<std::string> &names, std::string *r_error);
/* Makes an empty category (a folder of Brushes) named `name`. Returns the name it got (made safe for a folder), or ""
 * with `r_error` (no library, no name, or one taken). */
std::string library_brush_category_add(const std::string &name, std::string *r_error);
/* Saves a preset into the library, in `category` (a folder of Brushes, made when new): its shape too
 * when the library lacks it (or has another image under its name: then the copy gets a number and the
 * saved preset points to it; `r_shape_copied` says whether it was copied). Returns the name it was
 * saved under, or "" with `r_error`. */
std::string library_brush_preset_save(const BrushPreset &preset, const std::string &category, std::string *r_error,
                                      bool *r_shape_copied = nullptr);
/* Writes `with` over the library preset `name`, which keeps its name and group: a library preset's own file, or
 * for an app brush a library one of its name, which wins over it. Its shape goes in as Save's does. */
bool library_brush_preset_replace(const std::string &name, const BrushPreset &with, std::string *r_error,
                                  bool *r_shape_copied = nullptr);
/* Writes `with` over the library preset `name` as `to`, in its group and its place there: its file goes, an app brush's
 * stays as it came and shows beside it. False with `r_error` when the library has a brush named `to`. */
bool library_brush_preset_rename(const std::string &name, const std::string &to, const BrushPreset &with,
                                 std::string *r_error, bool *r_shape_copied = nullptr);
/* Deletes a library preset's file (a library brush with an app brush's name: the app's shows again). */
bool library_brush_preset_remove(const std::string &name, std::string *r_error);

/* The text of a preset's .oabrush file. */
std::string brush_preset_file_text(const BrushPreset &preset);
/* The file a library preset was read from ("" for an app brush, or when it's gone). */
std::string library_brush_preset_file(const BrushPreset &preset);

/* The file presets' shape copies, registered so brush_find finds them when the library doesn't have
 * a shape by that name. Call after the document's presets change (opening, adding, removing). */
void brush_presets_register_shapes(const Document &doc);

}  // namespace oanim
