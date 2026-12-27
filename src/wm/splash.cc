#include "wm/splash.hh"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>

#include "imgui.h"
#include "imgui_internal.h"

#include "ops/file_ops.hh"
#include "ops/operator.hh"
#include "ops/user_settings.hh"
#include "core/app_files.hh"
#include "ui/icons.hh"
#include "ui/ui_colors.hh"
#include "wm/context.hh"
#include "wm/keymap.hh"

namespace oanim {

namespace fs = std::filesystem;

static bool g_requested = false;
static bool g_open = false;
static const char *SPLASH_POPUP = "##splash";
static const char *SPLASH_MORE = "##splash_more";
/* The splash beside Preferences: a plain window, blocking nothing. */
static const char *SPLASH_WINDOW = "##splash_beside";
static float g_rect[4] = {0, 0, 0, 0};
static int g_art_pixels = 0;
static bool g_beside = false;

void splash_request()
{
  g_requested = true;
}

bool splash_is_open()
{
  return g_open || g_requested;
}

bool splash_is_beside()
{
  return g_open && g_beside;
}

void splash_rect(float r[4])
{
  std::copy_n(g_open ? g_rect : std::array<float, 4>{}.data(), 4, r);
}

int splash_art_pixels()
{
  return g_art_pixels;
}

static SplashRow op_row(Context &C, const char *label, const char *icon, const char *idname)
{
  SplashRow row;
  row.label = label;
  row.icon = icon;
  row.op = idname;
  row.shortcut = keymaps().shortcut_for(idname);
  const OperatorType *ot = operators().find(idname);
  row.enabled = ot && operator_poll(C, *ot);
  return row;
}

SplashItems splash_items(Context &C, const std::vector<std::string> &recent)
{
  SplashItems items;
  if (settings_offered()) {
    const std::string label = "Import " + settings_previous_version() + " Settings";
    items.start.push_back(op_row(C, label.c_str(), "prefs_saveload", "preferences.import_previous"));
    items.start.back().tip = "Preferences, shortcuts, recent files and scripts";
    items.start.back().stays = true;
  }
  items.start.push_back(op_row(C, "New File", "file_new", "wm.read_homefile"));
  items.start.push_back(op_row(C, "Open...", "layer_group", "wm.open_mainfile"));
  items.start.push_back(op_row(C, "Recover Last Session", "recover_last", "wm.recover_last_session"));
  for (size_t i = 0; i < recent.size() && i < size_t(SPLASH_RECENT_SHOWN); i++) {
    SplashRow row;
    const fs::path path(std::u8string(recent[i].begin(), recent[i].end()));
    const std::u8string name = path.filename().u8string();
    row.label.assign(name.begin(), name.end());
    row.icon = "file_oanim";
    row.op = "wm.open_mainfile";
    row.file = recent[i];
    items.recent.push_back(std::move(row));
  }
  if (!recent.empty()) {
    SplashRow more;
    more.label = "More...";
    more.icon = "search";
    items.recent.push_back(std::move(more));
  }
  SplashRow news;
  news.label = "What's New";
  news.icon = "url";
  news.url = SPLASH_URL_WHATS_NEW;
  items.bottom.push_back(std::move(news));
  SplashRow support;
  support.label = "Support Open Animate";
  support.icon = "heart";
  support.url = SPLASH_URL_SUPPORT;
  items.bottom.push_back(std::move(support));
  items.bottom.push_back(op_row(C, "Report a Bug", "bug", "wm.report_bug"));
  return items;
}

/* ---------------------------------------------------------------------------------
 * The picture
 */

struct Picture {
  std::vector<uint8_t> rgba;
  int w = 0, h = 0;
  bool tried = false;
};

/* data/splash next to the executable in a build (copied there), else in the source tree. */
static fs::path splash_art_path()
{
  return app_file("splash/splash_art.png", "data/splash/splash_art.png");
}

static const Picture &splash_picture()
{
  static Picture picture;
  if (picture.tried) {
    return picture;
  }
  picture.tried = true;
  const std::u8string path = splash_art_path().u8string();
  SDL_Surface *loaded = SDL_LoadPNG(reinterpret_cast<const char *>(path.c_str()));
  if (!loaded) {
    return picture;
  }
  SDL_Surface *rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_ABGR8888);
  SDL_DestroySurface(loaded);
  if (!rgba) {
    return picture;
  }
  picture.w = rgba->w;
  picture.h = rgba->h;
  picture.rgba.resize(size_t(picture.w) * size_t(picture.h) * 4);
  for (int y = 0; y < picture.h; y++) {
    const uint8_t *row = static_cast<const uint8_t *>(rgba->pixels) + size_t(y) * size_t(rgba->pitch);
    std::copy(row, row + size_t(picture.w) * 4, picture.rgba.begin() + ptrdiff_t(size_t(y) * size_t(picture.w) * 4));
  }
  SDL_DestroySurface(rgba);
  return picture;
}

