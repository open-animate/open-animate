#pragma once

/* Reports: messages shown in the Info editor and printed to the console,
 * each with a level (Info, Warning, Error). */

#include <cstdint>
#include <string>
#include <vector>

namespace oanim {

enum class ReportType { Info, Operator, Warning, Error };

struct Report {
  ReportType type;
  std::string message;
};

/* `banner`: also shown in the status bar's reports banner (Info, Warning and Error ones), where
 * an operator's reports show; false for routine lines (undo steps, startup) that only the
 * Info editor needs. */
void report(ReportType type, const std::string &message, bool banner = true);
const std::vector<Report> &reports();

/* While one is alive, reports are kept in it and nothing is shown: for work that may be done over another way, whoever holds
 * them reporting those that still say something true. */
struct ReportsHeld {
  std::vector<Report> held;
  ReportsHeld();
  ~ReportsHeld();
  ReportsHeld(const ReportsHeld &) = delete;
  ReportsHeld &operator=(const ReportsHeld &) = delete;

 private:
  ReportsHeld *outer_;
};

/* The report the status bar shows: the latest Info, Warning or Error. `title` is a bold lead-in
 * (what went wrong) and `hint` what to do, when the report has them; `serial` counts them, so the
 * status bar sees a new one. */
struct BannerReport {
  ReportType type = ReportType::Info;
  std::string title;
  std::string message;
  std::string hint;
  /* A link at its end that runs an operator ("Undo"; report_link). */
  std::string link;
  std::string link_operator;
  uint64_t serial = 0;
};
/* A report with a bold title and a hint for the status bar (the Info editor gets `message`):
 * something not allowed, and how to do it instead. */
void report_banner(ReportType type, const std::string &message, const std::string &hint = "",
                   const std::string &title = "");
/* Ends the report just made with a link that runs an operator: what to do about it, one click away. */
void report_link(const std::string &label, const std::string &idname);
const BannerReport &banner_report();

}  // namespace oanim
