#include "ops/undo.hh"

#include "ops/gradient_ops.hh"
#include "ops/layer_transform.hh"

#include <algorithm>
#include <optional>
#include <thread>
#include <unordered_map>
#include <vector>

#include "anim/animation.hh"
#include "anim/drivers.hh"
#include "anim/shape_tree.hh"
#include "core/parallel.hh"
#include "gpu/brush_dabs.hh"
#include "assets/brush_presets.hh"
#include "text/text_layer.hh"
#include "core/profile.hh"

namespace oanim {

/* Freeing a big document takes as long as copying it: what is let go of is freed on another thread. */
template<typename T> static void free_later(std::vector<T> &&gone)
{
  if (!gone.empty()) {
    std::thread([gone = std::move(gone)]() {}).detach();
  }
}

UndoStack::Compared UndoStack::compare(Document &doc, const Step &step)
{
  OANIM_PROFILE("undo_compare");
  Compared out;
  /* The step's layers by id, to share those that are the same. */
  std::unordered_map<uint64_t, std::shared_ptr<const Layer>> before;
  const auto index = [&](auto &&self, const std::vector<Node> &nodes) -> void {
    for (const Node &node : nodes) {
      before.emplace(node.layer->id, node.layer);
      self(self, node.children);
    }
  };
  index(index, step.layers);
  /* The same layers in the same places. */
  const auto same_tree = [&](auto &&self, const std::vector<Layer> &layers, const std::vector<Node> &nodes) -> bool {
    if (layers.size() != nodes.size()) {
      return false;
    }
    for (size_t i = 0; i < layers.size(); i++) {
      if (layers[i].id != nodes[i].layer->id || !self(self, layers[i].children, nodes[i].children)) {
        return false;
      }
    }
    return true;
  };
  out.same_but_view = same_tree(same_tree, doc.layers, step.layers);
  /* Each layer compared without its children (they are stored as nodes of their own, taken out for the while and put
   * back), every layer on its own, over the CPU's cores (a big document's comparing is most of a step's time). */
  std::vector<Layer *> flat;
  const auto gather = [&](auto &&self, std::vector<Layer> &layers) -> void {
    for (Layer &layer : layers) {
      flat.push_back(&layer);
      self(self, layer.children);
    }
  };
  gather(gather, doc.layers);
  std::vector<std::vector<Layer>> kids(flat.size());
  for (size_t i = 0; i < flat.size(); i++) {
    std::swap(kids[i], flat[i]->children);
  }
  enum : char { CHANGED, FOLDED, SAME };
  std::vector<char> state(flat.size(), CHANGED);
  parallel_for(flat.size(), 8, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; i++) {
      const auto it = before.find(flat[i]->id);
      if (it == before.end()) {
        continue;
      }
      if (*it->second == *flat[i]) {
        state[i] = SAME;
      }
      else if (flat[i]->is_group() && flat[i]->expanded != it->second->expanded) {
        /* A group folded or unfolded since is a change to how it is shown alone. */
        const bool expanded = flat[i]->expanded;
        flat[i]->expanded = it->second->expanded;
        state[i] = *it->second == *flat[i] ? FOLDED : CHANGED;
        flat[i]->expanded = expanded;
      }
    }
  });
  for (size_t i = flat.size(); i-- > 0;) {
    std::swap(kids[i], flat[i]->children);
  }
  for (size_t i = 0; i < flat.size(); i++) {
    if (state[i] == SAME) {
      out.same.emplace(flat[i], before.at(flat[i]->id));
    }
    out.same_but_view = out.same_but_view && state[i] != CHANGED;
  }
  return out;
}

