#include "wm/app.hh"

#include "anim/animation.hh"
#include "anim/edit_pose.hh"
#include "anim/dynamics.hh"
#include "anim/motion_path.hh"
#include "editors/header_row.hh"
#include "editors/text_panel.hh"
#include "editors/text_tool.hh"
#include "editors/switch_thumbnails.hh"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl3.h"
#include "imgui_internal.h"

#include "assets/brush_import.hh"
#include "assets/asset_library.hh"
#include "assets/brushes.hh"
#include "core/crash.hh"
#include "core/log.hh"
#include "data/layer_mirror.hh"
#include "wm/clipboard_image.hh"
#include "wm/cursor.hh"
#include "wm/system_contrast.hh"
#include "wm/input_log.hh"
#include "wm/ipad_link.hh"
#include "wm/mac_keys.hh"
#include "wm/ipad_server.hh"
#include "wm/pen_input.hh"
#include "wm/pen_wintab.hh"
#include "wm/bug_report.hh"
#include "wm/splash.hh"
#include "wm/trackpad.hh"
#include "wm/window_order.hh"
#include "data/camera.hh"
#include "data/media_layer.hh"
#include "assets/brush_pack.hh"
#include "assets/brush_presets.hh"
#include "editors/brush_editor.hh"
#include "editors/color_picker.hh"
#include "editors/editors.hh"
#include "editors/operator_search.hh"
#include "editors/preferences_window.hh"
#include "editors/raster_select.hh"
#include "ui/colour_sample.hh"
#include "ui/icons.hh"
#include "media/audio.hh"
#include "media/media.hh"
#include "editors/ui.hh"
#include "gpu/gpu_device.hh"
#include "ops/builtin_ops.hh"
#include "anim/edit_frame_zero.hh"
#include "editors/brush_pack_window.hh"
#include "ops/brush_pack_ops.hh"
#include "ops/edit_ops.hh"
#include "ops/file_ops.hh"
#include "ops/user_settings.hh"
#include "ops/media_ops.hh"
#include "ops/pose_library.hh"
#include "ops/gradient_ops.hh"
#include "ops/shape_tree_ops.hh"
#include "ops/text_ops.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "python/py_runtime.hh"
#include "text/text_layer.hh"
#include "ui/theme.hh"
#include "wm/event_system.hh"
#include "wm/file_dialog.hh"
#include "wm/file_drop.hh"
#include "wm/keymap.hh"
#include "wm/remote.hh"
#include "wm/render_animation.hh"
#include "core/app_files.hh"
#include "core/profile.hh"
#include "ui/ui_colors.hh"

namespace oanim {

/* SDL key names to the keymap's event type names ("Space" -> "SPACE", "A" -> "A"). */
static std::string key_type_from_sdl(SDL_Keycode key)
{
  static const std::pair<const char *, const char *> renames[] = {
      {"Space", "SPACE"},       {"Escape", "ESC"},          {"Return", "RET"},         {"Delete", "DEL"},
      {"Backspace", "BACK_SPACE"}, {"Tab", "TAB"},           {"PageUp", "PAGE_UP"},     {"PageDown", "PAGE_DOWN"},
      {"Left", "LEFT_ARROW"},   {"Right", "RIGHT_ARROW"},   {"Up", "UP_ARROW"},        {"Down", "DOWN_ARROW"},
      {"]", "RIGHT_BRACKET"},   {"[", "LEFT_BRACKET"},      {"}", "RIGHT_BRACKET"},    {"{", "LEFT_BRACKET"},
      {"/", "SLASH"},           {"?", "SLASH"},             {"Keypad /", "NUMPAD_SLASH"},
      {"Keypad 0", "NUMPAD_0"},
      {".", "PERIOD"},          {"Keypad .", "NUMPAD_PERIOD"},
      {"`", "ACCENT_GRAVE"},    {"~", "ACCENT_GRAVE"},      {"=", "EQUAL"},            {"+", "EQUAL"},
      {"-", "MINUS"},           {"Keypad +", "NUMPAD_PLUS"}, {"Keypad -", "NUMPAD_MINUS"},
  };
  std::string name = SDL_GetKeyName(key);
  for (const auto &[sdl_name, key_name] : renames) {
    if (name == sdl_name) {
      return key_name;
    }
  }
  for (char &c : name) {
    c = (c == ' ') ? '_' : char(std::toupper(static_cast<unsigned char>(c)));
  }
  return name;
}

/* Preferences read or changed wholesale (Revert, Load, Load Factory, the window's undo): what lives outside them
 * follows. The interface (scale, theme, keymaps) is put right at the next frame. */
static bool g_preferences_ui_pending = true;
static void preferences_applied()
{
  const Preferences &prefs = preferences();
  new_layers_key_whole_drawing() = prefs.new_key_whole_drawing;
  UndoStack::steps_max() = size_t(std::clamp(prefs.undo_steps, 1, 256));
  g_preferences_ui_pending = true;
}

int App::run(const LaunchOptions &options)
{
  wm_.background = options.background;
  /* Tests run without the user's preferences (and never change them). */
  preferences_set_persistent(!options.background);
  preferences_on_change(&preferences_applied);
  /* A crash writes a report (a minidump and a readable call stack) to %LOCALAPPDATA%\OpenAnimate\crashes;
   * tests never write to the user's folder. */
  if (!options.background) {
    crash_handler_install(crash_dir());
    /* This version's own settings folder, before anything reads it. */
    settings_dir_prepare();
  }
  preferences_load();
  /* Tests save over their own files again and again: no earlier versions beside them unless a test asks. */
  if (options.background) {
    preferences().save_versions = 0;
  }
  media_init();
  ctx_.document = &doc_;
  /* What the Motion Path tool asks of its drawings every frame, kept between frames (never for copies). */
  motion_path_live_document(&doc_);
  ctx_.undo = &undo_;
  ctx_.wm = &wm_;
  /* X mirror editing: new geometry, and a shape's look, are mirrored too, whatever made them. */
  undo_.before_push = [](Document &doc, const std::function<const Document &()> &previous_state, void *) {
    const std::vector<const Layer *> layers = document_layers_flat(doc);
    if (std::any_of(layers.begin(), layers.end(), [](const Layer *l) { return l->mirror_x; })) {
      const Document &previous = previous_state();
      document_mirror_layer_names(doc, previous);
      document_mirror_new_geometry(doc, previous, edits_go_into_setup(doc));
      document_mirror_looks(doc, previous);
      document_mirror_layer_order(doc, previous);
    }
  };
  /* A new document starts with one vector layer to draw on. */
  doc_ = document_new();
  animation_evaluate(doc_, doc_.frame_current);
  undo_.reset(doc_);
  wm_.saved_change = wm_.autosaved_change = undo_.change_count();

  builtin_operators_register();
  layer_operators_register();
  layer_clipboard_operators_register();
  pose_clipboard_operators_register();
  pose_library_operators_register();
  vector_operators_register();
  viewport_operators_register();
  asset_operators_register();
  brush_pack_operators_register();
  anim_operators_register();
  motion_path_operators_register();
  draw_order_operators_register();
  mask_operators_register();
  material_operators_register();
  annotation_operators_register();
  driver_operators_register();
  rig_operators_register();
  sculpt_operators_register();
  draw_operators_register();
  raster_select_operators_register();
  raster_transform_operators_register();
  raster_warp_operators_register();
  layer_convert_operators_register();
  frame_operators_register();
  ipad_operators_register();
  file_operators_register();
  media_operators_register();
  text_operators_register();
  gradient_operators_register();
  shape_tree_operators_register();
  draw_tool_start(wm_.tool_settings);

  /* Python starts before any file opens: the .fla and .xfl importers are Python.
   * Its scripts are next to the executable in a packaged copy, in the source tree while developing. */
  bool ok = python::init(app_file("scripts", "scripts"), &ctx_);
  /* The keymap the scripts made is the app's own; Preferences' changes go over it. */
  keymaps().mark_defaults();
  if (!preferences().keymap_changes.empty()) {
    keymaps().changes_load(preferences().keymap_changes);
  }
  /* The file opens before the scripts given with it, so they work on it. */
  const bool brushes_given = !options.open_file.empty() && !options.background &&
                             !options.open_file.ends_with(".oanim") && brush_file_is(options.open_file);
  if (brushes_given) {
    /* A brush pack opened with the app: its brushes are offered once the window's up. */
    brush_file_dropped(options.open_file, -1.0f, -1.0f);
  }
  ok = (options.open_file.empty() || brushes_given || document_open(ctx_, options.open_file)) && ok;
  /* Started without a file or a script: the new General document, and the splash over it (File > Recover > Last
   * Session, or the splash's Recover Last Session, brings back what was open at quitting). */
  if (options.open_file.empty() && options.python_files.empty() && options.python_exprs.empty() && !options.background) {
    splash_request();
  }
  report_hint_allowed_ = options.python_files.empty() && options.python_exprs.empty() && !options.background;

  for (const std::string &file : options.python_files) {
    ok = python::run_file(std::filesystem::path(reinterpret_cast<const char8_t *>(file.c_str()))) && ok;
  }
  for (const std::string &expr : options.python_exprs) {
    ok = python::run_string(expr) && ok;
  }

  if (options.background) {
    remote_stop();
    ipad_server_stop();
    python::shutdown();
    media_shutdown();
    return ok ? 0 : 1;
  }

  if (!window_init()) {
    python::shutdown();
    media_shutdown();
    return 1;
  }
  if (!audio_open()) {
    report(ReportType::Warning, std::string("No sound: ") + SDL_GetError(), false);
  }
  if (preferences().remote_control) {
    remote_start(preferences().remote_port);
  }
  /* The last session crashed: say where its report is. */
  if (const std::string crashed = crash_report_unseen(crash_dir()); !crashed.empty()) {
    report(ReportType::Warning, "Open Animate crashed last time. Its crash report is " + crashed);
    /* Offered once the splash and any prompt are closed (draw_ui). */
    if (preferences().ask_after_crash) {
      bug_report_crash_offer(crashed);
    }
  }
  main_loop();
  /* Requests still waiting run Python: stop before it does. */
  remote_stop();
  ipad_server_stop();
  autosave_quit(ctx_);
  audio_close();
  window_exit();
  python::shutdown();
  media_shutdown();
  return 0;
}

/* The scale of the display the window is on. */
static float display_scale_read(SDL_Window *window)
{
  float scale = SDL_GetWindowDisplayScale(window);
#ifdef __APPLE__
  /* A Mac's window is measured in points, each several pixels on a sharp display (ImGui's framebuffer scale), so
   * everything is the right size there already: only what is left over scales it. */
  if (const float density = SDL_GetWindowPixelDensity(window); density > 0.0f) {
    scale /= density;
  }
#endif
  /* (0 where it can't be told.) */
  return scale > 0.0f ? std::clamp(scale, 0.5f, 3.0f) : 1.0f;
}

/* The interface `ratio` times the size it was: the areas beside the viewport and the windows floating over them as much
 * bigger, so what is in them fits as it did, the windows kept within the app's own. */
static void interface_rescaled(float ratio)
{
  ImGuiContext &g = *GImGui;
  for (const ImGuiStoragePair &pair : g.DockContext.Nodes.Data) {
    if (ImGuiDockNode *node = static_cast<ImGuiDockNode *>(pair.val_p)) {
      node->SizeRef = ImVec2(node->SizeRef.x * ratio, node->SizeRef.y * ratio);
    }
  }
  const ImVec2 room = g.IO.DisplaySize;
  for (ImGuiWindow *window : g.Windows) {
    if ((window->Flags & (ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip |
                          ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize)) ||
        window->DockIsActive)
    {
      continue;
    }
    const ImVec2 size(std::floor(std::min(window->SizeFull.x * ratio, room.x)),
                      std::floor(std::min(window->SizeFull.y * ratio, room.y)));
    window->Pos = ImVec2(std::floor(std::clamp(window->Pos.x * ratio, 0.0f, room.x - size.x)),
                         std::floor(std::clamp(window->Pos.y * ratio, 0.0f, room.y - size.y)));
    window->SizeFull = size;
    if (!window->Collapsed) {
      window->Size = size;
    }
  }
  brush_window_rescaled(ratio);
}

bool App::window_init()
{
  /* The first click on the window while another app is focused still counts. */
  SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
#ifdef __APPLE__
  /* A trackpad's scroll rolls on after the fingers lift (wm/trackpad_mac.mm): SDL turns that off for the whole app
   * unless told before it starts. */
  SDL_SetHint(SDL_HINT_MAC_SCROLL_MOMENTUM, "1");
#endif
#ifndef _WIN32
  app_identity_set();
#endif
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    report(ReportType::Error, std::string("Could not start SDL: ") + SDL_GetError());
    return false;
  }

  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

  window_ = SDL_CreateWindow("Open Animate", 1600, 900,
                             SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                                 SDL_WINDOW_HIDDEN);
  if (!window_) {
    report(ReportType::Error, std::string("Could not create the window: ") + SDL_GetError());
    return false;
  }
  /* OpenGL 4.5 where the driver has it (compute shaders, multi-draw, direct state access for the renderer's newer
   * paths); 3.3 otherwise, everything the renderer needs at the least. */
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 5);
  gl_context_ = SDL_GL_CreateContext(window_);
  if (!gl_context_) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    gl_context_ = SDL_GL_CreateContext(window_);
  }
  if (!gl_context_) {
    report(ReportType::Error, std::string("Could not create an OpenGL 3.3 context: ") + SDL_GetError());
    return false;
  }
#ifdef __linux__
  window_icon_set(window_);
#endif
#ifdef __APPLE__
  trackpad_watch(SDL_GetPointerProperty(SDL_GetWindowProperties(window_), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr));
#endif
  SDL_GL_MakeCurrent(window_, gl_context_);
  SDL_GL_SetSwapInterval(1);
  {
    GLint major = 0, minor = 0, samples = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    glGetIntegerv(GL_MAX_SAMPLES, &samples);
    const char *renderer = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
    /* What a bug report says of this computer: the card, and the driver in OpenGL's version string. */
    const char *gl_version = reinterpret_cast<const char *>(glGetString(GL_VERSION));
    bug_report_system_set(app_version(), std::string(renderer ? renderer : "Unknown graphics card") +
                                             (gl_version ? std::string(", OpenGL ") + gl_version : std::string()));
    report(ReportType::Info,
           "OpenGL " + std::to_string(major) + "." + std::to_string(minor) + " on " + (renderer ? renderer : "?") +
               ", up to " + std::to_string(samples) + " samples a pixel",
           false);
  }

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  /* Number fields: a click without dragging starts typing, a drag changes the value. */
  io.ConfigDragClickToInputText = true;
#ifndef OANIM_DEV_WARNINGS
  /* Its notes over the window about mistakes in the code (the CMake option of that name shows them). */
  io.ConfigDebugHighlightIdConflicts = false;
  io.ConfigErrorRecoveryEnableTooltip = false;
#endif
  /* Layouts are the files' (screen_apply). */
  io.IniFilename = nullptr;
#ifdef __APPLE__
  /* Cmd is made Ctrl for the whole app in the main loop, ImGui included; it would swap the two on a Mac. */
  io.ConfigMacOSXBehaviors = false;
#endif
  /* Ctrl Tab is the keymap's (the tool pie), not ImGui's window switcher. */
  GImGui->ConfigNavWindowingKeyNext = 0;
  GImGui->ConfigNavWindowingKeyPrev = 0;

  /* Start at the display's scale (150% on many Windows laptops), times Preferences' Resolution Scale. */
  wm_.display_scale = display_scale_read(window_);
  wm_.ui_scale = std::clamp(wm_.display_scale * preferences().ui_scale, 0.5f, 4.0f);
  wm_.ui_scale_changed = true;
  /* Follow System: the preset for Windows' mode as it is now. */
  if (SDL_GetSystemTheme() != SDL_SYSTEM_THEME_UNKNOWN &&
      theme_follow_system_apply(SDL_GetSystemTheme() == SDL_SYSTEM_THEME_DARK))
  {
    preferences_save();
  }
  /* Follow Contrast Themes: Windows' contrast theme, if one is on. */
  if (SystemContrast sys; system_contrast_read(&sys) && theme_follow_contrast_apply(sys)) {
    preferences_save();
  }
  theme_load_fonts();

  ImGui_ImplSDL3_InitForOpenGL(window_, gl_context_);
  ImGui_ImplOpenGL3_Init("#version 330");

  workspaces_ = workspaces_default();
  wm_.workspace_count = int(workspaces_.size());

  /* Files dragged in from Explorer are known while still being dragged, for the editors to preview. */
  file_drop_install(window_);
  pen_input_install(window_);
  pen_input_set_api(TabletApi(preferences().tablet_api));

  update_window_title();
