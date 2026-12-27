#include "wm/bug_report.hh"

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>

#  include <shellapi.h>
#else
#  ifdef __APPLE__
#    include <sys/types.h>
#    include <sys/sysctl.h>
#  endif
#  include <sys/utsname.h>
#endif

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

#include <miniz.h>

#include "imgui.h"

#include "assets/asset_library.hh"
#include "core/log.hh"
#include "core/system.hh"
#include "editors/ui.hh"
#include "ops/file_ops.hh"
#include "ui/theme.hh"
#include "ui/ui_colors.hh"
#include "wm/context.hh"

namespace oanim {

namespace fs = std::filesystem;

namespace {

BugReportSystem g_system;

struct {
  bool open = false;
  /* Frames to wait before the picture: the menu that asked is still drawn on the first. */
  int capture_in = 0;
  std::vector<unsigned char> screenshot_png;
  BugReportOptions options;
  bool details_shown = false;
  std::string status;
  bool status_error = false;
  /* The crash report offered (the window says the app closed unexpectedly), and one waiting to be. */
  std::string crash;
  std::string crash_waiting;
} g;

fs::path path_from_utf8(const std::string &path)
{
  return fs::path(std::u8string(path.begin(), path.end()));
}

std::string path_to_utf8(const fs::path &path)
{
  const std::u8string s = path.u8string();
  return std::string(s.begin(), s.end());
}

std::string report_kind(ReportType type)
{
  switch (type) {
    case ReportType::Info: return "Info";
    case ReportType::Operator: return "Operator";
    case ReportType::Warning: return "Warning";
    case ReportType::Error: return "Error";
  }
  return "Info";
}

bool file_bytes(const fs::path &path, std::string *r_bytes)
{
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return false;
  }
  r_bytes->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return true;
}

/* "2026-12-18 1432", for the zip's name. */
std::string stamp_now()
{
  const std::tm local = local_time(std::time(nullptr));
  char text[32];
  std::strftime(text, sizeof(text), "%Y-%m-%d %H%M%S", &local);
  return text;
}

/* Only the newest reports stay in the folder. */
void reports_trim(const fs::path &folder, size_t keep)
{
  std::error_code ec;
  std::vector<fs::directory_entry> zips;
  for (const fs::directory_entry &e : fs::directory_iterator(folder, ec)) {
    if (e.is_regular_file(ec) && e.path().extension() == ".zip") {
      zips.push_back(e);
    }
  }
  if (zips.size() <= keep) {
    return;
  }
  std::sort(zips.begin(), zips.end(), [](const fs::directory_entry &a, const fs::directory_entry &b) {
    std::error_code e1, e2;
    return a.last_write_time(e1) > b.last_write_time(e2);
  });
  for (size_t i = keep; i < zips.size(); i++) {
    fs::remove(zips[i].path(), ec);
  }
}

}  // namespace

/* File Explorer opened on the folder with the zip picked, ready to drag; on Linux, the desktop's file manager on the
 * folder. */
void reveal_in_explorer(const std::string &path)
{
#ifdef _WIN32
  const std::wstring arg = L"/select,\"" + path_from_utf8(path).wstring() + L"\"";
  ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
#else
  std::string url = "file://";
  for (const char c : path_to_utf8(path_from_utf8(path).parent_path())) {
    url += c == '/' ? std::string("/") : url_query_encode(std::string(1, c));
  }
  SDL_OpenURL(url.c_str());
#endif
}

void bug_report_system_set(const std::string &version, const std::string &gpu)
{
  g_system.version = version;
  g_system.os = system_version_name();
  g_system.gpu = gpu;
}

const BugReportSystem &bug_report_system()
{
  if (g_system.os.empty()) {
    g_system.os = system_version_name();
  }
  return g_system;
}

std::string system_version_name()
{
#ifdef _WIN32
  /* RtlGetVersion tells the truth (GetVersionEx is held at Windows 8 for programs without a manifest saying
   * otherwise). Windows 11 is still 10.0, told apart by its build. */
  using RtlGetVersionFn = LONG(WINAPI *)(OSVERSIONINFOW *);
  OSVERSIONINFOW info{};
  info.dwOSVersionInfoSize = sizeof(info);
  const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  const auto get = ntdll ? reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void *>(GetProcAddress(ntdll, "RtlGetVersion")))
                         : nullptr;
  if (!get || get(&info) != 0) {
    return "Windows";
  }
  const bool eleven = info.dwMajorVersion == 10 && info.dwBuildNumber >= 22000;
  const std::string name = eleven ? "Windows 11"
                           : info.dwMajorVersion == 10
                               ? "Windows 10"
                               : "Windows " + std::to_string(info.dwMajorVersion) + "." +
                                     std::to_string(info.dwMinorVersion);
  return name + " (build " + std::to_string(info.dwBuildNumber) + ")";
