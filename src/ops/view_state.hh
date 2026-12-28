#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "data/document.hh"

namespace oanim {

/* What undo leaves alone: the playhead (but for a step that belongs to a frame, step_frame_show), text blocks, so
 * undoing a drawing change never loses typed code, and what is shown (overlays, shading, Motion Paths: the Motion Path tool turns
 * them on without an undo step, so undoing a stroke would hide the path it was made on). The action being edited is undone with the rest: its
 * keys are swapped into the channels, so the two always go together. Whatever else puts a document back as it was (Adjust Last
 * Operation, a transform box that goes on from before its first drag) leaves it alone too. */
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

ViewState view_state_get(const Document &doc);
void view_state_restore(Document &doc, ViewState &view);

}  // namespace oanim