#pragma warning(suppress : 4996)
  const bool private_window = std::getenv("OANIM_PRIVATE_WINDOW") != nullptr;
  if (private_window) {
    /* A private copy (tests, checks: tools/remote/oa_remote.py's private_env) opens on the leftmost monitor, filling
     * it, and leaves the focus where the user is working; their own app keeps the main monitor. Filled rather than
     * maximized: Windows maximizes a window only by activating it. */
    int count = 0;
    SDL_DisplayID *displays = SDL_GetDisplays(&count);
    SDL_Rect left{};
    bool found = false;
    for (int i = 0; i < count; i++) {
      SDL_Rect r;
      if (SDL_GetDisplayUsableBounds(displays[i], &r) && (!found || r.x < left.x)) {
        left = r;
        found = true;
      }
    }
    SDL_free(displays);
    if (found && count > 1) {
      int top = 0, l = 0, bottom = 0, right = 0;
      SDL_GetWindowBordersSize(window_, &top, &l, &bottom, &right);
      SDL_SetWindowPosition(window_, left.x + l, left.y + top);
      SDL_SetWindowSize(window_, left.w - l - right, left.h - top - bottom);
    }
    SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
  }
  else {
    SDL_MaximizeWindow(window_);
  }
  SDL_ShowWindow(window_);
  if (private_window) {
    /* Behind all the user's other windows, not only unfocused (shown, a window goes on top of them). */
    if (void *hwnd = SDL_GetPointerProperty(SDL_GetWindowProperties(window_), SDL_PROP_WINDOW_WIN32_HWND_POINTER,
                                            nullptr))
    {
      window_send_to_back(hwnd);
    }
  }
  report(ReportType::Info, std::string("Open Animate ") + app_version() + " started", false);
  return true;
}

void App::window_exit()
{
  /* The viewports' renderers freed on their context; any other renderer (held in a static) goes at exit, after the
   * context, and frees nothing (gpu::gl_context_destroyed). */
  if (gl_context_) {
    SDL_GL_MakeCurrent(window_, gl_context_);
    viewport_renderers_free();
    render_animation_free();
  }
  if (ImGui::GetCurrentContext()) {
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
  }
  if (gl_context_) {
    SDL_GL_DestroyContext(gl_context_);
    gpu::gl_context_destroyed();
  }
  if (window_) {
    SDL_DestroyWindow(window_);
  }
  SDL_Quit();
}

/* A number field being scrubbed grabs the mouse: the cursor hidden, only its motion
 * read (no screen edge to run into), then shown again where the drag began. A script's simulated mouse
 * drives the field directly instead. */
void App::update_number_grab()
{
  float back_x = 0.0f, back_y = 0.0f;
  const bool want = ui_number_grab_wanted(&back_x, &back_y) && !wm_.mouse_simulating;
  if (want == number_grab_) {
    return;
  }
  if (want) {
    /* The pointer's own speed and acceleration, so a scrub feels like moving the cursor. */
    SDL_SetHint(SDL_HINT_MOUSE_RELATIVE_SYSTEM_SCALE, "1");
    number_grab_ = SDL_SetWindowRelativeMouseMode(window_, true);
    ui_number_grab_set_active(number_grab_);
    return;
  }
  SDL_SetWindowRelativeMouseMode(window_, false);
  SDL_WarpMouseInWindow(window_, back_x, back_y);
  ImGui::GetIO().AddMousePosEvent(back_x, back_y);
  number_grab_ = false;
  ui_number_grab_set_active(false);
}

void App::update_cursor_wrap()
{
  const CursorGrab want = cursor_grab_take();
  /* A pen is where it points (nothing is grabbed for a tablet), and a script's mouse goes where it says. */
  const bool on = want.on && preferences().continuous_grab && !pointer_.pen && !wm_.mouse_simulating && !number_grab_;
  if (on) {
    if (!wrap_.active) {
      wrap_ = {};
      wrap_.active = true;
    }
    wrap_.lo_x = want.lo_x;
    wrap_.lo_y = want.lo_y;
    wrap_.hi_x = want.hi_x;
    wrap_.hi_y = want.hi_y;
    return;
  }
  if (!wrap_.active) {
    return;
  }
  /* Let go: ImGui's mouse back where the cursor is (the cursor left where it went round to). */
  if (wrap_.ox != 0.0f || wrap_.oy != 0.0f) {
    float x = 0.0f, y = 0.0f;
    SDL_GetMouseState(&x, &y);
    ImGui::GetIO().AddMousePosEvent(x, y);
  }
  wrap_ = {};
}

bool App::cursor_wrap_motion(SDL_Event &event)
{
  const float x = event.motion.x, y = event.motion.y;
  const float wx = cursor_wrap(x, wrap_.lo_x, wrap_.hi_x), wy = cursor_wrap(y, wrap_.lo_y, wrap_.hi_y);
  if (wx != x || wy != y) {
    const uint64_t now = SDL_GetTicksNS();
    /* Moves the system queued before the last wrap still read from before it: taken as going round again, the
     * mouse would jump a whole editor. */
    if (wrap_.warped_ns != 0 && now - wrap_.warped_ns < 60'000'000ull) {
      return false;
    }
    wrap_.ox += x - wx;
    wrap_.oy += y - wy;
    wrap_.warped_ns = now;
    SDL_WarpMouseInWindow(window_, wx, wy);
  }
  else {
    event.motion.x = x + wrap_.ox;
    event.motion.y = y + wrap_.oy;
    return true;
  }
  event.motion.x = wx + wrap_.ox;
  event.motion.y = wy + wrap_.oy;
  return true;
}

/* SDL's mouse, pen and focus events, for the input log (wm/input_log.hh). */
static void log_event(const SDL_Event &e)
{
  switch (e.type) {
    case SDL_EVENT_MOUSE_MOTION:
      input_log_add("SDL_MOUSE_MOTION", e.motion.which, e.motion.x, e.motion.y, 0, e.motion.state);
      break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
      input_log_add(e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? "SDL_MOUSE_DOWN" : "SDL_MOUSE_UP", e.button.which,
                    e.button.x, e.button.y, e.button.button, 0);
      break;
    case SDL_EVENT_PEN_MOTION:
      input_log_add("SDL_PEN_MOTION", e.pmotion.which, e.pmotion.x, e.pmotion.y, 0, e.pmotion.pen_state);
      break;
    case SDL_EVENT_PEN_DOWN:
    case SDL_EVENT_PEN_UP:
      input_log_add(e.type == SDL_EVENT_PEN_DOWN ? "SDL_PEN_DOWN" : "SDL_PEN_UP", e.ptouch.which, e.ptouch.x,
                    e.ptouch.y, e.ptouch.eraser ? 1 : 0, e.ptouch.pen_state);
      break;
    case SDL_EVENT_PEN_PROXIMITY_IN:
    case SDL_EVENT_PEN_PROXIMITY_OUT:
      input_log_add(e.type == SDL_EVENT_PEN_PROXIMITY_IN ? "SDL_PEN_NEAR" : "SDL_PEN_AWAY", e.pproximity.which, 0.0f,
                    0.0f, 0, 0);
      break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WINDOW_MOUSE_ENTER:
    case SDL_EVENT_WINDOW_MOUSE_LEAVE: {
      const char *what = e.type == SDL_EVENT_WINDOW_FOCUS_GAINED ? "SDL_FOCUS"
                         : e.type == SDL_EVENT_WINDOW_FOCUS_LOST ? "SDL_UNFOCUS"
                         : e.type == SDL_EVENT_WINDOW_MOUSE_ENTER ? "SDL_ENTER"
                                                                  : "SDL_LEAVE";
      input_log_add(what, 0, 0.0f, 0.0f, 0, 0);
      break;
    }
    default:
      break;
  }
}

void App::focus_lost_give()
{
  focus_lost_held_ = false;
  ImGui_ImplSDL3_ProcessEvent(&focus_lost_);
  handle_event(focus_lost_);
}

bool App::drop_waits() const
{
  return wm_.modal_running || viewport_drag_active() || ImGui::IsAnyMouseDown();
}

bool App::typing_ends_for(const SDL_Event &event) const
{
  /* A field typed in, a text layer's words too (the script editor is typed in for as long as it is open, and saves as it
   * is). */
  const ImGuiContext &g = *GImGui;
  if (g.ActiveId == 0 || g.InputTextState.ID != g.ActiveId ||
      ((g.InputTextState.Flags & ImGuiInputTextFlags_Multiline) && !properties_words_typed()))
  {
    return false;
  }
  switch (event.type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_DROP_FILE:
      return true;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
      return event.window.windowID == SDL_GetWindowID(window_);
    case SDL_EVENT_KEY_DOWN: {
      const SDL_Keymod mod = event.key.mod;
      return wm_key_past_typing(ctx_, {key_type_from_sdl(event.key.key), (mod & SDL_KMOD_CTRL) != 0,
                                       (mod & SDL_KMOD_SHIFT) != 0, (mod & SDL_KMOD_ALT) != 0});
    }
    default:
      return false;
  }
}

bool App::click_arriving() const
{
  for (const ImGuiInputEvent &e : GImGui->InputEventsQueue) {
    if (e.Type == ImGuiInputEventType_MouseButton) {
      return true;
    }
  }
  for (const WindowManager::SimulatedMouse &m : wm_.mouse_simulated) {
    if (m.button >= 0) {
      return true;
    }
  }
  return false;
}

std::vector<ImGuiInputEvent> App::press_waits_for_typing()
{
  ImGuiContext &g = *GImGui;
  ImVector<ImGuiInputEvent> &queue = g.InputEventsQueue;
  int at = 0;
  while (at < queue.Size && !(queue[at].Type == ImGuiInputEventType_MouseButton && queue[at].MouseButton.Down)) {
    at++;
  }
  if (at == queue.Size || queue[at].EventId == typing_passed_press_) {
    return {};
  }
  const ImGuiID press = queue[at].EventId;
  /* (The script editor is typed in for as long as it is open.) On the canvas too, drawn before its header: a line drawn
   * right after its Size is typed has that size. (It loses nothing: a pen's line has every sample since it touched.) */
  const bool lines = (g.InputTextState.Flags & ImGuiInputTextFlags_Multiline) != 0;
  /* (A number field dragged after it was typed in is not: a right click there gives the drag up.) */
  const bool typing = g.ActiveId != 0 && g.InputTextState.ID == g.ActiveId && !ui_number_dragged() &&
                      (!lines || properties_words_typed());
  if (typing_ended_press_ == press || !typing) {
    typing_passed_press_ = press;
    return {};
  }
  /* What was typed before the press goes in first, and the frame drawn with the mouse there says what is under it. */
  if (at == 0) {
    if (g.HoveredId == g.ActiveId || (lines && g.HoveredWindow == g.ActiveIdWindow)) {
      typing_passed_press_ = press;
      return {};
    }
    ImGui::ClearActiveID();
    typing_ended_press_ = press;
  }
  std::vector<ImGuiInputEvent> held(queue.Data + at, queue.Data + queue.Size);
  queue.resize(at);
  return held;
}

