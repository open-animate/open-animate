#include "ops/user_settings.hh"

#include <charconv>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

#include <nlohmann/json.hpp>

#include "assets/asset_library.hh"
#include "assets/brushes.hh"
#include "core/app_files.hh"
#include "ops/file_ops.hh"
#include "python/py_runtime.hh"
#include "wm/context.hh"
#include "wm/pen_usual.hh"
#include "wm/tool_pie.hh"

namespace oanim {

namespace fs = std::filesystem;

/* What a version keeps of its own, in its folder. */
static constexpr const char *FILES[] = {"preferences.json", "tool_pie.json", "recent-files.txt", "pen-pressure.txt",
                                       "color-picker.json"};
static constexpr const char *SCRIPTS = "scripts";

static bool g_offered = false;

static fs::path shared_dir()
{
  const std::string dir = user_data_dir();
  return fs::path(std::u8string(dir.begin(), dir.end()));
}

static std::string utf8(const fs::path &path)
{
  const std::u8string s = path.u8string();
  return std::string(s.begin(), s.end());
}

/* "0.10" as {0, 10}; {-1, -1} for a folder that isn't a version's. */
static std::pair<int, int> version_of(const std::string &name)
{
  int major = -1, minor = -1;
  const char *end = name.data() + name.size();
  const auto [dot, first] = std::from_chars(name.data(), end, major);
  if (first != std::errc{} || dot == end || *dot != '.') {
    return {-1, -1};
  }
  const auto [rest, second] = std::from_chars(dot + 1, end, minor);
  if (second != std::errc{} || rest != end || major < 0 || minor < 0) {
    return {-1, -1};
  }
  return {major, minor};
}

static bool has_settings(const fs::path &dir)
{
  std::error_code ec;
  for (const char *name : FILES) {
    if (fs::is_regular_file(dir / name, ec)) {
      return true;
    }
  }
  return fs::is_directory(dir / SCRIPTS, ec);
}

/* The newest version with settings, older than `below` ({-1, -1}: any at all). */
static std::string newest_with_settings(std::pair<int, int> below)
{
  std::string best;
  std::error_code ec;
  for (const fs::directory_entry &entry : fs::directory_iterator(shared_dir(), ec)) {
    const std::string name = utf8(entry.path().filename());
    const std::pair<int, int> version = version_of(name);
    if (version.first < 0 || !entry.is_directory(ec) || (below.first >= 0 && version >= below) ||
        (!best.empty() && version <= version_of(best)) || !has_settings(entry.path()))
    {
      continue;
    }
    best = name;
  }
  return best;
}

/* Whether a settings file can be used: one saved half-way (the power cut) can't be read. */
static bool settings_file_ok(const fs::path &path)
{
  if (path.extension() != ".json") {
    return true;
  }
  std::ifstream in(path, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return in.good() || in.eof() ? nlohmann::json::accept(text) : false;
}

/* The names of those not copied. */
static std::vector<std::string> copy_settings(const fs::path &from, const fs::path &to)
{
  std::vector<std::string> left;
  std::error_code ec;
  fs::create_directories(to, ec);
  for (const char *name : FILES) {
    if (!fs::is_regular_file(from / name, ec)) {
      continue;
    }
    if (!settings_file_ok(from / name) ||
        !fs::copy_file(from / name, to / name, fs::copy_options::overwrite_existing, ec))
    {
      left.push_back(name);
      continue;
    }
    /* A read-only one is copied read-only: nothing changed later would be kept. */
    fs::permissions(to / name, fs::perms::owner_write, fs::perm_options::add, ec);
  }
  if (fs::is_directory(from / SCRIPTS, ec)) {
    fs::copy(from / SCRIPTS, to / SCRIPTS, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    if (ec) {
      left.push_back(SCRIPTS);
    }
  }
  return left;
}

std::string settings_dir()
{
  return utf8(shared_dir() / app_version_series());
}

void settings_dir_prepare()
{
  const fs::path shared = shared_dir(), own = shared / app_version_series();
  if (has_settings(own)) {
    return;
  }
  /* The Store's copy, started for the first time: those of one installed from elsewhere come along. A copy, each version's
   * by itself, so an older one's are offered as they are anywhere. */
  if (const std::string outside = user_data_dir_outside_store();
      !outside.empty() && newest_with_settings({-1, -1}).empty())
  {
    std::error_code ec;
    for (const fs::directory_entry &entry :
         fs::directory_iterator(fs::path(std::u8string(outside.begin(), outside.end())), ec))
    {
      const std::string name = utf8(entry.path().filename());
      const std::pair<int, int> version = version_of(name);
      if (version.first >= 0 && version <= version_of(app_version_series()) && has_settings(entry.path())) {
        copy_settings(entry.path(), shared / name);
      }
    }
    if (has_settings(own)) {
      return;
    }
  }
  /* Before versions kept their own, the settings lay in the shared folder. A copy: an older build still open goes on
   * using those. Only for the first version to come: a later one is offered the version's before it. */
  if (newest_with_settings({-1, -1}).empty() && has_settings(shared)) {
    copy_settings(shared, own);
    return;
  }
  std::error_code ec;
  fs::create_directories(own, ec);
  g_offered = !settings_previous_version().empty();
}

std::string settings_previous_version()
{
  return newest_with_settings(version_of(app_version_series()));
}

bool settings_offered()
{
  return g_offered;
}

bool settings_import_previous(Context &C, std::vector<std::string> *r_left)
{
  const std::string previous = settings_previous_version();
  if (previous.empty()) {
    return false;
  }
  const fs::path own = shared_dir() / app_version_series();
  *r_left = copy_settings(shared_dir() / previous, own);
  g_offered = false;
  /* Put to use as at a start: the preferences with the library and theme they name, the tool pie and the scripts. */
  preferences_revert();
  brushes_reload();
  tool_pie_load();
  pen_usual_reload();
  if (!C.wm->background) {
    python::run_string("from oanim import _startup; _startup.load_user_scripts()");
  }
  return true;
}

}  // namespace oanim
