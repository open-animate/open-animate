#pragma once

/* The splash screen: shown when Open Animate starts without a file or a script, over the new General document it
 * starts with, and from Help > Splash Screen (wm.splash). Its picture (data/splash/splash_art.png) on top; below it a
 * Start column (New File, Open..., Recover Last Session; first Import Settings, in a new version's first run) beside Recent Files, and What's New, Support Open Animate
 * and Report a Bug along the bottom, two to a row. A click outside it, or Escape, closes it, as does anything picked in it. While Preferences is open
 * it blocks nothing and a click outside leaves it, so its theme colours can be changed with it in sight. */

#include <string>
#include <vector>

namespace oanim {

struct Context;

/* Shows the splash from the next frame on (once the asset library is set up: its own prompt goes first). */
void splash_request();
bool splash_is_open();
/* Draws the splash while it is open, `version` on its picture; once a frame, from the app's interface pass.
 * `beside`: Preferences is open, so the splash is a window beside it rather than a prompt over everything. */
void splash_draw(Context &C, const char *version, bool beside = false);
/* True while the splash is a window beside Preferences rather than a prompt (as last drawn). */
bool splash_is_beside();
/* Where the splash was last drawn, in the interface's units as oanim.wm.mouse_simulate takes them (x, y, width,
 * height); all 0 while it is closed. */
void splash_rect(float r[4]);
/* How many pixels wide its picture was made (tests). */
int splash_art_pixels();

/* One row of the splash, as it is drawn: its words, its icon, the operator it runs (or the web page it opens, or
 * the file it opens) and the shortcut shown beside it. */
struct SplashRow {
  std::string label;
  std::string icon;
  std::string op;
  std::string url;
  std::string file;
  std::string shortcut;
  std::string tip;
  bool enabled = true;
  /* Picked, it leaves the splash open. */
  bool stays = false;
};
struct SplashItems {
  std::vector<SplashRow> start;
  std::vector<SplashRow> recent;
  std::vector<SplashRow> bottom;
};
/* What the splash shows, with `recent` as the recent files (newest first): at most SPLASH_RECENT_SHOWN of them,
 * then More... when there are any. */
inline constexpr int SPLASH_RECENT_SHOWN = 5;
SplashItems splash_items(Context &C, const std::vector<std::string> &recent);

/* The web pages What's New and Support Open Animate open. */
inline constexpr const char *SPLASH_URL_WHATS_NEW = "https://openanimate.org/releases.html";
inline constexpr const char *SPLASH_URL_SUPPORT = "https://openanimate.org/support.html";

}  // namespace oanim