void App::main_loop()
{
  while (!wm_.quit_requested) {
    SDL_Event event;
    /* Keys held for a click that has now reached the tools, in the order they came. */
    if (!held_keys_.empty() && !click_arriving()) {
      const std::vector<SDL_Event> keys = std::move(held_keys_);
      held_keys_.clear();
      for (const SDL_Event &key : keys) {
        handle_event(key);
      }
    }
    update_cursor_wrap();
    /* A lost focus waiting for what was held to be let go of, and files dropped while something was being moved. */
    if (focus_lost_held_ && !ImGui::GetIO().MouseDown[0]) {
      focus_lost_give();
    }
    if (!held_drops_.empty() && !drop_waits()) {
      const std::vector<HeldDrop> drops = std::exchange(held_drops_, {});
      for (const HeldDrop &drop : drops) {
        SDL_Event e = drop.event;
        e.drop.data = drop.path.c_str();
        handle_event(e);
      }
    }
    /* What waited for a name being typed to be finished. */
    if (!typing_waits_.empty() && ImGui::GetFrameCount() > typing_ended_) {
      const std::vector<HeldDrop> waited = std::exchange(typing_waits_, {});
      for (const HeldDrop &held : waited) {
        SDL_Event e = held.event;
        if (e.type == SDL_EVENT_DROP_FILE) {
          e.drop.data = held.path.c_str();
        }
        handle_event(e);
      }
    }
    while (SDL_PollEvent(&event)) {
#ifdef __APPLE__
      if ((event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) && !mac_key_event(event.key)) {
        continue;
      }
#endif
      if (input_log_on()) {
        log_event(event);
      }
      if (number_grab_ && event.type == SDL_EVENT_MOUSE_MOTION) {
        /* A scrub reads how far the mouse goes; the hidden cursor stays where it was for ImGui. */
        ui_number_grab_motion(event.motion.xrel, event.motion.yrel);
        continue;
      }
      /* The pen's moves (and the mouse moves SDL makes of them) make it the pointer; a mouse move to where the pen
       * left the system cursor is that cursor reported (as the pen lifts or leaves), not the mouse: dropped, or the
       * cursor would flash there (wm/pointer_track.hh). */
      if (event.type == SDL_EVENT_PEN_MOTION || event.type == SDL_EVENT_PEN_DOWN || event.type == SDL_EVENT_PEN_UP ||
          (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.which == SDL_PEN_MOUSEID))
      {
        const float x = event.type == SDL_EVENT_PEN_MOTION     ? event.pmotion.x
                        : event.type == SDL_EVENT_MOUSE_MOTION ? event.motion.x
                                                               : event.ptouch.x;
        const float y = event.type == SDL_EVENT_PEN_MOTION     ? event.pmotion.y
                        : event.type == SDL_EVENT_MOUSE_MOTION ? event.motion.y
                                                               : event.ptouch.y;
        float gx = 0.0f, gy = 0.0f;
        int wx = 0, wy = 0;
        SDL_GetGlobalMouseState(&gx, &gy);
        SDL_GetWindowPosition(window_, &wx, &wy);
        pointer_pen_moved(pointer_, x, y, gx - float(wx), gy - float(wy));
      }
      else if (event.type == SDL_EVENT_MOUSE_MOTION && !pointer_mouse_moved(pointer_, event.motion.x, event.motion.y)) {
        input_log_add("DROPPED_STRAY", event.motion.which, event.motion.x, event.motion.y, 0, 0, true);
        continue;
      }
      if (wrap_.active && event.type == SDL_EVENT_MOUSE_MOTION && event.motion.which != SDL_PEN_MOUSEID &&
          !cursor_wrap_motion(event))
      {
        input_log_add("DROPPED_BEFORE_WRAP", event.motion.which, event.motion.x, event.motion.y, 0, 0, true);
        continue;
      }
      /* A release while the pen is down is SDL's check of the mouse's buttons letting go of the pen's: held back
       * until the pen lifts (wm/pointer_track.hh). */
      if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && !pointer_button_up(pointer_)) {
        input_log_add("HELD_RELEASE", event.button.which, event.button.x, event.button.y, event.button.button, 0, true);
        release_held_ = event;
        continue;
      }
      if (event.type == SDL_EVENT_DROP_FILE && event.drop.data && drop_waits()) {
        held_drops_.push_back({event, event.drop.data});
        continue;
      }
      /* The window losing focus with the button held (another window coming up mid-drag) lets go of it where the
       * mouse is, as its real release may never come. ImGui forgets the mouse's place and its buttons as it hears of
       * the focus, so it hears only once the release has been seen: every tool then ends as on any release. */
      if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED && focus_lost_held_) {
        focus_lost_give();
      }
      if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST && !focus_lost_held_ && ImGui::GetIO().MouseDown[0]) {
        pointer_pen_touch(pointer_, false);
        SDL_Event release{};
        release.type = SDL_EVENT_MOUSE_BUTTON_UP;
        release.button.windowID = event.window.windowID;
        release.button.button = SDL_BUTTON_LEFT;
        release.button.x = ImGui::GetIO().MousePos.x;
        release.button.y = ImGui::GetIO().MousePos.y;
        ImGui_ImplSDL3_ProcessEvent(&release);
        handle_event(release);
        wm_.mouse_simulated_held = false;
        focus_lost_ = event;
        focus_lost_held_ = true;
        continue;
      }
      /* Leaving or the window losing focus lifts it too, so a lost lift never holds every release after it. */
      if ((event.type == SDL_EVENT_PEN_DOWN || event.type == SDL_EVENT_PEN_UP ||
           event.type == SDL_EVENT_PEN_PROXIMITY_OUT || event.type == SDL_EVENT_WINDOW_FOCUS_LOST) &&
          pointer_pen_touch(pointer_, event.type == SDL_EVENT_PEN_DOWN))
      {
        SDL_Event release = release_held_;
        if (event.type == SDL_EVENT_PEN_UP) {
          release.button.x = event.ptouch.x;
          release.button.y = event.ptouch.y;
        }
        ImGui_ImplSDL3_ProcessEvent(&event);
        handle_event(event);
        ImGui_ImplSDL3_ProcessEvent(&release);
        handle_event(release);
        continue;
      }
      ImGui_ImplSDL3_ProcessEvent(&event);
      if (event.type == SDL_EVENT_MOUSE_MOTION && !wm_.mouse_simulated_held && wm_.mouse_simulated.empty()) {
        wm_.mouse_simulating = false;
      }
      if (event.type == SDL_EVENT_KEY_DOWN && (!held_keys_.empty() || click_arriving())) {
        held_keys_.push_back(event);
        continue;
      }
      /* Saving, closing or opening while a name is typed: the field is finished first, as a click elsewhere does, and
       * makes its step (the name went into the file, or was lost, with nothing said to be unsaved). */
      if (wm_.text_editing && (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_DROP_FILE ||
                               (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
                                event.window.windowID == SDL_GetWindowID(window_))))
      {
        text_tool_finish(ctx_);
      }
      const bool ends = typing_ends_for(event);
      if (ends) {
        ImGui::ClearActiveID();
        typing_ended_ = ImGui::GetFrameCount();
      }
      if (ends || (!typing_waits_.empty() && (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_DROP_FILE ||
                                              event.type == SDL_EVENT_QUIT)))
      {
        typing_waits_.push_back({event, event.type == SDL_EVENT_DROP_FILE && event.drop.data ? event.drop.data : ""});
        continue;
      }
      handle_event(event);
    }
    /* Remote control's requests run here, between frames (screenshots after drawing). */
    {
      OANIM_PROFILE("remote");
      remote_process(ctx_);
    }
    /* Draw on iPad's messages, the same way. */
    ipad_process(ctx_);
    /* A little more of an animation being rendered, minimized too. */
    const bool rendering = render_animation_step();
    if (SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) {
      SDL_Delay(rendering ? 1 : 10);
      continue;
    }

    if (!wm_.playing) {
      document_edit_mode_settle(doc_);
    }
    const int frame_before = doc_.frame_current;
    playback_update();
    /* (A colour dragged while it plays goes on over the frames, one step once it is let go of.) */
    if (!ImGui::IsAnyMouseDown()) {
      picked_color_frame_left(ctx_);
    }
    /* Mid-drag, bone dynamics keep their simulated frames until the mouse comes up. */
    dynamics_hold_cache(wm_.modal_running || ImGui::IsAnyMouseDown());
    switch_thumbnails_hold(wm_.modal_running || ImGui::IsAnyMouseDown() || wm_.playing);
    /* Something dragged while playing: the frame left is keyed with where the drag has it (auto-key
     * on), and the drag goes on from the new frame. */
    const bool recording = doc_.frame_current != frame_before && viewport_drag_active();
    if (!viewport_drag_active()) {
      /* Cancelled, a drag that recorded leaves its keys: a step of their own (none where letting go made it, or
       * where Auto Keying is off and nothing was recorded). */
      if (viewport_drag_followed() && doc_.auto_key) {
        /* (The frame shown worked out again first: the drag cancelled put back what its first frame had, another
         * drawing of a frame-by-frame layer, which would read as a change.) */
        animation_sync(doc_);
        undo_.push("Record", doc_);
      }
      viewport_drag_follow_forget();
    }
    /* The step it makes is undone back to where the recording began. */
    if (recording || (doc_.frame_current != frame_before && viewport_layers_dragged())) {
      undo_frame_next(frame_before, doc_.edit_frame_zero);
    }
    else if (!viewport_drag_active() && !viewport_layers_dragged() && !wm_.modal_running && !ImGui::IsAnyMouseDown()) {
      undo_frame_forget();
    }
    Document dragged;
    if (recording) {
      dragged = doc_;
    }
    /* The frame may have moved (playback, scrubbing): show its animation, leaving the drawings switches hide
     * that come out the same on every frame as they are while nothing was edited. */
    uint64_t edits = 0xcbf29ce484222325ull;
    for (const uint64_t v : {python::python_runs(), undo_.change_count(), undo_.unknown_changes(), operator_runs(),
                             ui_edits_})
    {
      edits = (edits ^ v) * 0x100000001b3ull;
    }
    {
      OANIM_PROFILE("main_sync");
      animation_sync_playing(doc_, edits);
    }
    revisions_check_frame(false);
    if (recording) {
      viewport_drag_follow_playback(dragged, doc_);
    }
    /* Bone dynamics follow a pose being changed in real time (the frame's own result once still). */
    {
      static uint64_t last_ns = SDL_GetTicksNS();
      const uint64_t now_ns = SDL_GetTicksNS();
      /* Not while playing, nor with Live Physics off in every viewport shown. */
      const std::vector<Area> &areas = workspaces_[wm_.workspace_index].areas;
      const bool live = std::any_of(areas.begin(), areas.end(), [&](const Area &a) {
        return a.open && a.type == EditorType::Viewport &&
               (a.id == wm_.viewport_active ? doc_.overlays : a.overlays).live_physics;
      });
      dynamics_live_tick(doc_, double(now_ns - last_ns) * 1e-9, live && !wm_.playing);
      last_ns = now_ns;
    }
    file_dialog_process(wm_.filepath);
    /* A contrast theme switched on or off in Windows' settings, looked for about once a second. */
    if (preferences().theme_follow_contrast) {
      static Uint64 contrast_looked = 0;
      if (const Uint64 now = SDL_GetTicks(); now - contrast_looked > 1000) {
        contrast_looked = now;
        if (SystemContrast sys; system_contrast_read(&sys) && theme_follow_contrast_apply(sys)) {
          wm_.ui_scale_changed = true;
          preferences_save();
        }
      }
    }
    autosave_update(ctx_, SDL_GetTicksNS());
    update_window_title();

    if (g_preferences_ui_pending) {
      g_preferences_ui_pending = false;
      wm_.ui_scale = std::clamp(wm_.display_scale * preferences().ui_scale, 0.5f, 4.0f);
      wm_.ui_scale_changed = true;
      if (!keymaps().changes_load(preferences().keymap_changes.empty() ? "[]" : preferences().keymap_changes)) {
        keymaps().restore_all();
      }
    }
    /* Find Colours Under Pointer marks the style's colours while it samples. */
    if (colour_sample_restyle_take()) {
      wm_.ui_scale_changed = true;
    }
    /* On a monitor of another scale now: the interface at that one's, its areas and windows with it. */
    float rescaled = 1.0f;
    if (wm_.display_scale_wanted > 0.0f) {
      if (std::abs(wm_.display_scale_wanted - wm_.display_scale) > 1e-3f) {
        const float before = wm_.ui_scale;
        wm_.display_scale = wm_.display_scale_wanted;
        wm_.ui_scale = std::clamp(wm_.display_scale * preferences().ui_scale, 0.5f, 4.0f);
        wm_.ui_scale_changed = true;
        rescaled = wm_.ui_scale / before;
      }
      wm_.display_scale_wanted = 0.0f;
    }
    if (wm_.ui_scale_changed) {
      theme_apply(wm_.ui_scale);
      wm_.ui_scale_changed = false;
    }

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    if (rescaled != 1.0f) {
      interface_rescaled(rescaled);
      for (Workspace &workspace : workspaces_) {
        for (Area &area : workspace.areas) {
          area.timeline_names_w *= rescaled;
        }
      }
    }
    cursor_apply(window_);
    /* With nothing over the window (as the pen leaves it), ImGui reads the system cursor, which the pen never moved:
     * that read is the stray place too, and the pen's own is kept. */
    if (pointer_.pen && !wm_.mouse_simulating) {
      const ImGuiInputEvent *last = nullptr;
      for (const ImGuiInputEvent &e : GImGui->InputEventsQueue) {
        last = e.Type == ImGuiInputEventType_MousePos ? &e : last;
      }
      if (last && pointer_stray(pointer_, last->MousePos.PosX, last->MousePos.PosY)) {
        ImGui::GetIO().AddMousePosEvent(pointer_.pen_x, pointer_.pen_y);
      }
    }
    if (wm_.mouse_simulating && wm_.mouse_simulated.empty()) {
      ImGui::GetIO().AddMousePosEvent(wm_.mouse_simulated_x, wm_.mouse_simulated_y);
    }
    /* SDL hears nothing of a pen through WinTab: the mouse it moves looks like a mouse. */
    if (pen_input_from_wintab()) {
      const TabletState &tablet = tablet_state();
      wm_.pen_near = tablet.in_range;
      wm_.pen_eraser = tablet.in_range && tablet.eraser;
      wm_.pen_pressure = tablet.touching ? tablet.pressure : 1.0f;
    }
    if (!wm_.mouse_simulating) {
      if (pen_input_from_wintab()) {
        /* The mouse moving with no word from the tablet is the mouse's own. */
        static uint64_t samples = 0;
        static ImVec2 mouse;
        const uint64_t heard = tablet_state().samples;
        const ImVec2 now = ImGui::GetIO().MousePos;
        if (heard != samples) {
          wm_.pen_last = true;
        }
        else if (now.x != mouse.x || now.y != mouse.y) {
          wm_.pen_last = false;
        }
        samples = heard;
        mouse = now;
      }
      else {
        wm_.pen_last = pointer_.pen;
      }
    }
    if (!wm_.mouse_simulated.empty()) {
      const WindowManager::SimulatedMouse m = wm_.mouse_simulated.front();
      wm_.mouse_simulated.erase(wm_.mouse_simulated.begin());
      ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, m.ctrl);
      ImGui::GetIO().AddKeyEvent(ImGuiMod_Alt, m.alt);
      ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, m.shift);
      ImGui::GetIO().AddMousePosEvent(m.x, m.y);
      wm_.mouse_simulating = true;
      wm_.mouse_simulated_x = m.x;
      wm_.mouse_simulated_y = m.y;
      wm_.pen_last = m.has_pen;
      if (m.has_pen) {
        if ((m.button == 0 && m.down) || m.pen_down) {
          pen_simulate_down(m.pen_eraser);
          wm_.pen_near = true;
          wm_.pen_eraser = m.pen_eraser;
        }
        for (const PenSample &sample : m.pen) {
          pen_simulate_sample(sample);
          wm_.pen_pressure = sample.pressure;
        }
        if (m.button == 0 && !m.down) {
          pen_simulate_up();
        }
      }
      if (m.button >= 0) {
        wm_.mouse_simulated_held = m.down;
        ImGui::GetIO().AddMouseButtonEvent(m.button, m.down);
      }
      if (m.wheel != 0.0f) {
        ImGui::GetIO().AddMouseWheelEvent(0.0f, m.wheel);
      }
      if (m.scroll_x != 0.0f || m.scroll_y != 0.0f) {
        trackpad_scroll_add(m.scroll_x, m.scroll_y, m.scroll_natural);
      }
      if (m.pinch != 0.0f) {
        trackpad_pinch_add(m.pinch);
      }
      if (m.double_tap) {
        trackpad_double_tap_add();
      }
    }
    /* The window system reports the real mouse (outside the window, say): a simulated one is over it. */
    if (wm_.mouse_simulating && (ImGui::GetIO().BackendFlags & ImGuiBackendFlags_HasMouseHoveredViewport)) {
      ImGui::GetIO().AddMouseViewportEvent(ImGui::GetMainViewport()->ID);
    }
    /* Tab is the keymap's (the setup frame) wherever the mouse is; only while a field is being typed
     * in do Tab and Shift Tab hop to the next or previous field. Never ImGui's jump into
     * a text field of whichever panel was clicked last. */
    GImGui->ConfigNavEnableTabbing = ImGui::GetIO().WantTextInput &&
                                     (ctx_.area_type != "Viewport" || ui_action_panel_typing());
    const std::vector<ImGuiInputEvent> pressed = press_waits_for_typing();
    ImGui::NewFrame();
    /* While something is moved with the mouse, one ImGui no longer knows the place of (the window has lost the focus) is
     * where it last was, not at the end of the world. */
    {
      static ImVec2 known;
      if (ImGui::IsMousePosValid()) {
        known = ImGui::GetIO().MousePos;
      }
      else if (wm_.modal_running) {
        ImGui::GetIO().MousePos = known;
      }
    }
    for (const ImGuiInputEvent &e : pressed) {
      GImGui->InputEventsQueue.push_back(e);
    }
    trackpad_frame_begin();
    ui_right_click_frame_begin();
    ui_drags_frame_begin(ctx_);
    /* Esc with a menu or popover up, and nothing in it being dragged or typed: closed after it is drawn, unless it took
     * the key itself (the colour picker puts its colour back). */
    const ImGuiID esc_popup = ImGui::IsKeyPressed(ImGuiKey_Escape, false) && GImGui->ActiveId == 0 &&
                                      !GImGui->OpenPopupStack.empty() && !ImGui::GetTopMostPopupModal() ?
                                  GImGui->OpenPopupStack.back().PopupId :
                                  0;
    /* A double tap over a viewport is Local View, as the / key; not while something is dragged or typed. */
    if (ctx_.area_type == "Viewport" && trackpad_double_tap_take() && !wm_.modal_running &&
        !ImGui::IsAnyMouseDown() && !ImGui::GetIO().WantTextInput && !ImGui::GetTopMostPopupModal())
    {
      operator_call(ctx_, "view.local_view");
    }
    colour_sample_frame_begin();
    wm_.timeline_drop_areas.clear();
    {
      OANIM_PROFILE("draw_ui");
      draw_ui();
    }
    revisions_check_frame(true);
    brush_window_draw(ctx_);
    ui_driver_window_draw(ctx_);
    ui_switch_link_report_draw(ctx_);
    /* A linked shape's look edited this frame (a colour being dragged) shows on every shape sharing
     * its material from the next frame; a text changed (from Python, a driver) has its letters made
     * again. */
    document_sync_materials(doc_);
    document_sync_text(doc_);
    brush_presets_register_shapes(doc_);
    brush_editor_frame_end(ctx_);
    if (esc_popup != 0 && !GImGui->OpenPopupStack.empty() && GImGui->OpenPopupStack.back().PopupId == esc_popup) {
      /* A menu with the menus it came out of (left open, the one under the mouse would open again). */
      int level = GImGui->OpenPopupStack.Size - 1;
      while (level > 0 && GImGui->OpenPopupStack[level].Window &&
             (GImGui->OpenPopupStack[level].Window->Flags & ImGuiWindowFlags_ChildMenu))
      {
        level--;
      }
      ImGui::ClosePopupToLevel(level, true);
    }
    if (ImGui::GetDragDropPayload() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      /* A right click lets go of what is dragged (a card, a row), as Esc does. */
      ImGui::ClearDragDrop();
      ImGui::ClearActiveID();
      ui_right_click_spend();
    }
    record_selection();
    update_number_grab();
    undo_join_frame_end();
    ui_dropdowns_place();
    ImGui::Render();
    colour_sample_collect(ImGui::GetDrawData());

    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(window_, &width, &height);
    glViewport(0, 0, width, height);
    glClearColor(0.086f, 0.086f, 0.086f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    {
      OANIM_PROFILE("imgui_gl");
      ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    }
    ui_eyedropper_sample(height);
    remote_capture(width, height);
    bug_report_capture(width, height);
    {
      OANIM_PROFILE("swap");
      SDL_GL_SwapWindow(window_);
    }
    gpu::spares_tidy();
    profile_frame_end();
  }
}

/* Advances the current frame in real time at the document's frame rate. When drawing falls
 * behind, Frame Dropping skips frames so playback keeps the true speed; Play Every Frame shows each
 * one and plays slower instead; Sync to Audio shows the frame the sound being heard is on (Frame
 * Dropping when there is no sound). Sound plays forward only. */
