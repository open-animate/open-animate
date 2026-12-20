#pragma once

/* Undo: a list of document states, one per finished undoable operator.
 *
 * Each step stores the state *after* its operator ran;
 * undoing restores the step before the active one. A step holds the document's settings and
 * its layers as shared, read-only copies (each without its children, the tree kept beside
 * them): a layer the same as in the step before is that step's copy, so a step costs only
 * what changed. */

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "data/document.hh"

namespace oanim {

class UndoStack {
 public:
  /* Clears the history and records the starting state. */
  void reset(const Document &doc);
  /* Records the document's edits as keys first (anim/animation.hh), so each step holds them. */
  void push(const std::string &name, Document &doc);
  /* Runs on the document just before each push; `previous` gives the state of the step before, made
   * only when asked for (the app sets it: X mirror editing carries shape looks over to their mirror
   * shapes). */
  void (*before_push)(Document &doc, const std::function<const Document &()> &previous, void *data) = nullptr;
  void *before_push_data = nullptr;

  bool can_undo() const { return active_ > 0; }
  bool can_redo() const { return active_ + 1 < steps_.size(); }
  bool undo(Document &doc);
  bool redo(Document &doc);

  size_t size() const { return steps_.size(); }
  size_t active() const { return active_; }
  const std::string &step_name(size_t index) const { return steps_[index].name; }
  /* A step's own number: none other has it, before or since (the iPad names the step it undoes by it). */
  uint64_t step_serial(size_t index) const { return steps_[index].serial; }
  /* Grows with every push, undo, redo and reset, so a saved count tells whether the
   * document changed since (the unsaved-changes mark and autosave use it). */
  uint64_t change_count() const { return changes_; }
  /* A change that has no undo step of its own (typing in a text, a script setting a
   * property) still counts as unsaved. */
  void mark_changed()
  {
    changes_++;
    unknown_changes_++;
    marked_changes_++;
  }
  /* A change to nothing but how the viewports show the document (their overlays, their shading): unsaved. */
  void mark_view_changed()
  {
    mark_changed();
    view_changes_++;
  }
  /* change_count less the changes to nothing but how it is shown. */
  uint64_t data_changes() const { return changes_ - view_changes_; }
  /* A change to nothing but what is selected (keys picked on a motion path) and the frame shown: unsaved, as
   * mark_changed, but what is worked out from the document (the paths, on copies of it) stays as it was. */
  void mark_selection_changed()
  {
    mark_changed();
    selection_changes_++;
  }
  /* change_count less the changes to nothing but what is selected. */
  uint64_t content_change_count() const { return changes_ - selection_changes_; }
  /* Grows with every push, undo, redo and reset, and not with what has no step (mark_changed). */
  uint64_t step_changes() const { return changes_ - marked_changes_; }
  /* Grows with changes not made through a push (mark_changed, reset): what changed isn't known. */
  uint64_t unknown_changes() const { return unknown_changes_; }

  /* How many steps are kept (Preferences' Undo Steps, 64 as the app comes, 1 to 256). */
  static constexpr size_t STEPS_MAX = 64;
  static size_t &steps_max();

 private:
  /* A layer as stored (no children) and the stored layers inside it. */
  struct Node {
    std::shared_ptr<const Layer> layer;
    std::vector<Node> children;
  };
  struct Step {
    std::string name;
    /* Everything but the layers (they are left out of it). */
    std::shared_ptr<const Document> settings;
    std::vector<Node> layers;
    /* The layer tree's shape (ids in order, nesting): when it differs from the step before, layers came, went
     * or moved. */
    uint64_t tree_shape = 0;
    uint64_t serial = 0;
  };
  /* `doc` as a step, sharing what is the same as in `previous` (may be null). */
  static Step store(const std::string &name, Document &doc, const Step *previous);
  /* The document a step holds. */
  static Document rebuild(const Step &step);

  /* A deque: growing never moves the steps. */
  std::deque<Step> steps_;
  size_t active_ = 0;
  uint64_t changes_ = 0;
  uint64_t unknown_changes_ = 0;
  uint64_t selection_changes_ = 0;
  uint64_t marked_changes_ = 0;
  uint64_t view_changes_ = 0;
  uint64_t serials_ = 0;
};

/* The next push named as the last step replaces that step, so two pushes are one step to undo: a pen lifted off a
 * number field and put back on it mid-drag (editors/number_pen.hh). Asked for over `frames` frames (the field's push
 * comes the frame after it lets go); undo_join_frame_end, once a frame, lets it lapse. */
void undo_join_next(int frames = 2);
void undo_join_frame_end();

/* A step held back till its gesture is over (Lock Camera to View's wheel zoom, pushed once the wheel has rested a
 * moment): `waiting` says whether one is, `push` pushes it now. Undo and Redo push it first, so neither goes past it
 * (the step landing on top later, the redo lost). Set by whatever holds one back. */
void undo_held_set(bool (*waiting)(), void (*push)(struct Context &C));
bool undo_held_waiting();
void undo_held_push(struct Context &C);

}  // namespace oanim