UndoStack::Step UndoStack::store(const std::string &name, Document &doc, const Step *previous, const Compared &compared)
{
  OANIM_PROFILE("undo_store");
  Step step;
  step.name = name;
  /* The changed (or new) layers, what was drawn of them out of date, each copied without its children (stored as nodes of
   * their own, taken out for the while and put back) on its own, over the CPU's cores: the first edit on another frame
   * changes nearly every layer. */
  std::vector<Layer *> flat;
  const auto gather = [&](auto &&self, std::vector<Layer> &layers) -> void {
    for (Layer &layer : layers) {
      if (!compared.same.contains(&layer)) {
        layer_touch(layer);
        flat.push_back(&layer);
      }
      self(self, layer.children);
    }
  };
  gather(gather, doc.layers);
  std::vector<std::vector<Layer>> kids(flat.size());
  for (size_t i = 0; i < flat.size(); i++) {
    std::swap(kids[i], flat[i]->children);
  }
  std::vector<std::shared_ptr<const Layer>> copies(flat.size());
  parallel_for(flat.size(), 4, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; i++) {
      copies[i] = std::make_shared<const Layer>(*flat[i]);
    }
  });
  for (size_t i = flat.size(); i-- > 0;) {
    std::swap(kids[i], flat[i]->children);
  }
  size_t next = 0;
  const auto take = [&](auto &&self, const std::vector<Layer> &layers) -> std::vector<Node> {
    std::vector<Node> nodes;
    nodes.reserve(layers.size());
    for (const Layer &layer : layers) {
      Node node;
      const auto it = compared.same.find(&layer);
      node.layer = it != compared.same.end() ? it->second : std::move(copies[next++]);
      step.tree_shape = (step.tree_shape ^ layer.id) * 1099511628211ull;
      step.tree_shape = (step.tree_shape ^ 0x5bd1e995u) * 1099511628211ull;
      node.children = self(self, layer.children);
      step.tree_shape = (step.tree_shape ^ 0x27d4eb2fu) * 1099511628211ull;
      nodes.push_back(std::move(node));
    }
    return nodes;
  };
  step.layers = take(take, doc.layers);
  if (!previous || previous->tree_shape != step.tree_shape) {
    doc.tree_revision.value = revision_next();
  }
  /* The settings, without the layers; the previous step's when nothing in them changed. */
  std::vector<Layer> layers;
  std::swap(layers, doc.layers);
  if (previous && *previous->settings == doc) {
    step.settings = previous->settings;
  }
  else {
    step.settings = std::make_shared<const Document>(doc);
  }
  std::swap(layers, doc.layers);
  return step;
}

Document UndoStack::rebuild(const Step &step)
{
  OANIM_PROFILE("undo_rebuild");
  Document doc = *step.settings;
  /* Each layer copied on its own, over the CPU's cores, then put in its place. */
  std::vector<const Layer *> flat;
  const auto gather = [&](auto &&self, const std::vector<Node> &nodes) -> void {
    for (const Node &node : nodes) {
      flat.push_back(node.layer.get());
      self(self, node.children);
    }
  };
  gather(gather, step.layers);
  std::vector<std::optional<Layer>> copies(flat.size());
  parallel_for(flat.size(), 8, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; i++) {
      copies[i].emplace(*flat[i]);
    }
  });
  size_t next = 0;
  const auto put = [&](auto &&self, const std::vector<Node> &nodes) -> std::vector<Layer> {
    std::vector<Layer> layers;
    layers.reserve(nodes.size());
    for (const Node &node : nodes) {
      layers.push_back(std::move(*copies[next++]));
      layers.back().children = self(self, node.children);
    }
    return layers;
  };
  doc.layers = put(put, step.layers);
  return doc;
}

void UndoStack::reset(const Document &doc)
{
  std::vector<Step> gone(std::make_move_iterator(steps_.begin()), std::make_move_iterator(steps_.end()));
  free_later(std::move(gone));
  steps_.clear();
  unknown_changes_++;
  Document copy = doc;
  steps_.push_back(store("Original", copy, nullptr, Compared()));
  steps_.back().serial = ++serials_;
  active_ = 0;
  changes_++;
}

/* What undo leaves as it is (the view, the frame shown, the timeline's switches: see view_state_restore in
 * builtin_ops.cc), which `before`, a copy, takes from `doc`; the groups' folds are the layers' own. */