#else
  /* The system as it names itself, and the kernel. */
#  ifdef __APPLE__
  std::string name = "macOS";
  char version[64] = "";
  size_t length = sizeof(version) - 1;
  if (sysctlbyname("kern.osproductversion", version, &length, nullptr, 0) == 0) {
    name += std::string(" ") + version;
  }
#  else
  std::string name = "Linux";
  std::ifstream release("/etc/os-release");
  std::string line;
  while (std::getline(release, line)) {
    if (line.starts_with("PRETTY_NAME=")) {
      name = line.substr(12);
      std::erase(name, '"');
    }
  }
#  endif
  utsname kernel{};
  return uname(&kernel) == 0 ? name + " (kernel " + kernel.release + ")" : name;
#endif
}

std::string url_query_encode(const std::string &text)
{
  static const char *HEX = "0123456789ABCDEF";
  std::string out;
  for (const unsigned char c : text) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
        c == '_' || c == '~')
    {
      out += char(c);
    }
    else {
      out += '%';
      out += HEX[c >> 4];
      out += HEX[c & 15];
    }
  }
  return out;
}

static std::string query(std::initializer_list<std::pair<const char *, std::string>> fields)
{
  std::string out;
  for (const auto &[key, value] : fields) {
    if (value.empty()) {
      continue;
    }
    out += out.empty() ? "?" : "&";
    out += key;
    out += "=";
    out += url_query_encode(value);
  }
  return out;
}

std::string bug_report_url()
{
  const BugReportSystem &s = bug_report_system();
  return std::string(BUG_REPORT_PAGE) +
         query({{"version", s.version}, {"os", s.os}, {"gpu", s.gpu}, {"zip", "1"}});
}

std::string idea_url()
{
  return std::string(IDEA_PAGE) + query({{"version", bug_report_system().version}});
}

static std::string text_of(const std::string &path)
{
  std::string bytes;
  return file_bytes(path_from_utf8(path), &bytes) ? bytes : std::string();
}

std::string bug_report_details(const std::string &crash_report)
{
  const BugReportSystem &s = bug_report_system();
  std::string text = "Open Animate " + (s.version.empty() ? std::string("(version unknown)") : s.version) + "\n";
  text += s.os + "\n";
  text += (s.gpu.empty() ? std::string("Graphics card unknown") : s.gpu) + "\n";
  const std::vector<Report> &log = reports();
  const size_t first = log.size() > size_t(BUG_REPORT_LOG_LINES) ? log.size() - size_t(BUG_REPORT_LOG_LINES) : 0;
  text += "\nInfo log (the newest " + std::to_string(log.size() - first) + " lines):\n";
  for (size_t i = first; i < log.size(); i++) {
    text += "[" + report_kind(log[i].type) + "] " + log[i].message + "\n";
  }
  if (!crash_report.empty()) {
    text += "\nCrash report (" + path_to_utf8(path_from_utf8(crash_report).filename()) + "):\n" + text_of(crash_report);
  }
  return text;
}

std::string bug_report_folder()
{
  return path_to_utf8(path_from_utf8(user_data_dir()) / "Bug Reports");
}