void App::playback_update()
{
  const double fps = std::max(double(doc_.fps), 1.0);
  const bool sound = wm_.playing && !wm_.play_reverse && doc_.play_audio && media_has_sound(doc_);
  if (!sound && audio_playing()) {
    audio_stop();
  }
  if (!wm_.playing) {
    wm_.play_last_ns = 0;
    /* Scrubbing: a frame's worth of sound each time the frame changes. */
    if (doc_.frame_current != scrub_frame_) {
      if (scrub_frame_ >= 0 && doc_.audio_scrub && doc_.play_audio && media_has_sound(doc_)) {
        audio_scrub(doc_, double(document_frame(doc_)) / fps);
      }
      scrub_frame_ = doc_.frame_current;
    }
    return;
  }
  /* (Another frame gone to while it plays, too: the frame shown follows the sound, which would play on from where it was.) */
  if (sound && (!audio_playing() || (doc_.sync == PlaybackSync::Audio && doc_.frame_current != scrub_frame_))) {
    audio_play_from(doc_, double(document_frame(doc_)) / fps);
  }
  scrub_frame_ = doc_.frame_current;
  audio_feed(doc_);
  const uint64_t now = SDL_GetTicksNS();
  if (wm_.play_last_ns == 0) {
    wm_.play_last_ns = now;
    return;
  }
  wm_.play_frames_due += double(now - wm_.play_last_ns) * 1e-9 * fps;
  wm_.play_last_ns = now;

  int frames = int(wm_.play_frames_due);
  wm_.play_frames_due -= frames;
  if (sound && doc_.sync == PlaybackSync::Audio) {
    /* The frame the sound being heard is on. */
    frames = int(std::floor(audio_clock() * fps + 1e-6)) - document_frame(doc_);
    wm_.play_frames_due = 0.0;
  }
  else if (doc_.sync == PlaybackSync::EveryFrame && frames > 1) {
    /* One frame per redraw: the time a slow one took is not made up later. */
    frames = 1;
  }
  if (frames <= 0) {
    return;
  }

  /* Play Path Range's own range, which always loops; else the Preview Range while on, else Start to End. */
  const bool ranged = wm_.play_range_last > 0;
  const int start = ranged ? wm_.play_range_first : document_play_first(doc_);
  const int end = ranged ? std::max(start, wm_.play_range_last) : document_play_last(doc_);
  bool stop = false;
  const int frame = playback_frame_step(document_frame(doc_), frames, wm_.play_reverse, wm_.play_loop || ranged, start,
                                        end, stop);
  if (stop) {
    wm_.playing = false;
  }
  /* Looping back to the start (or drifting off): the sound starts again from the frame. */
  if (sound && wm_.playing && std::fabs(audio_clock() - double(frame) / fps) > 0.2) {
    audio_play_from(doc_, double(frame) / fps);
  }
  /* Frame 0 plays with its pose. */
  doc_.frame_current = document_frame_played(doc_, frame);
  scrub_frame_ = doc_.frame_current;
}

void App::handle_event(const SDL_Event &event)
{
  switch (event.type) {
    case SDL_EVENT_QUIT:
      /* Through the operator, which asks about unsaved changes first. */
      operator_call(ctx_, "wm.quit");
      break;
    case SDL_EVENT_SYSTEM_THEME_CHANGED:
      /* Windows switched between light and dark: Follow System picks the matching preset. */
      if (SDL_GetSystemTheme() != SDL_SYSTEM_THEME_UNKNOWN &&
          theme_follow_system_apply(SDL_GetSystemTheme() == SDL_SYSTEM_THEME_DARK))
      {
        wm_.ui_scale_changed = true;
        preferences_save();
      }
      break;
    case SDL_EVENT_DROP_FILE:
      if (event.drop.data && media_kind_from_path(event.drop.data) != MediaKind::None) {
        /* A picture, video or sound becomes a Media layer: starting on the frame it is dropped on in a
         * timeline, else on frame 1; its options then show in the ViewportActionPanel. */
        int start = 1;
        uint64_t into = 0;
        /* Where it landed; a drop that came without a position (Windows' older drop messages) is where
         * the mouse is. */
        float drop_x = event.drop.x, drop_y = event.drop.y;
        if (drop_x == 0.0f && drop_y == 0.0f) {
          float gx = 0.0f, gy = 0.0f;
          int wx = 0, wy = 0;
          SDL_GetGlobalMouseState(&gx, &gy);
          SDL_GetWindowPosition(window_, &wx, &wy);
          drop_x = gx - float(wx);
          drop_y = gy - float(wy);
        }
        for (const WindowManager::TimelineDropArea &a : wm_.timeline_drop_areas) {
          if (drop_x >= a.x0 && drop_x < a.x1 && drop_y >= a.y0 && drop_y < a.y1 &&
              (!into || a.media_layer))
          {
            start = std::max(1, int(std::lround(a.first_frame + (drop_x - a.x0) * a.frames_per_unit)));
            into = a.media_layer;
          }
        }
        if (into) {
          /* On a Media layer's clips row: a clip of that layer, where it lands. */
          operator_call(ctx_, "media.clip_add",
                        {{"layer", std::to_string(into)}, {"filepath", event.drop.data}, {"frame", std::to_string(start)}});
          break;
        }
        const std::string area = ctx_.area_type;
        ctx_.area_type = "Viewport";
        operator_call(ctx_, "media.add", {{"filepath", event.drop.data}, {"frame_start", std::to_string(start)}});
        ctx_.area_type = area;
      }
      else if (event.drop.data && brush_file_dropped(event.drop.data, event.drop.x, event.drop.y)) {
        /* Brushes: taken with the others dropped together (brush_pack_windows_draw). */
      }
      else if (event.drop.data) {
        operator_call(ctx_, "wm.open_mainfile", {{"filepath", event.drop.data}});
      }
      break;
    case SDL_EVENT_PINCH_UPDATE:
      trackpad_pinch_add(event.pinch.scale - 1.0f);
      break;
    case SDL_EVENT_PEN_AXIS:
      if (event.paxis.axis == SDL_PEN_AXIS_PRESSURE) {
        wm_.pen_pressure = event.paxis.value;
      }
      break;
    /* Which end of the pen is in use: the eraser end draws nothing, and erases where a tool erases. */
    case SDL_EVENT_PEN_PROXIMITY_IN:
      wm_.pen_near = true;
      break;
    case SDL_EVENT_PEN_PROXIMITY_OUT:
      wm_.pen_near = false;
      wm_.pen_eraser = false;
      break;
    case SDL_EVENT_PEN_DOWN:
      wm_.pen_near = true;
      wm_.pen_eraser = event.ptouch.eraser;
      break;
    case SDL_EVENT_PEN_MOTION:
      wm_.pen_near = true;
      wm_.pen_eraser = (event.pmotion.pen_state & SDL_PEN_INPUT_ERASER_TIP) != 0;
      break;
    case SDL_EVENT_MOUSE_MOTION:
      /* A real mouse draws at full pressure; pen-made mouse events keep the pen's. */
      if (event.motion.which != SDL_PEN_MOUSEID) {
        wm_.pen_pressure = 1.0f;
        wm_.pen_eraser = false;
      }
      wm_.touch_input = event.motion.which == SDL_TOUCH_MOUSEID;
      break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
      wm_.touch_input = event.button.which == SDL_TOUCH_MOUSEID;
      break;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
      if (event.window.windowID == SDL_GetWindowID(window_)) {
        operator_call(ctx_, "wm.quit");
      }
      break;
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
      if (event.window.windowID == SDL_GetWindowID(window_)) {
        wm_.display_scale_wanted = display_scale_read(window_);
      }
      break;
    case SDL_EVENT_KEY_DOWN: {
      /* While typing in a text field, or with the mouse over the text editor or console, only
       * that editor's keymap applies (Alt P in the text editor), so arrows, Ctrl Z and the like
       * stay with the text. */
      bool typing = ImGui::GetIO().WantTextInput || ctx_.area_type == "Text Editor" ||
                    ctx_.area_type == "Console";
      /* A running G/R/S takes the keys itself (X, Y, numbers, Enter, Esc), and a modal
       * prompt (unsaved changes) keeps shortcuts from editing behind it. */
      const SDL_Keymod mod = event.key.mod;
      const KeyEvent key{key_type_from_sdl(event.key.key), (mod & SDL_KMOD_CTRL) != 0,
                         (mod & SDL_KMOD_SHIFT) != 0, (mod & SDL_KMOD_ALT) != 0};
      if (wm_.modal_running) {
        wm_.modal_keys.push_back({key.type, key.ctrl, key.shift, key.alt});
        break;
      }
      /* Preferences takes a key being set in its Keymap, and keeps the document's shortcuts from firing under it. */
      if (show_preferences_ && preferences_window_key(key)) {
        break;
      }
      if (ImGui::GetTopMostPopupModal() || viewport_box_dragged() || workspace_dragging_ != 0 || operator_search_is_open()) {
        break;
      }
      /* Esc closes the menu that is up, and stops nothing else. */
      if (key.type == "ESC" && !GImGui->OpenPopupStack.empty()) {
        break;
      }
      /* With a menu open a shortcut waits: the menu lies over what it would change (a Delete behind it went unseen). */
      if (ui_menu_open()) {
        break;
      }
      /* With the button held, whatever is dragged keeps the document as it was: an undo, a delete or a change of frame
       * under it would be written over as it ends (and an undo's Redo lost). Not while the playhead is dragged (keys go
       * in as it goes), and Space still stops what plays. */
      if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !timeline_scrubbing() && !(wm_.playing && key.type == "SPACE")) {
        break;
      }
      /* Typing on the canvas: every key is the text's (Ctrl B is bold, not a shortcut), save aside. */
      if (wm_.text_editing) {
        if (!(key.ctrl && key.type == "S")) {
          break;
        }
        /* What was typed is in the file saved: its step is made first, or the file would read as unsaved after. */
        text_tool_record(ctx_);
      }
      /* Tab with the mouse over the viewport toggles the setup frame even while a text field
       * elsewhere is being edited: that field lets go (its edit stays). In the viewport's own panel it goes to the next
       * field. */
      if (key.type == "TAB" && ctx_.area_type == "Viewport" && !ui_action_panel_typing()) {
        if (ImGui::GetActiveID() != 0) {
          ImGui::ClearActiveID();
        }
        typing = false;
      }
      /* Over a number field, its keys are its own (copy and paste its value, flip it, its default). */
      if (!typing && ui_number_field_hovered() &&
          (((key.type == "C" || key.type == "V") && key.ctrl) || key.type == "-" || key.type == "KEYPAD_-" ||
           key.type == "BACK_SPACE"))
      {
        break;
      }
      /* Over the Asset Shelf the arrows go through its tiles. */
      if (!typing && asset_shelf_takes_arrows() && key.type.ends_with("_ARROW")) {
        break;
      }
      /* Over the Brush Settings' Hardness curve, X and V are the curve's. */
      if (!typing && brush_falloff_graph_hovered() && !key.ctrl && !key.alt &&
          (key.type == "X" || key.type == "V" || key.type == "DEL"))
      {
        break;
      }
      if (!key.type.empty()) {
        wm_handle_key_event(ctx_, key, typing);
        update_window_title();
      }
      break;
    }
    default:
      break;
  }
}

/* "Open Animate - walk.oanim * (D:/Anim/walk.oanim)", with * while there are unsaved changes. */
void App::update_window_title()
{
  if (!window_) {
    return;
  }
  std::string title = "Open Animate - ";
  if (wm_.filepath.empty()) {
    title += doc_.name;
  }
  else {
    const std::u8string name = std::filesystem::path(std::u8string(wm_.filepath.begin(), wm_.filepath.end())).filename().u8string();
    title += std::string(name.begin(), name.end());
  }
  if (document_is_dirty(ctx_)) {
    title += " *";
  }
  if (!wm_.filepath.empty()) {
    title += " (" + wm_.filepath + ")";
  }
  if (title != window_title_) {
    window_title_ = title;
    SDL_SetWindowTitle(window_, title.c_str());
  }
}

void App::build_default_layout(Workspace &workspace, ImGuiID dockspace_id)
{
  ImGui::DockBuilderRemoveNode(dockspace_id);
  ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
  /* The work area as this frame's top and status bars leave it: on the first frame WorkSize still has the bars in
   * it, and the viewport, the central node, would keep the difference once they take their room. */
  ImGuiViewportP *viewport = static_cast<ImGuiViewportP *>(ImGui::GetMainViewport());
  ImGui::DockBuilderSetNodeSize(dockspace_id, viewport->GetBuildWorkRect().GetSize());

  /* Docking node for each editor type; types without one go to the main node. */
  ImGuiID main_id = dockspace_id;
  ImGuiID node_for[std::size(EDITOR_TYPES)] = {};
  const auto node_of = [&](EditorType type) -> ImGuiID & { return node_for[int(type)]; };

  if (workspace.kind == WorkspaceKind::Layout) {
    /* Layout: the timeline and the Asset Shelf along the whole bottom, above them the viewport with
     * Layers over Properties in a narrow column on its right. */
    ImGuiID bottom = ImGui::DockBuilderSplitNode(main_id, ImGuiDir_Down, 0.2275f, nullptr, &main_id);
    ImGuiID right = ImGui::DockBuilderSplitNode(main_id, ImGuiDir_Right, 0.162f, nullptr, &main_id);
    node_of(EditorType::Layers) = ImGui::DockBuilderSplitNode(right, ImGuiDir_Up, 0.451f, nullptr, &right);
    node_of(EditorType::Properties) = right;
    node_of(EditorType::AssetShelf) = ImGui::DockBuilderSplitNode(bottom, ImGuiDir_Right, 0.35f, nullptr, &bottom);
    node_of(EditorType::Timeline) = bottom;
    node_of(EditorType::Viewport) = main_id;
  }
  else if (workspace.kind == WorkspaceKind::Animation) {
    /* Layers above Properties down the right; the timeline along the bottom of the rest; beside the viewport the
     * Path Timing graph above the Asset Shelf. */
    ImGuiID right = ImGui::DockBuilderSplitNode(main_id, ImGuiDir_Right, 0.177f, nullptr, &main_id);
    node_of(EditorType::Layers) = ImGui::DockBuilderSplitNode(right, ImGuiDir_Up, 0.454f, nullptr, &right);
    node_of(EditorType::Properties) = right;
    node_of(EditorType::Timeline) = ImGui::DockBuilderSplitNode(main_id, ImGuiDir_Down, 0.23f, nullptr, &main_id);
    ImGuiID side = ImGui::DockBuilderSplitNode(main_id, ImGuiDir_Right, 0.171f, nullptr, &main_id);
    node_of(EditorType::PathTiming) = ImGui::DockBuilderSplitNode(side, ImGuiDir_Up, 0.5f, nullptr, &side);
    node_of(EditorType::AssetShelf) = side;
    node_of(EditorType::Viewport) = main_id;
  }
  else {
    /* Scripting: viewport, console and info down the left, the text editor in the
     * middle, properties on the right. */
    node_of(EditorType::Properties) = ImGui::DockBuilderSplitNode(main_id, ImGuiDir_Right, 0.2f, nullptr,
                                                                  &main_id);
    ImGuiID left = ImGui::DockBuilderSplitNode(main_id, ImGuiDir_Left, 0.42f, nullptr, &main_id);
    node_of(EditorType::Info) = ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.2f, nullptr, &left);
    node_of(EditorType::Console) = ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.55f, nullptr, &left);
    node_of(EditorType::Viewport) = left;
    node_of(EditorType::TextEditor) = main_id;
  }

  /* One area a node: with no tabs, one of two in the same place would be hidden. Another of its kind, or one the layout has
   * no place for, takes half of where it would go. */
  std::set<ImGuiID> taken;
  std::map<int, ImGuiID> places;
  for (const Area &area : workspace.areas) {
    ImGuiID &node = node_of(area.type) ? node_of(area.type) : main_id;
    if (taken.count(node)) {
      const ImGuiID whole = node;
      ImGuiID beside = 0;
      ImGui::DockBuilderSplitNode(whole, ImGuiDir_Right, 0.5f, &beside, &node);
      /* (What went there already goes on being the left half, under whichever name it is kept.) */
      for (ImGuiID &other : node_for) {
        other = other == whole ? node : other;
      }
      main_id = main_id == whole ? node : main_id;
      for (const Area &before : workspace.areas) {
        if (&before == &area) {
          break;
        }
        if (places[before.id] == whole) {
          places[before.id] = node;
        }
      }
      places[area.id] = beside;
      taken.insert(beside);
      taken.insert(node);
      continue;
    }
    taken.insert(node);
    places[area.id] = node;
  }
  for (const Area &area : workspace.areas) {
    ImGui::DockBuilderDockWindow(area.window_name().c_str(), places[area.id]);
  }
  ImGui::DockBuilderFinish(dockspace_id);
}