static void view_state_take(Document &before, const Document &doc)
{
  before.frame_current = doc.frame_current;
  before.edit_frame_zero = doc.edit_frame_zero;
  before.edit_mode_frame = doc.edit_mode_frame;
  before.edit_mode_layer = doc.edit_mode_layer;
  before.edit_mode_drawing = doc.edit_mode_drawing;
  before.texts = doc.texts;
  before.overlays = doc.overlays;
  before.shading = doc.shading;
  before.ui_open = doc.ui_open;
  before.view = doc.view;
  before.motion_paths = doc.motion_paths;
  before.onion_skin = doc.onion_skin;
  before.onion_style = doc.onion_style;
  before.onion_tint = doc.onion_tint;
  before.onion_opacity = doc.onion_opacity;
  before.onion_mode = doc.onion_mode;
  before.onion_before = doc.onion_before;
  before.onion_after = doc.onion_after;
  before.onion_color_before = doc.onion_color_before;
  before.onion_color_after = doc.onion_color_after;
  before.auto_key = doc.auto_key;
  before.auto_key_mode = doc.auto_key_mode;
  before.time_together = doc.time_together;
  before.timeline_only_selected = doc.timeline_only_selected;
  before.timeline_lock = doc.timeline_lock;
  before.timeline_locked = doc.timeline_locked;
  before.timeline_show = doc.timeline_show;
  before.timeline_kinds = doc.timeline_kinds;
  before.timeline_search = doc.timeline_search;
}

bool UndoStack::unchanged(Document &doc, const Step &step, const Compared &compared,
                          const std::function<const Document &()> &was)
{
  OANIM_PROFILE("undo_unchanged");
  if (compared.same_but_view) {
    Document settings = *step.settings;
    view_state_take(settings, doc);
    std::vector<Layer> layers;
    std::swap(layers, doc.layers);
    const bool same = settings == doc;
    std::swap(layers, doc.layers);
    if (same) {
      return true;
    }
  }
  /* Pushed on another frame, the step shows that frame's pose: shown on this one, is it the same? */
  if (step.settings->frame_current == doc.frame_current) {
    return false;
  }
  Document before = was();
  view_state_take(before, doc);
  document_folds_set(before, document_folds(doc));
  animation_evaluate(before, doc.frame_current);
  return before == doc;
}

/* A step's change to the document: boxes round what isn't picked any more are let go of, and one turned with what it
 * holds is square with its layer again, its pivot in the middle (the box's own drag puts its turn back after its step,
 * gizmo_boxes_keep). */
static void gizmo_boxes_step(Document &doc)
{
  GizmoBoxes &boxes = doc.gizmo_boxes;
  if (boxes == GizmoBoxes()) {
    return;
  }
  const uint64_t selection = document_selection_hash(doc);
  for (GizmoBox *box : {&boxes.points, &boxes.bones}) {
    if (box->selection != selection) {
      *box = GizmoBox();
    }
    else if (box->turned != 0.0f) {
      box->angle -= box->turned;
      box->turned = 0.0f;
      box->pivot = {};
      box->square.reset();
    }
  }
  if (!boxes.layers.layers.empty()) {
    if (boxes.layers.layers != transform_layers(doc)) {
      boxes.layers = LayerBox();
    }
    boxes.layers.turned = 0.0f;
  }
}

void UndoStack::gizmo_boxes_keep(const GizmoBoxes &boxes)
{
  if (steps_.empty() || steps_[active_].settings->gizmo_boxes == boxes) {
    return;
  }
  Document settings = *steps_[active_].settings;
  settings.gizmo_boxes = boxes;
  steps_[active_].settings = std::make_shared<const Document>(std::move(settings));
}

