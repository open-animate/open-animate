#include "core/app_files.hh"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

#ifdef _WIN32
#  include <windows.h>
#  include <appmodel.h>
#elif defined(__APPLE__)
#  include <mach-o/dyld.h>
#endif

#ifndef OANIM_VERSION
/* The iPad page's engine, which has no version of its own. */
#  define OANIM_VERSION "0.0.0"
#endif

namespace oanim {

namespace fs = std::filesystem;

const char *app_version()
{
  return OANIM_VERSION;
}

const std::string &app_version_series()
{
  static const std::string series = [] {
    const std::string version = OANIM_VERSION;
    return version.substr(0, version.find('.', version.find('.') + 1));
  }();
  return series;
}

static std::optional<std::string> g_store_package;

const std::string &app_store_package()
{
  if (!g_store_package) {
    std::string family;
#ifdef _WIN32
    /* (A program another packaged app starts has that app's package.) */
    wchar_t name[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    UINT32 length = UINT32(std::size(name));
    if (GetCurrentPackageFamilyName(&length, name) == ERROR_SUCCESS) {
      for (const wchar_t *c = name; *c; c++) {
        family += char(*c);  /* (letters, digits, dots, dashes and an underscore) */
      }
    }
#endif
    app_store_package_simulate(family);
  }
  return *g_store_package;
}

void app_store_package_simulate(const std::string &family)
{
  g_store_package = family.starts_with("OpenAnimate.") ? family : std::string();
}

const fs::path &app_program()
{
  static const fs::path program = [] {
#ifdef _WIN32
    /* Grown until it fits: a path can be longer than MAX_PATH. */
    std::wstring name(MAX_PATH, L'\0');
    for (;;) {
      const DWORD length = GetModuleFileNameW(nullptr, name.data(), DWORD(name.size()));
      if (length < name.size()) {
        name.resize(length);
        break;
      }
      name.resize(name.size() * 2);
    }
    return fs::path(name);
#elif defined(__linux__)
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec);
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string name(size, '\0');
    if (_NSGetExecutablePath(name.data(), &size) != 0) {
      return fs::path();
    }
    name.resize(name.find('\0') == std::string::npos ? name.size() : name.find('\0'));
    std::error_code ec;
    const fs::path whole = fs::canonical(name, ec);
    return ec ? fs::path(name) : whole;
#else
    return fs::path();
#endif
  }();
  return program;
}

const fs::path &app_dir()
{
  static const fs::path dir = [] {
    const fs::path beside = app_program().parent_path();
#ifdef __APPLE__
    /* In a Mac app the program is in Contents/MacOS, which holds programs alone, and its files in Contents/Resources. */
    std::error_code ec;
    if (const fs::path files = beside.parent_path() / "Resources";
        beside.filename() == "MacOS" && fs::is_directory(files / "scripts", ec))
    {
      return files;
    }
#endif
    return beside;
  }();
  return dir;
}

/* The two lines of source_paths.txt (UTF-8); empty in a packaged copy, which has no such file. */
struct SourcePaths {
  fs::path source;
  fs::path python;
};

static const SourcePaths &source_paths()
{
  static const SourcePaths paths = [] {
    SourcePaths read;
    std::ifstream file(app_dir() / "source_paths.txt", std::ios::binary);
    for (fs::path *path : {&read.source, &read.python}) {
      std::string line;
      if (std::getline(file, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
          line.pop_back();
        }
        *path = fs::path(reinterpret_cast<const char8_t *>(line.c_str()));
      }
    }
    return read;
  }();
  return paths;
}

fs::path app_file(const fs::path &packaged, const fs::path &source)
{
  const fs::path next = app_dir() / packaged;
  std::error_code ec;
  if (fs::exists(next, ec) || source_paths().source.empty()) {
    return next;
  }
  return source_paths().source / source;
}

fs::path app_python_home()
{
  const fs::path packaged = app_dir() / "python";
  std::error_code ec;
#ifdef _WIN32
  const fs::path library = packaged / "Lib";
#else
  const fs::path library = packaged / "lib" / "python3.14";
#endif
  if (fs::exists(library / "encodings", ec)) {
    return packaged;
  }
  return source_paths().python;
}

/* How many bytes the UTF-8 character at `i` takes, 0 where there is none. */
static size_t utf8_length(const std::string &text, size_t i)
{
  const auto at = [&](size_t k) { return k < text.size() ? static_cast<unsigned char>(text[k]) : 0u; };
  const unsigned c = at(i);
  const size_t more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : 9;
  if (more == 9 || (c == 0xE0 && at(i + 1) < 0xA0) || (c == 0xED && at(i + 1) > 0x9F) || (c == 0xF0 && at(i + 1) < 0x90) ||
      (c == 0xF4 && at(i + 1) > 0x8F))
  {
    return 0;
  }
  for (size_t k = 1; k <= more; k++) {
    if ((at(i + k) & 0xC0) != 0x80) {
      return 0;
    }
  }
  return more + 1;
}

bool text_is_utf8(const std::string &text)
{
  for (size_t i = 0; i < text.size();) {
    const size_t length = utf8_length(text, i);
    if (length == 0) {
      return false;
    }
    i += length;
  }
  return true;
}

std::string text_readable(const std::string &text)
{
  std::string out;
  for (size_t i = 0; i < text.size();) {
    const size_t length = utf8_length(text, i);
    out += length > 0 ? text.substr(i, length) : "\xEF\xBF\xBD";
    i += std::max<size_t>(length, 1);
  }
  return out;
}

std::string name_for_file(std::string name)
{
  for (char &c : name) {
    if (static_cast<unsigned char>(c) < 32 || std::string("<>:\"/\\|?*").find(c) != std::string::npos) {
      c = '_';
    }
  }
  return name.empty() ? "Untitled" : name;
}

bool file_replace(const fs::path &path, const std::string &text)
{
  std::error_code ec;
  /* A link stays one: what it leads to is replaced. */
  const fs::path linked = fs::is_symlink(path, ec) ? fs::canonical(path, ec) : fs::path();
  const fs::path target = linked.empty() ? path : linked;
  fs::path temp = target;
  temp += "@";
  std::ofstream out(temp, std::ios::binary | std::ios::trunc);
  out << text;
  out.close();
  if (!out) {
    fs::remove(temp, ec);
    return false;
  }
  fs::rename(temp, target, ec);
  if (ec) {
    fs::remove(temp, ec);
    return false;
  }
  return true;
}

}  // namespace oanim
