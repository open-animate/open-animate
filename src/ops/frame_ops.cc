/* Frame-by-frame layers' operators, `fbf.*` idnames, and those that make such layers (anim/frame_by_frame.hh). */

#include <algorithm>
#include <climits>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "anim/animation.hh"
#include "anim/edit_pose.hh"
#include "anim/frame_by_frame.hh"
#include "anim/frame_convert.hh"
#include "core/id_text.hh"
#include "core/log.hh"
#include "data/document.hh"
#include "data/raster.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "wm/context.hh"

namespace oanim {

/* The layer given, or the active one, as whose drawings it shows; null with a layer that has none. */
static Layer *owner_given(Context &C)
{
  if (!C.document) {
    return nullptr;
  }
  Document &doc = *C.document;
  if (op_has_arg(C, "layer")) {
    const Layer *layer = layer_by_name_or_id(doc, op_arg(C, "layer"));
    return layer ? frames_owner(doc, layer->id) : nullptr;
  }
  return frames_owner(doc, doc.active_layer);
}

static bool owner_poll(Context &C)
{
  const Document *doc = C.document;
  return doc && frames_owner(*doc, doc->active_layer);
}

/* The layer given, whose timing can be changed on the frame shown; null, having said why, where it can't. */
static Layer *owner_timed(Context &C)
{
  Layer *owner = owner_given(C);
  if (!owner) {
    report(ReportType::Error, "Needs a Frame by Frame layer");
    return nullptr;
  }
  return layer_keys_refused(*C.document, *owner) ? nullptr : owner;
}

static int frame_given(Context &C)
{
  return op_has_arg(C, "frame") ? std::clamp(op_arg_int(C, "frame", 0), 0, KEY_FRAME_LAST) : document_frame(*C.document);
}

static void frame_operator(const char *idname, const char *name, const char *description, std::function<OpStatus(Context &)> exec,
                           std::function<bool(Context &)> poll = nullptr)
{
  OperatorType ot;
  ot.idname = idname;
  ot.name = name;
  ot.description = description;
  ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  /* (A layer given needs no active one.) */
  ot.poll = poll ? std::move(poll) : [](Context &C) { return C.document && (C.op_args || owner_poll(C)); };
  ot.exec = std::move(exec);
  operators().add(std::move(ot));
}

static OpStatus no_frames()
{
  report(ReportType::Error, "Needs a Frame by Frame layer");
  return OpStatus::Cancelled;
}

/* The playhead on `frame`, in Edit there: a drawing made is drawn next. */
static void go_and_edit(Document &doc, int frame)
{
  if (document_frame(doc) != frame) {
    animation_record(doc);
    doc.frame_current = frame;
    animation_sync(doc);
  }
  document_edit_mode_set(doc, document_frame(doc) == 0 ? EditMode::Edit : EditMode::EditFrameZero);
}

/* The drawing given by id or name; 0 for none. */
static int drawing_given(Context &C, const Layer &owner)
{
  const std::string given = op_arg(C, "drawing");
  if (given.empty()) {
    return frame_drawing_at(owner, frame_given(C));
  }
  const std::optional<uint64_t> only = id_from_text(given);
  for (const auto &[id, name] : frame_drawing_names(owner)) {
    if (only ? uint64_t(id) == *only : name == given || std::to_string(id) == given) {
      return id;
    }
  }
  return 0;
}

static std::string frames_text(int start, int end)
{
  const int from = std::max(start, 1);
  return end == INT_MAX   ? "from frame " + std::to_string(from) + " on" :
         end - from == 1 ? "frame " + std::to_string(from) :
                           "frames " + std::to_string(from) + " to " + std::to_string(end - 1);
}

/* The blocks picked in the timeline (their start's key selected), else the one at the frame. */
static std::vector<int> blocks_picked(Context &C, const Layer &owner)
{
  std::vector<int> starts;
  const std::vector<FrameBlock> blocks = frame_blocks(owner);
  if (!op_has_arg(C, "frame")) {
    for (const FrameBlock &b : blocks) {
      const Key<float> *key = owner.frame_keys.key_at(b.start);
      if (key && key->selected) {
        starts.push_back(b.start);
      }
    }
  }
  if (starts.empty()) {
    if (const FrameBlock *b = frame_block_at(blocks, frame_given(C))) {
      starts.push_back(b->start);
    }
  }
  return starts;
}

/* A layer just added, into the frame-by-frame group that was active, or around the layer that was. */
static void into_active_group(Document &doc, uint64_t active)
{
  const Layer *was = active ? layer_find(doc, active) : nullptr;
  if (!was || !was->frame_by_frame) {
    return;
  }
  const uint64_t added = doc.active_layer;
  int index = 0;
  const Layer *group = was;
  if (!was->is_group()) {
    group = layer_parent(doc, active);
    if (!group || !group->frame_by_frame) {
      return;
    }
    layer_container(doc, active, &index);
  }
  document_reparent_layer(doc, added, group->id, index);
}

void frame_operators_register()
{
  const auto document_poll = [](Context &C) { return C.document != nullptr; };

  frame_operator("layer.new_fbf_vector", "New Frame by Frame Vector Layer",
                 "Add a vector layer of drawings, each shown for a stretch of frames, above the active layer",
                 [](Context &C) {
                   Document &doc = *C.document;
                   const uint64_t active = doc.active_layer;
                   Layer &layer = document_add_layer(doc, LayerType::Vector, document_layer_unique_name(doc, "Frame by Frame"));
                   layer.frame_by_frame = true;
                   layer.key_whole_drawing = false;
                   into_active_group(doc, active);
                   return OpStatus::Finished;
                 },
                 document_poll);
  frame_operator("layer.new_fbf_raster", "New Frame by Frame Raster Layer",
                 "Add a raster layer of drawings, each shown for a stretch of frames, above the active layer",
                 [](Context &C) {
                   Document &doc = *C.document;
                   const uint64_t active = doc.active_layer;
                   Layer &layer = document_add_layer(doc, LayerType::Raster,
                                                     document_layer_unique_name(doc, "Frame by Frame Raster"));
                   layer.frame_by_frame = true;
                   layer.key_whole_drawing = false;
                   layer.raster.pixel_size = raster_pixel_size_for(doc, raster_camera_resolution(doc, layer));
                   into_active_group(doc, active);
                   return OpStatus::Finished;
                 },
                 document_poll);
  frame_operator("layer.new_fbf_group", "New Frame by Frame Group",
                 "Add a group whose Frame by Frame layers share one timing, above the active layer",
                 [](Context &C) {
                   Document &doc = *C.document;
                   Layer &layer = document_add_layer(doc, LayerType::Group,
                                                     document_layer_unique_name(doc, "Frame by Frame Group"));
                   layer.frame_by_frame = true;
                   layer.key_whole_drawing = false;
                   return OpStatus::Finished;
                 },
                 document_poll);

  frame_operator("layer.convert_to_fbf", "Convert to Frame by Frame",
                 "Make a vector or raster layer Frame by Frame, its artwork the first drawing, on every frame, or a switch, its "
                 "layers the drawings",
                 [](Context &C) {
                   Document &doc = *C.document;
                   animation_record(doc);
                   /* On the main timeline, an action being edited put away: the drawing is there in every timeline, not
                    * only in the action open. */
                   return on_mainline_while(doc, [&]() -> OpStatus {
                     const Layer *given = op_has_arg(C, "layer") ? layer_by_name_or_id(doc, op_arg(C, "layer")) : nullptr;
                     std::vector<uint64_t> ids;
                     for (const Layer *layer : document_layers_flat(doc)) {
                       if (given ? layer == given : layer->id == doc.active_layer || layer->selected) {
                         ids.push_back(layer->id);
                       }
                     }
                     int made = 0, keyed = 0;
                     std::string refused;
                     std::vector<uint64_t> locked;
                     for (const uint64_t id : ids) {
                       Layer *found = layer_find(doc, id);
                       if (!found) {
                         /* One of a switch's, picked with it: a drawing of it now. */
                         continue;
                       }
                       Layer &layer = *found;
                       if (const Layer *it = layer_locked_in(layer)) {
                         locked.push_back(it->id);
                         continue;
                       }
                       if (layer.is_switch()) {
                         int went = 0;
                         if (const std::string why = switch_to_frames(doc, id, &went); !why.empty()) {
                           refused = why;
                           continue;
                         }
                         keyed += went;
                         made++;
                         continue;
                       }
                       if (const std::string why = layer_to_frames_refuses(doc, layer); !why.empty()) {
                         refused = why;
                         continue;
                       }
                       keyed += layer_to_frames(doc, layer);
                       made++;
                     }
                     if (made == 0 && refused.empty() && locked.size() == 1) {
                       layer_locked_refused(*layer_find(doc, locked.front()));
                       return OpStatus::Cancelled;
                     }
                     const std::string left = locked.empty() ? "" : layers_locked_left_text(locked.size());
                     if (made == 0) {
                       report_banner(ReportType::Warning, !refused.empty() ? refused + (left.empty() ? "" : "; " + left) :
                                                          !left.empty()    ? left :
                                                                             "Needs a vector or raster layer, or a switch");
                       return OpStatus::Cancelled;
                     }
                     if (keyed > 0) {
                       report(ReportType::Warning, "The drawing's own animation went (Frame by Frame drawings have no keys)" +
                                                       (left.empty() ? "" : "; " + left));
                     }
                     else if (!refused.empty() || !left.empty()) {
                       report(left.empty() ? ReportType::Info : ReportType::Warning,
                              refused + (refused.empty() || left.empty() ? "" : "; ") + left);
                     }
                     return OpStatus::Finished;
                   });
                 },
                 [](Context &C) { return C.document && (C.op_args || document_active_layer(*C.document)); });

  frame_operator("layer.group_as_fbf", "Group as Frame by Frame",
                 "Put the picked Frame by Frame layers in a new group that times them together",
                 [](Context &C) {
                   Document &doc = *C.document;
                   animation_record(doc);
                   std::vector<uint64_t> ids;
                   for (const Layer *layer : document_layers_flat(doc)) {
                     if (layer->id == doc.active_layer || layer->selected) {
                       if (!layer->frame_by_frame || layer->is_group()) {
                         report_banner(ReportType::Warning, "Pick only Frame by Frame layers: " + layer->name + " isn't one");
                         return OpStatus::Cancelled;
                       }
                       ids.push_back(layer->id);
                     }
                   }
                   if (ids.empty()) {
                     return OpStatus::Cancelled;
                   }
                   if (const std::string why = frames_group_lost(doc, ids); !why.empty()) {
                     report_banner(ReportType::Warning, why);
                     return OpStatus::Cancelled;
                   }
                   /* The one with the most drawings times them, tried on a copy first. */
                   const auto drawings = [&](uint64_t id) { return frames_owner(doc, id)->frame_drawings.size(); };
                   const uint64_t lead = *std::max_element(ids.begin(), ids.end(), [&](uint64_t a, uint64_t b) {
                     return drawings(a) < drawings(b);
                   });
                   Layer like = *frames_owner(doc, lead);
                   like.type = LayerType::Group;
                   like.id = 0;
                   for (const uint64_t id : ids) {
                     if (const std::string why = frames_group_refuses(doc, like, *layer_find(doc, id)); !why.empty()) {
                       report_banner(ReportType::Warning, layer_find(doc, id)->name + "'s timing differs from " +
                                                              layer_find(doc, lead)->name + "'s" + why.substr(why.rfind(" at ")));
                       return OpStatus::Cancelled;
                     }
                   }
                   const ClipTaken clip = clip_taken_from(doc, ids);
                   Layer &group = document_add_layer(doc, LayerType::Group,
                                                     document_layer_unique_name(doc, "Frame by Frame Group"));
                   group.frame_by_frame = true;
                   group.key_whole_drawing = false;
                   const uint64_t group_id = group.id;
                   clip_give(doc, group_id, ids, clip);
                   /* The lead first, whose timing the empty group takes. */
                   on_mainline_while(doc, [&] {
                     document_reparent_layer(doc, lead, group_id, 0);
                     frames_groups_mend(doc);
                     int index = 0;
                     for (const uint64_t id : ids) {
                       if (id != lead) {
                         document_reparent_layer(doc, id, group_id, index);
                       }
                       index++;
                     }
                     return true;
                   });
                   for (const Layer *layer : document_layers_flat(doc)) {
                     const_cast<Layer *>(layer)->selected = false;
                   }
                   doc.active_layer = group_id;
                   frames_groups_mend(doc);
                   return OpStatus::Finished;
                 },
                 [](Context &C) { return owner_poll(C); });

  frame_operator("fbf.drawing_new", "New Drawing", "Add a drawing after the one shown, and go to it to draw", [](Context &C) {
    Layer *owner = owner_timed(C);
    if (!owner) {
      return OpStatus::Cancelled;
    }
    const std::string mode = op_arg(C, "mode", "BLANK");
    if (mode != "BLANK" && mode != "DUPLICATE" && mode != "EMPTY") {
      report(ReportType::Error, "fbf.drawing_new takes mode=BLANK, DUPLICATE or EMPTY");
      return OpStatus::Cancelled;
    }
    Document &doc = *C.document;
    animation_record(doc);
    const int frame = frame_given(C), step = op_arg_int(C, "step", owner->frame_step);
    if (step < 1 || step > FRAME_STEP_MOST) {
      report(ReportType::Error, "A drawing is held for at least one frame, and " + std::to_string(FRAME_STEP_MOST) + " at most");
      return OpStatus::Cancelled;
    }
    int id = 0;
    const uint64_t owner_id = owner->id;
    const int at = frame_drawing_new(doc, *owner, mode == "DUPLICATE" ? FrameNew::Duplicate : mode == "EMPTY" ? FrameNew::Empty :
                                                                                                                FrameNew::Blank,
                                     frame, step, op_arg_bool(C, "here"), &id);
    if (at < 0) {
      report_banner(ReportType::Info, "The drawing shown starts on this frame: draw on it, or use New for the next");
      return OpStatus::Cancelled;
    }
    go_and_edit(doc, at);
    owner = layer_find(doc, owner_id);
    const std::vector<FrameBlock> blocks = frame_blocks(*owner);
    const FrameBlock *made = frame_block_at(blocks, at);
    report(ReportType::Info, frame_drawing_name(*owner, id) + ", " + (made ? frames_text(made->start, made->end) : ""));
    return OpStatus::Finished;
  });

  frame_operator("fbf.hold_set", "Set Hold", "Hold the picked blocks, or the one shown, for a number of frames", [](Context &C) {
    Layer *owner = owner_timed(C);
    if (!owner) {
      return OpStatus::Cancelled;
    }
    const int length = std::min(op_arg_int(C, "length", 0), KEY_FRAME_LAST);
    if (length < 1) {
      report(ReportType::Error, "fbf.hold_set takes length=, 1 or more");
      return OpStatus::Cancelled;
    }
    Document &doc = *C.document;
    const bool push = !op_has_arg(C, "push") || op_arg_bool(C, "push");
    std::vector<int> starts = blocks_picked(C, *owner);
    if (starts.empty()) {
      report_banner(ReportType::Info, "No drawing is shown on this frame");
      return OpStatus::Cancelled;
    }
    bool any = false;
    /* The last first, so those before it are still where they were. */
    for (auto it = starts.rbegin(); it != starts.rend(); ++it) {
      any = frame_hold_set(doc, *owner, *it, length, push) || any;
    }
    return any ? OpStatus::Finished : OpStatus::Cancelled;
  });

  frame_operator("fbf.step_set", "Set Step", "How many frames a new drawing is held", [](Context &C) {
    Layer *owner = owner_given(C);
    if (!owner) {
      return no_frames();
    }
    const int step = op_arg_int(C, "step", 0);
    if (step < 1 || step > FRAME_STEP_MOST) {
      report(ReportType::Error, "fbf.step_set takes step=, from 1");
      return OpStatus::Cancelled;
    }
    if (owner->frame_step == step) {
      return OpStatus::Cancelled;
    }
    owner->frame_step = step;
    return OpStatus::Finished;
  });

  frame_operator("fbf.drawing_place", "Place Drawing", "Show a drawing on the frame, in the block there or a new one",
                 [](Context &C) {
                   Layer *owner = owner_timed(C);
                   if (!owner) {
                     return OpStatus::Cancelled;
                   }
                   const int id = drawing_given(C, *owner);
                   if (id == 0 || op_arg(C, "drawing").empty()) {
                     report(ReportType::Error, "fbf.drawing_place takes drawing=, a drawing's id or name");
                     return OpStatus::Cancelled;
                   }
                   return frame_drawing_place(*C.document, *owner, frame_given(C), id) ? OpStatus::Finished :
                                                                                         OpStatus::Cancelled;
                 });

  for (const int dir : {1, -1}) {
    frame_operator(dir > 0 ? "fbf.drawing_next" : "fbf.drawing_previous", dir > 0 ? "Next Drawing" : "Previous Drawing",
                   dir > 0 ? "Show the next drawing in the block on this frame" : "Show the previous drawing in the block on this frame",
                   [dir](Context &C) {
                     Layer *owner = owner_timed(C);
                     if (!owner) {
                       return OpStatus::Cancelled;
                     }
                     const int now = frame_drawing_at(*owner, document_frame(*C.document));
                     const std::vector<int> ids = frame_drawings_in_order(*owner);
                     const auto at = std::find(ids.begin(), ids.end(), now);
                     if (at == ids.end() || ids.size() < 2) {
                       report_banner(ReportType::Info, at == ids.end() ? "No drawing is shown on this frame" : "It has one drawing");
                       return OpStatus::Cancelled;
                     }
                     const int n = int(ids.size()), next = ids[size_t((int(at - ids.begin()) + dir + n) % n)];
                     if (!frame_drawing_place(*C.document, *owner, document_frame(*C.document), next)) {
                       return OpStatus::Cancelled;
                     }
                     C.undo_name = owner->name + ": " + frame_drawing_name(*owner, next);
                     return OpStatus::Finished;
                   },
                   [](Context &C) { return owner_poll(C); });
    OperatorType jump;
    jump.idname = dir > 0 ? "fbf.block_next" : "fbf.block_previous";
    jump.name = dir > 0 ? "Go to Next Block" : "Go to Previous Block";
    jump.description = dir > 0 ? "Go to where the next drawing starts being shown" : "Go to where this drawing, or the one before, starts being shown";
    jump.poll = [](Context &C) { return owner_poll(C); };
    jump.exec = [dir](Context &C) {
      Document &doc = *C.document;
      const Layer *owner = frames_owner(doc, doc.active_layer);
      const int now = document_frame(doc);
      int to = -1;
      for (const FrameBlock &b : frame_blocks(*owner)) {
        const int start = std::max(b.start, 1);
        if (dir > 0 ? start > now && to < 0 : start < now) {
          to = start;
        }
      }
      if (to < 0) {
        report(ReportType::Info, "No more drawings in this direction");
        return OpStatus::Cancelled;
      }
      doc.frame_current = to;
      return OpStatus::Finished;
    };
    operators().add(std::move(jump));
  }

  frame_operator("fbf.block_clear", "Clear Block", "Show nothing where the picked blocks, or the one shown, are",
                 [](Context &C) {
                   Layer *owner = owner_timed(C);
                   if (!owner) {
                     return OpStatus::Cancelled;
                   }
                   const std::vector<int> starts = blocks_picked(C, *owner);
                   if (starts.empty()) {
                     report_banner(ReportType::Info, "No drawing is shown on this frame");
                     return OpStatus::Cancelled;
                   }
                   std::vector<FrameBlock> blocks = frame_blocks(*owner);
                   std::erase_if(blocks, [&](const FrameBlock &b) {
                     return std::find(starts.begin(), starts.end(), b.start) != starts.end();
                   });
                   frame_blocks_set(*C.document, *owner, std::move(blocks));
                   return OpStatus::Finished;
                 });

  frame_operator("fbf.drawing_duplicate", "Duplicate Drawing", "Add a copy of a drawing to the list, not shown anywhere yet",
                 [](Context &C) {
                   Layer *owner = owner_given(C);
                   if (!owner) {
                     return no_frames();
                   }
                   const int id = drawing_given(C, *owner);
                   animation_record(*C.document);
                   if (id == 0 || frame_drawing_copy(*owner, id) == 0) {
                     report(ReportType::Error, "No such drawing");
                     return OpStatus::Cancelled;
                   }
                   return OpStatus::Finished;
                 });

  frame_operator("fbf.drawing_rename", "Rename Drawing", "Name a drawing; with no name it goes by its number", [](Context &C) {
    Layer *owner = owner_given(C);
    if (!owner) {
      return no_frames();
    }
    FrameDrawing *d = frame_drawing_find(*owner, drawing_given(C, *owner));
    if (!d) {
      report(ReportType::Error, "No such drawing");
      return OpStatus::Cancelled;
    }
    const std::string name = op_arg(C, "name");
    if (d->name == name || frame_drawing_name(*owner, d->id) == name) {
      return OpStatus::Cancelled;
    }
    d->name = name;
    return OpStatus::Finished;
  });

  frame_operator("fbf.mark_set", "Mark Drawing", "Mark a drawing as a key, a breakdown or an in-between", [](Context &C) {
    Layer *owner = owner_given(C);
    if (!owner) {
      return no_frames();
    }
    static constexpr const char *MARKS[] = {"NONE", "KEY", "BREAKDOWN", "IN_BETWEEN"};
    const auto mark = std::find_if(std::begin(MARKS), std::end(MARKS), [&](const char *m) { return op_arg(C, "mark") == m; });
    if (mark == std::end(MARKS)) {
      report(ReportType::Error, "fbf.mark_set takes mark=NONE, KEY, BREAKDOWN or IN_BETWEEN");
      return OpStatus::Cancelled;
    }
    std::set<int> ids;
    if (op_has_arg(C, "drawing")) {
      ids.insert(drawing_given(C, *owner));
    }
    else {
      const std::vector<FrameBlock> blocks = frame_blocks(*owner);
      for (const int start : blocks_picked(C, *owner)) {
        ids.insert(frame_block_at(blocks, start)->drawing);
      }
    }
    bool any = false;
    for (const int id : ids) {
      FrameDrawing *d = frame_drawing_find(*owner, id);
      const FrameMark now = FrameMark(mark - std::begin(MARKS));
      if (d && d->mark != now) {
        d->mark = now;
        any = true;
      }
    }
    return any ? OpStatus::Finished : OpStatus::Cancelled;
  });

  frame_operator("fbf.drawing_delete", "Delete Drawing", "Delete a drawing, leaving the frames it was shown on empty",
                 [](Context &C) {
                   Layer *owner = owner_given(C);
                   if (!owner) {
                     return no_frames();
                   }
                   /* (A group's drawing is one of each of its layers.) */
                   if (const Layer *locked = layer_locked_in(*owner)) {
                     layer_locked_refused(*locked);
                     return OpStatus::Cancelled;
                   }
                   Document &doc = *C.document;
                   const int id = drawing_given(C, *owner);
                   if (id == 0) {
                     report(ReportType::Error, "No such drawing");
                     return OpStatus::Cancelled;
                   }
                   animation_record(doc);
                   std::string frames;
                   int uses = 0;
                   for (const FrameBlock &b : frame_blocks(*owner)) {
                     if (b.drawing == id && uses++ < 4) {
                       frames += (frames.empty() ? "" : ", ") + frames_text(b.start, b.end);
                     }
                   }
                   const std::string name = frame_drawing_name(*owner, id);
                   if (!frame_drawing_delete(doc, *owner, id)) {
                     return OpStatus::Cancelled;
                   }
                   report(ReportType::Info, name + " deleted" + (frames.empty() ? "" : ", empty now: " + frames + (uses > 4 ? "..." : "")));
                   return OpStatus::Finished;
                 });
}

}  // namespace oanim