bool UndoStack::changed_on_frame(const Step &before, const Step &step)
{
  if (before.settings != step.settings &&
      (layer_frame_data_differs(before.settings->camera, step.settings->camera) ||
       layer_frame_data_differs(before.settings->simulation, step.settings->simulation)))
  {
    return true;
  }
  /* Lifted pixels are the setup frame's, their box shown there alone. */
  if (before.settings->pixel_transform != step.settings->pixel_transform) {
    return true;
  }
  std::unordered_map<uint64_t, const Layer *> was;
  const auto index = [&](auto &&self, const std::vector<Node> &nodes) -> void {
    for (const Node &node : nodes) {
      was.emplace(node.layer->id, node.layer.get());
      self(self, node.children);
    }
  };
  index(index, before.layers);
  const auto differs = [&](auto &&self, const std::vector<Node> &nodes) -> bool {
    for (const Node &node : nodes) {
      const auto it = was.find(node.layer->id);
      if (it != was.end() && it->second != node.layer.get() && layer_frame_data_differs(*it->second, *node.layer)) {
        return true;
      }
      if (self(self, node.children)) {
        return true;
      }
    }
    return false;
  };
  return differs(differs, step.layers);
}

static int g_step_frame = FRAME_NONE;
static bool g_step_edit = false;

void undo_frame_next(int frame, bool edit_frame_zero)
{
  if (g_step_frame == FRAME_NONE) {
    g_step_frame = frame;
    g_step_edit = edit_frame_zero;
  }
}

void undo_frame_forget()
{
  g_step_frame = FRAME_NONE;
}

static int g_join_frames = 0;

void undo_join_next(int frames)
{
  g_join_frames = frames;
}

void undo_join_frame_end()
{
  g_join_frames = std::max(g_join_frames - 1, 0);
}

static int g_steps_made = 0;

int undo_steps_made()
{
  return g_steps_made;
}

static bool (*g_held_waiting)() = nullptr;
static void (*g_held_push)(Context &C) = nullptr;

void undo_held_set(bool (*waiting)(), void (*push)(Context &C))
{
  g_held_waiting = waiting;
  g_held_push = push;
}

bool undo_held_waiting()
{
  return g_held_waiting && g_held_waiting();
}

void undo_held_push(Context &C)
{
  if (undo_held_waiting() && g_held_push) {
    g_held_push(C);
  }
}