/* Docking IDs that don't depend on ImGui's window ID stack, so a workspace's dockspace can be
 * kept alive from inside another window while it isn't shown. */
static ImGuiID workspace_dockspace_id(Workspace &workspace)
{
  if (workspace.number == 0) {
    static int last = 0;
    workspace.number = ++last;
  }
  return ImHashStr(("OpenAnimate.Dockspace." + std::to_string(workspace.number)).c_str());
}

static bool screen_node_central(const ScreenNode &node)
{
  return node.central || std::any_of(node.children.begin(), node.children.end(), screen_node_central);
}

/* A layout's areas by their new numbers. */
static void screen_node_renumber(ScreenNode &node, const std::map<int, int> &numbers)
{
  for (int &area : node.areas) {
    const auto it = numbers.find(area);
    area = it != numbers.end() ? it->second : 0;
  }
  for (ScreenNode &child : node.children) {
    screen_node_renumber(child, numbers);
  }
}

/* A part of a layout built into a docking node. */
static void screen_node_build(ImGuiID id, const ScreenNode &node)
{
  if (node.children.size() != 2) {
    for (const int area : node.areas) {
      ImGui::DockBuilderDockWindow(Area{area}.window_name().c_str(), id);
    }
    return;
  }
  /* The half split off comes first; the other stays the central one, which takes up what room is left. */
  const bool second_off = screen_node_central(node.children[0]);
  const ImGuiDir dir = node.axis == 'Y' ? (second_off ? ImGuiDir_Down : ImGuiDir_Up) :
                                          (second_off ? ImGuiDir_Right : ImGuiDir_Left);
  ImGuiID off = 0, rest = 0;
  ImGui::DockBuilderSplitNode(id, dir, second_off ? 1.0f - node.ratio : node.ratio, &off, &rest);
  screen_node_build(second_off ? rest : off, node.children[0]);
  screen_node_build(second_off ? off : rest, node.children[1]);
}

void App::build_layout(Workspace &workspace, ImGuiID dockspace_id)
{
  ImGui::DockBuilderRemoveNode(dockspace_id);
  ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
  ImGuiViewportP *viewport = static_cast<ImGuiViewportP *>(ImGui::GetMainViewport());
  const ImRect room = viewport->GetBuildWorkRect();
  ImGui::DockBuilderSetNodeSize(dockspace_id, room.GetSize());
  screen_node_build(dockspace_id, workspace.layout);
  ImGui::DockBuilderFinish(dockspace_id);
  for (const ScreenFloat &f : workspace.floating) {
    /* Within the window, which may be smaller than the one it was left in. */
    const ImVec2 size = ImMin(ImVec2(f.size.x, f.size.y), room.GetSize());
    const ImVec2 at = ImClamp(ImVec2(f.position.x, f.position.y), room.Min,
                              ImVec2(room.Max.x - size.x, room.Max.y - size.y));
    if (f.node.children.size() != 2 && f.node.areas.size() == 1) {
      /* Alone in its node, an area's own window says where it is. */
      for (Area &area : workspace.areas) {
        if (area.id == f.node.areas[0]) {
          ImGui::DockBuilderDockWindow(area.window_name().c_str(), 0);
          area.place_x = at.x, area.place_y = at.y, area.place_w = size.x, area.place_h = size.y;
        }
      }
      continue;
    }
    const ImGuiID id = ImGui::DockBuilderAddNode(0, ImGuiDockNodeFlags_None);
    ImGui::DockBuilderSetNodePos(id, at);
    ImGui::DockBuilderSetNodeSize(id, size);
    screen_node_build(id, f.node);
    ImGui::DockBuilderFinish(id);
  }
}

/* A docking node as the file keeps it; false when no area of `areas` is in it (and it isn't the central one). */
static bool screen_node_take(const ImGuiDockNode *node, const std::map<const ImGuiWindow *, int> &areas, ScreenNode &r)
{
  if (!node) {
    return false;
  }
  if (node->IsSplitNode()) {
    ScreenNode a, b;
    const bool has_a = screen_node_take(node->ChildNodes[0], areas, a);
    const bool has_b = screen_node_take(node->ChildNodes[1], areas, b);
    if (!has_a || !has_b) {
      r = has_a ? std::move(a) : std::move(b);
      return has_a || has_b;
    }
    const ImGuiAxis axis = node->SplitAxis == ImGuiAxis_Y ? ImGuiAxis_Y : ImGuiAxis_X;
    const float first = node->ChildNodes[0]->Size[axis], second = node->ChildNodes[1]->Size[axis];
    r.axis = axis == ImGuiAxis_Y ? 'Y' : 'X';
    r.ratio = first + second > 0.0f ? std::clamp(first / (first + second), 0.02f, 0.98f) : 0.5f;
    r.children.push_back(std::move(a));
    r.children.push_back(std::move(b));
    return true;
  }
  for (const ImGuiWindow *window : node->Windows) {
    if (const auto it = areas.find(window); it != areas.end()) {
      r.areas.push_back(it->second);
    }
  }
  if (node->VisibleWindow) {
    if (const auto it = areas.find(node->VisibleWindow); it != areas.end()) {
      std::erase(r.areas, it->second);
      r.areas.push_back(it->second);
    }
  }
  r.central = node->IsCentralNode();
  return r.central || !r.areas.empty();
}

/* How a layout lies, whatever its sizes: what changes it is an edit. */
static void screen_node_text(const ScreenNode &node, std::string &r_text)
{
  if (node.children.size() == 2) {
    r_text += node.axis;
    r_text += '(';
    screen_node_text(node.children[0], r_text);
    screen_node_text(node.children[1], r_text);
    r_text += ')';
    return;
  }
  for (const int area : node.areas) {
    r_text += std::to_string(area) + ' ';
  }
  r_text += ';';
}

static_assert(std::size(SCREEN_EDITORS) == size_t(EditorType::PathTiming) + 1);

void App::screen_keep()
{
  /* A file just opened: its workspaces are yet to be put in place of these. */
  if (wm_.screen_load != WindowManager::ScreenLoad::None) {
    return;
  }
  workspace_changes_take();
  Workspace &shown = workspaces_[wm_.workspace_index];
  if (shown.layout_built && ImGui::GetFrameCount() >= shown.built_frame + 4) {
    std::map<const ImGuiWindow *, int> windows;
    for (const Area &area : shown.areas) {
      if (const ImGuiWindow *window = ImGui::FindWindowByName(area.window_name().c_str())) {
        windows[window] = area.id;
      }
    }
    ScreenNode layout;
    screen_node_take(ImGui::DockBuilderGetNode(workspace_dockspace_id(shown)), windows, layout);
    std::vector<ScreenFloat> floating;
    std::set<const ImGuiDockNode *> roots;
    for (const Area &area : shown.areas) {
      const ImGuiWindow *window = ImGui::FindWindowByName(area.window_name().c_str());
      if (!window) {
        continue;
      }
      ScreenFloat f{{window->Pos.x, window->Pos.y}, {window->SizeFull.x, window->SizeFull.y}, {}};
      if (const ImGuiDockNode *root = window->DockNode ? ImGui::DockNodeGetRootNode(window->DockNode) : nullptr) {
        if (root->IsDockSpace() || !roots.insert(root).second || !screen_node_take(root, windows, f.node)) {
          continue;
        }
        if (root->HostWindow) {
          f.position = {root->Pos.x, root->Pos.y};
          f.size = {root->Size.x, root->Size.y};
        }
      }
      else {
        f.node.areas = {area.id};
      }
      floating.push_back(std::move(f));
    }
    shown.has_layout = true;
    shown.layout = std::move(layout);
    shown.floating = std::move(floating);
  }

  Screen screen;
  std::vector<std::pair<std::string, std::pair<std::string, std::string>>> seen;
  for (const Workspace &from : workspaces_) {
    ScreenWorkspace ws{from.name, SCREEN_KINDS[int(from.kind)], {}, from.has_layout, from.layout, from.floating};
    std::string areas, lies;
    for (const Area &area : from.areas) {
      ScreenArea a;
      a.id = area.id;
      a.type = SCREEN_EDITORS[int(area.type)];
      a.view_center = {area.view_center_x, area.view_center_y};
      a.view_zoom = area.view_navigated ? area.view_zoom : 0.0f;
      a.shading = area.shading;
      a.shading_last = area.shading_last;
      a.overlays = area.overlays;
      /* The one last used's is the window manager's, which it takes as it next draws. */
      a.local_view = area.id == wm_.viewport_active ? wm_.local_view : area.local_view_now();
      a.camera_view = area.camera_view;
      a.camera_lock = area.camera_view && area.camera_lock;
      if (area.view_initialized) {
        a.view_start = area.view_start;
        a.view_end = area.view_end;
      }
      a.names_width = area.timeline_names_w;
      a.tab = area.properties_tab;
      a.draw_order_view = area.layers_draw_order_view;
      a.only_shown_switch = area.layers_only_shown_switch;
      a.restrict = area.layers_restrict;
      a.switch_all = area.layers_switch_all;
      a.shelf_section = area.shelf_section;
      a.shelf_tab = area.shelf_tab;
      a.shelf_tile = area.shelf_tile;
      a.shelf_preview = area.shelf_hover_preview;
      a.shelf_folded = area.shelf_folded;
      a.shelf_pins = area.shelf_pins;
      a.shelf_pose_pins = area.shelf_pose_pins;
      a.shelf_pose_folded = area.shelf_pose_folded;
      a.shelf_names = area.shelf_show_switch_name;
      a.line_numbers = area.show_line_numbers;
      ws.areas.push_back(std::move(a));
      areas += std::to_string(area.id) + SCREEN_EDITORS[int(area.type)] + ' ';
    }
    if (from.has_layout) {
      screen_node_text(from.layout, lies);
      for (const ScreenFloat &f : from.floating) {
        lies += "float ";
        screen_node_text(f.node, lies);
      }
    }
    seen.push_back({from.name, {std::move(areas), std::move(lies)}});
    screen.workspaces.push_back(std::move(ws));
  }
  screen.active = wm_.workspace_index;
  screen.viewport = wm_.viewport_active;
  wm_.screen = std::move(screen);

  bool changed = !screen_seen_.empty() && seen.size() != screen_seen_.size();
  for (size_t i = 0; !changed && i < screen_seen_.size(); i++) {
    const auto &[name, was] = screen_seen_[i];
    changed = name != seen[i].first || was.first != seen[i].second.first ||
              (!was.second.empty() && !seen[i].second.second.empty() && was.second != seen[i].second.second);
  }
  screen_seen_ = std::move(seen);
  if (changed) {
    undo_.mark_view_changed();
  }
}

void App::screen_apply()
{
  const auto load = std::exchange(wm_.screen_load, WindowManager::ScreenLoad::None);
  if (load == WindowManager::ScreenLoad::None) {
    return;
  }
  wm_.workspace_renamed = false;
  wm_.workspace_moves.clear();
  workspace_renaming_ = 0;
  workspace_dragging_ = 0;
  for (Workspace &ws : workspaces_) {
    if (ws.layout_built) {
      ImGui::DockBuilderRemoveNode(workspace_dockspace_id(ws));
    }
    /* Areas are numbered anew, and a number's window must not go where the one before it was. */
    for (const Area &area : ws.areas) {
      ImGui::DockBuilderDockWindow(area.window_name().c_str(), 0);
    }
  }
  screen_seen_.clear();
  next_area_id_ = 1;
  wm_.workspace_index = 0;
  wm_.viewport_active = 0;
  if (load == WindowManager::ScreenLoad::Default) {
    workspaces_ = workspaces_default();
  }
  else {
    workspaces_.clear();
    std::map<int, int> numbers;
    for (const ScreenWorkspace &from : wm_.screen.workspaces) {
      Workspace ws{from.name, WorkspaceKind::Layout, {}};
      const auto kind = std::find(std::begin(SCREEN_KINDS), std::end(SCREEN_KINDS), from.kind);
      ws.kind = kind != std::end(SCREEN_KINDS) ? WorkspaceKind(kind - std::begin(SCREEN_KINDS)) : ws.kind;
      for (const ScreenArea &a : from.areas) {
        const auto type = std::find(std::begin(SCREEN_EDITORS), std::end(SCREEN_EDITORS), a.type);
        if (type == std::end(SCREEN_EDITORS)) {
          continue;
        }
        Area area{next_area_id_++, EditorType(type - std::begin(SCREEN_EDITORS))};
        numbers[a.id] = area.id;
        area.view_serial = doc_.view_serial;
        area.view_center_x = a.view_center.x;
        area.view_center_y = a.view_center.y;
        area.view_zoom = a.view_zoom;
        area.view_navigated = a.view_zoom > 0.0f;
        area.shading = a.shading;
        area.shading_last = a.shading_last;
        area.overlays = a.overlays;
        area.local_view = a.local_view;
        area.camera_view = a.camera_view;
        area.camera_lock = a.camera_lock;
        area.view_start = a.view_start;
        area.view_end = a.view_end;
        area.view_initialized = a.view_end > a.view_start;
        area.timeline_names_w = a.names_width;
        area.properties_tab = a.tab;
        area.layers_draw_order_view = a.draw_order_view;
        area.layers_only_shown_switch = a.only_shown_switch;
        area.layers_restrict = a.restrict;
        area.layers_switch_all = a.switch_all;
        area.shelf_section = a.shelf_section;
        area.shelf_tab = a.shelf_tab;
        area.shelf_tile = a.shelf_tile;
        area.shelf_hover_preview = a.shelf_preview;
        area.shelf_folded = a.shelf_folded;
        area.shelf_pins = a.shelf_pins;
        area.shelf_pose_pins = a.shelf_pose_pins;
        area.shelf_pose_folded = a.shelf_pose_folded;
        area.shelf_show_switch_name = a.shelf_names;
        area.show_line_numbers = a.line_numbers;
        ws.areas.push_back(std::move(area));
      }
      ws.has_layout = from.has_layout;
      ws.layout = from.layout;
      ws.floating = from.floating;
      screen_node_renumber(ws.layout, numbers);
      for (ScreenFloat &f : ws.floating) {
        screen_node_renumber(f.node, numbers);
      }
      workspaces_.push_back(std::move(ws));
    }
    wm_.workspace_index = std::clamp(wm_.screen.active, 0, int(workspaces_.size()) - 1);
    /* The document's shading and overlays are that viewport's. */
    wm_.viewport_active = wm_.screen.viewport ? numbers[wm_.screen.viewport] : 0;
    wm_.viewport_active_frame = ImGui::GetFrameCount();
  }
  wm_.workspace_count = int(workspaces_.size());
  /* Opened on that workspace, not gone to: the tool stays. */
  workspace_shown_ = wm_.workspace_index;
}

/* Menu item that runs an operator, showing its shortcut and greyed out when its poll fails. */
static void menu_operator(Context &C, const char *label, const char *idname, const OpArgs &args = {})
{
  const OperatorType *ot = operators().find(idname);
  if (!ot) {
    return;
  }
  const std::string shortcut = keymaps().shortcut_for(idname);
  if (ImGui::MenuItem(label, shortcut.empty() ? nullptr : shortcut.c_str(), false, operator_poll(C, *ot))) {
    operator_call(C, idname, args);
  }
  if (!ot->description.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    if (preferences().python_tooltips) {
      ImGui::SetTooltip("%s\n\nPython: oanim.ops.%s()", ot->description.c_str(), idname);
    }
    else {
      ImGui::SetTooltip("%s", ot->description.c_str());
    }
  }
}

/* Open Animate's mark at the left of the top bar: the O and the P in one colour, cut out where they
 * cross (scripts/icons/app_mark.svg). */
static void app_icon_draw()
{
  const float h = ImGui::GetFrameHeight();
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::Dummy(ImVec2(h, h));
  /* Centred on the bar, which is taller than a frame (draw_top_bar's padding), not on the frame at its top. */
  const ImRect bar = ImGui::GetCurrentWindow()->MenuBarRect();
  ui_icon_centered(ImGui::GetWindowDrawList(), "app_mark", ImVec2(p.x + h * 0.5f, (bar.Min.y + bar.Max.y) * 0.5f),
                   std::floor(h * 0.9f), ui_col(UiColor::Text));
}