/* One axis of an area resample: each new pixel the average of the old ones it covers (a share of those it covers
 * in part), so the picture made smaller keeps its thin lines without shimmer. Larger, each takes its nearest. */
static std::vector<float> resample_axis(const std::vector<float> &src, int len, int count, int stride_in, int lines,
                                        int new_len)
{
  std::vector<float> out(size_t(new_len) * size_t(lines) * 4, 0.0f);
  const float step = float(len) / float(new_len);
  for (int line = 0; line < lines; line++) {
    for (int i = 0; i < new_len; i++) {
      const float a = float(i) * step, b = a + step;
      float sum[4] = {0, 0, 0, 0}, weight = 0.0f;
      for (int s = int(std::floor(a)); s < int(std::ceil(b)) && s < len; s++) {
        const float w = std::min(b, float(s + 1)) - std::max(a, float(s));
        if (w <= 0.0f) {
          continue;
        }
        const float *p = &src[(size_t(line) * size_t(stride_in) + size_t(s) * size_t(count)) * 4];
        for (int c = 0; c < 4; c++) {
          sum[c] += p[c] * w;
        }
        weight += w;
      }
      float *o = &out[(size_t(line) * size_t(new_len) + size_t(i)) * 4];
      for (int c = 0; c < 4; c++) {
        o[c] = weight > 0.0f ? sum[c] / weight : 0.0f;
      }
    }
  }
  return out;
}

/* The picture `w` by `h` pixels, as a texture made once for that size. */
static GLuint splash_texture(int w, int h)
{
  static GLuint texture = 0;
  static int made_w = 0, made_h = 0;
  if (texture && made_w == w && made_h == h) {
    return texture;
  }
  const Picture &picture = splash_picture();
  if (picture.w <= 0 || w <= 0 || h <= 0) {
    return 0;
  }
  std::vector<float> src(picture.rgba.size());
  for (size_t i = 0; i < src.size(); i++) {
    src[i] = float(picture.rgba[i]);
  }
  /* Across each row, then down each column (the rows made `w` wide are read with a stride of one pixel). */
  const std::vector<float> across = resample_axis(src, picture.w, 1, picture.w, picture.h, w);
  std::vector<float> turned(across.size());
  for (int y = 0; y < picture.h; y++) {
    for (int x = 0; x < w; x++) {
      std::copy_n(&across[(size_t(y) * size_t(w) + size_t(x)) * 4], 4, &turned[(size_t(x) * size_t(picture.h) + size_t(y)) * 4]);
    }
  }
  const std::vector<float> down = resample_axis(turned, picture.h, 1, picture.h, w, h);
  std::vector<uint8_t> rgba(size_t(w) * size_t(h) * 4);
  for (int x = 0; x < w; x++) {
    for (int y = 0; y < h; y++) {
      for (int c = 0; c < 4; c++) {
        rgba[(size_t(y) * size_t(w) + size_t(x)) * 4 + size_t(c)] =
            uint8_t(std::clamp(std::lround(down[(size_t(x) * size_t(h) + size_t(y)) * 4 + size_t(c)]), 0L, 255L));
      }
    }
  }
  if (!texture) {
    glGenTextures(1, &texture);
  }
  glBindTexture(GL_TEXTURE_2D, texture);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  made_w = w;
  made_h = h;
  return texture;
}

/* ---------------------------------------------------------------------------------
 * Drawing
 */

