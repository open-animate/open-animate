#pragma once

/* The application: owns the document, undo history and window, and runs the main loop.
 * In background mode (--background) it only runs Python scripts and exits, with no window. */

#include <memory>
#include <string>
#include <vector>

#include <SDL3/SDL_events.h>

#include "imgui.h"
#include "imgui_internal.h"

#include "data/document.hh"
#include "editors/editors.hh"
#include "gpu/scene_renderer.hh"
#include "ops/undo.hh"
#include "wm/context.hh"
#include "wm/pointer_track.hh"

struct SDL_Window;
struct SDL_GLContextState;

namespace oanim {

/* A workspace: a saved screen layout for one kind of work, chosen from the top bar's tabs,
 * Basic (Layout in files and in the code), Animation or Scripting. Each keeps its own areas and docking layout; going to
 * Basic picks the Select Box tool and going to Animation the Motion Path tool. */
enum class WorkspaceKind { Layout, Scripting, Animation };

struct Workspace {
  std::string name;
  WorkspaceKind kind;
  std::vector<Area> areas;
  /* Its own number for as long as the app runs, which its docking goes by: its name can change. 0: none yet. */
  int number = 0;
  bool layout_built = false;
  /* UI frame it was built in: a new layout settles over the first few. */
  int built_frame = 0;
  /* The layout to build (a file's), then as it is shown, kept while the workspace is hidden; none: its kind's default. */
  bool has_layout = false;
  ScreenNode layout;
  std::vector<ScreenFloat> floating;
};

struct LaunchOptions {
  bool background = false;
  std::vector<std::string> python_files;
  std::vector<std::string> python_exprs;
  /* A .oanim file to open before running scripts. */
  std::string open_file;
};

class App {
 public:
  /* Returns the process exit code. */
  int run(const LaunchOptions &options);

 private:
  bool window_init();
  void window_exit();
  void main_loop();
  void update_number_grab();
  /* A modal's Continuous Grab (wm/cursor.hh): taken on or off at the start of each frame, and each mouse move
   * mapped (the cursor wrapped round inside the editor, the move ImGui gets running on past its edges); false: a
   * move the system queued before the last wrap, dropped. */
  void update_cursor_wrap();
  bool cursor_wrap_motion(SDL_Event &event);
  void handle_event(const SDL_Event &event);
  void playback_update();
  /* The frame last shown, to play a frame's sound when scrubbing moves it. */
  int scrub_frame_ = -1;
  void draw_ui();
  /* A selection changed with no undo step of its own gets one ("Select"), once the mouse is up. */
  void record_selection();
  uint64_t selection_seen_changes_ = ~uint64_t(0);
  uint64_t selection_seen_ = 0;
  /* The newest revision when the selection was last looked at: none since, nothing could have changed. */
  uint64_t selection_seen_revision_ = 0;
  /* Revisions (see Revision): what was seen last frame, to tell whether this one may have changed anything
   * nobody said; and, with OANIM_CHECK_REVISIONS set, every layer as it was, to catch changes made
   * without a new revision. */
  int revision_frame_ = 0;
  uint64_t revision_python_runs_ = 0;
  uint64_t revision_unknown_changes_ = 0;
  /* Grows with every frame the UI may have edited something unsaid (a field dragged, a modal, a click): with Python
   * runs, undo steps and operators run, the stamp of edits animation_sync_playing keeps what it found by. */
  uint64_t ui_edits_ = 0;
  void revisions_check_frame(bool after_ui);
  void revisions_verify();
  void draw_top_bar();
  void build_default_layout(Workspace &workspace, unsigned int dockspace_id);
  void build_layout(Workspace &workspace, unsigned int dockspace_id);
  Workspace workspace_new(const std::string &name, WorkspaceKind kind);
  std::vector<Workspace> workspaces_default();
  /* A file's workspaces put in place of the ones shown (WindowManager::screen_load), and the ones shown put into
   * WindowManager::screen, marking the file unsaved when an area was split, closed, moved or given another editor, or
   * a workspace added or deleted (resizing one isn't an edit). */
  void screen_apply();
  void screen_keep();
  std::string workspace_unique_name(const std::string &base) const;
  void draw_workspace_tabs();
  /* Does to the workspaces what screen.workspace_move and screen.workspace_rename were asked for
   * (WindowManager::workspace_moves, workspace_renamed). */
  void workspace_changes_take();
  void areas_split_requested(Workspace &workspace, unsigned int dockspace_id);
  void update_window_title();
  void draw_file_menu();
  void render_frame();
  void draw_render_result();
  /* The last render: Save As (a file dialog) and Copy Image (to the clipboard). */
  void render_save_as();
  void render_copy();
  void draw_unsaved_changes_prompt();
  void draw_saved_over_prompt();
  void draw_asset_library_prompts();
  void draw_report_hint();