/* A workspace tab `size` big at `p`: plain text, the active one on a lighter rounded block. */
static void workspace_tab_draw(const ImVec2 &p, const ImVec2 &size, const char *label, bool active, bool hovered,
                               const char *icon = nullptr)
{
  const ImGuiStyle &style = ImGui::GetStyle();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  if (active || hovered) {
    const ImU32 back = active ? ui_col(UiColor::WindowTabActive) : ui_col(UiColor::WindowTab);
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), back, style.FrameRounding);
  }
  const ImU32 text = (active || hovered) ? ui_col(UiColor::WindowTabTextActive) : ui_col(UiColor::WindowTabText);
  if (icon) {
    ui_icon_centered(dl, icon, ImVec2(p.x + size.x * 0.5f, p.y + size.y * 0.5f), ui_sign_icon_size(), text);
  }
  else {
    dl->AddText(ImVec2(p.x + style.FramePadding.x, p.y + (size.y - ImGui::GetFontSize()) * 0.5f), text, label);
  }
}

/* The tab where the cursor is; true when clicked. `icon` (optional): a sign icon drawn in place of the label's text,
 * which stays its id. `dragged`: only its room, as it is drawn where the mouse has it. */
static bool workspace_tab(const char *label, bool active, const char *tooltip = nullptr, const char *icon = nullptr,
                          bool dragged = false)
{
  const float width = icon ? ui_sign_icon_size() : ImGui::CalcTextSize(label).x;
  const ImVec2 size(width + ImGui::GetStyle().FramePadding.x * 2.0f, ImGui::GetFrameHeight());
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const bool clicked = ImGui::InvisibleButton(label, size);
  if (!dragged) {
    workspace_tab_draw(p, size, label, active, ImGui::IsItemHovered(), icon);
  }
  if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", tooltip);
  }
  return clicked;
}

std::vector<Workspace> App::workspaces_default()
{
  std::vector<Workspace> out;
  out.push_back(workspace_new("Basic", WorkspaceKind::Layout));
  out.push_back(workspace_new("Animation", WorkspaceKind::Animation));
  out.push_back(workspace_new("Scripting", WorkspaceKind::Scripting));
  return out;
}

Workspace App::workspace_new(const std::string &name, WorkspaceKind kind)
{
  const auto area = [this](EditorType type) { return Area{next_area_id_++, type}; };
  if (kind == WorkspaceKind::Animation) {
    return {name, kind,
            {area(EditorType::Viewport), area(EditorType::PathTiming), area(EditorType::AssetShelf),
             area(EditorType::Layers), area(EditorType::Properties), area(EditorType::Timeline)}};
  }
  if (kind == WorkspaceKind::Scripting) {
    return {name, kind,
            {area(EditorType::Viewport), area(EditorType::Console), area(EditorType::Info),
             area(EditorType::TextEditor), area(EditorType::Properties)}};
  }
  return {name, kind,
          {area(EditorType::Viewport), area(EditorType::Layers), area(EditorType::Properties),
           area(EditorType::Timeline), area(EditorType::AssetShelf)}};
}

std::string App::workspace_unique_name(const std::string &base) const
{
  const auto taken = [&](const std::string &name) {
    return std::any_of(workspaces_.begin(), workspaces_.end(),
                       [&](const Workspace &ws) { return ws.name == name; });
  };
  if (!taken(base)) {
    return base;
  }
  for (int i = 1;; i++) {
    char suffix[8];
    std::snprintf(suffix, sizeof(suffix), ".%03d", i);
    if (!taken(base + suffix)) {
      return base + suffix;
    }
  }
}

void App::workspace_changes_take()
{
  for (const auto &[from, to] : std::exchange(wm_.workspace_moves, {})) {
    if (std::max(from, to) >= int(workspaces_.size())) {
      continue;
    }
    Workspace moved = std::move(workspaces_[from]);
    workspaces_.erase(workspaces_.begin() + from);
    workspaces_.insert(workspaces_.begin() + to, std::move(moved));
    /* The one shown is the same one, so it keeps its tool. */
    workspace_shown_ = workspace_place_moved(workspace_shown_, from, to);
  }
  if (!std::exchange(wm_.workspace_renamed, false) || wm_.screen.workspaces.size() != workspaces_.size()) {
    return;
  }
  for (size_t i = 0; i < workspaces_.size(); i++) {
    workspaces_[i].name = wm_.screen.workspaces[i].name;
  }
}

/* A tab's name being typed in its place: true once done (Enter, Escape, which puts the name back, or a click
 * elsewhere). */
static bool workspace_tab_field(const std::string &name, std::string &text, bool &focus)
{
  const float pad = ImGui::GetStyle().FramePadding.x * 2.0f;
  ImGui::SetNextItemWidth(std::max({ImGui::CalcTextSize(name.c_str()).x, ImGui::CalcTextSize(text.c_str()).x,
                                    ImGui::GetFontSize() * 4.0f}) +
                          pad + ImGui::GetFontSize() * 0.5f);
  /* (Never slid: it grows with the name.) */
  ui_input_text("##workspace_name", &text, ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_NoHorizontalScroll);
  if (focus) {
    focus = !ImGui::IsItemActive();
    if (focus) {
      /* (SetKeyboardFocusHere finds nothing in a menu bar once a menu there has closed.) */
      ImGui::ActivateItemByID(ImGui::GetItemID());
      GImGui->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
    }
    return false;
  }
  return !ImGui::IsItemActive();
}

void App::draw_workspace_tabs()
{
  workspace_changes_take();
  wm_.workspace_tabs.assign(workspaces_.size(), {});
  wm_.workspace_renaming = -1;
  /* The tabs as they lie: the dragged one where it would go. */
  std::vector<int> order;
  int dragged = -1;
  for (int i = 0; i < int(workspaces_.size()); i++) {
    workspace_dockspace_id(workspaces_[i]); /* (Its number.) */
    if (workspace_dragging_ != 0 && workspaces_[i].number == workspace_dragging_) {
      dragged = i;
    }
    else {
      order.push_back(i);
    }
  }
  if (dragged >= 0) {
    workspace_drag_to_ = std::clamp(workspace_drag_to_, 0, int(order.size()));
    order.insert(order.begin() + workspace_drag_to_, dragged);
  }
  else {
    workspace_dragging_ = 0;
  }
  const auto rename = [&](Workspace &ws) {
    workspace_renaming_ = ws.number;
    workspace_rename_text_ = ws.name;
    workspace_rename_focus_ = true;
  };
  const auto rename_done = [&](int i) {
    workspace_renaming_ = 0;
    if (workspace_rename_text_ != workspaces_[i].name) {
      operator_call(ctx_, "screen.workspace_rename", {{"index", std::to_string(i)}, {"name", workspace_rename_text_}});
      workspace_changes_take();
    }
  };
  /* Changes wait until after the loop so the list isn't modified while drawing it. */
  int duplicate_index = -1, delete_index = -1;
  std::optional<WorkspaceKind> add_kind;

  for (const int i : order) {
    ImGui::PushID(workspaces_[i].number);
    if (workspace_renaming_ != 0 && workspaces_[i].number == workspace_renaming_) {
      wm_.workspace_renaming = i;
      if (workspace_tab_field(workspaces_[i].name, workspace_rename_text_, workspace_rename_focus_)) {
        rename_done(i);
      }
    }
    else {
      /* (Let go of after a drag isn't a click.) */
      if (workspace_tab(workspaces_[i].name.c_str(), i == wm_.workspace_index, nullptr, nullptr, i == dragged) &&
          i != dragged)
      {
        wm_.workspace_index = i;
      }
      if (dragged < 0 && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
        workspace_dragging_ = workspaces_[i].number;
        workspace_drag_grab_ = ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left].x - ImGui::GetItemRectMin().x;
        workspace_drag_to_ = i;
      }
      if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        rename(workspaces_[i]);
      }
    }
    wm_.workspace_tabs[i] = {ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x,
                             ImGui::GetItemRectMax().y};
    if (wm_.workspace_renaming != i && ImGui::IsItemHovered() &&
        ImGui::IsMouseReleased(ImGuiMouseButton_Right))
    {
      ImGui::OpenPopup("##workspace_menu");
    }
    if (ui_menu_begin("##workspace_menu")) {
      ImGui::TextDisabled("%s", workspaces_[i].name.c_str());
      ImGui::Separator();
      if (ui_menu_item("Rename")) {
        rename(workspaces_[i]);
      }
      if (ui_menu_item("Duplicate")) {
        duplicate_index = i;
      }
      if (ui_menu_item("Delete", nullptr, false, workspaces_.size() > 1)) {
        delete_index = i;
      }
      ui_menu_end();
    }
    ImGui::PopID();
    ImGui::SameLine(0.0f, 2.0f);
  }

  if (dragged >= 0) {
    const auto &tabs = wm_.workspace_tabs;
    const ImVec2 size(tabs[dragged][2] - tabs[dragged][0], tabs[dragged][3] - tabs[dragged][1]);
    const float left = tabs[order.front()][0], right = tabs[order.back()][2];
    const float x = std::clamp(ImGui::GetIO().MousePos.x - workspace_drag_grab_, left, std::max(left, right - size.x));
    workspace_tab_draw(ImVec2(x, tabs[dragged][1]), size, workspaces_[dragged].name.c_str(),
                       dragged == wm_.workspace_index, true);
    const auto middle = [&](int place) { return (tabs[order[place]][0] + tabs[order[place]][2]) * 0.5f; };
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      /* Back where it was; the button still held takes hold of nothing. */
      workspace_dragging_ = 0;
      ImGui::ClearActiveID();
    }
    else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      workspace_dragging_ = 0;
      if (workspace_drag_to_ != dragged) {
        operator_call(ctx_, "screen.workspace_move",
                      {{"index", std::to_string(dragged)}, {"to", std::to_string(workspace_drag_to_)}});
      }
    }
    /* Past the middle of the one beside it, they change places. */
    else if (workspace_drag_to_ > 0 && x < middle(workspace_drag_to_ - 1)) {
      workspace_drag_to_--;
    }
    else if (workspace_drag_to_ + 1 < int(order.size()) && x + size.x > middle(workspace_drag_to_ + 1)) {
      workspace_drag_to_++;
    }
  }

  if (workspace_tab("+", false, "Add Workspace", "plus")) {
    ImGui::OpenPopup("##add_workspace");
  }
  if (ImGui::BeginPopup("##add_workspace")) {
    ImGui::TextDisabled("General");
    ImGui::Separator();
    if (ImGui::MenuItem("Animation")) {
      add_kind = WorkspaceKind::Animation;
    }
    if (ImGui::MenuItem("Basic")) {
      add_kind = WorkspaceKind::Layout;
    }
    if (ImGui::MenuItem("Scripting")) {
      add_kind = WorkspaceKind::Scripting;
    }
    ImGui::EndPopup();
  }

  if (add_kind) {
    const char *base = *add_kind == WorkspaceKind::Scripting ? "Scripting" :
                       *add_kind == WorkspaceKind::Animation ? "Animation" :
                                                               "Basic";
    workspaces_.push_back(workspace_new(workspace_unique_name(base), *add_kind));
    wm_.workspace_index = int(workspaces_.size()) - 1;
  }
  if (duplicate_index >= 0) {
    /* Its areas and how they lie, as it is shown or was left (screen_keep). */
    Workspace copy = workspaces_[duplicate_index];
    copy.name = workspace_unique_name(copy.name);
    copy.number = 0;
    copy.layout_built = false;
    copy.built_frame = 0;
    std::map<int, int> numbers;
    for (Area &area : copy.areas) {
      if (area.id == wm_.viewport_active) {
        area.local_view = wm_.local_view;
      }
      area.split_request = AreaSplit::None;
      area.renaming_layer = 0;
      area.glide_start = -1.0;
      numbers[area.id] = next_area_id_;
      area.id = next_area_id_++;
    }
    screen_node_renumber(copy.layout, numbers);
    for (ScreenFloat &f : copy.floating) {
      screen_node_renumber(f.node, numbers);
    }
    workspaces_.insert(workspaces_.begin() + duplicate_index + 1, std::move(copy));
    wm_.workspace_index = duplicate_index + 1;
  }
  if (delete_index >= 0 && workspaces_.size() > 1) {
    workspaces_.erase(workspaces_.begin() + delete_index);
    if (wm_.workspace_index >= delete_index) {
      wm_.workspace_index = std::max(0, wm_.workspace_index - 1);
    }
    /* The one shown keeps its tool where only its number changed; shown itself, the one beside it is another. */
    if (workspace_shown_ == delete_index) {
      workspace_shown_ = int(workspaces_.size());
    }
    else if (workspace_shown_ > delete_index) {
      workspace_shown_--;
    }
  }
  wm_.workspace_count = int(workspaces_.size());
  workspace_changes_take();
}

/* The docking library keeps the layout's main node even with nothing left in it (its area closed, or dragged out to float),
 * an empty hole beside the rest: another node becomes the main one, and the empty one goes as any other does. */
static void layout_hole_close(const Workspace &workspace, ImGuiID dockspace_id)
{
  ImGuiDockNode *root = ImGui::DockBuilderGetNode(dockspace_id);
  ImGuiDockNode *hole = root ? ImGui::DockBuilderGetCentralNode(dockspace_id) : nullptr;
  if (!hole || !hole->ParentNode || !hole->IsLeafNode() || !hole->IsCentralNode()) {
    return;
  }
  for (const Area &area : workspace.areas) {
    /* (One whose window isn't there yet, or not in its node yet, still has it coming.) */
    const ImGuiWindow *window = ImGui::FindWindowByName(area.window_name().c_str());
    if (!window || window->DockId == hole->ID || window->DockNode == hole) {
      return;
    }
  }
  ImGuiDockNode *next = hole->ParentNode->ChildNodes[hole->ParentNode->ChildNodes[0] == hole ? 1 : 0];
  while (next && next->IsSplitNode()) {
    const ImGuiDockNode *a = next->ChildNodes[0], *b = next->ChildNodes[1];
    next = next->ChildNodes[a->Size.x * a->Size.y >= b->Size.x * b->Size.y ? 0 : 1];
  }
  if (!next) {
    return;
  }
  next->SetLocalFlags(next->LocalFlags | ImGuiDockNodeFlags_CentralNode);
  hole->SetLocalFlags(hole->LocalFlags & ~ImGuiDockNodeFlags_CentralNode);
  root->CentralNode = next;
  ImGui::DockBuilderRemoveNode(hole->ID);
  /* (Worked out again as the dockspace is next shown: the node may have merged into the one above it.) */
  root->CentralNode = nullptr;
}

void App::areas_split_requested(Workspace &workspace, ImGuiID dockspace_id)
{
  /* Indexing, not references: adding an area may move the others in memory. */
  for (size_t i = 0; i < workspace.areas.size(); i++) {
    if (workspace.areas[i].split_request == AreaSplit::None) {
      continue;
    }
    const AreaSplit split = workspace.areas[i].split_request;
    workspace.areas[i].split_request = AreaSplit::None;
    /* The new area starts as a copy of the one that was split. */
    Area added = workspace.areas[i];
    added.id = next_area_id_++;
    added.renaming_layer = 0;
    added.glide_start = -1.0;
    if (workspace.areas[i].id == wm_.viewport_active) {
      /* The one last used's is the window manager's. */
      added.local_view = wm_.local_view;
    }
    const ImGuiWindow *window = ImGui::FindWindowByName(workspace.areas[i].window_name().c_str());
    const ImGuiDockNode *root = window && window->DockNode ? ImGui::DockNodeGetRootNode(window->DockNode) : nullptr;
    if (window && (!root || (!root->IsDockSpace() && !root->HostWindow))) {
      /* Floating alone, it is a window of its own: both go into a node where it was. */
      const ImVec2 at = window->Pos, size = window->SizeFull;
      const std::string name = workspace.areas[i].window_name();
      const ImGuiID id = ImGui::DockBuilderAddNode(0, ImGuiDockNodeFlags_None);
      ImGui::DockBuilderSetNodePos(id, at);
      ImGui::DockBuilderSetNodeSize(id, size);
      ImGuiID new_node = 0, old_node = 0;
      ImGui::DockBuilderSplitNode(id, split == AreaSplit::Vertical ? ImGuiDir_Right : ImGuiDir_Down, 0.5f, &new_node, &old_node);
      ImGui::DockBuilderDockWindow(name.c_str(), old_node);
      ImGui::DockBuilderDockWindow(added.window_name().c_str(), new_node);
      ImGui::DockBuilderFinish(id);
    }
    else if (window) {
      ImGuiID new_node = 0, old_node = 0;
      ImGui::DockBuilderSplitNode(window->DockNode->ID, split == AreaSplit::Vertical ? ImGuiDir_Right : ImGuiDir_Down,
                                  0.5f, &new_node, &old_node);
      ImGui::DockBuilderDockWindow(added.window_name().c_str(), new_node);
      ImGui::DockBuilderFinish(dockspace_id);
    }
    workspace.areas.push_back(added);
  }
}

