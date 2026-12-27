#include "ops/builtin_ops.hh"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>

#include <SDL3/SDL_stdinc.h>

#include "core/log.hh"
#include "anim/animation.hh"
#include "anim/channel.hh"
#include "anim/motion_path.hh"
#include "assets/asset_library.hh"
#include "assets/brush_presets.hh"
#include "anim/edit_pose.hh"
#include "data/document.hh"
#include "editors/color_picker.hh"
#include "io/pdf_export.hh"
#include "wm/render_animation.hh"
#include "io/svg_export.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "python/py_runtime.hh"
#include "wm/context.hh"
#include "wm/file_dialog.hh"

namespace oanim {

/* What a vector file doesn't have, to say so: "" when all of it is there. */
static std::string vector_left_out(const VectorLeftOut &out)
{
  std::string text;
  const auto add = [&](size_t count, const char *one, const char *many) {
    if (count > 0) {
      text += (text.empty() ? "" : ", ") + std::to_string(count) + (count == 1 ? one : many);
    }
  };
  add(out.rasters.size(), " raster layer", " raster layers");
  add(out.gradients.size(), " gradient layer", " gradient layers");
  add(out.masked.size(), " layer's Alpha Masks", " layers' Alpha Masks");
  add(out.clipped.size(), " layer's Clip to Below", " layers' Clip to Below");
  add(out.under.size(), " layer's Line: Under", " layers' Line: Under");
  text = text.empty() ? "" : ". Left out: " + text;
  return out.blends.empty() ? text : text + ". Blend modes are drawn as Normal";
}

/* An export's file: the "filepath" argument (its extension added when missing), or, with a window, asked for in a
 * save dialog that runs `idname` again with it (false then: nothing yet). */
static bool export_path(Context &C, const char *idname, const char *filter_name, const char *extension,
                        const std::string &default_name, std::string *r_path)
{
  std::string path = op_arg(C, "filepath");
  if (path.empty()) {
    if (C.wm->background) {
      report(ReportType::Error, std::string(idname) + " needs a filepath without a window");
      return false;
    }
    Context *ctx = &C;
    OpArgs args = C.op_args ? *C.op_args : OpArgs{};
    const std::string op = idname;
    file_dialog_save(filter_name, extension, default_name, [ctx, args, op](const std::string &chosen) mutable {
      args["filepath"] = chosen;
      operator_call(*ctx, op, args);
    });
    return false;
  }
  if (std::filesystem::path(std::u8string(path.begin(), path.end())).extension() != std::string(".") + extension) {
    path += std::string(".") + extension;
  }
  *r_path = path;
  return true;
}


/* What undo leaves alone: the playhead (but for a step that belongs to a frame, step_frame_show), text blocks, so
 * undoing a drawing change never loses typed code, and what is shown (overlays, shading, Motion Paths: the Motion Path tool turns
 * them on without an undo step, so undoing a stroke would hide the path it was made on). The action being edited is undone with the rest: its
 * keys are swapped into the channels, so the two always go together. */
struct ViewState {
  int frame_current;
  std::vector<Text> texts;
  ViewportOverlays overlays;
  ViewportShading shading;
  std::map<std::string, bool> ui_open;
  ViewportView view;
  bool motion_paths;
  /* Onion Skins' own switch and look, set with no undo step (its Step, Fade and All Layers make steps). */
  bool onion_skin;
  OnionStyle onion_style;
  float onion_tint, onion_opacity;
  OnionMode onion_mode;
  int onion_before, onion_after;
  Color onion_color_before, onion_color_after;
  /* The timeline header's switches are how to edit, not what was made (Auto Keying). */
  bool auto_key;
  AutoKeyMode auto_key_mode;
  bool time_together;
  /* The timeline's filters and Lock: what it shows, set with no undo step. */
  bool timeline_only_selected;
  bool timeline_lock;
  std::vector<uint64_t> timeline_locked;
  int timeline_show;
  uint32_t timeline_kinds;
  std::string timeline_search;
  /* The Layers editor's groups, folded or open. */
  std::map<uint64_t, bool> folds;
};

static ViewState view_state_get(const Document &doc)
{
  return {doc.frame_current, doc.texts,     doc.overlays,      doc.shading, doc.ui_open,
          doc.view,          doc.motion_paths, doc.onion_skin, doc.onion_style, doc.onion_tint,
          doc.onion_opacity, doc.onion_mode, doc.onion_before, doc.onion_after, doc.onion_color_before,
          doc.onion_color_after, doc.auto_key, doc.auto_key_mode, doc.time_together,
          doc.timeline_only_selected, doc.timeline_lock, doc.timeline_locked, doc.timeline_show,
          doc.timeline_kinds, doc.timeline_search, document_folds(doc)};
}

static void view_state_restore(Document &doc, ViewState &view)
{
  doc.frame_current = view.frame_current;
  doc.texts = std::move(view.texts);
  doc.overlays = view.overlays;
  doc.shading = view.shading;
  doc.ui_open = std::move(view.ui_open);
  doc.view = view.view;
  doc.motion_paths = view.motion_paths;
  doc.onion_skin = view.onion_skin;
  doc.onion_style = view.onion_style;
  doc.onion_tint = view.onion_tint;
  doc.onion_opacity = view.onion_opacity;
  doc.onion_mode = view.onion_mode;
  doc.onion_before = view.onion_before;
  doc.onion_after = view.onion_after;
  doc.onion_color_before = view.onion_color_before;
  doc.onion_color_after = view.onion_color_after;
  doc.auto_key = view.auto_key;
  doc.auto_key_mode = view.auto_key_mode;
  doc.time_together = view.time_together;
  doc.timeline_only_selected = view.timeline_only_selected;
  doc.timeline_lock = view.timeline_lock;
  doc.timeline_locked = std::move(view.timeline_locked);
  doc.timeline_show = view.timeline_show;
  doc.timeline_kinds = view.timeline_kinds;
  doc.timeline_search = std::move(view.timeline_search);
  document_folds_set(doc, view.folds);
}

/* The frame a step undone or redone was made on, gone to so what it changes is in view, and the mode it was made in, Edit
 * or Pose (none: the one shown stays, as while playing). */
static void step_frame_show(Context &C, int frame, bool edit_frame_zero)
{
  Document &doc = *C.document;
  if (frame != FRAME_NONE && !(C.wm && C.wm->playing)) {
    if (frame_number(frame) == 0 && document_frame(doc) != 0 && C.wm) {
      C.wm->frame_before_setup = doc.frame_current;
    }
    doc.frame_current = frame;
    doc.edit_frame_zero = edit_frame_zero;
  }
  /* In the step's own mode, till the frame or the layer changes. */
  document_edit_mode_keep(doc);
  /* Transform Pixels' box is up again: the Select tool's, as when it was started (under another tool it would be applied
   * again at once). */
  if (doc.pixel_transform && C.wm) {
    C.wm->tool_settings.tool = Tool::Select;
    C.wm->tool_settings.tool_temporary = false;
  }
}

/* Edits with no step yet get theirs: a camera move (undo_held_push), and the colour being picked, whose step otherwise
 * comes as its picker closes (undone over, it went with no way back). */
void waiting_edits_push(Context &C)
{
  undo_held_push(C);
  if (color_picker_changed()) {
    C.undo->push("Color", *C.document);
    color_picker_stepped();
  }
}

/* Stepped Preview is no step: switched since the step gone back to was made, its frame is worked out again. */
static void stepped_preview_show(Document &doc)
{
  if (doc.evaluated_frame != FRAME_NONE && doc.evaluated_stepped != stepped_preview()) {
    animation_evaluate_kept(doc);
  }
}

static void ed_undo_register()
{
  OperatorType ot;
  ot.idname = "ed.undo";
  ot.name = "Undo";
  ot.description = "Undo the last action";
  /* A camera move still to be pushed is undone first, as its own step (undo_held_push). */
  ot.poll = [](Context &C) { return C.undo && (C.undo->can_undo() || undo_held_waiting() || color_picker_changed()); };
  ot.exec = [](Context &C) {
    waiting_edits_push(C);
    if (!C.undo->can_undo()) {
      return OpStatus::Cancelled;
    }
    const std::string name = C.undo->step_name(C.undo->active());
    const int frame = C.undo->step_frame(C.undo->active());
    const bool edit = C.undo->step_edit_frame_zero(C.undo->active());
    ViewState view = view_state_get(*C.document);
    C.undo->undo(*C.document);
    view_state_restore(*C.document, view);
    stepped_preview_show(*C.document);
    step_frame_show(C, frame, edit);
    report(ReportType::Info, "Undo: " + name, false);
    return OpStatus::Finished;
  };
  operators().add(std::move(ot));
}

static void ed_redo_register()
{
  OperatorType ot;
  ot.idname = "ed.redo";
  ot.name = "Redo";
  ot.description = "Redo the last undone action";
  ot.poll = [](Context &C) { return C.undo && C.undo->can_redo(); };
  ot.exec = [](Context &C) {
    /* A camera move still to be pushed is a change made since the undo: nothing to redo past it. */
    waiting_edits_push(C);
    if (!C.undo->can_redo()) {
      return OpStatus::Cancelled;
    }
    ViewState view = view_state_get(*C.document);
    C.undo->redo(*C.document);
    view_state_restore(*C.document, view);
    stepped_preview_show(*C.document);
    step_frame_show(C, C.undo->step_frame(C.undo->active()), C.undo->step_edit_frame_zero(C.undo->active()));
    report(ReportType::Info, "Redo: " + C.undo->step_name(C.undo->active()), false);
    return OpStatus::Finished;
  };
  operators().add(std::move(ot));
}

static void wm_ui_scale_register(const char *idname, const char *name, float step)
{
  OperatorType ot;
  ot.idname = idname;
  ot.name = name;
  ot.description = step > 0.0f   ? "Make the interface larger"
                   : step < 0.0f ? "Make the interface smaller"
                                 : "Put the interface back to its normal size";
  ot.poll = [](Context &C) { return C.wm && !C.wm->background; };
  ot.exec = [step](Context &C) {
    /* Preferences' Resolution Scale, kept: the monitor's own scale times it. */
    float &factor = preferences().ui_scale;
    factor = (step == 0.0f) ? 1.0f : std::clamp(factor + step, 0.5f, 2.0f);
    C.wm->ui_scale = std::clamp(C.wm->display_scale * factor, 0.5f, 4.0f);
    C.wm->ui_scale_changed = true;
    preferences_save();
    return OpStatus::Finished;
  };
  operators().add(std::move(ot));
}

/* ---------------------------------------------------------------------------------
 * Frames and playback, the screen.* operators. Changing frames is not an undo step.
 */

static void frame_operator_register(const char *idname, const char *name, const char *description,
                                    std::function<OpStatus(Context &C)> exec)
{
  OperatorType ot;
  ot.idname = idname;
  ot.name = name;
  ot.description = description;
  ot.exec = std::move(exec);
  operators().add(std::move(ot));
}

static void animation_play_toggle(Context &C, bool reverse)
{
  WindowManager &wm = *C.wm;
  if (wm.playing && wm.play_reverse == reverse) {
    wm.playing = false;
    return;
  }
  if (!wm.playing) {
    wm.play_start_frame = C.document->frame_current;
    document_edit_mode_drop(*C.document);
    wm.play_range_first = wm.play_range_last = 0;
  }
  wm.playing = true;
  wm.play_reverse = reverse;
  wm.play_last_ns = 0;
  wm.play_frames_due = 0.0;
}

static void playback_operators_register()
{
  frame_operator_register("screen.animation_play", "Play Animation", "Play the animation, or pause it",
                          [](Context &C) {
                            animation_play_toggle(C, false);
                            return OpStatus::Finished;
                          });
  frame_operator_register("screen.animation_play_reverse", "Play Animation in Reverse",
                          "Play the animation backwards, or pause it", [](Context &C) {
                            animation_play_toggle(C, true);
                            return OpStatus::Finished;
                          });

  /* Alt Space: loop over just the motion paths' range, taken as playing starts so it holds still. */
  frame_operator_register(
      "screen.animation_play_path_range", "Play Path Range",
      "Loop the frames the motion paths cover, or pause",
      [](Context &C) {
        WindowManager &wm = *C.wm;
        Document &doc = *C.document;
        if (wm.playing) {
          wm.playing = false;
          return OpStatus::Finished;
        }
        int first = 0, last = 0;
        if (!motion_path_range(doc, motion_path_targets(C), first, last) || last <= first) {
          report(ReportType::Warning, "No range to play: select something with keys around this frame");
          return OpStatus::Cancelled;
        }
        wm.play_start_frame = doc.frame_current;
        document_edit_mode_drop(doc);
        wm.play_range_first = first;
        wm.play_range_last = last;
        doc.frame_current = first;
        wm.playing = true;
        wm.play_reverse = false;
        wm.play_last_ns = 0;
        wm.play_frames_due = 0.0;
        return OpStatus::Finished;
      });

  OperatorType cancel;
  cancel.idname = "screen.animation_cancel";
  cancel.name = "Cancel Animation";
  cancel.description = "Stop playback and return to the frame it started from";
  cancel.poll = [](Context &C) { return C.wm && C.wm->playing; };
  cancel.exec = [](Context &C) {
    C.wm->playing = false;
    C.document->frame_current = C.wm->play_start_frame;
    if (C.document->frame_current == FRAME_POSE) {
      /* Back in the pose on frame 0, as it was. */
      document_edit_mode_keep(*C.document);
    }
    return OpStatus::Finished;
  };
  operators().add(std::move(cancel));

  /* Tab, an edit mode toggle: to the setup frame (0), where the rig and drawing are
   * edited, and back to the frame you were posing on. */
  frame_operator_register("screen.frame_setup_toggle", "Toggle Setup Frame",
                          "Go to the setup frame (0), or back to the frame you came from (Tab)", [](Context &C) {
                            Document &doc = *C.document;
                            if (document_frame(doc) != 0) {
                              C.wm->frame_before_setup = doc.frame_current;
                              doc.frame_current = 0;
                            }
                            else {
                              doc.frame_current = C.wm->frame_before_setup > 0 ? C.wm->frame_before_setup
                                                                               : doc.frame_start;
                            }
                            return OpStatus::Finished;
                          });
  frame_operator_register("screen.frame_jump_start", "Jump to Start", "Jump to the first frame of the range",
                          [](Context &C) {
                            C.document->frame_current = document_play_first(*C.document);
                            return OpStatus::Finished;
                          });
  frame_operator_register("screen.frame_jump_end", "Jump to End", "Jump to the last frame of the range",
                          [](Context &C) {
                            C.document->frame_current = document_play_last(*C.document);
                            return OpStatus::Finished;
                          });
  frame_operator_register("screen.frame_offset_forward", "Next Frame", "Go forward one frame", [](Context &C) {
    /* Held at the last frame there is: past it the int wraps to a frame before the first. */
    C.document->frame_current = std::min(document_frame(*C.document), KEY_FRAME_LAST - 1) + 1;
    return OpStatus::Finished;
  });
  frame_operator_register("screen.frame_offset_backward", "Previous Frame", "Go back one frame", [](Context &C) {
    document_frame_go(*C.document, std::max(0, document_frame(*C.document) - 1));
    return OpStatus::Finished;
  });

  /* Keyframe jumps live with the other keyframe operators (ops/anim_ops.cc). */
}

/* ---------------------------------------------------------------------------------
 * Text editor, the text.* operators.
 */

static Text *active_text(Context &C)
{
  return C.document ? document_text_find(*C.document, C.text_name) : nullptr;
}

static void text_operators_register()
{
  OperatorType new_text;
  new_text.idname = "text.new";
  new_text.name = "New Text";
  new_text.description = "Create a new text block";
  new_text.exec = [](Context &C) {
    C.text_name = document_text_add(*C.document, "Text").name;
    C.undo->mark_changed();
    return OpStatus::Finished;
  };
  operators().add(std::move(new_text));

  OperatorType run;
  run.idname = "text.run_script";
  run.name = "Run Script";
  run.description = "Run the text in the text editor as a Python script";
  run.poll = [](Context &C) { return active_text(C) != nullptr; };
  run.exec = [](Context &C) {
    /* Copy: the script may add or remove texts while it runs. */
    const Text text = *active_text(C);
    return python::text_run(text.name, text.body) ? OpStatus::Finished : OpStatus::Cancelled;
  };
  operators().add(std::move(run));

  OperatorType save;
  save.idname = "text.save";
  save.name = "Save Text";
  save.description = "Save the text to the file it was opened from or last saved to";
  save.poll = [](Context &C) {
    const Text *text = active_text(C);
    return text && !text->filepath.empty();
  };
  save.exec = [](Context &C) {
    const Text &text = *active_text(C);
    std::ofstream file(std::filesystem::path(reinterpret_cast<const char8_t *>(text.filepath.c_str())),
                       std::ios::binary);
    file << text.body;
    if (!file) {
      report(ReportType::Error, "Could not save " + text.filepath);
      return OpStatus::Cancelled;
    }
    report(ReportType::Info, "Saved text \"" + text.filepath + "\"");
    return OpStatus::Finished;
  };
  operators().add(std::move(save));

  OperatorType remove;
  remove.idname = "text.unlink";
  remove.name = "Delete Text";
  remove.description = "Delete the text block from the document";
  remove.poll = [](Context &C) { return active_text(C) != nullptr; };
  remove.exec = [](Context &C) {
    std::erase_if(C.document->texts, [&](const Text &text) { return text.name == C.text_name; });
    C.undo->mark_changed();
    C.text_name = C.document->texts.empty() ? "" : C.document->texts.back().name;
    return OpStatus::Finished;
  };
  operators().add(std::move(remove));
}

static void workspace_operators_register()
{
  for (const int step : {1, -1}) {
    OperatorType ot;
    ot.idname = step > 0 ? "screen.workspace_cycle_next" : "screen.workspace_cycle_prev";
    ot.name = step > 0 ? "Next Workspace" : "Previous Workspace";
    ot.description = step > 0 ? "Switch to the next workspace tab" : "Switch to the previous workspace tab";
    ot.poll = [](Context &C) { return C.wm && C.wm->workspace_count > 1; };
    ot.exec = [step](Context &C) {
      WindowManager &wm = *C.wm;
      wm.workspace_index = (wm.workspace_index + step + wm.workspace_count) % wm.workspace_count;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  /* (Without a window, or with a file just opened, the one shown is the file's.) */
  const auto shown = [](const WindowManager &wm) {
    return !wm.background && wm.screen_load == WindowManager::ScreenLoad::None;
  };
  const auto index_of = [shown](Context &C) {
    const int now = shown(*C.wm) ? C.wm->workspace_index : C.wm->screen.active;
    const int index = op_has_arg(C, "index") ? op_arg_int(C, "index", -1) : now;
    if (index >= 0 && index < int(C.wm->screen.workspaces.size())) {
      return index;
    }
    report(ReportType::Warning, "No workspace there");
    return -1;
  };
  OperatorType move;
  move.idname = "screen.workspace_move";
  move.name = "Move Workspace";
  move.description = "Put a workspace's tab in another place (drag the tab)";
  move.poll = [](Context &C) { return C.wm && !C.wm->screen.workspaces.empty(); };
  move.exec = [shown, index_of](Context &C) {
    WindowManager &wm = *C.wm;
    std::vector<ScreenWorkspace> &list = wm.screen.workspaces;
    const int from = index_of(C), to = op_arg_int(C, "to", -1);
    if (from < 0 || from == to) {
      return OpStatus::Cancelled;
    }
    if (to < 0 || to >= int(list.size())) {
      report(ReportType::Warning, "No place there");
      return OpStatus::Cancelled;
    }
    ScreenWorkspace moved = std::move(list[from]);
    list.erase(list.begin() + from);
    list.insert(list.begin() + to, std::move(moved));
    wm.screen.active = workspace_place_moved(wm.screen.active, from, to);
    if (shown(wm)) {
      wm.workspace_index = workspace_place_moved(wm.workspace_index, from, to);
      wm.workspace_moves.push_back({from, to});
    }
    C.undo->mark_view_changed();
    return OpStatus::Finished;
  };
  operators().add(std::move(move));
  OperatorType ot;
  ot.idname = "screen.workspace_rename";
  ot.name = "Rename Workspace";
  ot.description = "Give a workspace another name (double-click its tab)";
  ot.poll = [](Context &C) { return C.wm && !C.wm->screen.workspaces.empty(); };
  ot.exec = [index_of](Context &C) {
    WindowManager &wm = *C.wm;
    std::vector<ScreenWorkspace> &list = wm.screen.workspaces;
    const int index = index_of(C);
    if (index < 0) {
      return OpStatus::Cancelled;
    }
    std::string name = op_arg(C, "name");
    for (char &c : name) {
      c = (unsigned char)c < 32 ? ' ' : c;
    }
    const size_t first = name.find_first_not_of(' ');
    if (first == std::string::npos) {
      return OpStatus::Cancelled;
    }
    name = name.substr(first, name.find_last_not_of(' ') - first + 1);
    if (name != list[index].name) {
      name = brush_preset_unique_name(name, [&](const std::string &other) {
        return std::any_of(list.begin(), list.end(),
                           [&](const ScreenWorkspace &ws) { return &ws != &list[index] && ws.name == other; });
      });
    }
    if (name == list[index].name) {
      return OpStatus::Cancelled;
    }
    list[index].name = name;
    wm.workspace_renamed = true;
    C.undo->mark_view_changed();
    return OpStatus::Finished;
  };
  operators().add(std::move(ot));
}

void builtin_operators_register()
{
  playback_operators_register();
  text_operators_register();
  workspace_operators_register();
  ed_undo_register();
  ed_redo_register();
  {
    OperatorType ot;
    ot.idname = "view.overlays_toggle";
    ot.name = "Toggle Overlays";
    ot.description = "Show or hide the viewport's overlays (Alt Z)";
    ot.poll = [](Context &C) { return C.wm != nullptr; };
    ot.exec = [](Context &C) {
      C.wm->overlays_toggle_request = true;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "view.snap_toggle";
    ot.name = "Toggle Snap";
    ot.description = "Turn snapping on or off (Shift Tab); Ctrl does the opposite";
    ot.poll = [](Context &C) { return C.wm != nullptr; };
    ot.exec = [](Context &C) {
      C.wm->tool_settings.snap = !C.wm->tool_settings.snap;
      C.undo->mark_changed(); /* Saved with the file. */
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "view.shading_toggle";
    ot.name = "Toggle Shading";
    ot.description = "Flip the viewport between Solid and Rendered shading";
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      ViewportShading &sh = C.document->shading;
      sh.mode_set(sh.rendered() ? ShadingMode::Solid : ShadingMode::Rendered);
      if (C.undo) {
        C.undo->mark_view_changed(); /* Saved with the file, as the buttons' change. */
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "view.shading_set";
    ot.name = "Set Shading";
    ot.description = "Set the shading of the viewport last used";
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      const std::string mode = op_arg(C, "mode");
      if (mode != "WIREFRAME" && mode != "SOLID" && mode != "RENDERED") {
        report(ReportType::Error, "mode= is WIREFRAME, SOLID or RENDERED");
        return OpStatus::Cancelled;
      }
      C.document->shading.mode_set(mode == "WIREFRAME" ? ShadingMode::Wireframe :
                                   mode == "SOLID"     ? ShadingMode::Solid :
                                                         ShadingMode::Rendered);
      if (C.undo) {
        C.undo->mark_view_changed();
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "view.wireframe_toggle";
    ot.name = "Toggle Wireframe";
    ot.description = "Show the viewport in Wireframe (Shift Z), and again as it was before";
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      ViewportShading &sh = C.document->shading;
      sh.mode_set(sh.wireframe() ? sh.mode_last : ShadingMode::Wireframe);
      if (C.undo) {
        C.undo->mark_view_changed();
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "view.shading_pie";
    ot.name = "View";
    ot.description = "Pie menu of the viewport's shading modes (Z)";
    ot.poll = [](Context &C) { return C.document && C.wm && C.wm->mouse_in_viewport; };
    ot.exec = [](Context &C) {
      C.wm->menu_request = "shading_pie";
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "view.local_view";
    ot.name = "Local View";
    ot.description = "Show only the picked layers in this viewport (/); again to show all";
    ot.poll = [](Context &C) { return C.wm != nullptr && C.document != nullptr; };
    ot.exec = [](Context &C) {
      WindowManager &wm = *C.wm;
      Document &doc = *C.document;
      if (!wm.local_view.empty()) {
        wm.local_view.clear();
        return OpStatus::Finished;
      }
      /* The picked layers; a layer inside a picked group comes with it anyway. */
      for (const Layer *l : document_layers_flat(doc)) {
        if (l->selected || l->id == doc.active_layer) {
          wm.local_view.push_back(l->id);
        }
      }
      if (wm.local_view.empty()) {
        report(ReportType::Info, "Pick the layers to show on their own");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    /* Camera View and its neighbours: each asks the viewport last used, which carries it out as it draws
     * (area_view_request in editors/camera_view.hh). A view, not an edit: Align Camera to View alone pushes an undo
     * step. */
    struct ViewOp {
      const char *idname, *name, *description;
      ViewRequest request;
    };
    static const ViewOp view_ops[] = {
        {"view.camera_view", "Camera View",
         "Look through the camera in this viewport (0)",
         ViewRequest::CameraView},
        {"view.camera_lock", "Lock Camera to View",
         "In Camera View, panning and zooming move the camera instead of the view",
         ViewRequest::CameraLock},
        {"view.camera_to_view", "Align Camera to View",
         "Move the camera to frame what this viewport shows (Ctrl Alt 0)",
         ViewRequest::AlignCamera},
        {"view.frame_camera", "Frame Camera", "Frame the camera in this viewport (Home)", ViewRequest::FrameCamera},
        {"view.frame_all", "Frame All",
         "Frame everything drawn and the camera in this viewport (Shift Home)",
         ViewRequest::FrameAll},
    };
    for (const ViewOp &op : view_ops) {
      OperatorType ot;
      ot.idname = op.idname;
      ot.name = op.name;
      ot.description = op.description;
      ot.poll = [](Context &C) { return C.wm != nullptr && C.document != nullptr; };
      const ViewRequest request = op.request;
      ot.exec = [request](Context &C) {
        C.wm->view_request = request;
        return OpStatus::Finished;
      };
      operators().add(std::move(ot));
    }
  }
  {
    /* Not an undo step: only what the next edits change. */
    OperatorType ot;
    ot.idname = "wm.edit_pose_toggle";
    ot.name = "Toggle Edit and Pose";
    ot.description = "Switch between Edit and Pose on frame 0, and Edit Frame 0 (Edit Drawing on Frame by Frame layers) on or off on other frames (`)";
    ot.poll = [](Context &C) { return C.wm != nullptr && C.document != nullptr && !C.wm->playing; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      /* What was changed so far belongs to the mode it was changed in. */
      animation_record(doc);
      const EditMode mode = document_edit_mode(doc);
      document_edit_mode_set(doc, mode != EditMode::Pose         ? EditMode::Pose :
                                  document_frame(doc) == 0 ? EditMode::Edit :
                                                             EditMode::EditFrameZero);
      /* An action bone's or a fix's action adds what changes from frame 0 on, a pose there too: worth knowing first. */
      if (doc.frame_current == FRAME_POSE && !doc.action.empty()) {
        const Layer *owner = layer_find(doc, doc.action_layer);
        if (owner && action_adds(*owner, doc.action) && !action_posed(doc, *owner, doc.action)) {
          report(ReportType::Info, "A pose on frame 0 of " + doc.action + " is added wherever it plays, at rest too");
        }
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    /* F9: Adjust Last Operation, opening (or folding) the ViewportActionPanel. */
    OperatorType ot;
    ot.idname = "screen.redo_last";
    ot.name = "Adjust Last Operation";
    ot.description = "Open or fold the last action's options (F9)";
    ot.poll = [](Context &C) { return C.wm != nullptr && operator_last_redo(C) != nullptr; };
    ot.exec = [](Context &C) {
      C.wm->action_panel_toggle_request = true;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  wm_ui_scale_register("wm.ui_scale_increase", "Increase Interface Scale", 0.25f);
  wm_ui_scale_register("wm.ui_scale_decrease", "Decrease Interface Scale", -0.25f);
  wm_ui_scale_register("wm.ui_scale_reset", "Reset Interface Scale", 0.0f);
  {
    /* Render Image: the current frame through the camera, at the document's size,
     * render quality and render samples, shown in the Render Result window. */
    OperatorType ot;
    ot.idname = "render.render";
    ot.name = "Render Frame";
    ot.description = "Render the current frame at the document's size and show it";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.wm && !C.wm->background; };
    ot.exec = [](Context &C) {
      C.wm->render_requested = true;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    /* Without a filepath, the window that asks for the format and the place (wm/render_animation.hh). */
    OperatorType ot;
    ot.idname = "render.render_animation";
    ot.name = "Render Animation";
    ot.description = "Render the frame range to a video or PNG sequence";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.wm && !C.wm->background; };
    ot.exec = [](Context &C) {
      RenderAnimation options = render_animation_from_document(C);
      options.path = op_arg(C, "filepath");
      if (options.path.empty()) {
        render_animation_window_open();
        return OpStatus::Finished;
      }
      if (op_has_arg(C, "format")) {
        const std::string format = op_arg(C, "format");
        if (format != "MP4" && format != "PNG") {
          report(ReportType::Error, "format is MP4 or PNG, not " + format);
          return OpStatus::Cancelled;
        }
        options.png = format == "PNG";
      }
      const std::filesystem::path path(std::u8string(options.path.begin(), options.path.end()));
      const std::u8string ending = path.extension().u8string();
      const auto ends = [&](const char *what) {
        return SDL_strcasecmp(reinterpret_cast<const char *>(ending.c_str()), what) == 0;
      };
      if (!op_has_arg(C, "format") && (ends(".mp4") || ends(".png"))) {
        options.png = ends(".png");
      }
      options.sound = op_has_arg(C, "sound") ? op_arg_bool(C, "sound") : options.sound;
      options.transparent = op_has_arg(C, "transparent") ? op_arg_bool(C, "transparent") : options.transparent;
      options.frame_first = op_arg_int(C, "frame_start", options.frame_first);
      options.frame_last = op_arg_int(C, "frame_end", options.frame_last);
      if (!options.png && !ends(".mp4")) {
        options.path += ".mp4";
      }
      std::string error;
      if (!render_animation_start(C, options, &error)) {
        report(ReportType::Error, error);
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    /* The current frame through the camera as vectors (io/svg_export.hh). */
    OperatorType ot;
    ot.idname = "export.svg";
    ot.name = "Export SVG";
    ot.description = "Save the current frame through the camera as an SVG file";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.wm != nullptr && C.document != nullptr; };
    ot.exec = [](Context &C) {
      char name[32];
      std::snprintf(name, sizeof(name), "_%04d.svg", document_frame(*C.document));
      std::string path;
      if (!export_path(C, "export.svg", "SVG images", "svg", C.document->name + name, &path)) {
        return OpStatus::Cancelled;
      }
      SvgExport options;
      options.width = op_arg_int(C, "width", 0);
      options.height = op_arg_int(C, "height", 0);
      options.transparent = op_has_arg(C, "transparent") ? op_arg_bool(C, "transparent") : C.document->render_transparent;
      std::string error;
      SvgExportReport made;
      if (!svg_export_frame(*C.document, path, options, &error, &made)) {
        report(ReportType::Error, error);
        return OpStatus::Cancelled;
      }
      std::string text = "Exported frame " + std::to_string(document_frame(*C.document)) + " as SVG to " + path + " (" +
                         std::to_string(made.fills) + " fills, " + std::to_string(made.lines) + " lines, " +
                         std::to_string(made.masks) + " masks";
      if (made.brushed > 0) {
        text += ", " + std::to_string(made.brushed) + " brushed lines as pictures";
      }
      if (made.pictures > 0) {
        text += ", " + std::to_string(made.pictures) + " media pictures";
      }
      VectorLeftOut left_out;
      vector_left_out_add(*C.document, left_out);
      const std::string missing = vector_left_out(left_out);
      report(missing.empty() ? ReportType::Info : ReportType::Warning, text + ")" + missing);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    /* Frames through the camera as vector pages, every layer a PDF layer (io/pdf_export.hh). */
    OperatorType ot;
    ot.idname = "export.pdf";
    ot.name = "Export PDF";
    ot.description = "Save frames through the camera as a PDF, a page per frame";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.wm != nullptr && C.document != nullptr; };
    ot.exec = [](Context &C) {
      const Document &doc = *C.document;
      const bool range = op_arg(C, "frames", "CURRENT") == "RANGE";
      const int first = op_arg_int(C, "frame_start", doc.frame_start);
      const int last = std::max(op_arg_int(C, "frame_end", doc.frame_end), first);
      char name[48];
      if (range) {
        std::snprintf(name, sizeof(name), "_%04d-%04d.pdf", first, last);
      }
      else {
        std::snprintf(name, sizeof(name), "_%04d.pdf", document_frame(doc));
      }
      std::string path;
      if (!export_path(C, "export.pdf", "PDF documents", "pdf", doc.name + name, &path)) {
        return OpStatus::Cancelled;
      }
      PdfExport options;
      options.width = op_arg_int(C, "width", 0);
      options.height = op_arg_int(C, "height", 0);
      options.transparent = op_has_arg(C, "transparent") ? op_arg_bool(C, "transparent") : C.document->render_transparent;
      if (range) {
        options.frame_first = first;
        options.frame_last = last;
      }
      std::string error;
      PdfExportReport made;
      if (!pdf_export(doc, path, options, &error, &made)) {
        report(ReportType::Error, error);
        return OpStatus::Cancelled;
      }
      std::string text = "Exported " + std::to_string(made.pages) + (made.pages == 1 ? " page" : " pages") +
                         " as PDF to " + path + " (" + std::to_string(made.layers) + " layers, " +
                         std::to_string(made.masks) + " masks";
      if (made.brushed > 0) {
        text += ", " + std::to_string(made.brushed) + " brushed lines as pictures";
      }
      if (made.pictures > 0) {
        text += ", " + std::to_string(made.pictures) + " media pictures";
      }
      char size[32];
      std::snprintf(size, sizeof(size), "; %.1f MB", double(made.bytes) / 1e6);
      const std::string missing = vector_left_out(made.left_out);
      report(missing.empty() ? ReportType::Info : ReportType::Warning, text + ")" + size + missing);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
}

}  // namespace oanim
