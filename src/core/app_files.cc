#include "core/app_files.hh"

#include <fstream>
#include <string>

#ifdef _WIN32
#  include <windows.h>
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