void App::draw_top_bar()
{
  /* The top bar is darker and a little taller than an area header. */
  ImGui::PushStyleColor(ImGuiCol_MenuBarBg, ui_col(UiColor::MenuBar));
  const ImGuiStyle &style = ImGui::GetStyle();
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(style.FramePadding.x * 1.4f, style.FramePadding.y * 1.6f));
  const bool open = ImGui::BeginMainMenuBar();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
  if (!open) {
    return;
  }

  /* Its menus and tabs slide when the window is too narrow for them. */
  {
    const ImGuiWindow *bar = ImGui::GetCurrentWindow();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const ImRect room = bar->MenuBarRect();
    header_row_begin("top_bar", room.Min, room.Max, ui_col(UiColor::MenuBar), !wm_.modal_running);
    ImGui::SetCursorScreenPos(ImVec2(at.x - header_row_shift(), at.y));
  }

  app_icon_draw();
  ImGui::SameLine();

  draw_file_menu();

  if (ImGui::BeginMenu("Edit")) {
    menu_operator(ctx_, "Undo", "ed.undo");
    menu_operator(ctx_, "Redo", "ed.redo");
    if (ImGui::BeginMenu("Undo History")) {
      for (size_t i = 0; i < undo_.size(); i++) {
        ImGui::MenuItem(undo_.step_name(i).c_str(), nullptr, i == undo_.active(), false);
      }
      ImGui::EndMenu();
    }
    ImGui::Separator();
    menu_operator(ctx_, "Operator Search...", "wm.search_operator");
    if (ImGui::MenuItem("Preferences...")) {
      show_preferences_ = true;
    }
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu("Render")) {
    menu_operator(ctx_, "Render Frame", "render.render");
    menu_operator(ctx_, "Render Animation...", "render.render_animation");
    if (ImGui::MenuItem("View Render", nullptr, show_render_, render_texture_ != 0)) {
      show_render_ = !show_render_;
    }
    ImGui::EndMenu();
  }

  if (ImGui::BeginMenu("Window")) {
    Workspace &workspace = workspaces_[wm_.workspace_index];
    if (ImGui::BeginMenu("New Area")) {
      for (EditorType type : EDITOR_TYPES) {
        if (ImGui::MenuItem(editor_type_label(type))) {
          /* Floating in the middle, each a little further than the last. */
          Area area{next_area_id_++, type};
          const ImGuiViewport *view = ImGui::GetMainViewport();
          const float step = ImGui::GetFrameHeight() * float(workspace.floating.size() % 8);
          area.place_w = view->WorkSize.x * 0.4f, area.place_h = view->WorkSize.y * 0.5f;
          area.place_x = view->WorkPos.x + (view->WorkSize.x - area.place_w) * 0.5f + step;
          area.place_y = view->WorkPos.y + (view->WorkSize.y - area.place_h) * 0.4f + step;
          workspace.areas.push_back(area);
        }
      }
      ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Reset Layout")) {
      workspace.layout_built = false;
      workspace.has_layout = false;
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Draw on iPad...", nullptr, ipad_server_running())) {
      operator_call(ctx_, "wm.ipad_draw_start");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s%s", operators().find("wm.ipad_draw_start")->description.c_str(),
                        preferences().python_tooltips ? "\n\nPython: oanim.ops.wm.ipad_draw_start()" : "");
    }
    ImGui::Separator();
    menu_operator(ctx_, "Next Workspace", "screen.workspace_cycle_next");
    menu_operator(ctx_, "Previous Workspace", "screen.workspace_cycle_prev");
    ImGui::Separator();
    ImGui::TextDisabled("Interface Scale: %d%%", int(wm_.ui_scale * 100.0f + 0.5f));
    menu_operator(ctx_, "Increase Interface Scale", "wm.ui_scale_increase");
    menu_operator(ctx_, "Decrease Interface Scale", "wm.ui_scale_decrease");
    menu_operator(ctx_, "Reset Interface Scale", "wm.ui_scale_reset");
    ImGui::Separator();
    const bool fullscreen = (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
    if (ImGui::MenuItem("Toggle Fullscreen", nullptr, fullscreen)) {
      SDL_SetWindowFullscreen(window_, !fullscreen);
    }
    ImGui::EndMenu();
  }

  const bool help_open = ImGui::BeginMenu("Help");
  if (!help_open) {
    help_menu_[0] = ImGui::GetItemRectMin().x;
    help_menu_[1] = ImGui::GetItemRectMin().y;
    help_menu_[2] = ImGui::GetItemRectMax().x;
    help_menu_[3] = ImGui::GetItemRectMax().y;
  }
  if (help_open) {
    menu_operator(ctx_, "Manual", "wm.manual");
    menu_operator(ctx_, "Python API Reference", "wm.python_docs");
    ImGui::Separator();
    menu_operator(ctx_, "Report a Bug...", "wm.report_bug");
    menu_operator(ctx_, "Suggest a Feature...", "wm.suggest_feature");
    ImGui::Separator();
    menu_operator(ctx_, "Splash Screen", "wm.splash");
    if (ImGui::MenuItem("About Open Animate")) {
      show_about_ = true;
    }
    ImGui::EndMenu();
  }

  /* A divider, then the workspace tabs. */
  {
    const float h = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float x = p.x + h * 0.35f;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(x, p.y + h * 0.2f), ImVec2(x, p.y + h * 0.8f),
                                        ui_col(UiColor::WindowTabEdge));
    ImGui::Dummy(ImVec2(h * 0.7f, h));
    ImGui::SameLine();
  }
  draw_workspace_tabs();
  header_row_end(ImGui::GetStyle().ItemSpacing.x);

  /* Hidden workspaces keep their docking layout alive while another one is shown. */
  for (int i = 0; i < int(workspaces_.size()); i++) {
    if (i != wm_.workspace_index && workspaces_[i].layout_built) {
      ImGui::DockSpace(workspace_dockspace_id(workspaces_[i]), ImVec2(0, 0), ImGuiDockNodeFlags_KeepAliveOnly);
    }
  }

  ImGui::EndMainMenuBar();
}

/* The file name, with the folder in a tooltip; the ## part keeps same-named files apart. */
static bool menu_file_item(const std::string &path, const std::string &label)
{
  const bool clicked = ImGui::MenuItem((label + "##" + path).c_str());
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("%s", path.c_str());
  }
  return clicked;
}

void App::draw_file_menu()
{
  if (!ImGui::BeginMenu("File")) {
    return;
  }
  menu_operator(ctx_, "New", "wm.read_homefile");
  menu_operator(ctx_, "Open...", "wm.open_mainfile");
  if (ImGui::BeginMenu("Open Recent")) {
    const std::vector<std::string> files = recent_files();
    if (files.empty()) {
      ImGui::MenuItem("No recent files", nullptr, false, false);
    }
    for (const std::string &file : files) {
      const std::u8string name = std::filesystem::path(std::u8string(file.begin(), file.end())).filename().u8string();
      if (menu_file_item(file, std::string(name.begin(), name.end()))) {
        operator_call(ctx_, "wm.open_mainfile", {{"filepath", file}});
      }
    }
    ImGui::EndMenu();
  }
  menu_operator(ctx_, "Revert", "wm.revert_mainfile");
  if (ImGui::BeginMenu("Recover")) {
    menu_operator(ctx_, "Last Session", "wm.recover_last_session");
    menu_operator(ctx_, "Auto Save...", "wm.recover_auto_save");
    ImGui::EndMenu();
  }
  ImGui::Separator();
  menu_operator(ctx_, "Save", "wm.save_mainfile");
  menu_operator(ctx_, "Save As...", "wm.save_as_mainfile");
  menu_operator(ctx_, "Save Copy...", "wm.save_copy");
  menu_operator(ctx_, "Save Copy Without Personal Brushes...", "wm.save_copy", {{"personal_brushes", "0"}});
  menu_operator(ctx_, "Save Incremental", "wm.save_incremental");
  ImGui::Separator();
  if (ImGui::BeginMenu("Import")) {
    menu_operator(ctx_, "Media (Image, Video, Sound)...", "media.add");
    menu_operator(ctx_, "Brushes...", "brush.import_open");
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("Export")) {
    menu_operator(ctx_, "SVG (Current Frame)...", "export.svg");
    menu_operator(ctx_, "PDF (Current Frame)...", "export.pdf", {{"frames", "CURRENT"}});
    menu_operator(ctx_, "PDF (Frame Range, a Page a Frame)...", "export.pdf", {{"frames", "RANGE"}});
    ImGui::EndMenu();
  }
  ImGui::Separator();
  menu_operator(ctx_, "Quit", "wm.quit");
  ImGui::EndMenu();
}

/* The same window's other question: the file being saved was saved over since it was opened (by another window). */
void App::draw_saved_over_prompt()
{
  const size_t slash = wm_.filepath.find_last_of("/\\");
  const std::string name = slash == std::string::npos ? wm_.filepath : wm_.filepath.substr(slash + 1);
  ImGui::Text("\"%s\" has been saved by another window or program since you opened it here.", name.c_str());
  ImGui::TextUnformatted("Saving now replaces what it saved.");
  ImGui::Spacing();
  enum { None, Over, As, Cancel } choice = None;
  if (ImGui::Button("Save Anyway")) {
    choice = Over;
  }
  ImGui::SameLine();
  if (ImGui::Button("Save As...")) {
    choice = As;
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    choice = Cancel;
  }
  if (choice == None) {
    return;
  }
  wm_.confirm_operator.clear();
  wm_.confirm_args.clear();
  const std::function<void()> then = std::exchange(wm_.confirm_then, {});
  ImGui::CloseCurrentPopup();
  if (choice != Cancel) {
    document_save_confirmed(ctx_, choice == As, then);
  }
}

/* Asks before New, Open, Recover or Quit throw away unsaved changes. */
void App::draw_unsaved_changes_prompt()
{
  const char *popup = "Unsaved Changes";
  if (!wm_.confirm_operator.empty() && !ImGui::IsPopupOpen(popup)) {
    ImGui::OpenPopup(popup);
  }
  if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    return;
  }
  const std::string idname = wm_.confirm_operator;
  OpArgs args = wm_.confirm_args;
  args["confirmed"] = "1";
  const bool revert = idname == "wm.revert_mainfile";
  if (idname == "wm.save_mainfile") {
    draw_saved_over_prompt();
    ImGui::EndPopup();
    return;
  }
  const char *when = idname == "wm.quit"            ? "quitting"
                     : idname == "wm.read_homefile" ? "starting a new document"
                     : idname == "wm.open_mainfile" ? "opening another file"
                                                    : "recovering";
  if (revert) {
    ImGui::TextUnformatted("Revert to the saved file? Unsaved changes will be lost.");
  }
  else {
    ImGui::Text("Save changes before %s?", when);
  }
  ImGui::Spacing();

  enum { None, Save, Discard, Cancel } choice = None;
  if (!revert && ImGui::Button("Save")) {
    choice = Save;
  }
  if (!revert) {
    ImGui::SameLine();
  }
  if (ImGui::Button(revert ? "Revert" : "Don't Save")) {
    choice = Discard;
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    choice = Cancel;
  }
  if (choice != None) {
    wm_.confirm_operator.clear();
    wm_.confirm_args.clear();
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();

  if (choice == Save) {
    document_save_then(ctx_, [this, idname, args] { operator_call(ctx_, idname, args); });
  }
  else if (choice == Discard) {
    operator_call(ctx_, idname, args);
  }
}

/* Without an asset library the app asks for a folder to set one up in. */
/* Where to report a bug, said once: after the first start's splash (or the crash report offered after it), a note
 * under the Help menu pointing at it. It takes neither the mouse nor the keyboard; any click or key lets it go. */
void App::draw_report_hint()
{
  Preferences &prefs = preferences();
  if (!report_hint_showing_) {
    if (!report_hint_allowed_ || prefs.report_hint_shown || !asset_library_ready() || splash_is_open() ||
        bug_report_is_open() || bug_report_crash_waiting() || ImGui::GetTopMostPopupModal() ||
        help_menu_[2] <= help_menu_[0])
    {
      return;
    }
    report_hint_showing_ = true;
    prefs.report_hint_shown = true;
    preferences_save();
  }
  bool gone = ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right) ||
              ImGui::IsMouseClicked(ImGuiMouseButton_Middle) || ImGui::GetIO().MouseWheel != 0.0f || trackpad_used();
  for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END && !gone; key++) {
    gone = ImGui::IsKeyPressed(ImGuiKey(key), false) && !(key >= ImGuiKey_MouseLeft && key <= ImGuiKey_MouseWheelY);
  }
  if (gone) {
    report_hint_showing_ = false;
    return;
  }
  const float u = ImGui::GetFrameHeight() / 21.0f;
  const char *title = "Found a bug?";
  const char *body = "Help > Report a Bug makes a report to send.";
  ImFont *bold = theme_font_bold();
  const float fs = ImGui::GetFontSize();
  const float pad = std::round(8.0f * u), gap = std::round(3.0f * u), arrow = std::round(6.0f * u);
  const ImVec2 title_size = bold->CalcTextSizeA(fs, FLT_MAX, 0.0f, title);
  const ImVec2 body_size = ImGui::CalcTextSize(body);
  const float w = std::max(title_size.x, body_size.x) + pad * 2.0f;
  const float h = title_size.y + gap + body_size.y + pad * 2.0f;
  const float tip_x = std::round((help_menu_[0] + help_menu_[2]) * 0.5f);
  const float top = std::round(help_menu_[3] + arrow);
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  const float left = std::round(std::clamp(tip_x - pad * 2.0f, vp->WorkPos.x + gap, vp->WorkPos.x + vp->WorkSize.x - w - gap));
  ImDrawList *dl = ImGui::GetForegroundDrawList();
  const ImU32 bg = ImGui::GetColorU32(ImGuiCol_PopupBg, 1.0f);
  const ImU32 edge = ImGui::GetColorU32(ImGuiCol_Border);
  const float round = std::round(4.0f * u);
  /* Its base a pixel into the box, over the box's edge. */
  const ImVec2 a(tip_x - arrow, top + 1.0f), b(tip_x, top - arrow), c(tip_x + arrow, top + 1.0f);
  dl->AddRectFilled(ImVec2(left, top), ImVec2(left + w, top + h), bg, round);
  dl->AddRect(ImVec2(left, top), ImVec2(left + w, top + h), edge, round);
  dl->AddTriangleFilled(a, b, c, bg);
  dl->AddLine(a, b, edge);
  dl->AddLine(b, c, edge);
  dl->AddText(bold, fs, ImVec2(left + pad, top + pad), ImGui::GetColorU32(ImGuiCol_Text), title);
  dl->AddText(ImVec2(left + pad, top + pad + title_size.y + gap), ImGui::GetColorU32(ImGuiCol_Text), body);
}

