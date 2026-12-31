#include "ops/operator.hh"

#include <optional>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include <SDL3/SDL_stdinc.h>

#include "anim/animation.hh"
#include "anim/drivers.hh"
#include "anim/edit_pose.hh"
#include "anim/edit_frame_zero.hh"
#include "editors/brush_editor.hh"
#include "anim/shape_tree.hh"
#include "assets/asset_library.hh"
#include "data/bones.hh"
#include "text/text_layer.hh"

#include <algorithm>
#include <memory>
#include <set>
#include <utility>

#include "core/log.hh"
#include "data/document.hh"
#include "ops/builtin_ops.hh"
#include "ops/edit_ops.hh"
#include "ops/op_options.hh"
#include "ops/stretch_sync.hh"
#include "ops/gradient_ops.hh"
#include "ops/undo.hh"
#include "ops/view_state.hh"
#include "wm/context.hh"
#include "core/profile.hh"

namespace oanim {

OperatorRegistry &operators()
{
  static OperatorRegistry registry;
  return registry;
}

void OperatorRegistry::add(OperatorType ot)
{
  remove(ot.idname);
  types_.push_back(std::move(ot));
}

bool OperatorRegistry::remove(std::string_view idname)
{
  auto it = std::find_if(types_.begin(), types_.end(), [&](const OperatorType &ot) { return ot.idname == idname; });
  if (it == types_.end()) {
    return false;
  }
  types_.erase(it);
  return true;
}

void OperatorRegistry::remove_python()
{
  std::erase_if(types_, [](const OperatorType &ot) { return ot.is_python; });
}

const OperatorType *OperatorRegistry::find(std::string_view idname) const
{
  for (const OperatorType &ot : types_) {
    if (ot.idname == idname) {
      return &ot;
    }
  }
  return nullptr;
}

bool operator_idname_valid(std::string_view idname)
{
  const size_t dot = idname.find('.');
  if (dot == std::string_view::npos || dot == 0 || dot == idname.size() - 1 ||
      idname.find('.', dot + 1) != std::string_view::npos)
  {
    return false;
  }
  return std::all_of(idname.begin(), idname.end(), [](char c) {
    return c == '.' || c == '_' || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
  });
}

bool operator_poll(Context &C, const OperatorType &ot)
{
  if (!ot.poll) {
    return true;
  }
  /* In Edit Frame 0 what changes artwork runs as on frame 0. */
  if (C.document && C.document->frame_current != 0 && document_artwork_editable(*C.document) && operator_edits_artwork(ot)) {
    struct AtZero {
      Document &doc;
      const int frame;
      const bool zero;
      explicit AtZero(Document &d)
          : doc(d), frame(std::exchange(d.frame_current, 0)), zero(std::exchange(d.edit_frame_zero, false))
      {
      }
      ~AtZero()
      {
        doc.frame_current = frame;
        doc.edit_frame_zero = zero;
      }
    } const at_zero(*C.document);
    return ot.poll(C);
  }
  return ot.poll(C);
}

/* The operator whose arguments are being read. */
static const OperatorType *g_reading = nullptr;

/* Tests run with OANIM_CHECK_OPTIONS=1: an option read that op_options.cc doesn't list ends the run, so the Python docs
 * and the check on misspelled options never miss one (ALL: said, and the run goes on). */
static void option_check(const Context &C, const std::string &name)
{
  static const char *const asked = SDL_getenv("OANIM_CHECK_OPTIONS");
  static const bool checking = asked != nullptr, checking_all = checking && std::string(asked) == "ALL";
  if (!checking || !C.op_args || !g_reading || g_reading->is_python) {
    return;
  }
  for (const OpOption &option : operator_options(*g_reading)) {
    if (option.name == name) {
      return;
    }
  }
  std::fprintf(stderr, "%s reads an option op_options.cc doesn't list: %s\n", g_reading->idname.c_str(), name.c_str());
  std::fflush(stderr);
  if (!checking_all) {
    std::_Exit(1);
  }
}

std::string op_arg(const Context &C, const std::string &name, const std::string &fallback)
{
  option_check(C, name);
  if (C.op_args) {
    if (auto it = C.op_args->find(name); it != C.op_args->end()) {
      return it->second;
    }
  }
  return fallback;
}

bool op_has_arg(const Context &C, const std::string &name)
{
  option_check(C, name);
  return C.op_args && C.op_args->count(name) > 0;
}

bool op_arg_bool(const Context &C, const std::string &name)
{
  const std::string value = op_arg(C, name);
  return value == "1" || value == "True" || value == "true";
}

int op_arg_int(const Context &C, const std::string &name, int fallback)
{
  const std::string value = op_arg(C, name);
  char *end = nullptr;
  const long v = std::strtol(value.c_str(), &end, 10);
  return (!value.empty() && end && *end == 0) ? int(v) : fallback;
}

float op_arg_float(const Context &C, const std::string &name, float fallback)
{
  const std::string value = op_arg(C, name);
  char *end = nullptr;
  const float v = std::strtof(value.c_str(), &end);
  /* "nan" and "inf" parse, but no setting means them: they'd spread through whatever they're mixed into. Nor one past
   * ten million (a bone moved or scaled by 1e30 posed its drawings out of float's range, every point inf). */
  return (!value.empty() && end && *end == 0 && std::isfinite(v) && std::abs(v) <= 1e7f) ? v : fallback;
}

/* oanim.ops.wm.open_mainfile(filepath="walk.oanim"), for the Info log. */
static std::string operator_call_repr(const std::string &idname, const OpArgs &args)
{
  std::string text = "oanim.ops." + idname + "(";
  bool first = true;
  for (const auto &[name, value] : args) {
    text += (first ? "" : ", ") + name + "=\"";
    for (const char c : value) {
      if (c == '\\' || c == '"') {
        text += '\\';
      }
      text += c;
    }
    text += "\"";
    first = false;
  }
  return text + ")";
}

static LastOperation g_last_redo;
static bool g_has_last_redo = false;
/* What it is run on instead (operator_last_redo_base). */
static std::shared_ptr<const Document> g_last_redo_base;
/* What it drew with (OPTYPE_DRAWS). */
static std::shared_ptr<const ToolSettings> g_last_redo_tool;

const LastOperation *operator_last_redo(const Context &C)
{
  if (!g_has_last_redo || !C.undo || C.undo->change_count() != g_last_redo.change_count ||
      !operators().find(g_last_redo.idname))
  {
    return nullptr;
  }
  return &g_last_redo;
}

void operator_last_redo_keep(const Context &C)
{
  if (g_has_last_redo && C.undo) {
    g_last_redo.change_count = C.undo->change_count();
  }
}

void operator_last_redo_base(const Document &base)
{
  g_last_redo_base = std::make_shared<const Document>(base);
}

void operator_last_redo_clear()
{
  g_has_last_redo = false;
  g_last_redo_base.reset();
  g_last_redo_tool.reset();
}

OpStatus operator_redo_last(Context &C, const OpArgs &args)
{
  const LastOperation *last = operator_last_redo(C);
  if (!last || !C.document) {
    return OpStatus::Cancelled;
  }
  const std::string idname = last->idname, area = last->area;
  const bool stepped = last->stepped;
  /* As Undo does: the frame, the texts and how it is shown and edited (Auto Keying) aren't part of the step. */
  const std::shared_ptr<const Document> base = g_last_redo_base;
  /* With no step of its own there is nothing to undo, and nothing to redo should it be cancelled: only what it is run
   * on is put in, and taken out again. */
  std::shared_ptr<const Document> unstepped;
  if (!stepped && base) {
    unstepped = std::make_shared<const Document>(*C.document);
  }
  /* Run again on the frame its step was made on, as Undo goes to it: a move made on frame 10 and adjusted from frame 0 took its
   * key away and moved the setup instead. */
  const int made_on = stepped && !(C.wm && C.wm->playing) ? C.undo->step_frame(C.undo->active()) : FRAME_NONE;
  const bool goes = made_on != FRAME_NONE && made_on != C.document->frame_current;
  const bool made_edit = goes && C.undo->step_edit_frame_zero(C.undo->active());
  if (goes && C.wm && frame_number(made_on) == 0 && document_frame(*C.document) != 0) {
    C.wm->frame_before_setup = C.document->frame_current;
  }
  const auto step = [&](bool back) {
    if (!stepped && !base) {
      return;
    }
    ViewState view = view_state_get(*C.document);
    /* Nor is whether it edits or poses there: the step was made in the mode it is in. */
    const bool edit_frame_zero = C.document->edit_frame_zero;
    const int mode_frame = C.document->edit_mode_frame;
    const uint64_t mode_layer = C.document->edit_mode_layer;
    const bool mode_drawing = C.document->edit_mode_drawing;
    if (back) {
      if (stepped) {
        C.undo->undo(*C.document);
      }
      if (base) {
        *C.document = *base;
      }
    }
    else if (stepped) {
      C.undo->redo(*C.document);
    }
    else {
      *C.document = *unstepped;
    }
    view_state_restore(*C.document, view);
    C.document->edit_frame_zero = edit_frame_zero;
    C.document->edit_mode_frame = mode_frame;
    C.document->edit_mode_layer = mode_layer;
    C.document->edit_mode_drawing = mode_drawing;
    if (goes) {
      C.document->frame_current = made_on;
      C.document->edit_frame_zero = made_edit;
      document_edit_mode_keep(*C.document);
    }
    /* The frame gone to is shown first: what runs on it would be recorded as the frame the state was kept on. */
    animation_sync(*C.document);
  };
  step(true);
  /* As it was first run: from the same editor. */
  const std::string saved_area = C.area_type;
  C.area_type = area;
  /* And with what it drew with; the tool is as it was left after. */
  const std::shared_ptr<const ToolSettings> drew_with = g_last_redo_tool;
  std::optional<ToolSettings> picked;
  if (drew_with && C.wm) {
    picked = std::exchange(C.wm->tool_settings, *drew_with);
  }
  const OpStatus status = operator_call(C, idname, args);
  if (picked) {
    /* (But for what these keep for the next one, as their panels set it.) */
    const ToolSettings &ran = C.wm->tool_settings;
    if (idname == "draw.fill_bucket") {
      picked->fill_bucket = ran.fill_bucket;
    }
    if (idname == "mesh.primitive_grid_add") {
      picked->grid_columns = ran.grid_columns;
      picked->grid_rows = ran.grid_rows;
    }
    if (ran.draw_fill != drew_with->draw_fill) {
      picked->draw_fill = ran.draw_fill;
    }
    C.wm->tool_settings = std::move(*picked);
  }
  C.area_type = saved_area;
  if (status == OpStatus::Cancelled) {
    /* The last result stands, and the panel stays on what was asked, for another option to make it work. */
    step(false);
    g_last_redo.args = args;
    operator_last_redo_keep(C);
  }
  g_last_redo_base = base;
  return status;
}

/* How many operators that make an undo step are running: one called inside another's run is part of
 * that step (macros, a Python operator calling others), so only the outermost pushes. */
static int g_undo_depth = 0;

static std::string g_note;

void op_note(const std::string &note)
{
  g_note = note;
}

void op_arg_used(Context &C, const std::string &name, const std::string &value)
{
  if (C.op_args_used) {
    (*C.op_args_used)[name] = value;
  }
}

OpProperty op_float_property(const char *name, const char *label, const char *description, const char *fallback,
                             float min, float max, float step)
{
  OpProperty p;
  p.name = name;
  p.label = label;
  p.description = description;
  p.kind = OpProperty::Kind::Float;
  p.fallback = fallback;
  p.min = min;
  p.max = max;
  p.step = step;
  return p;
}

OpProperty op_bool_property(const char *name, const char *label, const char *description, const char *fallback)
{
  OpProperty p;
  p.name = name;
  p.label = label;
  p.description = description;
  p.kind = OpProperty::Kind::Bool;
  p.fallback = fallback;
  return p;
}

static uint64_t g_operator_runs = 0;

uint64_t operator_runs()
{
  return g_operator_runs;
}

/* Operators running, each called by the one before it: as many as any needs, far under what fills the stack. */
static constexpr int CALLS_DEEP_MOST = 50;
static int g_calls_deep = 0;

/* Operators whose keys only keep what moves as it was, whatever is set for new keys (NewKeysPlain): a new one that makes
 * such keys is listed here. */
static bool operator_keeps_motion(const OperatorType &ot)
{
  static const std::set<std::string_view> names = {
      "layer.parent_bone_set",       "layer.break_reference",       "armature.apply_pose_as_rest",
      "armature.apply_selected_as_rest", "armature.bone_relations_set", "armature.dynamics_bake",
      "anim.driver_unlink",
  };
  return ot.idname.rfind("weight.", 0) == 0 || names.count(ot.idname) != 0;
}

/* What an operator made in Local View (the layers from id `first_new` on) shows there too, as it was made to be seen: a layer
 * drawn on, or a copy. A new group round layers there already comes with them; of others in it only what is new does. */
static void local_view_take_new(const Document &doc, WindowManager &wm, uint64_t first_new)
{
  if (wm.local_view.empty() || doc.next_layer_id == first_new) {
    return;
  }
  const auto all_new = [&](const auto &self, const Layer &l) -> bool {
    return l.id >= first_new &&
           std::all_of(l.children.begin(), l.children.end(), [&](const Layer &child) { return self(self, child); });
  };
  const auto take = [&](const auto &self, const std::vector<Layer> &layers) -> void {
    for (const Layer &l : layers) {
      if (std::find(wm.local_view.begin(), wm.local_view.end(), l.id) != wm.local_view.end()) {
        continue; /* All of it shows. */
      }
      if (all_new(all_new, l)) {
        wm.local_view.push_back(l.id);
      }
      else {
        self(self, l.children);
      }
    }
  };
  take(take, doc.layers);
}

OpStatus operator_call(Context &C, std::string_view idname, const OpArgs &args)
{
  if (g_calls_deep >= CALLS_DEEP_MOST) {
    report(ReportType::Error, std::string(idname) + " stopped: operators calling each other in a circle");
    return OpStatus::Cancelled;
  }
  struct Deeper {
    Deeper() { g_calls_deep++; }
    ~Deeper() { g_calls_deep--; }
  } const deeper;
  const OperatorType *found = operators().find(idname);
  if (!found) {
    report(ReportType::Error, "Operator not found: " + std::string(idname));
    return OpStatus::Cancelled;
  }
  /* Copy: a Python operator may re-register operators while it runs. */
  const OperatorType ot = *found;
  ProfileScope profile(ot.idname.c_str());

  /* The poll sees the arguments too: an operator told which layer to work on (layer=) can run whatever
   * layer is active. */
  {
    const OpArgs *outer = C.op_args;
    const OperatorType *outer_reading = g_reading;
    C.op_args = &args;
    g_reading = &ot;
    const bool can_run = operator_poll(C, ot);
    /* Refused only because the fix being edited blends nothing on this frame (its points locked): it says so. */
    if (!can_run && C.document) {
      if (const std::string locked = bone_fix_points_locked(*C.document); !locked.empty()) {
        editable_layers_fix_lock(false);
        const bool unlocked = operator_poll(C, ot);
        editable_layers_fix_lock(true);
        if (unlocked) {
          report_banner(ReportType::Warning, locked);
        }
      }
    }
    C.op_args = outer;
    g_reading = outer_reading;
    if (!can_run) {
      return OpStatus::Cancelled;
    }
  }

  /* Arguments are visible to the operator while it runs; restore for nested calls. */
  const OpArgs *outer_args = C.op_args;
  const OperatorType *outer_reading = g_reading;
  C.op_args = &args;
  g_reading = &ot;
  OpArgs *outer_used = C.op_args_used;
  OpArgs used;
  C.op_args_used = &used;
  const std::string outer_undo = C.undo_name;
  C.undo_name.clear();
  const bool undo_step = (ot.flag & OPTYPE_UNDO) && g_undo_depth == 0;
  const uint64_t first_new = C.document ? C.document->next_layer_id : 0;
  std::shared_ptr<const ToolSettings> draws_with;
  if ((ot.flag & OPTYPE_DRAWS) && !outer_args && C.wm) {
    draws_with = std::make_shared<const ToolSettings>(C.wm->tool_settings);
  }
  struct UndoDepth {
    bool counts;
    explicit UndoDepth(bool c) : counts(c) { g_undo_depth += counts ? 1 : 0; }
    ~UndoDepth() { g_undo_depth -= counts ? 1 : 0; }
  };
  OpStatus status;
  if (!outer_args) {
    g_note.clear();
    /* What it works on, and the step it leaves, is the document without the brush the mouse rests on. */
    brush_hover_take_off(C);
  }
  {
    const UndoDepth depth((ot.flag & OPTYPE_UNDO) != 0);
    /* Mirror editing: the mirror images join the selection for the run (an outer run did it already). */
    const bool mirror = (ot.flag & OPTYPE_MIRROR) && !outer_args;
    const MirrorSelection mirrored = mirror ? mirror_selection_begin(C) : MirrorSelection();
    g_operator_runs++;
    /* Time Together: the timing edits reach the linked channels (an outer run's does it once). */
    const auto together_arg = args.find("together");
    const bool together = (ot.flag & OPTYPE_TIMING) && !outer_args && C.document && C.document->time_together &&
                          (together_arg == args.end() || together_arg->second != "0") && (!ot.timing || ot.timing(C));
    TimeTogetherEdit timing_edit;
    if (together) {
      timing_edit.start(*C.document);
    }
    /* Several stretches picked: a timing edit to the active one goes to the others too (an outer run's does it). */
    PickedStretchSync stretch_sync;
    const bool syncs = (ot.flag & OPTYPE_TIMING) && !outer_args && C.document;
    if (syncs) {
      stretch_sync.start(C);
    }
    /* Gradients' points are their stops: an operator that adds or takes one away (or draws on one) leaves them as
     * they were (the gradient.* operators keep them right). */
    const bool guard = C.document && !outer_args;
    /* (Run by another that doesn't itself, a Python one or a macro, too: nothing where one is on already.) */
    FrameZeroEdit zero;
    if (C.document && operator_edits_artwork(ot)) {
      zero.begin(*C.document);
    }
    const GradientsKept gradients = guard ? gradients_keep(*C.document) : GradientsKept();
    /* Transform Pixels' box is applied first by anything else that changes the document (back if it changed nothing). */
    const auto lifted = guard ? C.document->pixel_transform : nullptr;
    const auto warped = guard ? C.document->raster_warp : nullptr;
    if (guard) {
      raster_transform_apply_before(C, ot);
      raster_warp_apply_before(C, ot);
    }
    {
      const NewKeysPlain plain(operator_keeps_motion(ot));
      const SetupKeysPlain setup_plain(C.document && !C.document->action.empty());
      std::optional<TwoWayKeys> linked;
      if (undo_step && C.document && !C.document->drivers.empty()) {
        linked.emplace(*C.document);
      }
      status = ot.exec(C);
      if (linked && C.document && status == OpStatus::Finished) {
        linked->finish(*C.document);
      }
    }
    if (lifted && C.document && !C.document->pixel_transform && status != OpStatus::Finished) {
      C.document->pixel_transform = lifted;
    }
    if (warped && C.document && !C.document->raster_warp && status != OpStatus::Finished) {
      C.document->raster_warp = warped;
    }
    if (guard && !gradients.items.empty()) {
      gradients_restore(*C.document, gradients);
    }
    /* A sub shape whose parent an operator took away (or opened) goes back into the list. */
    if (guard && status == OpStatus::Finished) {
      document_shape_trees_mend(*C.document);
    }
    if (syncs && status == OpStatus::Finished) {
      stretch_sync.finish(C);
    }
    /* IK Ends' paths follow their chains' keys (a key added, moved or taken away). */
    if (guard && status == OpStatus::Finished) {
      document_ik_paths_sync(*C.document);
    }
    if (status != OpStatus::Finished) {
      zero.cancel();
    }
    else if (!zero.finish()) {
      status = OpStatus::Cancelled;
    }
    if (together && status == OpStatus::Finished) {
      keys_moved_report(timing_edit.finish(*C.document));
    }
    if (mirror) {
      mirror_selection_end(C, mirrored);
    }
  }
  if (undo_step && status == OpStatus::Finished && C.document && C.wm) {
    local_view_take_new(*C.document, *C.wm, first_new);
  }
  const std::string undo_name = C.undo_name.empty() ? ot.name : C.undo_name;
  C.undo_name = outer_undo;
  C.op_args = outer_args;
  g_reading = outer_reading;
  C.op_args_used = outer_used;
  /* An operator that changed the frame (a frame jump, undo) shows the new frame's values. */
  if (C.document) {
    if (!outer_args && !(ot.flag & OPTYPE_UNDO)) {
      picked_color_frame_left(C);
    }
    animation_sync(*C.document);
    /* Layers moved into or out of a bone layer gain or lose their Armature modifier. */
    document_sync_armature_modifiers(*C.document);
    /* A text changed has its letters made again. */
    document_sync_text(*C.document);
  }
  /* Edit or Pose goes back to the frame's own once the frame or the active layer changed, after the step is made. */
  struct EditModeSettles {
    Context &C;
    ~EditModeSettles()
    {
      if (C.document && !(C.wm && C.wm->playing) && document_edit_mode_settle(*C.document)) {
        animation_sync(*C.document);
      }
    }
  } const settles{C};
  if (status != OpStatus::Finished) {
    return status;
  }

  /* Preferences' Log Operators as Python: every operator the person runs (not those run inside another), not only the
   * registered ones. */
  if ((ot.flag & OPTYPE_REGISTER) || (preferences().log_operators && !outer_args)) {
    report(ReportType::Operator, operator_call_repr(ot.idname, args));
  }
  if (undo_step && C.undo && C.document) {
    const uint64_t changes_before = C.undo->change_count();
    C.undo->push(undo_name, *C.document);
    /* Recording may have keyed a bone that drives an action bone action. */
    animation_refresh_action_bones(*C.document);
    /* Run by the user (not inside another operator) with options: it can be adjusted now. */
    if (!ot.props.empty() && !outer_args) {
      g_last_redo.idname = ot.idname;
      g_last_redo.args = args;
      for (const auto &[name, value] : used) {
        g_last_redo.args.try_emplace(name, value);
      }
      for (const OpProperty &prop : ot.props) {
        g_last_redo.args.try_emplace(prop.name, prop.fallback);
      }
      /* The editor it was done in: the one drawing its menu, else the one under the mouse. */
      g_last_redo.area = C.drawing_area.empty() ? C.area_type : C.drawing_area;
      g_last_redo.note = g_note;
      g_last_redo.change_count = C.undo->change_count();
      g_last_redo.stepped = g_last_redo.change_count != changes_before;
      g_has_last_redo = true;
      g_last_redo_base.reset();
      g_last_redo_tool = draws_with;
    }
  }
  return status;
}

const char *op_status_name(OpStatus status)
{
  switch (status) {
    case OpStatus::Finished:
      return "FINISHED";
    case OpStatus::Cancelled:
      return "CANCELLED";
    case OpStatus::PassThrough:
      return "PASS_THROUGH";
  }
  return "CANCELLED";
}

bool operator_edits_artwork(const OperatorType &ot)
{
  if (!(ot.flag & OPTYPE_UNDO)) {
    return false;
  }
  const std::string &id = ot.idname;
  const auto any_of = [&](std::initializer_list<const char *> names) {
    return std::any_of(names.begin(), names.end(), [&](const char *name) { return id == name; });
  };
  if (id.rfind("raster.", 0) == 0) {
    return any_of({"raster.fill", "raster.clear", "raster.copy_to_layer"});
  }
  if (id.rfind("draw.", 0) == 0) {
    return any_of({"draw.stroke", "draw.stroke_finish", "draw.quick_shape", "draw.fill_bucket"});
  }
  /* Not what picks, or moves points: that is taken into frame 0 as it is recorded (edits_into_frame_zero). Subdivide begins
   * one itself where it needs to (splits_as_stored), and Paste Shapes without the shapes' keys: those come in as stored. */
  return id.rfind("mesh.", 0) == 0 && id.find("select") == std::string::npos && id.find("point_group") == std::string::npos &&
         !any_of({"mesh.translate", "mesh.rotate", "mesh.resize", "mesh.slide", "mesh.transform_selected", "mesh.cage_transform",
                  "mesh.radius_scale", "mesh.points_keyframe", "mesh.points_mean_set", "mesh.clear_location",
                  "mesh.clear_handles", "mesh.smooth_points", "mesh.brush_set", "mesh.copy", "mesh.paste", "mesh.knife",
                  "mesh.subdivide"});
}

}  // namespace oanim