/* The splash's measures at 100%, as the mockup has them: 500 wide, the picture 500 by 250, two columns 210 wide. */
static constexpr float WIDTH = 500.0f;
static constexpr float ART_HEIGHT = 250.0f;
static constexpr float COLUMN_LEFT = 24.0f;
static constexpr float COLUMN_RIGHT = 264.0f;
static constexpr float COLUMN_WIDTH = 212.0f;
static constexpr float HEADING_GAP = 18.0f;
static constexpr float ROWS_GAP = 40.0f;
static constexpr float ROW = 21.0f;
static constexpr float SEPARATOR_GAP = 10.0f;
static constexpr float BOTTOM_GAP = 13.0f;
static constexpr float END_GAP = 15.0f;
/* Rounder than the windows' corners (UI_WINDOW_ROUNDING): a picture card, as the mockup draws it. */
static constexpr float ROUNDING = 12.0f;

/* A row: its icon, its words and its shortcut. True when clicked. */
static bool splash_row(const SplashRow &row, ImVec2 at, float u, const char *id)
{
  ImDrawList *dl = ImGui::GetWindowDrawList();
  ImGui::SetCursorScreenPos(at);
  ImGui::PushID(id);
  const bool clicked = ImGui::Selectable("##row", false, row.enabled ? 0 : ImGuiSelectableFlags_Disabled,
                                         ImVec2(COLUMN_WIDTH * u, ROW * u));
  const bool hovered = ImGui::IsItemHovered();
  ImGui::PopID();
  if (hovered && !row.file.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", row.file.c_str());
  }
  if (hovered && !row.tip.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", row.tip.c_str());
  }
  const float icon = std::floor(16.0f * u);
  const ImU32 icon_col = row.icon == "file_oanim"  ? ImU32(ui_col(UiColor::IconFile))
                         : row.icon == "heart"     ? ImU32(ui_col(UiColor::SplashHeart))
                         : row.enabled             ? ImU32(ui_col(UiColor::PopupIcon))
                                                   : ImU32(ui_col(UiColor::PopupIconOff));
  ui_icon_centered(dl, row.icon.c_str(), ImVec2(at.x + 14.0f * u, at.y + ROW * u * 0.5f), icon, icon_col);
  const float text_y = at.y + (ROW * u - ImGui::GetFontSize()) * 0.5f;
  dl->AddText(ImVec2(at.x + 30.0f * u, text_y),
              ImU32(ui_col(row.enabled ? UiColor::PopupText : UiColor::PopupOff)), row.label.c_str());
  if (!row.shortcut.empty()) {
    const float w = ImGui::CalcTextSize(row.shortcut.c_str()).x;
    dl->AddText(ImVec2(at.x + COLUMN_WIDTH * u - 8.0f * u - w, text_y), ImU32(ui_col(UiColor::PopupQuiet)),
                row.shortcut.c_str());
  }
  return clicked && row.enabled;
}

/* Where the splash goes beside Preferences: to its left if there is room, else to its right, else in the middle. */
static ImVec2 splash_beside_pos(ImVec2 size)
{
  const ImGuiViewport *viewport = ImGui::GetMainViewport();
  const ImVec2 lo = viewport->WorkPos, hi(lo.x + viewport->WorkSize.x, lo.y + viewport->WorkSize.y);
  ImVec2 at(lo.x + (viewport->WorkSize.x - size.x) * 0.5f, lo.y + (viewport->WorkSize.y - size.y) * 0.5f);
  if (const ImGuiWindow *prefs = ImGui::FindWindowByName("Preferences")) {
    const float gap = ImGui::GetStyle().ItemSpacing.x * 2.0f;
    at.y = std::clamp(prefs->Pos.y, lo.y, std::max(lo.y, hi.y - size.y));
    if (prefs->Pos.x - gap - size.x >= lo.x) {
      at.x = prefs->Pos.x - gap - size.x;
    }
    else if (prefs->Pos.x + prefs->Size.x + gap + size.x <= hi.x) {
      at.x = prefs->Pos.x + prefs->Size.x + gap;
    }
  }
  return ImVec2(std::round(at.x), std::round(at.y));
}