void App::draw_asset_library_prompts()
{
  const bool ready = asset_library_ready();

  const char *setup = "Set Up Asset Library";
  if (!ready && !ImGui::IsPopupOpen(setup)) {
    ImGui::OpenPopup(setup);
  }
  if (ImGui::BeginPopupModal(setup, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
    ImGui::TextUnformatted("Open Animate keeps its brushes in an asset library folder, shared by all your documents.");
    if (preferences().asset_library.empty()) {
      ImGui::TextUnformatted("Pick a folder where Open Animate can set one up.");
    }
    else {
      ImGui::Text("The asset library at %s can't be found.", preferences().asset_library.c_str());
      ImGui::TextUnformatted("Pick a folder for a new one, or find the old one.");
    }
    ImGui::Spacing();
    if (ImGui::Button("Choose Folder...")) {
      operator_call(ctx_, "preferences.asset_library_set");
    }
    if (ready) {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }

}

/* Renders the current frame through the camera: the document's size, background, render
 * quality and render samples. */
void App::render_frame()
{
  wm_.render_requested = false;
  if (!render_renderer_) {
    render_renderer_ = std::make_unique<SceneRenderer>();
  }
  const int width = std::max(doc_.width, 1), height = std::max(doc_.height, 1);
  /* The camera's frame (data/camera.hh) fills the picture: 2 units tall in its own space. */
  const float scale = float(height) * 0.5f;
  const Transform2D document_to_pixels = Transform2D{scale, 0, 0, scale, float(width) * 0.5f, float(height) * 0.5f} *
                                         camera_to_frame(doc_);
  const uint64_t start = SDL_GetTicksNS();
  render_transparent_ = doc_.render_transparent;
  render_renderer_->set_clear_background(render_transparent_);
  render_texture_ = render_renderer_->render(doc_, width, height, document_to_pixels, doc_.render_quality,
                                             doc_.render_samples, &doc_.background);
  glFinish();
  render_seconds_ = double(SDL_GetTicksNS() - start) * 1e-9;
  render_frame_ = document_frame(doc_);
  render_width_ = width;
  render_height_ = height;
  show_render_ = render_texture_ != 0;
  char text[128];
  std::snprintf(text, sizeof(text), "Rendered frame %d (%d x %d, %d samples) in %.2f s", render_frame_, width, height,
                render_renderer_->samples(), render_seconds_);
  report(ReportType::Info, text);
}

/* Saves the last render as a PNG. */
static void render_save_png(SceneRenderer &renderer, const std::string &path)
{
  std::vector<uint8_t> pixels;
  int width = 0, height = 0;
  if (!renderer.read_pixels_straight(pixels, &width, &height)) {
    return;
  }
  SDL_Surface *surface = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, pixels.data(), width * 4);
  const bool saved = surface && SDL_SavePNG(surface, path.c_str());
  SDL_DestroySurface(surface);
  report(saved ? ReportType::Info : ReportType::Error,
         saved ? "Saved render to " + path : "Could not save " + path + ": " + SDL_GetError());
}

void App::render_save_as()
{
  char name[64];
  std::snprintf(name, sizeof(name), "_%04d.png", render_frame_);
  SceneRenderer *renderer = render_renderer_.get();
  file_dialog_save("PNG images", "png", doc_.name + name, [renderer](const std::string &path) {
    std::string file = path;
    if (file.size() < 4 || file.compare(file.size() - 4, 4, ".png") != 0) {
      file += ".png";
    }
    render_save_png(*renderer, file);
  });
}

void App::render_copy()
{
  std::vector<uint8_t> pixels;
  int width = 0, height = 0;
  std::string error;
  if (!render_renderer_ || !render_renderer_->read_pixels_straight(pixels, &width, &height) ||
      !clipboard_set_image(pixels.data(), width, height, &error))
  {
    report(ReportType::Error, "Could not copy the render: " + (error.empty() ? std::string("there is none") : error));
    return;
  }
  char text[96];
  std::snprintf(text, sizeof(text), "Copied the render (%d x %d) to the clipboard", width, height);
  report(ReportType::Info, text);
}

/* The render window: the last render, fitted to the window, with Save As; right-click (or Ctrl C)
 * copies it. */
void App::draw_render_result()
{
  if (!show_render_ || !render_texture_) {
    return;
  }
  const ImGuiViewport *main = ImGui::GetMainViewport();
  ImGui::SetNextWindowSize(ImVec2(main->Size.x * 0.6f, main->Size.y * 0.6f), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowPos(main->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
  if (!ImGui::Begin("Render Result", &show_render_, ImGuiWindowFlags_NoCollapse)) {
    ImGui::End();
    return;
  }
  if (ImGui::Button("Save As...")) {
    render_save_as();
  }
  ImGui::SameLine();
  ImGui::TextDisabled("Frame %d  |  %d x %d  |  %d samples  |  %.2f s", render_frame_, render_width_, render_height_,
                      render_renderer_->samples(), render_seconds_);
  /* Fit the image to the window, keeping its shape. */
  const ImVec2 avail = ImGui::GetContentRegionAvail();
  const float scale = std::min(avail.x / float(render_width_), avail.y / float(render_height_));
  const ImVec2 size(float(render_width_) * scale, float(render_height_) * scale);
  const ImVec2 cursor = ImGui::GetCursorScreenPos();
  const ImVec2 at(cursor.x + (avail.x - size.x) * 0.5f, cursor.y + (avail.y - size.y) * 0.5f);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  if (render_transparent_) {
    /* Over a checkerboard, where it is clear; its colours are premultiplied. */
    ImGui::RenderColorRectWithAlphaCheckerboard(dl, at, ImVec2(at.x + size.x, at.y + size.y), 0,
                                                std::round(ui_space(8.0f)), ImVec2(0, 0));
    dl->AddCallback([](const ImDrawList *, const ImDrawCmd *) { glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); }, nullptr);
  }
  dl->AddImage(ImTextureRef(ImTextureID(intptr_t(render_texture_))), at, ImVec2(at.x + size.x, at.y + size.y),
               ImVec2(0, 1), ImVec2(1, 0));
  if (render_transparent_) {
    dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
  }
  ImGui::Dummy(avail);
  if (ImGui::BeginPopupContextItem("##render_menu")) {
    if (ImGui::MenuItem("Copy Image", "Ctrl C")) {
      render_copy();
    }
    if (ImGui::MenuItem("Save As...")) {
      render_save_as();
    }
    ImGui::EndPopup();
  }
  if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput &&
      ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C))
  {
    render_copy();
  }
  ImGui::End();
}

/* What is drawn of each layer is kept while its revision stays (see Revision). A frame that may have changed
 * things nobody said which gives every layer a new one: the frame moved or plays, a script ran, a change was
 * marked without an undo step, a field is being dragged, or the mouse is down (or a tool runs) for anything
 * but a point move, which says which layers it moves, or a line being drawn, which changes nothing until it
 * lifts (ui_changes_unknown), or a raster selection being dragged, which changes only the selection (Move Pixels says
 * which layer it paints). Undo steps say which layers changed. */
void App::revisions_check_frame(bool after_ui)
{
  bool unknown = python::python_runs() != revision_python_runs_ ||
                 undo_.unknown_changes() != revision_unknown_changes_;
  if (!after_ui) {
    unknown = unknown || doc_.frame_current != revision_frame_ || wm_.playing;
  }
  else {
    const bool precise = viewport_precise_edit();
    /* Panning or zooming the view with the middle button changes nothing (and the viewport's last image, moved,
     * stands for it). */
    const bool navigating = (viewport_navigating() && !ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
                             !ImGui::IsMouseDown(ImGuiMouseButton_Right)) ||
                            viewport_nav_bar_navigating();
    unknown = unknown || ui_changes_unknown(ImGui::IsAnyItemActive(), ImGui::IsAnyMouseDown(),
                                            wm_.modal_running && !wm_.box_selecting, precise, navigating,
                                            viewport_stroke_drawing() || raster_select_busy() || wm_.box_selecting);
    /* A Boolean modifier makes a layer from others: a move of theirs changes it too. */
    /* Precise drags say what they edit, but still edit: counted too. */
    ui_edits_ += unknown || (wm_.modal_running && !wm_.box_selecting) ? 1 : 0;
    if (precise && !unknown) {
      for (const Layer *l : document_layers_flat(doc_)) {
        for (const Modifier &m : l->modifiers) {
          unknown = unknown || m.type == ModifierType::Boolean;
        }
      }
    }
  }
  if (unknown) {
    document_touch_all(doc_);
  }
  revision_frame_ = doc_.frame_current;
  revision_python_runs_ = python::python_runs();
  revision_unknown_changes_ = undo_.unknown_changes();
  if (after_ui) {
    revisions_verify();
  }
}

/* OANIM_CHECK_REVISIONS: every layer compared with how it was last frame; one that changed while its revision
 * stayed is reported (its drawing would show out of date). For finding edits that forget to say so. */
void App::revisions_verify()
{
#pragma warning(suppress : 4996)
  static const bool on = std::getenv("OANIM_CHECK_REVISIONS") != nullptr;
  if (!on) {
    return;
  }
  static std::map<uint64_t, Layer> seen;
  static std::set<uint64_t> reported;
  for (const Layer *flat : document_layers_flat(doc_)) {
    Layer &l = *layer_find(doc_, flat->id);
    std::vector<Layer> children;
    std::swap(children, l.children);
    const auto it = seen.find(l.id);
    if (it != seen.end() && it->second.revision.value == l.revision.value && !(it->second == l) &&
        reported.insert(l.id).second)
    {
      report(ReportType::Warning, "Revision check: layer \"" + l.name + "\" changed without a new revision", false);
      std::fprintf(stderr, "Revision check: layer \"%s\" changed without a new revision\n", l.name.c_str());
    }
    seen[l.id] = l;
    std::swap(children, l.children);
  }
}

void App::record_selection()
{
  /* No revision given since the last look and no step: the selection is as it was. */
  if (revision_latest() == selection_seen_revision_ && undo_.change_count() == selection_seen_changes_) {
    return;
  }
  /* Mid-drag or playing nothing is recorded: looked at once it's over (hashing every point's selection each frame
   * of a drag costs a big document milliseconds, and playing changes no selection). */
  if (wm_.modal_running || ImGui::IsAnyMouseDown() || wm_.playing) {
    return;
  }
  /* Nor while a text layer's words are typed in the Text tab: each letter makes its points again, none of them picked by
   * anyone. (On the canvas each letter marks the document changed, below.) */
  if (properties_words_typed()) {
    return;
  }
  selection_seen_revision_ = revision_latest();
  const uint64_t selection = document_selection_hash(doc_);
  if (undo_.change_count() != selection_seen_changes_) {
    /* Something was recorded (or undone) since: that is the selection the history has. */
    selection_seen_changes_ = undo_.change_count();
    selection_seen_ = selection;
    return;
  }
  if (selection == selection_seen_ || wm_.modal_running || ImGui::IsAnyMouseDown()) {
    return;
  }
  undo_.push("Select", doc_);
  selection_seen_changes_ = undo_.change_count();
  selection_seen_ = selection;
}

void App::render_to_file()
{
  WindowManager::RenderFile request = wm_.render_file;
  wm_.render_file.pending = false;
  if (!file_renderer_) {
    file_renderer_ = std::make_unique<SceneRenderer>();
  }
  const int width = request.width > 0 ? request.width : std::max(doc_.width, 1);
  const int height = request.height > 0 ? request.height : std::max(doc_.height, 1);
  /* As Render Frame: the camera's frame, 2 units tall, fills the picture. */
  const float scale = float(height) * 0.5f;
  const Transform2D document_to_pixels = Transform2D{scale, 0, 0, scale, float(width) * 0.5f, float(height) * 0.5f} *
                                         camera_to_frame(doc_);
  file_renderer_->set_show_guides(request.guides);
  file_renderer_->set_wait_for_media(true);
  /* A final render leaves guides out: with them it is as a viewport draws, which is always clear. */
  const bool clear = request.transparent || request.guides;
  file_renderer_->set_clear_background(clear);
  if (file_renderer_->render(doc_, width, height, document_to_pixels, doc_.render_quality, doc_.render_samples,
                             request.guides ? nullptr : &doc_.background) == 0)
  {
    report(ReportType::Error, "Could not render " + request.path);
    return;
  }
  glFinish();
  render_save_png(*file_renderer_, request.path);
}

void App::draw_ui()
{
  operator_search_run_picked(ctx_);
  if (wm_.render_requested) {
    render_frame();
  }
  if (wm_.render_file.pending) {
    render_to_file();
  }
  screen_apply();
  /* Panels open or folded as the project keeps them. */
  ui_bind_project(&doc_, &undo_);
  draw_top_bar();
  ui_status_bar_draw(ctx_, app_version());

  wm_.workspace_index = std::clamp(wm_.workspace_index, 0, int(workspaces_.size()) - 1);
  Workspace &workspace = workspaces_[wm_.workspace_index];
  /* Gone to another workspace (its tab, Ctrl Page Up/Down, or the one beside a deleted one): Basic picks the
   * Select Box tool and Animation the Motion Path tool; Scripting keeps the tool there was. */
  if (workspace_shown_ != wm_.workspace_index) {
    if (workspace_shown_ >= 0) {
      if (workspace.kind == WorkspaceKind::Layout) {
        operator_call(ctx_, "wm.tool_select");
      }
      else if (workspace.kind == WorkspaceKind::Animation) {
        operator_call(ctx_, "wm.tool_motion_path");
      }
    }
    workspace_shown_ = wm_.workspace_index;
  }
  const ImGuiID dockspace_id = workspace_dockspace_id(workspace);
  if (workspace.layout_built) {
    layout_hole_close(workspace, dockspace_id);
  }
  ImGui::DockSpaceOverViewport(dockspace_id, ImGui::GetMainViewport());
  if (!workspace.layout_built) {
    if (workspace.has_layout) {
      build_layout(workspace, dockspace_id);
    }
    else {
      build_default_layout(workspace, dockspace_id);
    }
    workspace.layout_built = true;
    workspace.built_frame = ImGui::GetFrameCount();
  }
  areas_split_requested(workspace, dockspace_id);

  std::string hovered_area = "Window";
  wm_.mouse_in_viewport = false;
  for (Area &area : workspace.areas) {
    if (area_draw(area, ctx_)) {
      hovered_area = editor_keymap_name(area.type);
    }
  }
  std::erase_if(workspace.areas, [](const Area &area) { return !area.open; });
  if (const ImGuiID typed_in = text_tool_viewport();
      typed_in != 0 && std::none_of(workspace.areas.begin(), workspace.areas.end(), [&](const Area &area) {
        return area.type == EditorType::Viewport && ImHashStr(area.window_name().c_str()) == typed_in;
      }))
  {
    /* Left on, the typing would keep every key. */
    text_tool_viewport_gone(ctx_);
  }
  screen_keep();
  ctx_.area_type = hovered_area;
  /* A G/R/S/E request no viewport picked up (the mouse wasn't over one) expires. */
  wm_.transform_request = 0;
  /* So do the Motion Path tool's: pressed over its shelf or the toolbar, or over a timeline with no timing chart. */
  wm_.path_keys_request = 0;
  wm_.path_scale_request = wm_.path_chart_scale_request = wm_.path_dots_request = false;
  if (wm_.menu_request == "motion_path_handles") {
    wm_.menu_request.clear();
  }
  /* What a drawing's tile or a controller's spot under the mouse shows in the viewports goes with its panel. */
  asset_shelf_preview_check(ctx_);
  controller_spots_preview_check();

  operator_search_draw(ctx_);
  draw_unsaved_changes_prompt();
  file_dialog_overwrite_draw();
  draw_render_result();
  if (preferences_window_open_requested()) {
    show_preferences_ = true;
  }
  preferences_window_draw(ctx_, &show_preferences_);
  /* The asset library's prompt first: the splash waits for it. But not while the splash offers an older version's
   * settings, which name the library. */
  const bool offer = settings_offered() && splash_is_open();
  if (!offer) {
    draw_asset_library_prompts();
  }
  if (offer || asset_library_ready()) {
    splash_draw(ctx_, app_version(), show_preferences_);
  }
  ui_eyedropper_overlay();
  if (color_picker_step_take() && ctx_.undo && ctx_.document) {
    ctx_.undo->push("Color", *ctx_.document);
  }
  ui_layer_eyedropper_overlay();
  if (!show_preferences_) {
    colour_sample_cancel();
  }
  const bool finding = colour_sample_on();
  colour_sample_overlay();
  if (finding && !colour_sample_on() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
    ui_right_click_spend(); /* (Its release would open the menu of what is under it.) */
  }
  ui_flash_update(wm_);

  ipad_window_draw(ctx_);
  /* After a crash: the report offered once nothing else is asked. */
  if (bug_report_crash_waiting() && asset_library_ready() && !splash_is_open() && !ImGui::GetTopMostPopupModal()) {
    bug_report_crash_show();
  }
  bug_report_window_draw(ctx_);
  render_animation_window_draw(ctx_);
  brush_pack_windows_draw(ctx_);
  draw_report_hint();
  if (show_about_) {
    ImGui::OpenPopup("About Open Animate");
    show_about_ = false;
  }
  if (ImGui::BeginPopupModal("About Open Animate", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::Text("Open Animate %s", app_version());
    ImGui::TextDisabled("2D animation and rigging");
    ImGui::TextDisabled("Dear ImGui %s", IMGUI_VERSION);
    if (ImGui::Button("Close")) {
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }
}

}  // namespace oanim

