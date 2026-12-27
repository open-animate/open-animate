#pragma once

/* Help > Report a Bug and Suggest a Feature: the website's report and idea pages. Nothing leaves the computer by
 * itself. Report a Bug's window shows what a report holds and makes it a zip here (this computer's details and the
 * Info log, and only when ticked a copy of the open file and a picture of the window), shows the zip in File
 * Explorer and opens the report page with the version, system and graphics card filled in, for the zip to be
 * dragged onto its upload box. Suggest a Feature opens the idea page with the version filled in. */

#include <string>

namespace oanim {

struct Context;

inline constexpr const char *BUG_REPORT_PAGE = "https://openanimate.org/report.html";
inline constexpr const char *IDEA_PAGE = "https://openanimate.org/idea.html";
/* The written guides. */
inline constexpr const char *MANUAL_PAGE = "https://openanimate.org/docs.html";
/* The Python docs (made by tools/python_docs/make_docs.py). */
inline constexpr const char *PYTHON_DOCS_PAGE = "https://openanimate.org/python/index.html";
/* How much of the Info log a report holds: the newest lines. */
inline constexpr int BUG_REPORT_LOG_LINES = 200;

/* This computer as a report gives it: the app's version, the system's and the graphics card with its driver
 * (empty without a window, as in a background run). Set once the window's OpenGL is up. */
struct BugReportSystem {
  std::string version;
  std::string os;
  std::string gpu;
};
/* File Explorer opened on a file's folder with it picked. */
void reveal_in_explorer(const std::string &path);

void bug_report_system_set(const std::string &version, const std::string &gpu);
const BugReportSystem &bug_report_system();
/* "Windows 11 (build 26100)", "Ubuntu 26.04 LTS (kernel 7.0.0)". */
std::string system_version_name();

/* `text` made safe for a link's query (RFC 3986: letters, digits and -._~ kept, the rest %XX). */
std::string url_query_encode(const std::string &text);
/* The pages with what this computer is filled in; the report page's `zip=1` asks for the zip. */
std::string bug_report_url();
std::string idea_url();

/* The details a report holds, as text: the version, system and graphics card, then the Info log's newest lines, then
 * the text of `crash_report` (a crash's .txt) when given. */
std::string bug_report_details(const std::string &crash_report = "");

struct BugReportOptions {
  bool include_file = false;
  bool include_screenshot = false;
  /* A crash's report (its .txt), put in the zip as it is; with `include_dump` its minidump (the .dmp beside it). */
  std::string crash_report;
  bool include_dump = true;
};
/* Makes the zip in `folder` (created if need be): details.txt, and as asked a copy of the open document,
 * screenshot.png (the picture taken as Report a Bug opened) and the crash's report and dump. Its path, or empty with
 * `r_error` why. */
std::string bug_report_make(Context &C, const std::string &folder, const BugReportOptions &options,
                            std::string *r_error);
/* Where the window puts reports: <user data>\Bug Reports, the newest ten kept. */
std::string bug_report_folder();

/* The window: opened by wm.report_bug, a picture of the window taken first (the frame after the menu closes). */
void bug_report_open();
bool bug_report_is_open();
/* After a crash (Preferences' Ask After a Crash): the window offers a report holding the crash's report (`crash_txt`),
 * waiting till the splash and any prompt are closed, when the app calls `bug_report_crash_show`. */
void bug_report_crash_offer(const std::string &crash_txt);
bool bug_report_crash_waiting();
void bug_report_crash_show();
/* The crash report the open window offers, or "". */
const std::string &bug_report_crash();
void bug_report_close();
void bug_report_window_draw(Context &C);
/* The app reads the window back after drawing while a picture is wanted (`bug_report_capture_wanted`). */
bool bug_report_capture_wanted();
void bug_report_capture(int width, int height);
/* Whether a picture of the window is held (for the Include a Screenshot row). */
bool bug_report_has_screenshot();

}  // namespace oanim