  Document doc_;
  UndoStack undo_;
  WindowManager wm_;
  Context ctx_;

  std::vector<Workspace> workspaces_;
  /* The workspace drawn last frame: another one now was just gone to, and picks its tool. -1 at launch, which picks
   * none. */
  int workspace_shown_ = -1;
  int next_area_id_ = 1;
  /* The tab whose name is being typed (its Workspace::number, 0: none), the text, and whether its field is yet to
   * take the keyboard. */
  int workspace_renaming_ = 0;
  std::string workspace_rename_text_;
  bool workspace_rename_focus_ = false;
  /* The tab being dragged (its Workspace::number, 0: none), how far into it the mouse took hold, and the place it
   * would go to now. */
  int workspace_dragging_ = 0;
  float workspace_drag_grab_ = 0.0f;
  int workspace_drag_to_ = 0;
  /* The workspaces as screen_keep last saw them, by name: their areas, and how they lie (empty: not shown yet). */
  std::vector<std::pair<std::string, std::pair<std::string, std::string>>> screen_seen_;
  bool show_about_ = false;
  /* The pointer to Help > Report a Bug: may show (started as a person starts it, not by a script), is showing, and
   * the Help menu's place in the menu bar as last drawn closed (left, top, right, bottom). */
  bool report_hint_allowed_ = false;
  bool report_hint_showing_ = false;
  float help_menu_[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  /* A number field's scrub has the mouse grabbed (relative mouse mode). */
  bool number_grab_ = false;
  /* A modal's Continuous Grab: the editor it wraps in, how far the mouse ImGui sees is from the cursor's own place
   * (the wraps added up), and when the cursor was last put back round (ns). */
  struct {
    bool active = false;
    float lo_x = 0.0f, lo_y = 0.0f, hi_x = 0.0f, hi_y = 0.0f;
    float ox = 0.0f, oy = 0.0f;
    uint64_t warped_ns = 0;
  } wrap_;
  /* Whether the pen or the mouse is the pointer: a pen's lift doesn't flash the cursor where the mouse was. */
  PointerTrack pointer_;
  /* The button release held back while the pen is on the tablet, sent as it lifts. */
  SDL_Event release_held_ = {};
  /* Keys pressed while a click is still on its way to the tools (ImGui hands a click's press and release over one
   * frame each), held until it has arrived: G right after clicking a point moves that point, as its selection is
   * there by then. */
  std::vector<SDL_Event> held_keys_;
  bool click_arriving() const;
  /* A press elsewhere than in the field being typed in, kept from ImGui (with what came after it) until the field has
   * been drawn again and has made its edit: what is pressed may change what the field is for, and is often drawn first.
   * The press the field was ended for, and the last one let by, by ImGui's numbers for its events. */
  ImGuiID typing_ended_press_ = 0, typing_passed_press_ = 0;
  std::vector<ImGuiInputEvent> press_waits_for_typing();
  /* The focus lost while the mouse's button was held, told to ImGui a frame after the release made for it. */
  SDL_Event focus_lost_ = {};
  bool focus_lost_held_ = false;
  void focus_lost_give();
  /* Files dropped while something is being moved, opened once it is let go of: what is moving would put its own
   * document back over a file opened meanwhile. */
  struct HeldDrop {
    SDL_Event event;
    std::string path;
  };
  std::vector<HeldDrop> held_drops_;
  /* Shortcuts, files dropped and the window closed while a text field was typed in, a frame later: the field ended in
   * frame `typing_ended_`, and its edit is made as the next is drawn. */
  std::vector<HeldDrop> typing_waits_;
  int typing_ended_ = 0;
  bool typing_ends_for(const SDL_Event &event) const;
  bool drop_waits() const;
  bool show_preferences_ = false;
  /* The last render (Render Frame), shown in the Render Result window. */
  std::unique_ptr<SceneRenderer> render_renderer_;
  /* oanim.wm.render_png's: a renderer of its own, so the Render Result window keeps its picture. */
  std::unique_ptr<SceneRenderer> file_renderer_;
  void render_to_file();
  unsigned int render_texture_ = 0;
  bool show_render_ = false;
  int render_frame_ = 0;
  /* It was made without the background. */
  bool render_transparent_ = false;
  int render_width_ = 0, render_height_ = 0;
  double render_seconds_ = 0.0;
  std::string window_title_;

  SDL_Window *window_ = nullptr;
  SDL_GLContextState *gl_context_ = nullptr;
};

}  // namespace oanim
