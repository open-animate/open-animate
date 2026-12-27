/* Crash reports on Linux and the Mac (core/crash.hh): crash_<time>.txt, with the signal and the call stack's function names. There
 * is no minidump: the system keeps its own core dump of the crash where it is set up to. */

#include "core/crash.hh"

#include <cxxabi.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>

#include "core/app_files.hh"
#include "core/system.hh"

namespace oanim {

namespace {

char g_dir[PATH_MAX] = "", g_program[PATH_MAX] = "";
std::atomic<bool> g_writing{false};

const char *signal_text(int number)
{
  switch (number) {
    case SIGSEGV:
    case SIGBUS:
      return "access violation (bad memory read or write)";
    case SIGILL:
      return "illegal instruction";
    case SIGFPE:
      return "arithmetic error (such as an integer divided by zero)";
    default:
      return "abort";
  }
}

void write_report(const char *reason, const siginfo_t *info)
{
  if (g_writing.exchange(true) || g_dir[0] == '\0') {
    return;
  }
  /* A crash inside the memory allocator would leave this waiting on it for good: ended after a while instead. */
  std::signal(SIGALRM, SIG_DFL);
  alarm(10);
  mkdir(g_dir, 0700);
  const std::tm t = local_time(std::time(nullptr));
  static char path[PATH_MAX + 64], marker[PATH_MAX + 64];
  std::snprintf(path, sizeof(path), "%s/crash_%04d%02d%02d-%02d%02d%02d.txt", g_dir, t.tm_year + 1900, t.tm_mon + 1,
                t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
  std::snprintf(marker, sizeof(marker), "%s/unseen.txt", g_dir);
  FILE *out = std::fopen(path, "w");
  if (!out) {
    return;
  }
  std::fprintf(out, "Open Animate crashed on %04d-%02d-%02d at %02d:%02d:%02d\n", t.tm_year + 1900, t.tm_mon + 1,
               t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
  std::fprintf(out, "Program: %s\n", g_program);
  std::fprintf(out, "Reason: %s\n", reason);
  if (info) {
    std::fprintf(out, "Signal %d: %s", info->si_signo, signal_text(info->si_signo));
    if (info->si_signo == SIGSEGV || info->si_signo == SIGBUS) {
      std::fprintf(out, ", address %p", info->si_addr);
    }
    std::fprintf(out, "\n");
  }
  std::fprintf(out, "\nCall stack (most recent first):\n");
  void *frames[64];
  const int count = backtrace(frames, 64);
  for (int i = 0; i < count; i++) {
    Dl_info at{};
    const bool found = dladdr(frames[i], &at) != 0 && at.dli_fname;
    const char *module = found ? std::strrchr(at.dli_fname, '/') : nullptr;
    std::fprintf(out, "  %2d  %s!", i, module ? module + 1 : found ? at.dli_fname : "?");
    const char *address = static_cast<const char *>(frames[i]);
    if (found && at.dli_sname) {
      int status = 0;
      char *name = abi::__cxa_demangle(at.dli_sname, nullptr, nullptr, &status);
      std::fprintf(out, "%s+0x%lX\n", status == 0 && name ? name : at.dli_sname,
                   static_cast<unsigned long>(address - static_cast<const char *>(at.dli_saddr)));
      std::free(name);
    }
    else {
      /* Its place in the file, which addr2line finds in the build's own copy. */
      std::fprintf(out, "0x%lX\n",
                   static_cast<unsigned long>(found ? address - static_cast<const char *>(at.dli_fbase) : 0));
    }
  }
  std::fclose(out);
  /* Told about on the next start. */
  if (FILE *m = std::fopen(marker, "w")) {
    std::fprintf(m, "%s", path);
    std::fclose(m);
  }
  alarm(0);
}

void on_signal(int number, siginfo_t *info, void *)
{
  write_report(number == SIGABRT ? "abort" : "unhandled signal", info);
  /* As it would have ended without this: the system's own core dump, the same exit status. */
  std::signal(number, SIG_DFL);
  raise(number);
}

void on_terminate()
{
  write_report("std::terminate (an exception nothing caught, or a failed noexcept)", nullptr);
  std::abort();
}

}  // namespace

void crash_handler_install(const std::string &dir)
{
  std::snprintf(g_dir, sizeof(g_dir), "%s", dir.c_str());
  std::snprintf(g_program, sizeof(g_program), "%s", app_program().c_str());
  /* A stack of its own, so running out of stack is reported too. */
  static char stack[256 * 1024];
  stack_t own{};
  own.ss_sp = stack;
  own.ss_size = sizeof(stack);
  sigaltstack(&own, nullptr);
  /* Its library loaded now: not while crashing. */
  void *frame[1];
  backtrace(frame, 1);
  struct sigaction action{};
  action.sa_sigaction = on_signal;
  action.sa_flags = SA_SIGINFO | SA_ONSTACK;
  sigemptyset(&action.sa_mask);
  for (const int number : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) {
    sigaction(number, &action, nullptr);
  }
  std::set_terminate(on_terminate);
}

std::string crash_report_unseen(const std::string &dir)
{
  const std::filesystem::path marker = std::filesystem::path(dir) / "unseen.txt";
  std::error_code ec;
  if (!std::filesystem::exists(marker, ec)) {
    return "";
  }
  std::ifstream in(marker);
  std::string path;
  std::getline(in, path);
  in.close();
  std::filesystem::remove(marker, ec);
  return path;
}

void crash_now()
{
  volatile int *nowhere = nullptr;
  *nowhere = 1;
  std::abort();
}

}  // namespace oanim
