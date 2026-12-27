/* Open Animate entry point.
 *
 *   Open Animate                                   open the window
 *   OpenAnimate walk.oanim                          open a file
 *   OpenAnimate --background --python script.py   run a script without a window, then exit
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#  include <windows.h>
#  include <shellapi.h>
#endif

#include <string>
#include <vector>

#include "core/app_files.hh"
#include "wm/app.hh"

/* Open Animate is a windowed app, so Windows gives it no console. When output is already
 * redirected (ctest, pipes) the standard handles work as-is; when started from a terminal,
 * attach to that terminal so printing and --background output still appear. */
static void console_attach_to_parent()
{
#ifdef _WIN32
  const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  if (out != nullptr && out != INVALID_HANDLE_VALUE) {
    return;
  }
  if (AttachConsole(ATTACH_PARENT_PROCESS)) {
    FILE *stream = nullptr;
    freopen_s(&stream, "CONOUT$", "w", stdout);
    freopen_s(&stream, "CONOUT$", "w", stderr);
  }
#endif
}

static void print_help()
{
  std::printf(
      "Usage: OpenAnimate [options] [file.oanim]\n"
      "\n"
      "  -b, --background       Run without a window and exit when scripts finish.\n"
      "                         The exit code is 1 if any script raised an error.\n"
      "  -P, --python FILE      Run a Python script after startup (repeatable).\n"
      "  --python-expr CODE     Run Python code after startup (repeatable).\n"
      "  -h, --help             Show this help.\n");
}

/* The arguments in UTF-8. Windows hands main() them in the system's code page, which has no room for every file name
 * (a file double-clicked in Explorer comes this way). */
static std::vector<std::string> arguments_utf8(int argc, char **argv)
{
  std::vector<std::string> args;
#ifdef _WIN32
  (void)argc;
  (void)argv;
  int count = 0;
  wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &count);
  for (int i = 0; wide && i < count; i++) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
    std::string arg(size_t(size > 0 ? size : 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, arg.data(), size, nullptr, nullptr);
    arg.pop_back();
    args.push_back(std::move(arg));
  }
  LocalFree(wide);
#else
  args.assign(argv, argv + argc);
#endif
  return args;
}

int main(int argc, char **argv)
{
  console_attach_to_parent();
#ifdef __APPLE__
  /* Fontconfig, which finds the system's fonts, is told where a Mac keeps them (unless the user has told it). */
  setenv("FONTCONFIG_FILE", oanim::app_file("fonts/mac_fonts.conf", "data/fonts/mac_fonts.conf").c_str(), 0);
#endif
  const std::vector<std::string> args = arguments_utf8(argc, argv);
  const int count = int(args.size());

  oanim::LaunchOptions options;
  for (int i = 1; i < count; i++) {
    const char *arg = args[size_t(i)].c_str();
    const bool has_value = i + 1 < count;
    if (std::strcmp(arg, "-b") == 0 || std::strcmp(arg, "--background") == 0) {
      options.background = true;
    }
    else if ((std::strcmp(arg, "-P") == 0 || std::strcmp(arg, "--python") == 0) && has_value) {
      options.python_files.push_back(args[size_t(++i)]);
    }
    else if (std::strcmp(arg, "--python-expr") == 0 && has_value) {
      options.python_exprs.push_back(args[size_t(++i)]);
    }
    else if (std::strcmp(arg, "-h") == 0 || std::strcmp(arg, "--help") == 0) {
      print_help();
      return 0;
    }
#ifdef __APPLE__
    else if (std::strncmp(arg, "-psn_", 5) == 0) {
      /* The Finder's own number for the program it starts. */
    }
#endif
    else if (arg[0] != '-' && options.open_file.empty()) {
      options.open_file = arg;
    }
    else {
      std::fprintf(stderr, "Unknown or incomplete argument: %s\n\n", arg);
      print_help();
      return 2;
    }
  }

  oanim::App app;
  return app.run(options);
}
