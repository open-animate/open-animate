#pragma once

/* Brush packs: brushes as files people share, read and written here, and taken into the asset library.
 *
 * A pack (.oabrushes) is a zip holding pack.json (its name, who made it, the licence, each brush's settings, and which
 * picture files each tip and paper is) and those pictures as they were, pictures/<n>.png, the same one once. Everything
 * its brushes draw with is in it.
 *
 * A pack comes from somebody else, so nothing in it is trusted: only pack.json and the PNGs it names are read, into
 * memory, with limits on how many and how big (counted as they unpack, not as the zip says), and no name in it ever
 * becomes a file's without brush_name_for_file.
 *
 * The same BrushPack stands for a single .oabrush, the brushes a project carries and another program's file read by an
 * importer (assets/brush_import.hh), so one window takes them all in. */

#include <memory>
#include <string>
#include <vector>

#include "data/vector.hh"

namespace oanim {

struct Document;

inline constexpr const char *BRUSH_PACK_EXT = "oabrushes";
inline constexpr const char *BRUSH_FILE_EXT = "oabrush";
/* Newer packs are refused: what they hold can't be known. */
inline constexpr int BRUSH_PACK_VERSION = 1;

/* What others may do with a brush. Kept by name; one this version doesn't know is shown as it is. */
inline constexpr const char *BRUSH_LICENCE_FREE = "free"; /* Anyone can use and share it. */
inline constexpr const char *BRUSH_LICENCE_BY = "by";     /* The same, naming who made it (CC BY). */
inline constexpr const char *BRUSH_LICENCE_OWN = "own";   /* To draw with, not to pass on. */
/* "Free to use", and what it means ("" for one this version doesn't know). */
std::string brush_licence_name(const std::string &licence);
std::string brush_licence_meaning(const std::string &licence);
/* A brush's licence: its own, or Personal use only for one read from another program's file (what that program's
 * brushes may be used for isn't known). "" for the person's own. */
std::string brush_licence_of(const BrushPreset &preset);
/* Whether somebody else made it: it has a name or licence, and not the name this person signs with. */
bool brush_is_theirs(const std::string &author, const std::string &licence);

/* A PNG, and not one that would unpack to more than a tip or paper could ever be. */
bool brush_picture_ok(const std::string &bytes);
/* A picture's PNG bytes, shared by every brush that uses it. */
using BrushPicture = std::shared_ptr<const std::string>;

struct PackTip {
  std::string name;
  std::vector<BrushPicture> pictures;
};

struct PackPaper {
  std::string name;
  BrushPicture picture;
};

struct PackBrush {
  std::string name;
  std::string author;
  std::string licence;
  /* The group it was in, for a file that says (another program's). */
  std::string group;
  /* Its tips and papers named as in the pack's lists. */
  BrushSettings settings;
  /* Another program's settings (BrushPreset::imported). Not in a pack. */
  std::string imported;
};

enum class BrushPackKind { Pack, Brush, Project, Other };

struct BrushPack {
  BrushPackKind kind = BrushPackKind::Pack;
  std::string name;
  std::string author;
  std::string licence;
  std::vector<PackBrush> brushes;
  std::vector<PackTip> tips;
  std::vector<PackPaper> papers;
  /* What to tell about it (a tip it lacks, a newer brush). */
  std::vector<std::string> notes;
  /* BrushImportResult::pressure_curve. */
  std::vector<std::vector<double>> pressure_curve;
};

/* A name as shown: no control characters, trimmed, at most 80 bytes; `fallback` when nothing is left. */
std::string brush_name_clean(const std::string &name, const char *fallback);
/* A name safe as a file's or folder's on Windows. */
std::string brush_name_for_file(const std::string &name, const char *fallback);

/* Whether `path` is a file brushes can come from (by its extension; a project too). */
bool brush_file_is(const std::string &path);
/* Every extension it takes, "a;b;c". */
std::string brush_file_pattern();
/* Reads any of them. False with `r_error`, in words for the person. A project without brushes gives none. */
bool brush_pack_read(const std::string &path, BrushPack &r_pack, std::string *r_error);
/* The group a brush goes into when none is picked: the one it says, else one named after a pack of several, else My
 * Brushes. */
std::string brush_pack_group(const BrushPack &pack, const PackBrush &brush);
/* Puts `from`'s brushes after `into`'s, each with the group it would go into, for several files dropped together. */
void brush_pack_merge(BrushPack &into, BrushPack from);

/* A pack of `presets` (with their pictures from the library or the project), made by `author` under `licence` where a
 * brush has no maker of its own; a brush keeps its own maker's. */
BrushPack brush_pack_make(const std::vector<BrushPreset> &presets, const std::string &name, const std::string &author,
                          const std::string &licence);
bool brush_pack_write(const BrushPack &pack, const std::string &path, std::string *r_error);

/* Registers a pack's pictures as guests (brushes_set_guests), and a brush's settings to draw a preview from them. */
void brush_pack_guests_set(const BrushPack &pack);
BrushSettings brush_pack_guest_settings(const BrushPack &pack, const BrushSettings &settings);

/* How a pack's brush stands to the library's. */
enum class PackMatch {
  New,
  /* The library has a brush that draws the same. */
  Same,
  /* Another brush of the library has its name. */
  NameUsed
};
/* `r_where`: the library brush's name when it's the same (one called the same before any other), its group when only the
 * name is used. */
PackMatch brush_pack_match(const BrushPack &pack, const PackBrush &brush, std::string *r_where);

/* What an import did, so it can be taken back. */
struct BrushImportDone {
  struct File {
    std::string path;
    /* As written, and as it was (when it was there before). */
    std::string written;
    bool was_there = false;
    std::string before;
    /* A tip's or a paper's picture: kept while something still draws with it. */
    std::string picture_of;
    bool paper = false;
  };
  std::vector<File> files;
  std::vector<std::string> folders;
  /* The library's Brushes folder they went into. */
  std::string library;
  /* The brushes' names in the library, and the groups they went into. */
  std::vector<std::string> names;
  std::vector<std::string> groups;
};

struct BrushImportItem {
  size_t brush = 0;
  /* Written over the library's brush of its name (which keeps its group); else under a name of its own. */
  bool replace = false;
};

/* Copies brushes into the library: ordinary .oabrush files in `group` ("": the group each says, else one named after
 * the pack, My Brushes for a lone brush), with their tips and papers where the library hasn't the same pictures under any
 * name. Nothing it has is changed but the brushes replaced. False with `r_error`, what was written taken back. */
bool brush_pack_import(const BrushPack &pack, const std::vector<BrushImportItem> &items, const std::string &group,
                       BrushImportDone &r_done, std::string *r_error);
/* Takes it back: the files still as it wrote them, but for pictures the library, `doc` or a brush of `also` draws with. */
void brush_pack_import_undo(const BrushImportDone &done, Document &doc, const std::vector<BrushSettings> &also);

}  // namespace oanim