std::string bug_report_make(Context &C, const std::string &folder, const BugReportOptions &options,
                            std::string *r_error)
{
  const fs::path dir = path_from_utf8(folder);
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (!fs::is_directory(dir, ec)) {
    *r_error = "Can't make the folder " + folder;
    return {};
  }
  /* Built in memory: miniz's file functions can't open non-ASCII Windows paths. */
  mz_zip_archive zip{};
  if (!mz_zip_writer_init_heap(&zip, 0, 0)) {
    *r_error = "Can't start the zip";
    return {};
  }
  const std::string details = bug_report_details();
  bool built = mz_zip_writer_add_mem(&zip, "details.txt", details.data(), details.size(), MZ_BEST_COMPRESSION);
  if (built && !options.crash_report.empty()) {
    /* The crash's own files under their own names, so they match the crashes folder. */
    fs::path crash = path_from_utf8(options.crash_report);
    std::string bytes;
    if (!file_bytes(crash, &bytes)) {
      mz_zip_writer_end(&zip);
      *r_error = "Can't read the crash report " + options.crash_report;
      return {};
    }
    built = mz_zip_writer_add_mem(&zip, path_to_utf8(crash.filename()).c_str(), bytes.data(), bytes.size(),
                                  MZ_BEST_COMPRESSION);
    if (built && options.include_dump && file_bytes(crash.replace_extension(".dmp"), &bytes)) {
      built = mz_zip_writer_add_mem(&zip, path_to_utf8(crash.filename()).c_str(), bytes.data(), bytes.size(),
                                    MZ_BEST_COMPRESSION);
    }
  }
  if (built && options.include_screenshot && !g.screenshot_png.empty()) {
    built = mz_zip_writer_add_mem(&zip, "screenshot.png", g.screenshot_png.data(), g.screenshot_png.size(),
                                  MZ_NO_COMPRESSION);
  }
  if (built && options.include_file && C.document) {
    std::string name = C.wm && !C.wm->filepath.empty() ? path_to_utf8(path_from_utf8(C.wm->filepath).filename())
                                                       : std::string("Untitled.oanim");
    if (path_from_utf8(name).extension() != ".oanim") {
      name += ".oanim";
    }
    const fs::path copy = dir / ("copy " + stamp_now() + ".oanim");
    std::string error, bytes;
    if (!document_write_quiet(C, path_to_utf8(copy), &error) || !file_bytes(copy, &bytes)) {
      fs::remove(copy, ec);
      mz_zip_writer_end(&zip);
      *r_error = "Can't copy the open file: " + error;
      return {};
    }
    fs::remove(copy, ec);
    /* Already a zip: stored as it is. */
    built = mz_zip_writer_add_mem(&zip, name.c_str(), bytes.data(), bytes.size(), MZ_NO_COMPRESSION);
  }
  void *data = nullptr;
  size_t size = 0;
  built = built && mz_zip_writer_finalize_heap_archive(&zip, &data, &size);
  if (!built) {
    mz_zip_writer_end(&zip);
    *r_error = "Can't build the zip";
    return {};
  }
  const fs::path path = dir / ("Open Animate bug report " + stamp_now() + ".zip");
  {
    std::ofstream out(path, std::ios::binary);
    out.write(static_cast<const char *>(data), std::streamsize(size));
    built = bool(out);
  }
  mz_zip_writer_end(&zip);
  if (!built) {
    fs::remove(path, ec);
    *r_error = "Can't write " + path_to_utf8(path);
    return {};
  }
  return path_to_utf8(path);
}

void bug_report_open()
{
  g.open = true;
  /* From the menu: about no crash. */
  g.crash = {};
  g.options.crash_report.clear();
  g.status.clear();
  g.screenshot_png.clear();
  g.capture_in = 2;
}

bool bug_report_is_open()
{
  return g.open;
}

void bug_report_crash_offer(const std::string &crash_txt)
{
  g.crash_waiting = crash_txt;
}

bool bug_report_crash_waiting()
{
  return !g.crash_waiting.empty();
}

void bug_report_crash_show()
{
  if (g.crash_waiting.empty()) {
    return;
  }
  /* No picture: the window as it starts again shows nothing of the crash. */
  g.open = true;
  g.status.clear();
  g.screenshot_png.clear();
  g.capture_in = 0;
  g.crash = g.crash_waiting;
  g.options.crash_report = g.crash;
  g.options.include_screenshot = false;
  g.crash_waiting.clear();
}

const std::string &bug_report_crash()
{
  return g.crash;
}

void bug_report_close()
{
  g.open = false;
  g.capture_in = 0;
}

bool bug_report_has_screenshot()
{
  return !g.screenshot_png.empty();
}

bool bug_report_capture_wanted()
{
  return g.open && g.capture_in > 0;
}

void bug_report_capture(int width, int height)
{
  if (!bug_report_capture_wanted() || --g.capture_in > 0 || width <= 0 || height <= 0) {
    return;
  }
  std::vector<unsigned char> rgba(size_t(width) * size_t(height) * 4);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
  /* Read bottom row first: turned the right way up, without its alpha. */
  std::vector<unsigned char> rgb(size_t(width) * size_t(height) * 3);
  for (int y = 0; y < height; y++) {
    const unsigned char *from = rgba.data() + size_t(height - 1 - y) * size_t(width) * 4;
    unsigned char *to = rgb.data() + size_t(y) * size_t(width) * 3;
    for (int x = 0; x < width; x++) {
      to[x * 3 + 0] = from[x * 4 + 0];
      to[x * 3 + 1] = from[x * 4 + 1];
      to[x * 3 + 2] = from[x * 4 + 2];
    }
  }
  size_t size = 0;
  void *png = tdefl_write_image_to_png_file_in_memory_ex(rgb.data(), width, height, 3, &size, MZ_DEFAULT_LEVEL,
                                                         MZ_FALSE);
  if (png) {
    g.screenshot_png.assign(static_cast<unsigned char *>(png), static_cast<unsigned char *>(png) + size);
    mz_free(png);
  }
}