void UndoStack::push(const std::string &name, Document &doc)
{
  OANIM_PROFILE("undo_push");
  /* Joined to the last step: it goes, and this push is made against the step before it (nothing redone since). */
  const bool join = g_join_frames > 0;
  g_join_frames = 0;
  const int step_frame = g_step_frame != FRAME_NONE ? g_step_frame : doc.frame_current;
  const bool step_edit = g_step_frame != FRAME_NONE ? g_step_edit : doc.edit_frame_zero;
  g_step_frame = FRAME_NONE;
  std::vector<Step> joined;
  struct FreeAtEnd {
    std::vector<Step> &steps;
    ~FreeAtEnd()
    {
      free_later(std::move(steps));
    }
  } free_at_end{joined};
  if (join && active_ > 0 && active_ + 1 == steps_.size() && steps_[active_].name == name) {
    joined.push_back(std::move(steps_.back()));
    steps_.pop_back();
    active_--;
    changes_++;
  }
  /* A text changed has its letters made again, before the step holds them. */
  document_sync_text(doc);
  /* A linked shape's look changed changes its material, and the step holds every shape using it. */
  document_sync_materials(doc);
  /* An edit outside the operators (a tool's) that left a segment out of its shape: drawn with it before the step. */
  document_shape_trees_mend(doc);
  std::unique_ptr<Document> previous;
  std::unique_ptr<Document> just_before;
  struct FreeCopies {
    std::unique_ptr<Document> &previous, &just_before;
    ~FreeCopies()
    {
      std::vector<std::unique_ptr<Document>> gone;
      for (std::unique_ptr<Document> *copy : {&previous, &just_before}) {
        if (*copy) {
          gone.push_back(std::move(*copy));
        }
      }
      free_later(std::move(gone));
    }
  } free_copies{previous, just_before};
  const auto was = [&]() -> const Document & {
    if (!previous) {
      previous = std::make_unique<Document>(rebuild(steps_[active_]));
    }
    return *previous;
  };
  /* What the document was just before this edit: joined, the step it replaces (its fixes' poses already kept), not
   * the step before that. */
  const auto was_last = [&]() -> const Document & {
    if (joined.empty()) {
      return was();
    }
    if (!just_before) {
      just_before = std::make_unique<Document>(rebuild(joined.front()));
    }
    return *just_before;
  };
  /* The last guard of gradients' points (an edit outside the operators that added or took one away). */
  if (!steps_.empty()) {
    gradients_check(doc, was);
  }
  if (before_push && !steps_.empty()) {
    before_push(doc, was, before_push_data);
  }
  document_line_seeds_keep(doc);
  animation_record(doc);
  /* A main action changed under a fix: the fix's poses stay as made. */
  if (!steps_.empty()) {
    paths_on_path_end(doc, was_last);
    bone_fixes_follow_sides(doc, was_last);
    bone_fixes_keep_poses(doc, was_last);
  }
  bone_fixes_tidy(doc);
  controller_spots_tidy(doc);
  drivers_follow(doc);
  const bool started = steps_.empty();
  if (started) {
    reset(doc);
  }
  const Compared compared = compare(doc, steps_[active_]);
  if (!started && unchanged(doc, steps_[active_], compared, was)) {
    /* Nothing changed (a move by nothing, a key type it already has): no step, as there's nothing to undo, and what
     * can be redone stays. */
    return;
  }
  /* A new action discards everything that was undone. */
  std::vector<Step> gone;
  while (steps_.size() > active_ + 1) {
    gone.push_back(std::move(steps_.back()));
    steps_.pop_back();
  }
  gizmo_boxes_step(doc);
  steps_.push_back(store(name, doc, &steps_.back(), compared));
  steps_.back().serial = ++serials_;
  steps_.back().frame = step_frame;
  steps_.back().edit_frame_zero = step_edit;
  /* (Asked in any case: it is this step's.) */
  const bool unkeyed = animation_unkeyed_edit_take();
  steps_.back().on_frame = changed_on_frame(steps_[steps_.size() - 2], steps_.back()) || unkeyed;
  while (steps_.size() > std::max<size_t>(steps_max(), 2)) {
    gone.push_back(std::move(steps_.front()));
    steps_.pop_front();
  }
  free_later(std::move(gone));
  active_ = steps_.size() - 1;
  changes_++;
  g_steps_made++;
}

size_t &UndoStack::steps_max()
{
  static size_t steps = STEPS_MAX;
  return steps;
}

bool UndoStack::undo(Document &doc)
{
  if (!can_undo()) {
    return false;
  }
  active_--;
  std::vector<Document> gone;
  const HiddenChildEdited child_edited = doc.child_edited;
  gone.push_back(std::move(doc));
  free_later(std::move(gone));
  doc = rebuild(steps_[active_]);
  /* What is shown for editing is the user's look at it, not the step's. */
  doc.child_edited = child_edited;
  drivers_follow_afresh(doc);
  /* What it was drawn as may be from any time: everything is drawn anew. */
  document_touch_all(doc);
  brush_presets_register_shapes(doc);
  changes_++;
  return true;
}

bool UndoStack::redo(Document &doc)
{
  if (!can_redo()) {
    return false;
  }
  active_++;
  std::vector<Document> gone;
  const HiddenChildEdited child_edited = doc.child_edited;
  gone.push_back(std::move(doc));
  free_later(std::move(gone));
  doc = rebuild(steps_[active_]);
  /* What is shown for editing is the user's look at it, not the step's. */
  doc.child_edited = child_edited;
  drivers_follow_afresh(doc);
  /* What it was drawn as may be from any time: everything is drawn anew. */
  document_touch_all(doc);
  brush_presets_register_shapes(doc);
  changes_++;
  return true;
}

}  // namespace oanim
