#include "ops/file_ops.hh"

#include "anim/animation.hh"
#include "assets/asset_library.hh"
#include "assets/brush_carry.hh"
#include "core/app_files.hh"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <utility>

#include <SDL3/SDL.h>

#include "core/log.hh"
#include "core/system.hh"
#include "data/document.hh"
#include "data/media_layer.hh"
#include "io/oanim_file.hh"
#include "ops/builtin_ops.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "ops/user_settings.hh"
#include "python/py_runtime.hh"
#include "editors/brush_editor.hh"
#include "editors/operator_search.hh"
#include "editors/ui.hh"
#include "wm/bug_report.hh"
#include "wm/context.hh"
#include "wm/file_dialog.hh"
#include "wm/render_animation.hh"
#include "wm/splash.hh"

namespace oanim {

namespace fs = std::filesystem;

static constexpr const char *FILTER_NAME = "Open Animate files";
static constexpr const char *FILTER_PATTERN = "oanim";
/* Opening also takes files saved before Open Animate was renamed from SkyAnimate (.sky). */
/* A name typed ending in .sky keeps it (path_with_extension); the dialog's answer is checked with it too. */
static constexpr const char *SAVE_KEEP = "sky";
static constexpr const char *OPEN_PATTERN = "oanim;sky;fla;xfl";
/* Autosave every 2 minutes. */
/* The recent files kept (Preferences' Recent Files lists up to that many of them). */
static constexpr size_t RECENT_FILES_MAX = 30;

/* ---------------------------------------------------------------------------------
 * Paths
 */

static fs::path path_from_utf8(const std::string &path)
{
  return fs::path(std::u8string(path.begin(), path.end()));
}

static std::string path_to_utf8(const fs::path &path)
{
  const std::u8string s = path.u8string();
  return std::string(s.begin(), s.end());
}

static std::string file_name(const std::string &path)
{
  return path_to_utf8(path_from_utf8(path).filename());
}

/* An absolute path with backslashes, so one file is always named the same way (recent files,
 * the window title) however it was given. */
static std::string path_normalize(const std::string &path)
{
  std::error_code ec;
  fs::path p = fs::absolute(path_from_utf8(path), ec);
  if (ec) {
    p = path_from_utf8(path);
  }
  return path_to_utf8(p.lexically_normal().make_preferred());
}

/* Adds .oanim unless the name already ends in it (or in .sky, the extension from before Open Animate
 * was renamed). */
static std::string path_with_extension(const std::string &path)
{
  fs::path p = path_from_utf8(path);
  std::string ext = path_to_utf8(p.extension());
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return ext == ".oanim" || ext == ".sky" ? path : path + ".oanim";
}

std::string user_data_dir()
{
  std::error_code temp_ec;
  fs::path base = fs::temp_directory_path(temp_ec);
#ifdef _WIN32
  wchar_t *local = nullptr;
  size_t length = 0;
  if (_wdupenv_s(&local, &length, L"LOCALAPPDATA") == 0 && local) {
    base = fs::path(local);
    if (const std::string &package = app_store_package(); !package.empty()) {
      /* The package's own folder by its real name: what it writes to %LOCALAPPDATA% itself, Windows puts where no
       * other program sees it (Explorer, asked to show a crash report). */
      base = base / "Packages" / package / "LocalState";
    }
  }
  std::free(local);
#else
  /* Where the desktop keeps apps' data: $XDG_DATA_HOME (an absolute folder, or it doesn't count), else
   * ~/.local/share, or on a Mac ~/Library/Application Support. */
  const char *data = std::getenv("XDG_DATA_HOME"), *home = std::getenv("HOME");
  if (data && data[0] == '/') {
    base = fs::path(data);
  }
  else if (home && home[0] == '/') {
#  ifdef __APPLE__
    base = fs::path(home) / "Library" / "Application Support";
#  else
    base = fs::path(home) / ".local" / "share";
#  endif
  }
#endif
  const fs::path dir = base / "OpenAnimate";
  std::error_code ec;
  /* The first run after the rename from SkyAnimate brings its preferences, autosaves and crash
   * reports along (a copy: a SkyAnimate still open keeps its own). */
  if (const fs::path old = base / "SkyAnimate"; !fs::exists(dir, ec) && fs::is_directory(old, ec)) {
    fs::copy(old, dir, fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
    fs::remove(dir / "remote.json", ec);
  }
  fs::create_directories(dir, ec);
  return path_to_utf8(dir);
}

std::string user_data_dir_outside_store()
{
#ifdef _WIN32
  wchar_t *local = nullptr;
  size_t length = 0;
  if (!app_store_package().empty() && _wdupenv_s(&local, &length, L"LOCALAPPDATA") == 0 && local) {
    const fs::path dir = fs::path(local) / "OpenAnimate";
    std::free(local);
    return path_to_utf8(dir);
  }
#endif
  return "";
}

std::string crash_dir()
{
  return path_to_utf8(path_from_utf8(user_data_dir()) / "crashes");
}

std::string autosave_dir()
{
  /* Preferences' Auto Save Folder, else the app's own. */
  const std::string &chosen = preferences().auto_save_dir;
  const fs::path dir = chosen.empty() ? path_from_utf8(user_data_dir()) / "autosave" : path_from_utf8(chosen);
  std::error_code ec;
  fs::create_directories(dir, ec);
  return path_to_utf8(dir);
}

std::string quit_file_path()
{
  return path_to_utf8(path_from_utf8(user_data_dir()) / "quit.oanim");
}

static std::string time_label(const fs::path &path)
{
  std::error_code ec;
  const fs::file_time_type written = fs::last_write_time(path, ec);
  if (ec) {
    return "";
  }
#ifdef __APPLE__  /* (its library has no clock_cast) */
  const std::time_t t = std::chrono::system_clock::to_time_t(
      std::chrono::time_point_cast<std::chrono::system_clock::duration>(std::chrono::file_clock::to_sys(written)));
#else
  const std::time_t t = std::chrono::system_clock::to_time_t(std::chrono::clock_cast<std::chrono::system_clock>(written));
#endif
  const std::tm local = local_time(t);
  char text[32];
  std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local);
  return text;
}

/* ---------------------------------------------------------------------------------
 * Recent files
 */

static fs::path recent_files_path()
{
  return path_from_utf8(settings_dir()) / "recent-files.txt";
}

std::vector<std::string> recent_files()
{
  std::vector<std::string> files;
  std::ifstream in(recent_files_path());
  std::string line;
  const size_t shown = size_t(std::clamp(preferences().recent_files, 0, int(RECENT_FILES_MAX)));
  while (std::getline(in, line) && files.size() < shown) {
    if (!line.empty()) {
      files.push_back(line);
    }
  }
  return files;
}

static void recent_files_add(const Context &C, const std::string &path)
{
  if (C.wm->background) {
    return;
  }
  /* Every file kept, not only those listed, so raising Recent Files brings them back. */
  std::vector<std::string> files;
  {
    std::ifstream in(recent_files_path());
    std::string line;
    while (std::getline(in, line) && files.size() < RECENT_FILES_MAX) {
      if (!line.empty()) {
        files.push_back(line);
      }
    }
  }
  std::erase(files, path);
  files.insert(files.begin(), path);
  files.resize(std::min(files.size(), RECENT_FILES_MAX));
  std::string text;
  for (const std::string &file : files) {
    text += file + '\n';
  }
  file_replace(recent_files_path(), text);
}

/* ---------------------------------------------------------------------------------
 * Loading and saving
 */

bool document_is_dirty(const Context &C)
{
  return C.undo->change_count() != C.wm->saved_change;
}

/* When a file was last written and how big it is, to tell whether another window has saved over it since (0 without one). */
static std::pair<int64_t, uint64_t> file_stamp(const std::string &path)
{
  std::error_code ec;
  if (path.empty()) {
    return {};
  }
  const fs::path file = path_from_utf8(path);
  const auto time = fs::last_write_time(file, ec);
  const uint64_t size = ec ? 0 : fs::file_size(file, ec);
  return ec ? std::pair<int64_t, uint64_t>() : std::pair<int64_t, uint64_t>(time.time_since_epoch().count(), size);
}

/* Replaces the document and starts a fresh undo history. */
/* What goes with the file but isn't the document's while it is worked on: Snap and the
 * workspaces, put into it while it is written. */
struct WithSettings {
  Document &doc;
  explicit WithSettings(Context &C) : doc(*C.document)
  {
    brush_hover_take_off(C);
    const ToolSettings &ts = C.wm->tool_settings;
    doc.snap = ts.snap;
    doc.snap_points = ts.snap_points;
    doc.screen = C.wm->screen;
    /* The viewport last used's Local View as it is now (its area takes it as it next draws). */
    for (ScreenWorkspace &ws : doc.screen.workspaces) {
      for (ScreenArea &a : ws.areas) {
        if (a.id == doc.screen.viewport && a.type == "VIEWPORT") {
          a.local_view = C.wm->local_view;
        }
      }
    }
  }
  ~WithSettings()
  {
    doc.screen = {};
  }
};

static void document_replace(Context &C, Document &&doc, const std::string &filepath, bool saved)
{
  *C.document = std::move(doc);
  document_opened_add();
  /* Local View names the last file's layers. */
  C.wm->local_view.clear();
  ToolSettings &ts = C.wm->tool_settings;
  ts.snap = C.document->snap;
  ts.snap_points = C.document->snap_points;
  /* Its workspaces, put back by the app; a file from before they were saved leaves those shown. */
  Screen screen = std::exchange(C.document->screen, {});
  if (!screen.workspaces.empty()) {
    /* The viewport last used's Local View, the others' put back with their areas. */
    for (const ScreenWorkspace &ws : screen.workspaces) {
      for (const ScreenArea &a : ws.areas) {
        if (a.id == screen.viewport && a.type == "VIEWPORT") {
          C.wm->local_view = a.local_view;
        }
      }
    }
    C.wm->screen = std::move(screen);
    C.wm->screen_load = WindowManager::ScreenLoad::File;
  }
  else if (C.wm->background) {
    C.wm->screen = {};
  }
  C.wm->filepath = filepath;
  C.wm->file_stamp = file_stamp(filepath);
  C.wm->playing = false;
  /* What was picked on the old document's paths goes with it: the new one's layers may have the same ids. */
  C.wm->path_dots.clear();
  C.wm->path_channels.clear();
  C.wm->path_handle_picks.clear();
  C.wm->path_timing_point = -1;
  C.wm->path_timing_picks.clear();
  /* The path chosen to show too (motion_path_active): the same ids may name other bones now. */
  C.wm->path_active_set = false;
  C.wm->path_snapshot.clear();
  /* What waits for a click on a layer (Inside..., Behind..., Pick Layer, an eyedropper), for the last file's; the masking
   * areas picked there; the drawings and groups last moved into. */
  C.wm->mask_pick = {};
  C.wm->draw_order_pick = {};
  C.wm->move_pick = {};
  ui_layer_eyedropper_cancel();
  C.wm->mask_area_pick = {};
  C.wm->mask_area_rows.clear();
  C.wm->move_to_layer_recent.clear();
  C.wm->move_to_group_recent.clear();
  /* Tab's way back from frame 0, and Play Path Range's frames. */
  C.wm->frame_before_setup = 0;
  C.wm->play_range_first = C.wm->play_range_last = 0;
  render_animation_question_drop();
  motion_path_tool_sync(C);
  C.undo->reset(*C.document);
  /* A recovered document isn't saved anywhere yet, so it starts out with unsaved changes. */
  C.wm->saved_change = saved ? C.undo->change_count() : std::numeric_limits<uint64_t>::max();
  C.wm->autosaved_change = C.undo->change_count();
}

Document document_new()
{
  Document doc;
  /* What Preferences' Animation section gives new documents. */
  const Preferences &prefs = preferences();
  doc.fps = prefs.new_fps;
  doc.frame_end = std::max(prefs.new_frame_end, doc.frame_start + 1);
  doc.auto_key = prefs.new_auto_key;
  /* A new document starts with one vector layer to draw on. */
  document_add_layer(doc, LayerType::Vector, "Layer 1");
  return doc;
}

/* Says when squares of painted pictures in the file just read couldn't be (one damaged). */
static void pictures_lost_report()
{
  if (const int lost = raster_tiles_lost_take(); lost > 0) {
    report_banner(ReportType::Warning,
                  "This file is damaged: " + std::to_string(lost) +
                      (lost == 1 ? " square of its painted pictures" : " squares of its painted pictures") +
                      " couldn't be read",
                  "Saving over it leaves them out for good: keep a copy of it, or look for an earlier version",
                  "Damaged file");
  }
}

static bool document_read(const std::string &path, Document &r_doc)
{
  std::string error;
  raster_tiles_lost_take();
  if (!oanim_file_read(path, r_doc, &error)) {
    report(ReportType::Error, error);
    return false;
  }
  return true;
}

/* An .fla (the older binary format, or XFL: a zip of XML, or an unzipped
 * .xfl project): converted by scripts/modules/oanim/io_fla.py (io_xfl.py for XFL) into an .oanim
 * in the temp folder and opened from there, untitled and unsaved (named after the .fla), so saving asks
 * where to keep it and the .fla is never written. What didn't come across is listed in the Info editor. */
static bool document_import_fla(Context &C, const std::string &path)
{
  std::error_code ec;
  const fs::path temp = fs::temp_directory_path(ec) / ("oanim_fla_" + std::to_string(process_id()) + ".oanim");
  fs::remove(temp, ec);
  /* Paths as Python string literals: forward slashes, quotes escaped. */
  const auto literal = [](std::string text) {
    std::replace(text.begin(), text.end(), '\\', '/');
    std::string out = "'";
    for (const char ch : text) {
      out += ch == '\'' ? std::string("\\'") : std::string(1, ch);
    }
    return out + "'";
  };
  const std::string code = "import oanim, oanim.io_fla\n"
                           "_r = oanim.io_fla.convert(" + literal(path) + ", " + literal(path_to_utf8(temp)) +
                           ", compress=False)\n"
                           "for _n in _r['notes']:\n"
                           "    oanim.wm.report('From the .fla: ' + _n, 'WARNING')\n";
  if (!python::run_string(code) || !fs::exists(temp, ec)) {
    report(ReportType::Error, "Could not open \"" + file_name(path) + "\" (see the Info editor)");
    return false;
  }
  Document doc;
  const bool read = document_read(path_to_utf8(temp), doc);
  fs::remove(temp, ec);
  if (!read) {
    return false;
  }
  doc.name = path_to_utf8(path_from_utf8(path).stem());
  document_replace(C, std::move(doc), "", false);
  report(ReportType::Info, "Opened \"" + file_name(path) + "\" from the .fla: save it as an .oanim to keep it");
  return true;
}

bool document_open(Context &C, const std::string &given_path)
{
  const std::string path = path_normalize(given_path);
  {
    std::string ext = path_to_utf8(path_from_utf8(path).extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    if (ext == ".fla" || ext == ".xfl") {
      return document_import_fla(C, path);
    }
  }
  Document doc;
  if (!document_read(path, doc)) {
    return false;
  }
  document_replace(C, std::move(doc), path, true);
  recent_files_add(C, path);
  report(ReportType::Info, "Opened \"" + file_name(path) + "\"");
  /* Missing media say so once, and where to fix it (no dialog in the way). */
  if (const int missing = media_missing_count(*C.document); missing > 0) {
    report_banner(ReportType::Warning,
                  std::to_string(missing) + (missing == 1 ? " media file is" : " media files are") +
                      " missing (moved or renamed)",
                  "Select its Media layer (marked red in the Layers editor) and click Locate in its Media tab",
                  "Missing media");
  }
  pictures_lost_report();
  return true;
}

/* Preferences' Save Versions: the file about to be written over kept as walk.oanim1, the one before as walk.oanim2,
 * and on, the oldest past `count` let go. The file is copied before the save (`save_version_copy`, to a name of its own),
 * and the older ones move up only once that has worked: a save that fails leaves them all as they were. */
static fs::path save_version_path(const std::string &path, const std::string &end)
{
  fs::path p = path_from_utf8(path);
  p += end;
  return p;
}

static bool save_version_copy(const std::string &path, int count)
{
  std::error_code ec;
  if (count <= 0 || !fs::is_regular_file(path_from_utf8(path), ec)) {
    return false;
  }
  const fs::path kept = save_version_path(path, "1@");
  if (!fs::copy_file(path_from_utf8(path), kept, fs::copy_options::overwrite_existing, ec)) {
    fs::remove(kept, ec);
    return false;
  }
  return true;
}

static void save_versions_shift(const std::string &path, int count, bool saved)
{
  std::error_code ec;
  if (!saved) {
    fs::remove(save_version_path(path, "1@"), ec);
    return;
  }
  const auto version = [&](int n) { return save_version_path(path, std::to_string(n)); };
  fs::remove(version(count), ec);
  for (int n = count - 1; n >= 1; n--) {
    if (fs::exists(version(n), ec)) {
      fs::rename(version(n), version(n + 1), ec);
    }
  }
  fs::rename(save_version_path(path, "1@"), version(1), ec);
}

bool document_write_quiet(Context &C, const std::string &path, std::string *r_error)
{
  animation_record(*C.document);
  const WithSettings with(C);
  return oanim_file_write(*C.document, path, r_error);
}

/* Writes the document. `remember` makes the path the document's file (Save, Save As);
 * Save Copy leaves it alone. */
static bool document_write(Context &C, const std::string &given_path, bool remember, bool personal_brushes = true)
{
  const std::string path = path_normalize(given_path);
  std::string error;
  brush_hover_take_off(C);
  if (remember) {
    waiting_edits_push(C);
  }
  animation_record(*C.document);
  const WithSettings with(C);
  const int versions = remember ? preferences().save_versions : 0;
  const bool version_kept = save_version_copy(path, versions);
  const bool saved = oanim_file_write(*C.document, path, &error, personal_brushes);
  if (version_kept) {
    save_versions_shift(path, versions, saved);
  }
  if (!saved) {
    report(ReportType::Error, error);
    return false;
  }
  if (remember) {
    C.wm->filepath = path;
    C.wm->file_stamp = file_stamp(path);
    C.wm->saved_change = C.undo->change_count();
  }
  else if (std::error_code ec; !C.wm->filepath.empty() && fs::equivalent(path_from_utf8(path), path_from_utf8(C.wm->filepath), ec)) {
    /* A copy onto the document's own file is this window's writing too, not another's (file_saved_over). */
    C.wm->file_stamp = file_stamp(C.wm->filepath);
  }
  recent_files_add(C, path);
  /* Whoever is given the file is given its brushes' pictures: say so where they are for the person's own use. */
  std::string personal;
  for (const CarriedPictures &c : brush_pictures_used(*C.document)) {
    if (brush_pictures_personal(c)) {
      personal += (personal.empty() ? "" : ", ") + c.name;
    }
  }
  report(ReportType::Info, std::string(remember ? "Saved" : "Saved copy") + " \"" + file_name(path) + "\"" +
                               (personal.empty()   ? std::string() :
                                personal_brushes ? ". It holds pictures for your own use only: " + personal :
                                                   " without the pictures for your own use only: " + personal));
  return true;
}

static std::string default_save_path(const Context &C)
{
  return C.wm->filepath.empty() ? name_for_file(C.document->name) + ".oanim" : C.wm->filepath;
}

/* Whether the document's file was saved over since this window opened or saved it. (One deleted meanwhile is only
 * written again.) */
static bool file_saved_over(const Context &C)
{
  const auto now = file_stamp(C.wm->filepath);
  return now != decltype(now)() && now != C.wm->file_stamp;
}

/* Leaves the save for the window to ask about (App::draw_saved_over_prompt), `then` to go on with after it. */
static bool confirm_saved_over(Context &C, std::function<void()> then)
{
  if (C.wm->background || op_arg_bool(C, "confirmed") || !file_saved_over(C)) {
    return false;
  }
  C.wm->confirm_operator = "wm.save_mainfile";
  C.wm->confirm_args.clear();
  C.wm->confirm_then = std::move(then);
  return true;
}

static void document_save_as_then(Context &C, std::function<void()> then);

void document_save_confirmed(Context &C, bool as, const std::function<void()> &then)
{
  if (as) {
    document_save_as_then(C, then);
  }
  else if (document_write(C, C.wm->filepath, true) && then) {
    then();
  }
}

void document_save_then(Context &C, std::function<void()> then)
{
  if (!C.wm->filepath.empty()) {
    if (!confirm_saved_over(C, then) && document_write(C, C.wm->filepath, true)) {
      then();
    }
    return;
  }
  document_save_as_then(C, std::move(then));
}

static void document_save_as_then(Context &C, std::function<void()> then)
{
  Context *ctx = &C;
  file_dialog_save(
      FILTER_NAME, FILTER_PATTERN, default_save_path(C),
      [ctx, then](const std::string &path) {
        if (document_write(*ctx, path_with_extension(path), true) && then) {
          then();
        }
      },
      SAVE_KEEP);
}

/* New, Open and Quit would lose unsaved changes: in the window they first ask, by leaving
 * the call for the window's prompt, which runs it again with confirmed=1. */
static bool confirm_unsaved(Context &C, const char *idname)
{
  if (C.wm->background || op_arg_bool(C, "confirmed")) {
    return false;
  }
  waiting_edits_push(C);
  if (!document_is_dirty(C)) {
    return false;
  }
  C.wm->confirm_operator = idname;
  C.wm->confirm_args = C.op_args ? *C.op_args : OpArgs{};
  return true;
}

/* Runs `idname` again with the path a dialog returns. Without a window there's no dialog. */
static OpStatus ask_for_path(Context &C, const char *idname, bool save, const std::string &folder = {})
{
  if (C.wm->background) {
    report(ReportType::Error, std::string(idname) + " needs a filepath without a window");
    return OpStatus::Cancelled;
  }
  Context *ctx = &C;
  OpArgs args = C.op_args ? *C.op_args : OpArgs{};
  auto done = [ctx, idname, args, save](const std::string &path) mutable {
    args["filepath"] = save ? path_with_extension(path) : path;
    operator_call(*ctx, idname, args);
  };
  if (save) {
    file_dialog_save(FILTER_NAME, FILTER_PATTERN, default_save_path(C), std::move(done), SAVE_KEEP);
  }
  else {
    file_dialog_open(FILTER_NAME, OPEN_PATTERN, std::move(done), folder);
  }
  /* Nothing happened yet; the dialog's answer runs the operator for real. */
  return OpStatus::Cancelled;
}

/* scene.oanim -> scene_001.oanim, scene_001.oanim -> scene_002.oanim, skipping files that exist. */
static std::string incremented_path(const std::string &path)
{
  const fs::path p = path_from_utf8(path);
  std::string stem = path_to_utf8(p.stem());
  size_t digits_at = stem.size();
  while (digits_at > 0 && std::isdigit(static_cast<unsigned char>(stem[digits_at - 1]))) {
    digits_at--;
  }
  /* As many digits as it has (take_09 -> take_10, not take_010, which sorts before it); three for a first. Counted up
   * as text, so a number of any length goes on (as a long long, past 19 digits it wrapped round to a minus). */
  std::string digits = "000";
  if (digits_at < stem.size()) {
    digits = stem.substr(digits_at);
    stem.resize(digits_at);
  }
  else {
    stem += "_";
  }
  const auto next = [](std::string d) {
    for (size_t i = d.size(); i-- > 0;) {
      if (d[i] != '9') {
        d[i]++;
        return d;
      }
      d[i] = '0';
    }
    return "1" + d;
  };
  for (;;) {
    digits = next(digits);
    const fs::path candidate = p.parent_path() / path_from_utf8(stem + digits + ".oanim");
    /* (Where it can't be told, a folder gone or a name too long, saving there says so.) */
    std::error_code ec;
    if (!fs::exists(candidate, ec)) {
      return path_to_utf8(candidate);
    }
  }
}

/* ---------------------------------------------------------------------------------
 * Operators
 */

static void file_operator_add(const char *idname, const char *name, const char *description,
                              std::function<OpStatus(Context &C)> exec, std::function<bool(Context &C)> poll = {})
{
  OperatorType ot;
  ot.idname = idname;
  ot.name = name;
  ot.description = description;
  ot.flag = OPTYPE_REGISTER;
  ot.exec = std::move(exec);
  ot.poll = std::move(poll);
  operators().add(std::move(ot));
}

static bool has_filepath(Context &C)
{
  return !C.wm->filepath.empty();
}

/* Whether something is being moved with the mouse, which another document would be put under: said, and refused. */
static bool drag_going_on(Context &C)
{
  if (!C.wm->modal_running) {
    return false;
  }
  report(ReportType::Warning, "Finish what is being moved first: click to keep it, or press Esc");
  return true;
}

void file_operators_register()
{
  file_operator_add("wm.read_homefile", "New", "Start a new document", [](Context &C) {
    if (drag_going_on(C) || confirm_unsaved(C, "wm.read_homefile")) {
      return OpStatus::Cancelled;
    }
    document_replace(C, document_new(), "", true);
    C.wm->screen = {};
    C.wm->screen_load = WindowManager::ScreenLoad::Default;
    return OpStatus::Finished;
  });

  file_operator_add("wm.open_mainfile", "Open", "Open a .oanim file, or an .fla or .xfl file as a new one", [](Context &C) {
    const std::string path = op_arg(C, "filepath");
    if (path.empty()) {
      return ask_for_path(C, "wm.open_mainfile", false);
    }
    /* (A file that isn't there, or a folder, says so, without asking to save this one first.) */
    std::error_code ec;
    if (fs::exists(path_from_utf8(path), ec) && !fs::is_directory(path_from_utf8(path), ec) && (drag_going_on(C) || confirm_unsaved(C, "wm.open_mainfile"))) {
      return OpStatus::Cancelled;
    }
    return document_open(C, path) ? OpStatus::Finished : OpStatus::Cancelled;
  });

  file_operator_add("wm.save_mainfile", "Save", "Save the document, asking for a file the first time",
                    [](Context &C) {
                      const std::string path = op_arg(C, "filepath", C.wm->filepath);
                      if (path.empty()) {
                        return ask_for_path(C, "wm.save_mainfile", true);
                      }
                      if (path_normalize(path_with_extension(path)) == C.wm->filepath && confirm_saved_over(C, {})) {
                        return OpStatus::Cancelled;
                      }
                      return document_write(C, path_with_extension(path), true) ? OpStatus::Finished
                                                                                : OpStatus::Cancelled;
                    });

  file_operator_add("wm.save_as_mainfile", "Save As", "Save the document to a new file", [](Context &C) {
    const std::string path = op_arg(C, "filepath");
    if (path.empty()) {
      return ask_for_path(C, "wm.save_as_mainfile", true);
    }
    return document_write(C, path_with_extension(path), true) ? OpStatus::Finished : OpStatus::Cancelled;
  });

  file_operator_add("wm.save_copy", "Save Copy", "Save a copy, and keep working on the current file",
                    [](Context &C) {
                      const std::string path = op_arg(C, "filepath");
                      if (path.empty()) {
                        return ask_for_path(C, "wm.save_copy", true);
                      }
                      const bool personal = op_arg(C, "personal_brushes") != "0";
                      return document_write(C, path_with_extension(path), false, personal) ? OpStatus::Finished
                                                                                           : OpStatus::Cancelled;
                    });

  file_operator_add(
      "wm.save_incremental", "Save Incremental",
      "Save to the next numbered file and keep working there",
      [](Context &C) {
        return document_write(C, incremented_path(C.wm->filepath), true) ? OpStatus::Finished : OpStatus::Cancelled;
      },
      has_filepath);

  file_operator_add(
      "wm.revert_mainfile", "Revert", "Reload the saved file, losing unsaved changes",
      [](Context &C) {
        if (drag_going_on(C) || confirm_unsaved(C, "wm.revert_mainfile")) {
          return OpStatus::Cancelled;
        }
        return document_open(C, C.wm->filepath) ? OpStatus::Finished : OpStatus::Cancelled;
      },
      has_filepath);

  file_operator_add(
      "wm.recover_last_session", "Recover Last Session", "Open the document as it was when Open Animate last quit",
      [](Context &C) {
        if (drag_going_on(C) || confirm_unsaved(C, "wm.recover_last_session")) {
          return OpStatus::Cancelled;
        }
        Document doc;
        if (!document_read(quit_file_path(), doc)) {
          return OpStatus::Cancelled;
        }
        document_replace(C, std::move(doc), "", false);
        report(ReportType::Info, "Recovered the last session");
        pictures_lost_report();
        return OpStatus::Finished;
      },
      [](Context &) {
        std::error_code ec;
        return fs::exists(path_from_utf8(quit_file_path()), ec);
      });

  /* Help > Splash Screen: the splash again, any time (beside Preferences, to see its colours while they change). */
  file_operator_add("wm.splash", "Splash Screen", "Show the splash screen", [](Context &) {
    splash_request();
    return OpStatus::Finished;
  });

  /* The settings of the version before this one, over this one's: the splash offers it in a new version's first run. */
  file_operator_add(
      "preferences.import_previous", "Import Previous Settings",
      "Replace your settings with those of the last version of Open Animate: preferences, shortcuts, recent files and "
      "scripts",
      [](Context &C) {
        const std::string previous = settings_previous_version();
        std::vector<std::string> left;
        if (!settings_import_previous(C, &left)) {
          return OpStatus::Cancelled;
        }
        if (!left.empty()) {
          std::string names;
          for (const std::string &name : left) {
            names += (names.empty() ? "" : ", ") + name;
          }
          report(ReportType::Warning, "Couldn't bring over from Open Animate " + previous + ": " + names +
                                          ". Yours stay as they were");
          return OpStatus::Finished;
        }
        report(ReportType::Info, "Imported the settings of Open Animate " + previous);
        return OpStatus::Finished;
      },
      [](Context &) { return !settings_previous_version().empty(); });

  /* Help > Report a Bug: its window (wm/bug_report.hh), which makes the zip and opens the report page. */
  file_operator_add("wm.report_bug", "Report a Bug",
                    "Make a bug report and open the report page with details filled in",
                    [](Context &) {
                      bug_report_open();
                      return OpStatus::Finished;
                    });
  /* Help > Suggest a Feature: the idea page, the version filled in (not opened in a background run). */
  file_operator_add("wm.suggest_feature", "Suggest a Feature",
                    "Open the website's idea page in your browser, with the version filled in", [](Context &C) {
                      if (!C.wm->background) {
                        SDL_OpenURL(idea_url().c_str());
                      }
                      return OpStatus::Finished;
                    });

  /* Edit > Operator Search (editors/operator_search.hh). */
  file_operator_add("wm.search_operator", "Operator Search", "Find anything the app can do by its name, and run it",
                    [](Context &C) {
                      operator_search_open(C);
                      return OpStatus::Finished;
                    });

  /* Help > Manual: the website's docs page (not opened in a background run). */
  file_operator_add("wm.manual", "Manual", "Open the manual in your browser", [](Context &C) {
    if (!C.wm->background) {
      SDL_OpenURL(MANUAL_PAGE);
    }
    return OpStatus::Finished;
  });

  /* Help > Python API Reference: the website's Python docs (not opened in a background run). */
  file_operator_add("wm.python_docs", "Python API Reference", "Open the Python docs in your browser", [](Context &C) {
    if (!C.wm->background) {
      SDL_OpenURL(PYTHON_DOCS_PAGE);
    }
    return OpStatus::Finished;
  });

  file_operator_add("wm.recover_auto_save", "Recover Auto Save", "Open an automatically saved document",
                    [](Context &C) {
                      const std::string path = op_arg(C, "filepath");
                      if (path.empty()) {
                        /* File > Recover > Auto Save...: the file browser, in the
                         * autosave folder. */
                        return ask_for_path(C, "wm.recover_auto_save", false,
                                            autosave_dir() + char(fs::path::preferred_separator));
                      }
                      if (drag_going_on(C) || confirm_unsaved(C, "wm.recover_auto_save")) {
                        return OpStatus::Cancelled;
                      }
                      Document doc;
                      if (!document_read(path, doc)) {
                        return OpStatus::Cancelled;
                      }
                      document_replace(C, std::move(doc), "", false);
                      report(ReportType::Info, "Recovered \"" + file_name(path) + "\"");
                      pictures_lost_report();
                      return OpStatus::Finished;
                    });

  /* Replaces the plain quit from builtin_ops, now that there's something to lose. */
  OperatorType quit;
  quit.idname = "wm.quit";
  quit.name = "Quit";
  quit.description = "Quit Open Animate";
  quit.exec = [](Context &C) {
    if (confirm_unsaved(C, "wm.quit")) {
      return OpStatus::Cancelled;
    }
    C.wm->quit_requested = true;
    return OpStatus::Finished;
  };
  operators().add(std::move(quit));
}

/* ---------------------------------------------------------------------------------
 * Autosave
 */

static fs::path g_autosave_path;
static uint64_t g_autosave_last_ns = 0;

/* An autosave being written on its own thread: making the file of a big document takes seconds, which
 * froze the window every few minutes. Only the copy it writes from is made on the main thread. */
struct AutosaveJob {
  std::future<bool> done;
  std::string error;
  fs::path path;
  uint64_t change = 0;
};
static AutosaveJob g_autosave_job;

/* Takes a finished autosave's result (or waits for it with `wait`). False while one is still writing. */
static bool autosave_job_finish(Context &C, bool wait)
{
  AutosaveJob &job = g_autosave_job;
  if (!job.done.valid()) {
    return true;
  }
  if (!wait && job.done.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
    return false;
  }
  if (!job.done.get()) {
    report(ReportType::Warning, "Autosave failed: " + job.error);
    return true;
  }
  /* Saving under a new name leaves one autosave per session, not one per name. */
  std::error_code ec;
  if (!g_autosave_path.empty() && g_autosave_path != job.path) {
    fs::remove(g_autosave_path, ec);
  }
  g_autosave_path = job.path;
  C.wm->autosaved_change = job.change;
  return true;
}

/* walk_12345_autosave.oanim: the process id keeps two running copies apart. */
std::string autosave_name_for(const std::string &filepath)
{
  std::string stem = filepath.empty() ? "untitled" : path_to_utf8(path_from_utf8(filepath).stem());
  /* A file's name is 255 bytes at most, this one's ending and a half-written one's in it: a longer one is cut, never in
   * the middle of a letter. */
  if (size_t end = 200; stem.size() > end) {
    while (end > 0 && (static_cast<unsigned char>(stem[end]) & 0xC0) == 0x80) {
      end--;
    }
    stem.resize(end);
  }
  return stem + "_" + std::to_string(process_id()) + "_autosave.oanim";
}

static fs::path autosave_path_for(const Context &C)
{
  return path_from_utf8(autosave_dir()) / path_from_utf8(autosave_name_for(C.wm->filepath));
}

void autosave_update(Context &C, uint64_t now_ns)
{
  if (!autosave_job_finish(C, false)) {
    return;
  }
  if (g_autosave_last_ns == 0) {
    g_autosave_last_ns = now_ns;
  }
  /* Preferences' Auto Save and its Timer. */
  const uint64_t interval_ns = uint64_t(std::max(preferences().auto_save_minutes, 1)) * 60ull * 1000000000ull;
  if (!preferences().auto_save || now_ns - g_autosave_last_ns < interval_ns) {
    return;
  }
  g_autosave_last_ns = now_ns;
  if (C.undo->change_count() == C.wm->autosaved_change || !document_is_dirty(C)) {
    return;
  }
  AutosaveJob &job = g_autosave_job;
  job.path = autosave_path_for(C);
  job.change = C.undo->change_count();
  job.error.clear();
  const WithSettings with(C);
  std::function<bool(std::string *)> write = oanim_file_writer(*C.document, path_to_utf8(job.path));
  job.done = std::async(std::launch::async, [write = std::move(write)]() { return write(&g_autosave_job.error); });
}

void autosave_quit(Context &C)
{
  autosave_job_finish(C, true);
  std::string error;
  const WithSettings with(C);
  /* Saved as it is: the snapshot is that file, copied (writing a large document again took seconds); but written again
   * where its media are beside it, no longer where it says (the project's folder was moved), or where another window has
   * saved over that file since. */
  std::error_code copy_ec;
  const std::vector<const Layer *> layers = document_layers_flat(*C.document);
  const bool moved = std::any_of(layers.begin(), layers.end(), [](const Layer *l) {
    return std::any_of(l->media.clips.begin(), l->media.clips.end(), [](const MediaClip &c) { return c.found_beside; });
  });
  /* A copy of a read-only file is read-only too: never left so, or no later session could write its own over it (nor over
   * one left by an older version). */
  const auto quit_file_writable = [] {
    std::error_code ec;
    if (const fs::path quit = path_from_utf8(quit_file_path()); fs::exists(quit, ec)) {
      fs::permissions(quit, fs::perms::owner_write, fs::perm_options::add, ec);
    }
  };
  quit_file_writable();
  const bool copied = !moved && !C.wm->filepath.empty() && !document_is_dirty(C) &&
                      file_stamp(C.wm->filepath) == C.wm->file_stamp &&
                      fs::copy_file(path_from_utf8(C.wm->filepath), path_from_utf8(quit_file_path()),
                                    fs::copy_options::overwrite_existing, copy_ec);
  if (copied) {
    quit_file_writable();
  }
  if (!copied && !oanim_file_write(*C.document, quit_file_path(), &error)) {
    report(ReportType::Warning, "Could not write quit.oanim: " + error);
  }
  std::error_code ec;
  if (!g_autosave_path.empty()) {
    fs::remove(g_autosave_path, ec);
  }
}

std::vector<RecoverableFile> autosave_files()
{
  std::vector<std::pair<fs::file_time_type, RecoverableFile>> found;
  std::error_code ec;
  for (const fs::directory_entry &entry : fs::directory_iterator(path_from_utf8(autosave_dir()), ec)) {
    if (entry.path().extension() != ".oanim" && entry.path().extension() != ".sky") {
      continue;
    }
    found.push_back({entry.last_write_time(ec),
                     {path_to_utf8(entry.path()), path_to_utf8(entry.path().filename()) + "  -  " + time_label(entry.path())}});
  }
  std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
  std::vector<RecoverableFile> files;
  for (auto &[time, file] : found) {
    files.push_back(std::move(file));
  }
  return files;
}

}  // namespace oanim