void splash_draw(Context &C, const char *version, bool beside)
{
  if (g_requested && !g_open) {
    g_requested = false;
    g_open = true;
  }
  if (!g_open) {
    return;
  }
  const float u = ImGui::GetFrameHeight() / ROW;
  const std::vector<std::string> recent = recent_files();
  const SplashItems items = splash_items(C, recent);
  const size_t rows = std::max<size_t>(items.start.size(), std::max<size_t>(items.recent.size(), 1));
  const float rows_top = ART_HEIGHT + ROWS_GAP;
  const float separator_y = rows_top + float(rows) * ROW + SEPARATOR_GAP;
  const float bottom_y = separator_y + BOTTOM_GAP;
  const float height = bottom_y + float((items.bottom.size() + 1) / 2) * ROW + END_GAP;

  const ImGuiViewport *viewport = ImGui::GetMainViewport();
  const ImVec2 size(std::round(WIDTH * u), std::round(height * u));
  const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar;
  /* Preferences opened or closed while it shows: the prompt let go of, or taken up again. */
  if (beside && ImGui::IsPopupOpen(SPLASH_POPUP)) {
    if (ImGui::BeginPopupModal(SPLASH_POPUP, nullptr, flags)) {
      ImGui::CloseCurrentPopup();
      ImGui::EndPopup();
    }
  }
  else if (!beside && !ImGui::IsPopupOpen(SPLASH_POPUP)) {
    ImGui::OpenPopup(SPLASH_POPUP);
  }
  const bool came_beside = beside && !g_beside;
  g_beside = beside;
  ImGui::SetNextWindowSize(size);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, std::round(ROUNDING * u));
  bool shown;
  if (beside) {
    /* A window of its own beside Preferences, moved where wanted (dragged by its empty parts), and in front when it
     * comes. Its ground the prompt's, solid. */
    ImGui::SetNextWindowPos(splash_beside_pos(size), came_beside ? ImGuiCond_Always : ImGuiCond_Appearing);
    if (came_beside) {
      ImGui::SetNextWindowFocus();
    }
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImU32(ui_col(UiColor::Popup)));
    shown = ImGui::Begin(SPLASH_WINDOW, nullptr, flags | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse);
    ImGui::PopStyleColor();
  }
  else {
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    /* No dimming: the new document stays seen behind it. Solid, not a menu's see-through ground: the editors behind
     * would show through its rows. */
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImU32(ui_col(UiColor::Popup)));
    shown = ImGui::BeginPopupModal(SPLASH_POPUP, nullptr, flags | ImGuiWindowFlags_NoMove);
    ImGui::PopStyleColor(2);
  }
  ImGui::PopStyleVar(2);
  if (!shown) {
    if (beside) {
      ImGui::End();
    }
    else {
      g_open = false;
    }
    return;
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 o = ImGui::GetWindowPos();
  g_rect[0] = o.x;
  g_rect[1] = o.y;
  g_rect[2] = ImGui::GetWindowWidth();
  g_rect[3] = ImGui::GetWindowHeight();
  const float rounding = ImGui::GetCurrentWindow()->WindowRounding;
  const int art_w = int(std::round(WIDTH * u)), art_h = int(std::round(ART_HEIGHT * u));
  /* Made at the screen's own pixels, two to a unit on a Retina screen: at one, it is enlarged and blurred. */
  const ImVec2 fb = ImGui::GetIO().DisplayFramebufferScale;
  g_art_pixels = int(std::lround(float(art_w) * std::max(1.0f, fb.x)));
  if (const GLuint texture = splash_texture(g_art_pixels, int(std::lround(float(art_h) * std::max(1.0f, fb.y))))) {
    dl->AddImageRounded(ImTextureRef(ImTextureID(intptr_t(texture))), o, ImVec2(o.x + float(art_w), o.y + float(art_h)),
                        ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, rounding, ImDrawFlags_RoundCornersTop);
  }
  if (version && version[0]) {
    const float w = ImGui::CalcTextSize(version).x;
    dl->AddText(ImVec2(o.x + (WIDTH - 16.0f) * u - w, o.y + 10.0f * u), ImU32(ui_col(UiColor::SplashVersion)),
                version);
  }

  const float heading_y = o.y + (ART_HEIGHT + HEADING_GAP) * u;
  dl->AddText(ImVec2(o.x + (COLUMN_LEFT + 6.0f) * u, heading_y), ImU32(ui_col(UiColor::PopupQuiet)), "Start");
  dl->AddText(ImVec2(o.x + (COLUMN_RIGHT + 6.0f) * u, heading_y), ImU32(ui_col(UiColor::PopupQuiet)), "Recent Files");

  /* What was picked runs after the splash is closed, so a prompt or file dialog it opens comes up on its own. */
  const SplashRow *picked = nullptr;
  bool more = false;
  auto column = [&](const std::vector<SplashRow> &list, float x, const char *id) {
    for (size_t i = 0; i < list.size(); i++) {
      const std::string row_id = std::string(id) + std::to_string(i);
      if (splash_row(list[i], ImVec2(o.x + x * u, o.y + (rows_top + float(i) * ROW) * u), u, row_id.c_str())) {
        if (list[i].label == "More..." && list[i].op.empty()) {
          more = true;
        }
        else {
          picked = &list[i];
        }
      }
    }
  };
  column(items.start, COLUMN_LEFT, "start");
  if (items.recent.empty()) {
    dl->AddText(ImVec2(o.x + (COLUMN_RIGHT + 6.0f) * u, o.y + rows_top * u + (ROW * u - ImGui::GetFontSize()) * 0.5f),
                ImU32(ui_col(UiColor::PopupOff)), "No recent files");
  }
  column(items.recent, COLUMN_RIGHT, "recent");
  dl->AddRectFilled(ImVec2(o.x + COLUMN_LEFT * u, o.y + separator_y * u),
                    ImVec2(o.x + (WIDTH - COLUMN_LEFT) * u, o.y + separator_y * u + std::max(1.0f, std::floor(u))),
                    ImU32(ui_col(UiColor::SplashSeparator)));
  for (size_t i = 0; i < items.bottom.size(); i++) {
    const std::string row_id = "bottom" + std::to_string(i);
    /* Two to a row, left then right. */
    const ImVec2 at(o.x + (i % 2 == 0 ? COLUMN_LEFT : COLUMN_RIGHT) * u, o.y + (bottom_y + float(i / 2) * ROW) * u);
    if (splash_row(items.bottom[i], at, u, row_id.c_str()))
    {
      picked = &items.bottom[i];
    }
  }

  /* More...: every recent file, as File > Open Recent lists them. */
  std::string more_file;
  if (more) {
    ImGui::OpenPopup(SPLASH_MORE);
  }
  if (ImGui::BeginPopup(SPLASH_MORE)) {
    for (const std::string &file : recent) {
      const fs::path path(std::u8string(file.begin(), file.end()));
      const std::u8string name = path.filename().u8string();
      if (ImGui::MenuItem(std::string(name.begin(), name.end()).c_str())) {
        more_file = file;
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("%s", file.c_str());
      }
    }
    ImGui::EndPopup();
  }

  /* A click outside it (not in its More... list), or Escape, closes it. Beside Preferences a click outside is
   * Preferences' (its colours being changed), and Escape only while the splash has the keyboard. */
  const ImVec2 shown_size = ImGui::GetWindowSize();
  const bool outside = !beside && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsPopupOpen(SPLASH_MORE) &&
                       !ImGui::IsMouseHoveringRect(o, ImVec2(o.x + shown_size.x, o.y + shown_size.y), false);
  const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsPopupOpen(SPLASH_MORE) &&
                      (!beside || ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows));
  const SplashRow chosen = picked ? *picked : SplashRow();
  const bool close = (picked && !picked->stays) || !more_file.empty() || outside || escape;
  if (close) {
    if (!beside) {
      ImGui::CloseCurrentPopup();
    }
    g_open = false;
  }
  if (beside) {
    ImGui::End();
  }
  else {
    ImGui::EndPopup();
  }

  if (!more_file.empty()) {
    operator_call(C, "wm.open_mainfile", {{"filepath", more_file}});
  }
  else if (picked) {
    if (!chosen.url.empty()) {
      SDL_OpenURL(chosen.url.c_str());
    }
    else if (!chosen.file.empty()) {
      operator_call(C, chosen.op, {{"filepath", chosen.file}});
    }
    else if (!chosen.op.empty()) {
      operator_call(C, chosen.op);
    }
  }
}

}  // namespace oanim