void bug_report_window_draw(Context &C)
{
  /* Shown once the picture is taken, so the window isn't in it. */
  if (!g.open || g.capture_in > 0) {
    return;
  }
  const float h = ImGui::GetFrameHeight();
  const float width = h * 19.0f;
  ImGui::SetNextWindowSize(ImVec2(width, 0.0f), ImGuiCond_Always);
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.4f),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  bool open = true;
  if (!ImGui::Begin("Report a Bug", &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
    ImGui::End();
    g.open = open;
    return;
  }
  const bool crashed = !g.crash.empty();
  ImGui::PushTextWrapPos(0.0f);
  if (crashed) {
    ImGui::PushFont(theme_font_bold());
    ImGui::TextUnformatted("Open Animate closed unexpectedly last time.");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, ui_space(UI_JOIN_GAP)));
  }
  ImGui::TextUnformatted("Makes a zip to drag onto the report page. Nothing is sent by itself.");
  ImGui::PopTextWrapPos();
  ImGui::Dummy(ImVec2(0.0f, ui_space(UI_GROUP_GAP)));
  if (ImGui::TreeNodeEx("What It Holds", g.details_shown ? ImGuiTreeNodeFlags_DefaultOpen : 0)) {
    g.details_shown = true;
    static std::string shown;
    shown = bug_report_details(g.crash);
    ImGui::InputTextMultiline("##bug_details", shown.data(), shown.size() + 1, ImVec2(-1.0f, h * 8.0f),
                              ImGuiInputTextFlags_ReadOnly);
    ImGui::TreePop();
  }
  else {
    g.details_shown = false;
  }
  ImGui::Dummy(ImVec2(0.0f, ui_space(UI_GROUP_GAP)));
  ui_checkbox("Include the open file", &g.options.include_file);
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Helps reproduce the bug");
  }
  if (crashed) {
    ui_checkbox("Include the crash dump", &g.options.include_dump);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("For debugging the crash");
    }
  }
  else {
    ImGui::BeginDisabled(!bug_report_has_screenshot());
    ui_checkbox("Include a screenshot", &g.options.include_screenshot);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("The window before this opened");
    }
  }
  ImGui::Dummy(ImVec2(0.0f, ui_space(UI_GROUP_GAP)));
  if (ui_button("Make Report")) {
    std::string error;
    const std::string path = bug_report_make(C, bug_report_folder(), g.options, &error);
    if (path.empty()) {
      g.status = error;
      g.status_error = true;
    }
    else {
      reports_trim(path_from_utf8(bug_report_folder()), 10);
      report(ReportType::Info, "Bug report made: " + path);
      reveal_in_explorer(path);
      SDL_OpenURL(bug_report_url().c_str());
      open = false;
    }
  }
  ImGui::SameLine();
  if (ui_button("Copy Details")) {
    ImGui::SetClipboardText(bug_report_details(g.crash).c_str());
    g.status = "Copied. Paste them where you're reporting it";
    g.status_error = false;
  }
  ImGui::SameLine();
  if (ui_button(crashed ? "Not Now" : "Cancel")) {
    open = false;
  }
  if (crashed) {
    ImGui::Dummy(ImVec2(0.0f, ui_space(UI_JOIN_GAP)));
    bool never = !preferences().ask_after_crash;
    if (ui_checkbox("Don't ask after a crash", &never)) {
      preferences().ask_after_crash = !never;
      preferences_save();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("Turn back on in Preferences > System");
    }
  }
  if (!g.status.empty()) {
    ImGui::PushTextWrapPos(0.0f);
    if (g.status_error) {
      ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::TextNotice));
      ImGui::TextUnformatted(g.status.c_str());
      ImGui::PopStyleColor();
    }
    else {
      ImGui::TextDisabled("%s", g.status.c_str());
    }
    ImGui::PopTextWrapPos();
  }
  ImGui::End();
  g.open = open;
  if (!open) {
    g.screenshot_png.clear();
    g.crash.clear();
    g.options.crash_report.clear();
  }
}

}  // namespace oanim
