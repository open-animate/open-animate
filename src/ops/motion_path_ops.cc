/* Motion path operators (anim/motion_path.hh): pinning a path, its colour and end, what paths are drawn relative to,
 * and a snapshot to compare an edit against. */

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <string>
#include <tuple>

#include "anim/animation.hh"
#include "anim/draw_order.hh"
#include "anim/motion_path.hh"
#include "core/log.hh"
#include "core/number_text.hh"
#include "core/profile.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "ops/edit_ops.hh"
#include "ops/stretch_sync.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "wm/context.hh"

namespace oanim {

void motion_path_tool_sync(Context &C)
{
  motion_path_tool_on(C.wm && C.wm->tool_settings.tool == Tool::MotionPath);
}

bool motion_paths_shown(const Context &C)
{
  return C.document && (C.document->motion_paths || (C.wm && C.wm->tool_settings.tool == Tool::MotionPath));
}

/* Own Motion is for the Motion Path tool (motion_path_own_motion): told whether it is on as an operator here ends. */
struct PathToolSync {
  Context &C;
  ~PathToolSync()
  {
    motion_path_tool_sync(C);
  }
};

std::vector<MotionPathTarget> motion_path_targets_all(Context &C)
{
  return motion_path_targets(*C.document, editable_layers(C), C.wm && C.wm->tool_settings.path_edit_layer);
}

static uint64_t active_bone_now(const Document &doc)
{
  const Layer *layer = layer_find(doc, doc.active_layer);
  return layer && layer->is_bone_layer() ? layer->active_bone : 0;
}

bool motion_path_active(Context &C, const std::vector<MotionPathTarget> &all, MotionPathTarget &r_active)
{
  if (all.empty()) {
    return false;
  }
  const Document &doc = *C.document;
  const auto find = [&](const MotionPathTarget &want) {
    for (const MotionPathTarget &t : all) {
      if (t.same(want)) {
        r_active = t;
        return true;
      }
    }
    return false;
  };
  /* Chosen: until another bone or layer is made active, which says to follow it instead (let go then, so making
   * the first one active again doesn't bring the choice back). */
  if (WindowManager *wm = C.wm; wm && wm->path_active_set) {
    if (wm->path_active_layer != doc.active_layer || wm->path_active_bone != active_bone_now(doc)) {
      wm->path_active_set = false;
    }
    else if (find(wm->path_active)) {
      return true;
    }
  }
  /* The active bone's IK End's point (an IK dot clicked makes its end bone active), else its head (a bone's only path:
   * a tip has none, nor a connected head). */
  if (const uint64_t bone = active_bone_now(doc)) {
    MotionPathTarget ik{doc.active_layer, bone, 0};
    ik.ik = true;
    MotionPathTarget head{doc.active_layer, bone, 0};
    head.head = true;
    if (find(ik) || find(head)) {
      return true;
    }
  }
  for (const MotionPathTarget &t : all) {
    if (t.layer == doc.active_layer) {
      r_active = t;
      return true;
    }
  }
  r_active = all.front();
  return true;
}

void motion_path_active_choose(Context &C, const MotionPathTarget &target)
{
  if (!C.wm) {
    return;
  }
  WindowManager &wm = *C.wm;
  wm.path_active_set = true;
  wm.path_also_shown.clear();
  wm.path_active = target;
  wm.path_active_layer = C.document->active_layer;
  wm.path_active_bone = active_bone_now(*C.document);
}

OpArgs motion_path_target_args(const Document &doc, const MotionPathTarget &t)
{
  OpArgs args = {{"layer", std::to_string(t.layer)}};
  if (const Layer *l = layer_find(doc, t.layer)) {
    for (const Bone &b : l->bones) {
      if (b.id == t.bone) {
        args["bone"] = b.name;
      }
    }
  }
  if (t.point) {
    args["point"] = std::to_string(t.point);
  }
  if (t.head) {
    args["head"] = "1";
  }
  if (t.ik) {
    args["ik"] = "1";
  }
  if (t.drawing) {
    args["drawing"] = "1";
  }
  if (!t.channel.empty()) {
    args["channel"] = t.channel;
  }
  return args;
}

bool motion_path_of_channel(Context &C, const Layer &layer, const std::string &path, MotionPathTarget &r_target)
{
  MotionPathTarget t;
  t.layer = layer.id;
  bool position = false;
  if (path.rfind("bones[\"", 0) == 0) {
    const size_t close = bone_path_name_end(path);
    if (close == std::string::npos) {
      return false;
    }
    const std::string name = path.substr(7, close - 7);
    for (const Bone &b : layer.bones) {
      if (b.name == name) {
        t.bone = b.id;
      }
    }
    position = path.compare(close + 2, std::string::npos, ".position") == 0;
  }
  else if (path.rfind("points[", 0) == 0) {
    const size_t i = size_t(std::strtoul(path.c_str() + 7, nullptr, 10));
    if (!layer.has_drawing() || i >= layer.drawing.points.size()) {
      return false;
    }
    t.point = layer.drawing.points[i].id;
  }
  if (!t.bone && !t.point) {
    return false;
  }
  const std::vector<MotionPathTarget> all = motion_path_targets_all(C);
  const auto find = [&](bool head) {
    MotionPathTarget want = t;
    want.head = head;
    for (const MotionPathTarget &o : all) {
      if (o.same(want)) {
        r_target = o;
        return true;
      }
    }
    return false;
  };
  return t.bone ? (find(position) || find(!position)) : find(false);
}

/* Picks made on a path no longer shown (another chosen, another bone made active) are let go, so no edit reaches a
 * hidden path through them: the dots, the path handles and control points, and the Path Timing graph's points (its
 * timing's: the path's own or the one it is timed by). Only what is stale is erased, so a caller going through the
 * picks while it asks for the paths again (the path shown the same) sees nothing move. */
static bool path_shown_in(const std::vector<MotionPathTarget> &shown, const MotionPathTarget &t)
{
  return std::any_of(shown.begin(), shown.end(), [&](const MotionPathTarget &s) { return s.same(t); });
}

/* Whether `t`'s timing is one a path of `shown` is timed by: its own, the one it is timed by (a whole drawing's, a folded
 * group's), or with a layer's origin shown its drawing's. */
static bool path_timed_in(const Document &doc, const std::vector<MotionPathTarget> &shown, const MotionPathTarget &t)
{
  return std::any_of(shown.begin(), shown.end(), [&](const MotionPathTarget &s) {
    const bool origin = !s.bone && !s.point && !s.drawing;
    return t.same(s) || t.same(motion_path_timing_owner(doc, s)) || (origin && t.drawing && t.layer == s.layer);
  });
}

/* Every key let go of, the camera's and the simulation's too. */
static void timeline_keys_deselect(Document &doc)
{
  std::vector<Layer *> all = {layer_find(doc, CAMERA_LAYER_ID), layer_find(doc, SIMULATION_LAYER_ID)};
  for (const Layer *l : document_layers_flat(doc)) {
    all.push_back(layer_find(doc, l->id));
  }
  layers_deselect_keys(all);
}

/* Whether `t` is a timing a timeline row can have picked with no path shown: one channel's, or a whole drawing's. */
static bool path_channel_there(const Document &doc, const MotionPathTarget &t)
{
  const Layer *layer = layer_find(doc, t.layer);
  if (!layer || !layer_keys_editable(doc, t.layer)) {
    return false;
  }
  return t.drawing ? layer->key_whole_drawing && layer->has_drawing()
                   : motion_path_channel_kind(*layer, t.channel) == PathChannelKind::Timed;
}

/* While an edit to the paths runs (path_edit_leaves_locked): a path on a locked layer is shown and picked as any other,
 * and left out of what the edit works on. */
struct PathEditing {
  /* It works on one path, the first of those shown unless one is named: never on the next instead of a locked one. */
  bool one = false;
  /* The dots picked on locked layers' paths, still picked after it. */
  std::vector<std::pair<MotionPathTarget, int>> dots;
};
static PathEditing *g_path_editing = nullptr;

/* The timings picked in timeline rows (WindowManager::path_channels) still picked: see there. */
static void path_channels_prune(Context &C)
{
  WindowManager &wm = *C.wm;
  const Document &doc = *C.document;
  if (!wm.path_channels.empty() &&
      (wm.path_channels_layer != doc.active_layer || wm.path_channels_bone != active_bone_now(doc)))
  {
    wm.path_channels.clear();
  }
  std::erase_if(wm.path_channels, [&](const MotionPathTarget &t) {
    if (!path_channel_there(doc, t)) {
      return true;
    }
    const auto on = [&](const auto &d) { return d.first.same(t); };
    const bool dots = std::any_of(wm.path_dots.begin(), wm.path_dots.end(), on) ||
                      (g_path_editing && std::any_of(g_path_editing->dots.begin(), g_path_editing->dots.end(), on));
    return !dots && motion_path_selected_keys(doc, {t}).empty();
  });
  std::erase_if(wm.path_dots, [&](const auto &d) {
    return !d.first.channel.empty() && !path_shown_in(wm.path_channels, d.first);
  });
}

/* Something about to be picked on `t`: a channel's, or a whole drawing's whose layer shows no path, is kept among the
 * timings picked with no path. */
static void path_channel_take(Context &C, const MotionPathTarget &t)
{
  WindowManager &wm = *C.wm;
  if (t.channel.empty() && !(t.drawing && !path_timed_in(*C.document, motion_path_targets(C), t))) {
    return;
  }
  const uint64_t layer = C.document->active_layer, bone = active_bone_now(*C.document);
  if (wm.path_channels_layer != layer || wm.path_channels_bone != bone) {
    wm.path_channels.clear();
    wm.path_channels_layer = layer;
    wm.path_channels_bone = bone;
  }
  if (!path_shown_in(wm.path_channels, t)) {
    wm.path_channels.push_back(t);
  }
}

std::vector<std::pair<MotionPathTarget, int>> motion_path_dots_on_paths(const WindowManager &wm)
{
  std::vector<std::pair<MotionPathTarget, int>> dots = wm.path_dots;
  std::erase_if(dots, [&](const auto &d) {
    return !d.first.channel.empty() || path_shown_in(wm.path_channels, d.first);
  });
  return dots;
}

static void path_picks_prune(Context &C, const std::vector<MotionPathTarget> &shown)
{
  WindowManager &wm = *C.wm;
  const Document &doc = *C.document;
  path_channels_prune(C);
  /* (A dot picked on a whole drawing's or a folded group's row is on the timing its paths share.) */
  std::erase_if(wm.path_dots, [&](const auto &d) {
    return !path_shown_in(wm.path_channels, d.first) && !path_timed_in(doc, shown, d.first);
  });
  std::erase_if(wm.path_handle_picks, [&](const MotionPathHandlePick &p) { return !path_shown_in(shown, p.target); });
  /* Only with something picked on the graph: whose timing each path shown follows is asked every frame, and a drawing
   * with no keys is looked over whole to say it has none. */
  if ((wm.path_timing_point >= 0 || !wm.path_timing_picks.empty()) &&
      !path_shown_in(wm.path_channels, wm.path_timing_point_target) &&
      !path_timed_in(doc, shown, wm.path_timing_point_target))
  {
    wm.path_timing_point = -1;
    wm.path_timing_picks.clear();
  }
}

static std::vector<MotionPathTarget> path_locked_left_out(const Document &doc, std::vector<MotionPathTarget> targets)
{
  if (g_path_editing) {
    std::erase_if(targets, [&](const MotionPathTarget &t) { return motion_path_target_locked(doc, t) != nullptr; });
  }
  return targets;
}

/* Whether the edit running is refused on `t` (said why). */
static bool path_edit_locked_refused(const Document &doc, const MotionPathTarget &t)
{
  const Layer *locked = g_path_editing ? motion_path_target_locked(doc, t) : nullptr;
  return locked && layer_locked_refused(*locked);
}

static std::vector<MotionPathTarget> paths_shown(Context &C)
{
  OANIM_PROFILE("mp_targets_c");
  std::vector<MotionPathTarget> all = motion_path_targets_all(C);
  MotionPathTarget active;
  if (C.document->path_show_all || all.size() < 2 || !motion_path_active(C, all, active)) {
    /* Every path traced shown: picks on one no longer traced (its bone let go) are let go too. */
    if (C.wm) {
      C.wm->path_also_shown.clear();
      path_picks_prune(C, all);
    }
    return all;
  }
  std::vector<MotionPathTarget> shown = {active};
  if (C.wm) {
    WindowManager &wm = *C.wm;
    /* Paths kept beside the chosen one while something on them is picked (dots, or the keys picked on them). */
    if (!wm.path_active_set) {
      wm.path_also_shown.clear();
    }
    std::erase_if(wm.path_also_shown, [&](const MotionPathTarget &t) {
      /* (A dot picked on a whole drawing's or a folded group's row is on the timing the path shares.) */
      const MotionPathTarget owner = motion_path_timing_owner(*C.document, t);
      const auto on = [&](const auto &d) { return d.first.same(t) || d.first.same(owner); };
      const bool dots = std::any_of(wm.path_dots.begin(), wm.path_dots.end(), on) ||
                        (g_path_editing && std::any_of(g_path_editing->dots.begin(), g_path_editing->dots.end(), on));
      return t.same(active) || !path_shown_in(all, t) ||
             (!dots && motion_path_selected_keys(*C.document, {t}).empty());
    });
    for (const MotionPathTarget &t : all) {
      if (path_shown_in(wm.path_also_shown, t)) {
        shown.push_back(t);
      }
    }
    path_picks_prune(C, shown);
  }
  return shown;
}

std::vector<MotionPathTarget> motion_path_targets(Context &C)
{
  return path_locked_left_out(*C.document, paths_shown(C));
}

std::vector<MotionPathTarget> motion_path_timing_targets(Context &C)
{
  const Document &doc = *C.document;
  std::vector<MotionPathTarget> out = motion_path_timing_targets(doc, editable_layers(C),
                                                                 C.wm && C.wm->tool_settings.path_edit_layer);
  if (doc.path_show_all) {
    return path_locked_left_out(doc, std::move(out));
  }
  /* One path shown: its own timing, or the one it is timed by (a whole drawing's, a folded group's); and with a
   * layer's origin shown, its drawing's (its own row left out when the layer doesn't move itself). */
  const std::vector<MotionPathTarget> shown = paths_shown(C);
  if (!shown.empty()) {
    std::erase_if(out, [&](const MotionPathTarget &t) { return !path_timed_in(doc, shown, t); });
  }
  return path_locked_left_out(doc, std::move(out));
}

std::vector<MotionPathTarget> motion_path_key_pick_targets(Context &C)
{
  std::vector<MotionPathTarget> out;
  const bool edit_layer = C.wm && C.wm->tool_settings.path_edit_layer;
  for (const MotionPathTarget &t : motion_path_timing_targets(C)) {
    /* Edit Layer off: bones and points, never the layer's own position. */
    if (edit_layer == (!t.bone && !t.point && !t.drawing)) {
      out.push_back(t);
    }
  }
  if (C.wm) {
    path_channels_prune(C);
    for (const MotionPathTarget &t : C.wm->path_channels) {
      if (!path_shown_in(out, t)) {
        out.push_back(t);
      }
    }
  }
  return path_locked_left_out(*C.document, std::move(out));
}

MotionPathPicks motion_path_picks(Context &C)
{
  OANIM_PROFILE("mp_picks");
  MotionPathPicks r;
  if (!C.document || !C.wm || C.wm->tool_settings.tool != Tool::MotionPath) {
    return r;
  }
  const WindowManager &wm = *C.wm;
  r.stretches = motion_path_picked_stretches(*C.document, motion_path_key_pick_targets(C), wm.path_dots,
                                             wm.path_handle_picks);
  r.spans = motion_path_picked_spans(r.stretches);
  r.shown = int(r.stretches.size()) - 1;
  for (size_t i = 0; i < r.stretches.size(); i++) {
    const MotionPathPickedStretch &p = r.stretches[i];
    if (p.target.same(wm.path_timing_target) && p.start < wm.path_timing_end && wm.path_timing_end <= p.end) {
      r.shown = int(i);
    }
  }
  return r;
}

MotionPathPickedOwners motion_path_picked_owners(Context &C)
{
  MotionPathPickedOwners r;
  if (!C.document || !C.wm || C.wm->tool_settings.tool != Tool::MotionPath) {
    return r;
  }
  const auto add = [&](const MotionPathTarget &t) {
    r.layers.insert(t.layer);
    if (!t.channel.empty()) {
      const Layer *layer = layer_find(*C.document, t.layer);
      if (const uint64_t bone = layer ? motion_path_channel_bone(*layer, t.channel) : 0) {
        r.bones.insert({t.layer, bone});
      }
    }
    else if (t.bone != 0) {
      r.bones.insert({t.layer, t.bone});
    }
    else if (t.point != 0 || t.drawing) {
      r.drawings.insert(t.layer);
    }
  };
  for (const MotionPathPickedStretch &p : motion_path_picks(C).stretches) {
    add(p.target);
  }
  /* A key picked on a path that picks no stretch of its own (a whole drawing's point, its timing the drawing's). */
  for (const auto &[t, frame] : motion_path_selected_keys(*C.document, motion_path_targets(C))) {
    add(t);
  }
  return r;
}

void PickedStretchSync::start(Context &C)
{
  snaps.clear();
  active = -1;
  if (!C.document) {
    return;
  }
  const MotionPathPicks picks = motion_path_picks(C);
  /* Several stretches, or one span picked on several paths (two bones keyed on the same frames). */
  if (picks.stretches.size() < 2) {
    return;
  }
  for (size_t i = 0; i < picks.stretches.size(); i++) {
    const MotionPathPickedStretch &p = picks.stretches[i];
    Snap snap{p, {}, {}};
    /* (One on a locked layer takes no other's timing.) */
    if (motion_path_target_locked(*C.document, p.target) ||
        !motion_path_span_interp(*C.document, p.target, p.start, p.end, snap.settings, snap.curve))
    {
      continue;
    }
    if (int(i) == picks.shown) {
      active = int(snaps.size());
    }
    snaps.push_back(std::move(snap));
  }
}

int PickedStretchSync::finish(Context &C) const
{
  if (active < 0 || !C.document) {
    return 0;
  }
  Document &doc = *C.document;
  const Snap &a = snaps[size_t(active)];
  /* Still the same stretch (its keys where they were), its timing changed. */
  int start = 0, end = 0;
  KeySettings settings;
  TimingCurve curve;
  if (!motion_path_stretch_at(doc, a.pick.target, a.pick.end, start, end) || start != a.pick.start ||
      end != a.pick.end || !motion_path_span_interp(doc, a.pick.target, start, end, settings, curve) ||
      (settings == a.settings && curve == a.curve))
  {
    return 0;
  }
  int followed = 0;
  for (size_t i = 0; i < snaps.size(); i++) {
    const Snap &o = snaps[i];
    KeySettings now;
    TimingCurve now_curve;
    /* One the edit changed itself (picked dots slid, a header change going to them all) keeps what it did. */
    if (int(i) == active || !motion_path_span_interp(doc, o.pick.target, o.pick.start, o.pick.end, now, now_curve) ||
        !(now == o.settings && now_curve == o.curve))
    {
      continue;
    }
    if (motion_path_span_interp_set(doc, o.pick.target, o.pick.start, o.pick.end, settings, curve) > 0) {
      followed++;
    }
  }
  return followed;
}

/* The stretch of `t` holding the picked one (a span across breakdowns is one). */
static bool stretch_holding(const Document &doc, const MotionPathPickedStretch &p, MotionPathStretch &r_stretch)
{
  for (const MotionPathStretch &s : motion_path_stretches(doc, p.target)) {
    if (s.start <= p.start && p.end <= s.end) {
      r_stretch = s;
      return true;
    }
  }
  return false;
}

bool motion_path_timing_shown(Context &C, MotionPathTarget &r_target, MotionPathStretch &r_stretch,
                              MotionPathPicks *r_picks)
{
  const Document &doc = *C.document;
  const WindowManager &wm = *C.wm;
  const MotionPathPicks picks = motion_path_picks(C);
  if (r_picks) {
    *r_picks = picks;
  }
  if (picks.shown >= 0) {
    const MotionPathPickedStretch &p = picks.stretches[size_t(picks.shown)];
    if (stretch_holding(doc, p, r_stretch)) {
      r_target = p.target;
      return true;
    }
  }
  /* (What it was picked by let go of, and not stepped to: the playhead's.) */
  const bool held = picks.shown >= 0 || wm.path_timing_stepped || !wm.path_dots.empty() ||
                    motion_path_key_selected(doc, wm.path_timing_target, wm.path_timing_end);
  const int end = held ? wm.path_timing_end : 0;
  return motion_path_timing_stretch(doc, motion_path_timing_targets(C), wm.path_timing_target, end,
                                    wm.path_timing_frame, r_target, r_stretch);
}

bool motion_path_pick_at(Context &C, const std::vector<MotionPathTarget> &targets, int frame, bool extend)
{
  Document &doc = *C.document;
  WindowManager &wm = *C.wm;
  /* Edits not yet recorded belong to the frame they were made at. */
  animation_record(doc);
  PathToolSync sync{C};
  /* Shift on the active one of several picked stretches, between its keys: it is unpicked, as a Shift click
   * on the active item is; the one picked before it is active then. */
  if (extend) {
    const MotionPathPicks picks = motion_path_picks(C);
    if (picks.spans > 1 && picks.shown >= 0) {
      const MotionPathPickedStretch active = picks.stretches[size_t(picks.shown)];
      int start = 0, end = 0;
      const bool on_active = std::any_of(targets.begin(), targets.end(), [&](const MotionPathTarget &t) {
        return t.same(active.target) && !motion_path_is_key(doc, t, frame) &&
               motion_path_stretch_at(doc, t, frame, start, end) && start == active.start && end == active.end;
      });
      if (on_active) {
        std::erase_if(wm.path_dots, [&](const auto &d) {
          return d.first.same(active.target) && d.second > active.start && d.second < active.end;
        });
        wm.path_handle_picks.clear();
        if (motion_path_key_selected(doc, active.target, active.end)) {
          motion_path_key_select(doc, active.target, active.end, false);
        }
        const MotionPathPicks left = motion_path_picks(C);
        if (!left.stretches.empty()) {
          wm.path_timing_target = left.stretches.back().target;
          wm.path_timing_end = left.stretches.back().end;
          wm.path_timing_stepped = false;
        }
        C.undo->mark_changed();
        return true;
      }
    }
  }
  if (!extend) {
    timeline_keys_deselect(doc);
    wm.path_dots.clear();
  }
  wm.path_handle_picks.clear();
  bool picked = false;
  for (const MotionPathTarget &t : targets) {
    Layer *layer = layer_find(doc, t.layer);
    int start = 0, end = 0;
    if (!layer) {
      continue;
    }
    path_channel_take(C, t);
    if (motion_path_is_key(doc, t, frame)) {
      layers_select_keys(motion_path_key_layers(doc, t), frame, frame, true, motion_path_key_filter(doc, t));
      wm.path_timing_target = t;
      wm.path_timing_end = frame;
      wm.path_timing_stepped = false;
      picked = true;
    }
    else if (frame > 0 && motion_path_stretch_at(doc, t, frame, start, end)) {
      if (std::none_of(wm.path_dots.begin(), wm.path_dots.end(),
                       [&](const auto &d) { return d.first.same(t) && d.second == frame; }))
      {
        wm.path_dots.push_back({t, frame});
      }
      wm.path_timing_target = t;
      wm.path_timing_end = end;
      wm.path_timing_stepped = false;
      picked = true;
    }
  }
  doc.frame_current = frame;
  wm.path_timing_frame = frame;
  animation_sync(doc);
  C.undo->mark_changed();
  return picked;
}

namespace {

/* The targets an operator works on: layer=id (with bone=name, and head=1 for its head's path rather than its tip's,
 * or point=id) for one, else those traced now. */
/* Copy Path's and Paste Path's path: layer=, bone=, point=, else the one under the mouse (Ctrl C and Ctrl V over a
 * path). Their poll needs one or the other, so off a path the keys go on to the viewport's own. */
bool op_targets(Context &C, std::vector<MotionPathTarget> &r_targets, bool channels = false);

/* A frame-by-frame drawing's point has no keys: its path is its layer's and its bones'. True (said why) when one of
 * `targets` is such a point. */
static bool targets_keyless(const Document &doc, const std::vector<MotionPathTarget> &targets)
{
  for (const MotionPathTarget &t : targets) {
    const Layer *layer = t.point ? layer_find(doc, t.layer) : nullptr;
    if (layer && layer->frame_by_frame) {
      report_banner(ReportType::Warning, "Frame by Frame drawings have no keys: move the layer, or its points in Edit Drawing");
      return true;
    }
  }
  return false;
}

/* A fix being edited on a frame it blends nothing on keeps its drawings' points as they are (document_editable_layers,
 * as G has it): a path of one of them isn't moved either. True (said why) when one of `targets` is such a point, or one with
 * no keys to move. */
static bool targets_locked(const Document &doc, const std::vector<MotionPathTarget> &targets)
{
  if (targets_keyless(doc, targets)) {
    return true;
  }
  const std::string locked = bone_fix_points_locked(doc);
  if (locked.empty()) {
    return false;
  }
  for (const MotionPathTarget &t : targets) {
    if (!t.bone && layer_inside(doc, t.layer, doc.action_layer)) {
      report_banner(ReportType::Warning, locked);
      return true;
    }
  }
  return false;
}

/* The document before the paths of the operator running were made ready (path_edit_prepare), kept only once they are. */
static std::shared_ptr<const Document> *g_before_prepare = nullptr;

static bool path_prepare_one(Document &doc, const MotionPathTarget &t, int frame)
{
  if (!t.ik && !t.bone) {
    return false;
  }
  if (g_before_prepare && !*g_before_prepare) {
    *g_before_prepare = document_kept(doc);
  }
  return motion_path_edit_prepare(doc, t, frame);
}

/* `idname` refused leaves the paths as they were: making them ready changes them, with no undo step to take it back. */
static void refused_puts_paths_back(const char *idname)
{
  OperatorType *ot = const_cast<OperatorType *>(operators().find(idname));
  if (!ot) {
    return;
  }
  ot->exec = [exec = ot->exec](Context &C) {
    std::shared_ptr<const Document> kept;
    std::shared_ptr<const Document> *const outer = g_before_prepare;
    g_before_prepare = &kept;
    const OpStatus status = exec(C);
    g_before_prepare = outer;
    if (status == OpStatus::Cancelled && kept) {
      document_put_back(*C.document, *kept);
    }
    return status;
  };
}

/* Before an edit to their paths' shape: paths an action moves put On Path, edited as they show, keys added where
 * they have none (motion_path_edit_prepare). */
static void path_edit_prepare(Document &doc, const std::vector<MotionPathTarget> &targets, int frame = -1)
{
  for (const MotionPathTarget &t : targets) {
    path_prepare_one(doc, t, frame);
  }
}

/* Whether an edit is refused, saying why, for a path of `targets` that loops: it would be put On Path first, which a
 * loop can't be (motion_path_edit_refusal). Nothing has changed by then. */
static bool path_edit_refused(const Document &doc, const std::vector<MotionPathTarget> &targets)
{
  for (const MotionPathTarget &t : targets) {
    if (const std::string why = motion_path_edit_refusal(doc, t); !why.empty()) {
      report(ReportType::Warning, why);
      return true;
    }
  }
  return false;
}

/* The same for one worked on every path traced: those that loop are left out (saying why), the edit refused where no
 * others are left. */
static bool path_loops_left_out(const Document &doc, std::vector<MotionPathTarget> &targets)
{
  const size_t were = targets.size();
  std::string why;
  std::erase_if(targets, [&](const MotionPathTarget &t) {
    const std::string refused = motion_path_edit_refusal(doc, t);
    why = why.empty() ? refused : why;
    return !refused.empty();
  });
  if (targets.size() < were) {
    report(ReportType::Warning, why);
  }
  return were > 0 && targets.empty();
}

/* An unpinned (FK) IK End's path about to be shaped on its selected keys (and the keys of the path handles picked):
 * those stretches fitted to how the bones take the point first (motion_path_edit_prepare). Whether any was. */
static bool ik_fk_prepare_picked(Context &C, Document &doc)
{
  bool fitted = false;
  std::vector<MotionPathTarget> iks;
  for (const MotionPathTarget &t : motion_path_targets(C)) {
    if (t.ik) {
      iks.push_back(t);
    }
  }
  for (const auto &[t, f] : motion_path_selected_keys(doc, iks)) {
    fitted |= path_prepare_one(doc, t, f);
  }
  if (C.wm) {
    for (const MotionPathHandlePick &p : C.wm->path_handle_picks) {
      if (p.target.ik) {
        fitted |= path_prepare_one(doc, p.target, p.frame);
      }
    }
  }
  return fitted;
}

static bool op_path_target(Context &C, std::vector<MotionPathTarget> &r_targets)
{
  if (op_has_arg(C, "layer")) {
    return op_targets(C, r_targets);
  }
  r_targets.clear();
  if (C.wm && C.wm->path_under && !path_edit_locked_refused(*C.document, C.wm->path_under_target)) {
    r_targets.push_back(C.wm->path_under_target);
  }
  return !r_targets.empty();
}

static bool op_path_target_poll(Context &C)
{
  return C.document && (op_has_arg(C, "layer") || (C.wm && C.wm->path_under));
}

/* `channels`: one channel's timing will do (channel=), or with no layer= the channels' picked in timeline rows; else it
 * must have a path. */
bool op_targets(Context &C, std::vector<MotionPathTarget> &r_targets, bool channels)
{
  Document &doc = *C.document;
  r_targets.clear();
  if (!op_has_arg(C, "layer")) {
    if (g_path_editing && g_path_editing->one) {
      std::vector<MotionPathTarget> shown = paths_shown(C);
      if (channels && shown.empty() && C.wm) {
        shown = C.wm->path_channels;
      }
      if (!shown.empty() && path_edit_locked_refused(doc, shown.front())) {
        return false;
      }
    }
    r_targets = motion_path_targets(C);
    if (channels && r_targets.empty() && C.wm) {
      r_targets = path_locked_left_out(doc, C.wm->path_channels);
    }
    return !r_targets.empty();
  }
  const Layer *layer = layer_find(doc, std::strtoull(op_arg(C, "layer", "0").c_str(), nullptr, 10));
  if (!layer) {
    report(ReportType::Warning, "No such layer");
    return false;
  }
  if (!layer_keys_editable(doc, layer->id)) {
    action_outside_report(doc, layer->name, 1);
    return false;
  }
  MotionPathTarget t;
  t.layer = layer->id;
  t.channel = op_arg(C, "channel");
  if (!t.channel.empty()) {
    const PathChannelKind kind = motion_path_channel_kind(*layer, t.channel);
    if (!channels || kind != PathChannelKind::Timed) {
      report(ReportType::Warning, kind == PathChannelKind::None ? layer->name + " has no " + t.channel
                                  : kind == PathChannelKind::Holds
                                      ? motion_path_label(doc, t) + " holds each key until the next: no timing to shape"
                                      : motion_path_label(doc, t) + " has no path, only its timing");
      return false;
    }
    if (path_edit_locked_refused(doc, t)) {
      return false;
    }
    r_targets.push_back(t);
    return true;
  }
  if (const std::string bone = op_arg(C, "bone"); !bone.empty()) {
    for (const Bone &b : layer->bones) {
      if (b.name == bone) {
        t.bone = b.id;
      }
    }
    if (!t.bone) {
      report(ReportType::Warning, "No bone named " + bone);
      return false;
    }
    t.head = op_arg_bool(C, "head");
    /* An IK End's point. */
    t.ik = op_arg_bool(C, "ik");
    if (t.ik && !motion_path_target_free(doc, t)) {
      report(ReportType::Warning, bone + " has no IK End");
      return false;
    }
  }
  t.point = std::strtoull(op_arg(C, "point", "0").c_str(), nullptr, 10);
  /* A Key Whole Drawing layer's drawing as a whole (its timing). */
  t.drawing = op_arg_bool(C, "drawing");
  if (t.drawing && !(layer->has_drawing() && layer->key_whole_drawing)) {
    report(ReportType::Warning, layer->name + " isn't keyed as a whole drawing");
    return false;
  }
  /* With its style (colour, pinned). */
  if (const MotionPathTarget *style = motion_path_style(doc, t)) {
    t = *style;
  }
  if (path_edit_locked_refused(doc, t)) {
    return false;
  }
  r_targets.push_back(t);
  return true;
}

bool parse_color(const std::string &text, Color &r_color)
{
  float c[3];
  const char *at = text.c_str();
  for (int i = 0; i < 3; i++) {
    char *end = nullptr;
    c[i] = std::strtof(at, &end);
    if (end == at || (i < 2 && *end != ',') || !std::isfinite(c[i])) {
      return false;
    }
    c[i] = std::clamp(c[i], 0.0f, 1.0f);
    at = end + (i < 2 ? 1 : 0);
  }
  r_color = {c[0], c[1], c[2], 1.0f};
  return true;
}

}  // namespace


/* The Motion Path tool with Edit, its shortcuts' poll. */
/* anim.motion_path_stroke's brush: brush=, else the tool's; shift=1 the one Shift swaps in. False for an unknown one. */
static bool stroke_brush(Context &C, PathBrush &r_brush)
{
  r_brush = C.wm ? C.wm->tool_settings.path_brush : PathBrush::Edit;
  if (op_has_arg(C, "brush") && !path_brush_from_id(op_arg(C, "brush"), &r_brush)) {
    return false;
  }
  if (op_arg_bool(C, "shift")) {
    r_brush = path_brush_shifted(r_brush);
  }
  return true;
}

static bool path_edit_poll(Context &C)
{
  return C.document && C.wm && C.wm->tool_settings.tool == Tool::MotionPath &&
         path_brush_is_edit(C.wm->tool_settings.path_brush);
}

/* Edit Path's own shortcuts (the keys and handles: G R S, V, X): not Edit Timing's, which takes only dots. */
static bool path_shape_poll(Context &C)
{
  return path_edit_poll(C) && C.wm->tool_settings.path_brush == PathBrush::Edit;
}

/* The keys selected on the paths traced. */
static std::vector<std::pair<MotionPathTarget, int>> path_selected_keys(Context &C)
{
  return motion_path_selected_keys(*C.document, motion_path_targets(C));
}

/* The path handles picked whose keys are still there. */
static bool path_handles_picked(Context &C)
{
  if (!C.wm || !C.document) {
    return false;
  }
  for (const MotionPathHandlePick &p : C.wm->path_handle_picks) {
    if (motion_path_pick_valid(*C.document, p)) {
      return true;
    }
  }
  return false;
}

/* The dots selected, then the keys selected: what Alt S scales the timing around. */
static std::vector<std::pair<MotionPathTarget, int>> path_selection(Context &C)
{
  std::vector<std::pair<MotionPathTarget, int>> all = C.wm ? C.wm->path_dots : std::vector<std::pair<MotionPathTarget, int>>();
  for (const auto &k : path_selected_keys(C)) {
    all.push_back(k);
  }
  if (C.wm) {
    for (const auto &k : motion_path_selected_keys(*C.document, path_locked_left_out(*C.document, C.wm->path_channels))) {
      all.push_back(k);
    }
  }
  return all;
}

/* What an edit to the paths works on, a path named (layer=) apart: the first shown, all of them, or the keys, dots and
 * handles picked (the first shown with frame= given). */
enum class PathEdit { One, Every, Picked };

/* Whether an option was given (not op_has_arg: most of these edits have no such option to read). */
static bool path_edit_given(const Context &C, const char *name)
{
  return C.op_args && C.op_args->contains(name);
}

/* The first locked layer in the way of an edit with nothing else to work on: every path shown, or all that is picked, is on
 * a locked one. Null where there is something, or nothing at all. */
static const Layer *path_edit_locked_all(Context &C, PathEdit kind)
{
  Document &doc = *C.document;
  const Layer *first = nullptr;
  bool others = false;
  const auto look = [&](const MotionPathTarget &t) {
    const Layer *locked = motion_path_target_locked(doc, t);
    others |= !locked;
    first = first ? first : locked;
  };
  if (kind == PathEdit::Picked) {
    for (const auto &[t, frame] : C.wm->path_dots) {
      look(t);
    }
    for (const MotionPathHandlePick &p : C.wm->path_handle_picks) {
      look(p.target);
    }
  }
  const std::vector<const Layer *> flat = document_layers_flat(doc);
  if (others || std::none_of(flat.begin(), flat.end(), [](const Layer *l) { return l->locked; })) {
    /* (Asking which paths are shown lets go of picks on the others, which an edit of those picks still does.) */
    return nullptr;
  }
  std::vector<MotionPathTarget> targets = path_edit_given(C, "all") && op_arg_bool(C, "all") ?
                                              motion_path_targets_every(doc) :
                                              paths_shown(C);
  if (kind == PathEdit::Picked) {
    targets.insert(targets.end(), C.wm->path_channels.begin(), C.wm->path_channels.end());
    for (const auto &[t, frame] : motion_path_selected_keys(doc, targets)) {
      look(t);
    }
  }
  else {
    std::for_each(targets.begin(), targets.end(), look);
  }
  return others ? nullptr : first;
}

/* `idname` leaves the paths on locked layers as they are, saying so when there is nothing else for it to change. */
static void path_edit_leaves_locked(const char *idname, PathEdit kind)
{
  OperatorType *ot = const_cast<OperatorType *>(operators().find(idname));
  if (!ot) {
    return;
  }
  ot->exec = [exec = ot->exec, kind](Context &C) {
    if (!C.document || !C.wm) {
      return exec(C);
    }
    const Document &doc = *C.document;
    WindowManager &wm = *C.wm;
    PathEditing editing;
    editing.one = kind == PathEdit::One || (kind == PathEdit::Picked && path_edit_given(C, "frame"));
    if (!editing.one && !path_edit_given(C, "layer")) {
      if (const Layer *locked = path_edit_locked_all(C, kind)) {
        layer_locked_refused(*locked);
        return OpStatus::Cancelled;
      }
    }
    const std::vector<std::pair<MotionPathTarget, int>> dots = wm.path_dots;
    const std::vector<MotionPathHandlePick> handles = wm.path_handle_picks;
    if (kind == PathEdit::Picked) {
      std::erase_if(wm.path_dots, [&](const auto &d) {
        const bool locked = motion_path_target_locked(doc, d.first) != nullptr;
        if (locked) {
          editing.dots.push_back(d);
        }
        return locked;
      });
      std::erase_if(wm.path_handle_picks,
                    [&](const MotionPathHandlePick &p) { return motion_path_target_locked(doc, p.target) != nullptr; });
    }
    const std::vector<std::pair<MotionPathTarget, int>> dots_left = wm.path_dots;
    const std::vector<MotionPathHandlePick> handles_left = wm.path_handle_picks;
    PathEditing *const outer = g_path_editing;
    g_path_editing = &editing;
    const OpStatus status = exec(C);
    g_path_editing = outer;
    /* (An edit that picks something else, or lets go of the picks, has said what is picked.) */
    if (wm.path_dots == dots_left) {
      wm.path_dots = dots;
    }
    if (wm.path_handle_picks == handles_left) {
      wm.path_handle_picks = handles;
    }
    return status;
  };
}

/* L and Shift L: the keys of the stretch of `target`'s path on `frame` (on a key, the stretches either side of it;
 * with `end`, the one ending on that key), breakdowns in it too, and its control points, picked with the keys and
 * control points picked already, or let go of (`deselect`). Path handles and dots picked go: they are picked on their
 * own. */
static OpStatus path_stretch_select(Context &C, const MotionPathTarget &target, int frame, int end, bool deselect)
{
  Document &doc = *C.document;
  Layer *layer = layer_find(doc, target.layer);
  if (!layer) {
    return OpStatus::Cancelled;
  }
  const bool on_key = !end && motion_path_is_key(doc, target, frame);
  std::vector<MotionPathStretch> stretches;
  for (const MotionPathStretch &s : motion_path_stretches(doc, target)) {
    if (end ? s.end == end : on_key ? s.start == frame || s.end == frame : frame > s.start && frame < s.end) {
      stretches.push_back(s);
    }
  }
  if (stretches.empty()) {
    report(ReportType::Info, "No stretch between two keys there");
    return OpStatus::Cancelled;
  }
  PathToolSync sync{C};
  std::vector<MotionPathHandlePick> &picks = C.wm->path_handle_picks;
  picks.erase(std::remove_if(picks.begin(), picks.end(),
                             [](const MotionPathHandlePick &p) { return p.control < 0 || p.control_handle != 0; }),
              picks.end());
  C.wm->path_dots.clear();
  for (const MotionPathStretch &s : stretches) {
    layers_select_keys(motion_path_key_layers(doc, target), s.start, s.end, !deselect,
                       motion_path_key_filter(doc, target));
    /* Each key in it keeps the control points of the way arriving at it. */
    for (int f = s.start + 1; f <= s.end; f++) {
      for (int i = 0;; i++) {
        const MotionPathHandlePick p{target, f, false, i};
        if (!motion_path_pick_valid(doc, p)) {
          break;
        }
        const auto it = std::find(picks.begin(), picks.end(), p);
        if (deselect && it != picks.end()) {
          picks.erase(it);
        }
        else if (!deselect && it == picks.end()) {
          picks.push_back(p);
        }
      }
    }
  }
  C.wm->path_timing_target = target;
  C.wm->path_timing_end = stretches.front().end;
  C.wm->path_timing_stepped = false;
  C.wm->path_timing_frame = doc.frame_current;
  C.undo->mark_selection_changed();
  return OpStatus::Finished;
}

/* The Path Timing graph's Edit mode picks: the stretch they're on (its thing, a frame inside it, its curve and frames)
 * and those still on its curve. */
/* The stretch the picks were made on, if its key is still where it was: one whose end key moved (or went) is another
 * stretch now, which they'd edit unseen, so they're let go. */
static bool timing_picks_stretch(WindowManager &wm, Document &doc, TimingCurve &r_curve, int *r_n)
{
  int start = 0, n = 0;
  if (!motion_path_timing_curve(doc, wm.path_timing_point_target, wm.path_timing_point_end - 1, r_curve, &start, &n)) {
    return false;
  }
  if (start + n != wm.path_timing_point_end) {
    wm.path_timing_picks.clear();
    wm.path_timing_point = -1;
    return false;
  }
  if (r_n) {
    *r_n = n;
  }
  return true;
}

static bool timing_picked(Context &C, MotionPathTarget &r_target, int &r_frame, TimingCurve &r_curve, int &r_n,
                          std::vector<TimingPick> &r_picks)
{
  WindowManager &wm = *C.wm;
  Document &doc = *C.document;
  animation_sync(doc);
  /* Picks on a path no longer shown are let go first (path_picks_prune). */
  (void)motion_path_targets(C);
  r_target = wm.path_timing_point_target;
  r_frame = wm.path_timing_point_end - 1;
  r_picks.clear();
  if (!wm.path_timing_picks.empty() && path_edit_locked_refused(doc, r_target)) {
    return false;
  }
  if (!wm.path_timing_picks.empty() && timing_picks_stretch(wm, doc, r_curve, &r_n)) {
    if (r_curve.empty()) {
      r_curve = timing_even();
    }
    for (const TimingPick &k : wm.path_timing_picks) {
      if (k.point >= 0 && size_t(k.point) < r_curve.points.size()) {
        r_picks.push_back(k);
      }
    }
  }
  if (r_picks.empty()) {
    report(ReportType::Warning, "Pick points or handles of the timing curve first");
    return false;
  }
  return true;
}

/* Whether the graph under the mouse is the one its picks are on, and it is in Edit mode (G R S and V's poll). */
static bool timing_picks_here(Context &C)
{
  if (!C.document || !C.wm) {
    return false;
  }
  const WindowManager &wm = *C.wm;
  return !wm.tool_settings.path_graph_sculpt && wm.path_graph_hovered && !wm.path_timing_picks.empty() &&
         wm.path_timing_point_target.same(wm.path_graph_target) && wm.path_timing_point_end == wm.path_graph_end;
}

/* Picks a stretch's points and handles (the stretch's thing `t`, ending at `end`, its curve `curve`): action "ALL" or
 * "NONE"; else point `index` (part: 0 the point, -1 or 1 a handle; `extend` toggles it in or out); or a box (x 0-1 of
 * its time, y the way along) picking the points and handle tips inside, `mode` SET, ADD or SUB. */
static void timing_select_apply(WindowManager &wm, const MotionPathTarget &t, int end, const TimingCurve &curve,
                                const std::string &action, int index, int part, bool extend, const float *box,
                                const std::string &mode)
{
  if (!wm.path_timing_point_target.same(t) || wm.path_timing_point_end != end) {
    wm.path_timing_picks.clear();
    wm.path_timing_point = -1;
  }
  wm.path_timing_point_target = t;
  wm.path_timing_point_end = end;
  std::vector<TimingPick> &picks = wm.path_timing_picks;
  const size_t count = curve.points.size();
  const auto has = [&](TimingPick k) { return std::find(picks.begin(), picks.end(), k) != picks.end(); };
  const auto take = [&](TimingPick k) { picks.erase(std::remove(picks.begin(), picks.end(), k), picks.end()); };
  if (action == "NONE") {
    picks.clear();
    wm.path_timing_point = -1;
    return;
  }
  if (action == "ALL") {
    picks.clear();
    for (size_t i = 1; i + 1 < count; i++) {
      picks.push_back({int(i), 0});
    }
    if (count >= 2) {
      picks.push_back({0, 1});
      picks.push_back({int(count) - 1, -1});
    }
    return;
  }
  if (box) {
    const float x0 = std::min(box[0], box[2]), x1 = std::max(box[0], box[2]);
    const float y0 = std::min(box[1], box[3]), y1 = std::max(box[1], box[3]);
    const auto in_box = [&](float2 p) { return p.x >= x0 && p.x <= x1 && p.y >= y0 && p.y <= y1; };
    std::vector<TimingPick> found;
    for (size_t i = 0; i < count; i++) {
      const float2 co = curve.points[i].co;
      if (i > 0 && i + 1 < count && in_box(co)) {
        found.push_back({int(i), 0});
      }
      float2 in, out;
      timing_point_handles(curve, i, in, out);
      if (i > 0 && in_box(co + in)) {
        found.push_back({int(i), -1});
      }
      if (i + 1 < count && in_box(co + out)) {
        found.push_back({int(i), 1});
      }
    }
    if (mode == "SET") {
      picks.clear();
    }
    for (const TimingPick &k : found) {
      if (mode == "SUB") {
        take(k);
      }
      else if (!has(k)) {
        picks.push_back(k);
      }
    }
    if (std::none_of(picks.begin(), picks.end(), [&](const TimingPick &k) { return k.point == wm.path_timing_point; }))
    {
      wm.path_timing_point = -1;
      for (const TimingPick &k : picks) {
        if (k.part == 0) {
          wm.path_timing_point = k.point;
        }
      }
    }
    return;
  }
  if (index < 0 || size_t(index) >= count) {
    return;
  }
  const TimingPick k{index, part};
  if (extend && has(k)) {
    take(k);
    if (wm.path_timing_point == index &&
        std::none_of(picks.begin(), picks.end(), [&](const TimingPick &o) { return o.point == index; }))
    {
      wm.path_timing_point = -1;
    }
    return;
  }
  if (!extend) {
    picks.clear();
  }
  if (!has(k)) {
    picks.push_back(k);
  }
  wm.path_timing_point = index;
}

void motion_path_operators_register()
{
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_on_path";
    ot.name = "On Path";
    ot.description = "Switch the traced paths between On Path and Follow Action";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets)) {
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      int changed = 0;
      std::string why;
      for (const MotionPathTarget &t : targets) {
        if (motion_path_on_path_allowed(doc, t)) {
          const bool on = op_has_arg(C, "on") ? op_arg_bool(C, "on") : !motion_path_on_path(doc, t);
          why = on && why.empty() ? motion_path_on_path_refusal(doc, t) : why;
          changed += motion_path_on_path_set(doc, t, on) ? 1 : 0;
        }
      }
      if (!why.empty()) {
        report(ReportType::Warning, why);
        return changed > 0 ? OpStatus::Finished : OpStatus::Cancelled;
      }
      if (changed == 0) {
        report(ReportType::Info, "No bone head path an action moves (on the mainline) to change");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_pin";
    ot.name = "Pin Motion Path";
    ot.description = "Keep the traced paths showing when they aren't selected";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets)) {
        return OpStatus::Cancelled;
      }
      for (const MotionPathTarget &t : targets) {
        MotionPathTarget &style = motion_path_style_ensure(*C.document, t);
        style.pinned = op_has_arg(C, "pinned") ? op_arg_bool(C, "pinned") : !style.pinned;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_active_set";
    ot.name = "Show Motion Path";
    ot.description = "Show only this path, the others traced hidden";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [](Context &C) {
      std::vector<MotionPathTarget> targets;
      if (!op_has_arg(C, "layer") || !op_targets(C, targets)) {
        return OpStatus::Cancelled;
      }
      const std::vector<MotionPathTarget> all = motion_path_targets_all(C);
      if (std::none_of(all.begin(), all.end(), [&](const MotionPathTarget &t) { return t.same(targets.front()); })) {
        report(ReportType::Warning, motion_path_label(*C.document, targets.front()) + " isn't traced now");
        return OpStatus::Cancelled;
      }
      C.wm->path_channels.clear();
      motion_path_active_choose(C, targets.front());
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  for (const auto &[idname, name, step] : {std::tuple{"anim.motion_path_active_next", "Next Motion Path", 1},
                                           std::tuple{"anim.motion_path_active_previous", "Previous Motion Path", -1}})
  {
    OperatorType ot;
    ot.idname = idname;
    ot.name = name;
    ot.description = step > 0 ? "Show the next of the paths traced, the others hidden"
                              : "Show the previous of the paths traced, the others hidden";
    ot.flag = OPTYPE_REGISTER;
    /* Only with more than one path to step through: else [ and ] go on to the switch layers'. */
    ot.poll = [](Context &C) {
      return C.document && C.wm && !C.document->path_show_all && motion_path_targets_all(C).size() > 1;
    };
    const int dir = step;
    ot.exec = [dir](Context &C) {
      const std::vector<MotionPathTarget> all = motion_path_targets_all(C);
      MotionPathTarget active;
      if (all.size() < 2 || !motion_path_active(C, all, active)) {
        return OpStatus::Cancelled;
      }
      const int n = int(all.size());
      int at = 0;
      for (int i = 0; i < n; i++) {
        if (all[size_t(i)].same(active)) {
          at = i;
        }
      }
      C.wm->path_channels.clear();
      motion_path_active_choose(C, all[size_t(((at + dir) % n + n) % n)]);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_style";
    ot.name = "Motion Path Style";
    ot.description = "Set the traced paths' colour";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets)) {
        return OpStatus::Cancelled;
      }
      Color color;
      const bool recolor = op_has_arg(C, "color");
      if (recolor && !op_arg(C, "color").empty() && !parse_color(op_arg(C, "color"), color)) {
        report(ReportType::Warning, "A colour is three numbers 0-1: \"1,0.5,0\"");
        return OpStatus::Cancelled;
      }
      for (const MotionPathTarget &t : targets) {
        MotionPathTarget &style = motion_path_style_ensure(*C.document, t);
        if (recolor) {
          style.has_color = !op_arg(C, "color").empty();
          style.color = style.has_color ? color : Color();
        }
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_relative";
    ot.name = "Motion Paths Relative To";
    ot.description = "Draw motion paths relative to the world, the camera or a parent";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const std::string to = op_arg(C, "to", "WORLD");
      if (to == "WORLD" || to == "CAMERA") {
        doc.path_relative = to == "WORLD" ? PathRelative::World : PathRelative::Camera;
        return OpStatus::Finished;
      }
      if (to != "PARENT") {
        report(ReportType::Warning, "Relative to WORLD, CAMERA or PARENT");
        return OpStatus::Cancelled;
      }
      const Layer *layer = op_has_arg(C, "layer") ? layer_find(doc, std::strtoull(op_arg(C, "layer", "0").c_str(), nullptr, 10))
                                                  : layer_find(doc, doc.active_layer);
      if (!layer) {
        report(ReportType::Warning, "Pick the layer the paths are relative to");
        return OpStatus::Cancelled;
      }
      uint64_t bone = 0;
      if (op_has_arg(C, "bone")) {
        for (const Bone &b : layer->bones) {
          if (b.name == op_arg(C, "bone")) {
            bone = b.id;
          }
        }
        if (!bone && !op_arg(C, "bone").empty()) {
          report(ReportType::Warning, "No bone named " + op_arg(C, "bone"));
          return OpStatus::Cancelled;
        }
      }
      else if (layer->is_bone_layer()) {
        bone = layer->active_bone;
      }
      doc.path_relative = PathRelative::Parent;
      doc.path_relative_layer = layer->id;
      doc.path_relative_bone = bone;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_snapshot";
    ot.name = "Motion Path Snapshot";
    ot.description = "Keep a faint copy of the paths to compare edits against";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [](Context &C) {
      WindowManager &wm = *C.wm;
      wm.path_snapshot.clear();
      if (op_arg_bool(C, "clear")) {
        return OpStatus::Finished;
      }
      const Document &doc = *C.document;
      const std::vector<MotionPathTarget> targets = motion_path_targets(C);
      int first = 0, last = 0;
      if (!motion_path_range(doc, targets, first, last)) {
        report(ReportType::Warning, "No motion paths to keep: select what to trace");
        return OpStatus::Cancelled;
      }
      for (const MotionPath &p : motion_paths_make(doc, targets, first, last)) {
        wm.path_snapshot.push_back(p.points);
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_select";
    ot.name = "Select Motion Path Dot";
    ot.description = "Select the key or dot on a path at a frame (Shift: toggle)";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets, true)) {
        return OpStatus::Cancelled;
      }
      /* Only free places have paths (a tip, or a connected head, has none): no dot to pick there. */
      for (const MotionPathTarget &t : targets) {
        if (!op_arg_bool(C, "none") && !motion_path_target_free(doc, t)) {
          report(ReportType::Warning, "No motion path there: only free places (an unconnected head, a pin, an IK End) "
                                      "have one");
          return OpStatus::Cancelled;
        }
      }
      /* Frame 0 only for its key, the setup's: picked for its out handle, never a dot to slide. */
      const int frame = std::clamp(op_arg_int(C, "frame", doc.frame_current), 0, KEY_FRAME_LAST);
      if (op_arg_bool(C, "go") && op_has_arg(C, "pick") && !op_arg_bool(C, "pick")) {
        doc.frame_current = frame;
        animation_sync(doc);
        C.undo->mark_selection_changed();
        return OpStatus::Finished;
      }
      PathToolSync sync{C};
      std::vector<std::pair<MotionPathTarget, int>> &dots = C.wm->path_dots;
      const bool none = op_arg_bool(C, "none");
      /* Keys and dots are never picked with path handles. Shift on a key keeps the control points picked: keys and
       * control points go together (as L picks a stretch's); on a dot they go too. */
      std::vector<MotionPathHandlePick> &picks = C.wm->path_handle_picks;
      const bool on_key = std::any_of(targets.begin(), targets.end(), [&](const MotionPathTarget &t) {
        return layer_find(doc, t.layer) && motion_path_is_key(doc, t, frame);
      });
      if (op_arg_bool(C, "extend") && !none && on_key) {
        picks.erase(std::remove_if(picks.begin(), picks.end(),
                                   [](const MotionPathHandlePick &p) { return p.control < 0 || p.control_handle != 0; }),
                    picks.end());
      }
      else {
        picks.clear();
      }
      if (op_arg_bool(C, "go") && !none) {
        /* On something selected already (a double click's second press, Go to Frame): only the frame changes. */
        for (const MotionPathTarget &t : targets) {
          const bool dot = std::any_of(dots.begin(), dots.end(),
                                       [&](const auto &d) { return d.first.same(t) && d.second == frame; });
          if (dot || motion_path_key_selected(doc, t, frame)) {
            doc.frame_current = frame;
            animation_sync(doc);
            C.undo->mark_selection_changed();
            return OpStatus::Finished;
          }
        }
      }
      if (!op_arg_bool(C, "extend") || none) {
        timeline_keys_deselect(doc);
        dots.clear();
      }
      if (none) {
        /* Nothing picked: the Path Timing panel follows the frame shown again. */
        C.wm->path_timing_end = 0;
        C.wm->path_timing_stepped = false;
        C.undo->mark_selection_changed();
        return OpStatus::Finished;
      }
      if (op_arg_bool(C, "go")) {
        doc.frame_current = frame;
        animation_sync(doc);
      }
      for (const MotionPathTarget &t : targets) {
        Layer *layer = layer_find(doc, t.layer);
        if (!layer) {
          continue;
        }
        /* In a folded group, the group's key (every layer's on the frame) and stretch. */
        const MotionPathTarget owner = motion_path_timing_owner(doc, t);
        path_channel_take(C, t);
        /* A diamond from what moves it, with no keys of its own (motion_path_edit_keys_at): nothing of its own to
         * select there, so picked as a dot is, showing the handles its key will have. */
        const bool unkeyed = !motion_path_is_key(doc, t, frame) && motion_path_edit_keys_at(doc, t, frame);
        if (motion_path_is_key(doc, t, frame) && !unkeyed) {
          /* The key, on every channel the path's keys are on (as the timeline shows them). */
          const bool was = motion_path_key_selected(doc, owner, frame);
          C.wm->path_timing_target = owner;
          C.wm->path_timing_end = frame;
          C.wm->path_timing_stepped = false;
          C.wm->path_timing_frame = doc.frame_current;
          layers_select_keys(motion_path_key_layers(doc, owner), frame, frame, !(was && op_arg_bool(C, "extend")),
                             motion_path_key_filter(doc, owner));
          continue;
        }
        if (frame == 0 && !unkeyed) {
          continue;
        }
        /* The Path Timing panel shows the stretch picked on. */
        C.wm->path_timing_target = owner;
        C.wm->path_timing_frame = doc.frame_current;
        for (const MotionPathStretch &s : motion_path_stretches(doc, owner)) {
          if (frame > s.start && frame < s.end) {
            C.wm->path_timing_end = s.end;
            C.wm->path_timing_stepped = false;
          }
        }
        const auto it = std::find_if(dots.begin(), dots.end(),
                                     [&](const auto &d) { return d.first.same(t) && d.second == frame; });
        if (it != dots.end()) {
          dots.erase(it);
        }
        else {
          dots.push_back({t, frame});
        }
      }
      C.undo->mark_selection_changed();
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_handle_select";
    ot.name = "Select Path Handle";
    ot.description = "Pick a path handle";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      PathToolSync picked{C};
      std::vector<MotionPathHandlePick> &picks = C.wm->path_handle_picks;
      if (op_arg_bool(C, "none")) {
        picks.clear();
        C.undo->mark_selection_changed();
        return OpStatus::Finished;
      }
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets)) {
        return OpStatus::Cancelled;
      }
      MotionPathHandlePick pick{targets.front(), op_arg_int(C, "frame", doc.frame_current), op_arg_bool(C, "out"),
                                op_arg_int(C, "control", -1)};
      if (pick.control >= 0) {
        pick.out = false;
        pick.control_handle = std::clamp(op_arg_int(C, "control_handle", 0), 0, 2);
      }
      if (!motion_path_pick_valid(doc, pick)) {
        report(ReportType::Warning, pick.control >= 0 ? "No such control point" : "No position key with path handles there");
        return OpStatus::Cancelled;
      }
      /* Whatever else is picked on the paths goes: a handle is picked alone or with other handles. A control point
       * with Shift keeps the keys selected (keys and control points go together, as L picks a stretch's), and lets go
       * of the handles picked with them. */
      const bool with_keys = op_arg_bool(C, "extend") && pick.control >= 0 && pick.control_handle == 0 &&
                             !path_selected_keys(C).empty();
      {
        PathToolSync sync{C};
        if (with_keys) {
          picks.erase(std::remove_if(picks.begin(), picks.end(),
                                     [](const MotionPathHandlePick &p) { return p.control < 0 || p.control_handle != 0; }),
                      picks.end());
        }
        else {
          timeline_keys_deselect(doc);
        }
        C.wm->path_dots.clear();
      }
      const auto it = std::find(picks.begin(), picks.end(), pick);
      if (!op_arg_bool(C, "extend")) {
        picks = {pick};
      }
      else if (it != picks.end()) {
        picks.erase(it);
      }
      else {
        picks.push_back(pick);
      }
      C.wm->path_timing_target = motion_path_timing_owner(doc, pick.target);
      C.undo->mark_selection_changed();
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_select_linked";
    ot.name = "Select Path Stretch";
    ot.description = "Pick the keys and control points of a path's stretch";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [](Context &C) {
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets)) {
        return OpStatus::Cancelled;
      }
      return path_stretch_select(C, targets.front(), op_arg_int(C, "frame", C.document->frame_current),
                                 op_arg_int(C, "end", 0), op_arg_bool(C, "deselect"));
    };
    operators().add(std::move(ot));
  }
  for (const bool deselect : {false, true}) {
    OperatorType ot;
    ot.idname = deselect ? "anim.motion_path_deselect_linked_pick" : "anim.motion_path_select_linked_pick";
    ot.name = deselect ? "Deselect Path Stretch" : "Select Path Stretch Under Mouse";
    ot.description = deselect ? "Deselect the path stretch under the mouse (Shift L)"
                              : "Select the path stretch under the mouse (L)";
    ot.flag = OPTYPE_REGISTER;
    /* Off the paths, L is the drawing's Select Linked. */
    ot.poll = [](Context &C) { return path_edit_poll(C) && C.wm->path_under; };
    ot.exec = [deselect](Context &C) {
      const WindowManager &wm = *C.wm;
      return path_stretch_select(C, wm.path_under_target, wm.path_under_frame, wm.path_under_end, deselect);
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_deselect_all";
    ot.name = "Deselect Path Picks";
    ot.description = "Deselect everything picked on the paths (Alt A)";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) {
      return path_edit_poll(C) && (!path_selected_keys(C).empty() || !C.wm->path_dots.empty() ||
                                   path_handles_picked(C));
    };
    ot.exec = [](Context &C) {
      PathToolSync sync{C};
      timeline_keys_deselect(*C.document);
      C.wm->path_dots.clear();
      C.wm->path_handle_picks.clear();
      C.wm->path_timing_end = 0;
      C.wm->path_timing_stepped = false;
      C.undo->mark_selection_changed();
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_handles_reset";
    ot.name = "Reset Path Handles";
    ot.description = "Reset picked path handles to Auto and delete picked control points (X)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return path_shape_poll(C) && path_handles_picked(C); };
    ot.exec = [](Context &C) {
      animation_sync(*C.document);
      std::vector<MotionPathHandlePick> &picks = C.wm->path_handle_picks;
      const int smooth = motion_path_control_handles_reset(*C.document, picks);
      const int controls = motion_path_controls_delete(*C.document, picks);
      const int handles = motion_path_handles_type_at(*C.document, picks, PathHandles::Auto);
      if (controls) {
        /* The control points after a deleted one are numbered again. */
        picks.erase(std::remove_if(picks.begin(), picks.end(), [](const auto &p) { return p.control >= 0; }),
                    picks.end());
      }
      /* Keys picked with the control points (L, Shift click): deleted with them. */
      int keys = 0;
      if (controls && smooth + handles == 0 && !path_selected_keys(C).empty()) {
        animation_record(*C.document);
        keys = motion_path_keys_delete(*C.document, motion_path_targets(C));
      }
      if (controls + handles + smooth + keys == 0) {
        report(ReportType::Info, "The handles are Auto already");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_control_add";
    ot.name = "Add Path Control Point";
    ot.description = "Add a control point to shape the path, without a key (Alt click)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets)) {
        return OpStatus::Cancelled;
      }
      if (path_edit_refused(doc, {targets.front()})) {
        return OpStatus::Cancelled;
      }
      path_edit_prepare(doc, targets, op_arg_int(C, "frame", doc.frame_current));
      animation_sync(doc);
      int end = 0, index = 0;
      if (!motion_path_control_add(doc, targets.front(), op_arg_int(C, "frame", doc.frame_current), &end, &index)) {
        report(ReportType::Warning, "Control points go on a path with handles, between two of its position keys, where the "
                                               "path is (not where a dot has gone past its key)");
        return OpStatus::Cancelled;
      }
      PathToolSync sync{C};
      timeline_keys_deselect(doc);
      C.wm->path_dots.clear();
      C.wm->path_handle_picks = {MotionPathHandlePick{targets.front(), end, false, index}};
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_control_move";
    ot.name = "Move Path Control Point";
    ot.description = "Move a path's control point";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets) || targets_locked(doc, targets)) {
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      const int end = op_arg_int(C, "frame", 0), index = op_arg_int(C, "index", 0);
      /* (Its handles' tips aren't wanted: each costs two more frames worked out.) */
      for (const MotionPathControl &c :
           motion_path_controls(doc, targets.front(), [](const MotionPathControl &) { return false; }))
      {
        if (c.end == end && c.index == index &&
            motion_path_control_set(doc, targets.front(), end, index, c.near_frame,
                                    float2{op_arg_float(C, "x", c.at.x), op_arg_float(C, "y", c.at.y)}))
        {
          return OpStatus::Finished;
        }
      }
      report(ReportType::Warning, "No such control point");
      return OpStatus::Cancelled;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_control_handle_move";
    ot.name = "Move Path Control Point Handle";
    ot.description = "Move a control point's handle (Alt: this one alone)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets) || targets_locked(doc, targets)) {
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      const int end = op_arg_int(C, "frame", 0), index = op_arg_int(C, "index", 0);
      const bool out = op_arg_bool(C, "out");
      for (const MotionPathControl &c : motion_path_controls(doc, targets.front(), [&](const MotionPathControl &c) {
             return c.end == end && c.index == index;
           }))
      {
        const float2 tip = out ? c.out_tip : c.in_tip;
        if (c.end == end && c.index == index &&
            motion_path_control_handle_set(doc, targets.front(), end, index, out, c.near_frame,
                                           float2{op_arg_float(C, "x", tip.x), op_arg_float(C, "y", tip.y)},
                                           op_arg_bool(C, "alone")))
        {
          return OpStatus::Finished;
        }
      }
      report(ReportType::Warning, "No such control point");
      return OpStatus::Cancelled;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_controls_align";
    ot.name = "Align Control Point Handles";
    ot.description = "Align or unalign the picked control points' handles";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) {
      return C.document && C.wm &&
             std::any_of(C.wm->path_handle_picks.begin(), C.wm->path_handle_picks.end(),
                         [&](const MotionPathHandlePick &p) {
                           return p.control >= 0 && motion_path_pick_valid(*C.document, p);
                         });
    };
    ot.exec = [](Context &C) {
      animation_sync(*C.document);
      if (motion_path_controls_align(*C.document, C.wm->path_handle_picks, op_arg_bool(C, "aligned")) == 0) {
        report(ReportType::Info, "Nothing to change");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_move";
    ot.name = "Move Motion Path Dot";
    ot.description = "Move what a path traces to a place on a frame, keying it there";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets) || targets_locked(doc, targets)) {
        return OpStatus::Cancelled;
      }
      if (path_edit_refused(doc, {targets.front()})) {
        return OpStatus::Cancelled;
      }
      path_edit_prepare(doc, targets);
      const MotionPathTarget t = targets.front();
      /* Keyed on a frame the playhead can reach (key_add's last). */
      const int keyed = std::clamp(op_arg_int(C, "frame", doc.frame_current), 1, KEY_FRAME_LAST);
      const MotionPathOnFrame on(doc, keyed);
      float2 at = {op_arg_float(C, "x", 0.0f), op_arg_float(C, "y", 0.0f)};
      if (op_arg_bool(C, "straight") && !motion_path_straighten(doc, t, at)) {
        report(ReportType::Warning, "Straight needs keys either side");
        return OpStatus::Cancelled;
      }
      if (!motion_path_place(doc, t, at)) {
        report(ReportType::Warning, "That can't be moved there (a connected bone's head goes with its parent)");
        return OpStatus::Cancelled;
      }
      motion_path_record(doc);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_breakdown";
    ot.name = "Motion Path Breakdown";
    ot.description = "Add a breakdown key partway along the arc (Shift drag a dot)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets) || targets_locked(doc, targets)) {
        return OpStatus::Cancelled;
      }
      if (path_edit_refused(doc, {targets.front()})) {
        return OpStatus::Cancelled;
      }
      path_edit_prepare(doc, targets);
      const MotionPathOnFrame on(doc, std::clamp(op_arg_int(C, "frame", doc.frame_current), 1, KEY_FRAME_LAST));
      if (!motion_path_breakdown(doc, targets.front(), op_arg_float(C, "factor", 0.5f))) {
        report(ReportType::Warning, "A breakdown goes between two keys");
        return OpStatus::Cancelled;
      }
      motion_path_record(doc);
      motion_path_key_type_set(doc, targets.front(), doc.frame_current, KeyType::Breakdown);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_stretch_reset";
    /* Its shape alone keeps the timing: nothing for the linked channels. */
    ot.timing = [](Context &C) { return !op_has_arg(C, "what") || op_arg(C, "what") != "SHAPE"; };
    ot.name = "Reset Stretch";
    ot.description = "Make a path's stretch straight, even in speed, or both";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets)) {
        return OpStatus::Cancelled;
      }
      const std::string what = op_has_arg(C, "what") ? op_arg(C, "what") : "BOTH";
      if (what != "BOTH" && what != "SHAPE" && what != "TIMING") {
        report(ReportType::Error, "what= is one of BOTH, SHAPE, TIMING");
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      if (!motion_path_stretch_reset(doc, targets.front(), op_arg_int(C, "frame", doc.frame_current), what != "TIMING",
                                     what != "SHAPE"))
      {
        report(ReportType::Warning, "Nothing to reset there");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_straighten";
    /* Its shape alone keeps the timing: nothing for the linked channels. */
    ot.timing = [](Context &C) { return op_arg_bool(C, "even"); };
    ot.name = "Straighten Stretches";
    ot.description = "Make the picked stretches straight lines from key to key";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      animation_sync(doc);
      const std::vector<MotionPathTarget> targets =
          op_arg_bool(C, "all") ? path_locked_left_out(doc, motion_path_targets_every(doc)) : motion_path_targets(C);
      int reached = 0;
      if (motion_path_straighten(doc, targets, motion_path_picks(C).stretches, op_arg_bool(C, "even"), true,
                                 &reached) == 0)
      {
        report(ReportType::Info, reached == 0 ? "Select the keys at both ends of a stretch, or pick a stretch" :
                                                "Nothing to straighten there");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_key_to_control";
    ot.name = "Convert to Control Point";
    ot.description = "Turn a position key into a control point, keeping the path's shape";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<std::pair<MotionPathTarget, int>> keys;
      if (op_has_arg(C, "layer")) {
        std::vector<MotionPathTarget> targets;
        if (!op_targets(C, targets)) {
          return OpStatus::Cancelled;
        }
        keys.push_back({targets.front(), op_arg_int(C, "frame", doc.frame_current)});
      }
      else {
        keys = path_selected_keys(C);
      }
      animation_sync(doc);
      int done = 0;
      std::string why;
      for (const auto &[t, frame] : keys) {
        if (!motion_path_key_to_control_allowed(doc, t, frame, &why)) {
          continue;
        }
        done += motion_path_key_to_control(doc, t, frame) ? 1 : 0;
      }
      if (done == 0) {
        report(ReportType::Warning, why.empty() ? "No position key to convert" : why);
        return OpStatus::Cancelled;
      }
      if (C.wm) {
        /* The keys it was are gone. */
        C.wm->path_dots.clear();
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_control_to_key";
    ot.name = "Convert to Key";
    ot.description = "Turn a control point into a position key, keeping the path's shape";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathHandlePick> picks;
      if (op_has_arg(C, "layer")) {
        std::vector<MotionPathTarget> targets;
        if (!op_targets(C, targets)) {
          return OpStatus::Cancelled;
        }
        MotionPathHandlePick p;
        p.target = targets.front();
        p.frame = op_arg_int(C, "end", 0);
        p.control = op_arg_int(C, "index", 0);
        picks.push_back(p);
      }
      else if (C.wm) {
        for (const MotionPathHandlePick &p : C.wm->path_handle_picks) {
          if (p.control >= 0 && p.control_handle == 0) {
            picks.push_back(p);
          }
        }
      }
      animation_sync(doc);
      const int done = motion_path_controls_to_keys(doc, picks);
      if (done == 0) {
        report(ReportType::Warning, "No control point to convert (or no frame inside its stretch for a key)");
        return OpStatus::Cancelled;
      }
      if (C.wm) {
        C.wm->path_handle_picks.clear();
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_smooth_arc";
    ot.name = "Smooth Arc";
    ot.description = "Even out a lumpy path, moving keys onto a smooth curve";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets)) {
        return OpStatus::Cancelled;
      }
      if (path_loops_left_out(doc, targets)) {
        return OpStatus::Cancelled;
      }
      path_edit_prepare(doc, targets);
      int first = 0, last = 0;
      if (!motion_path_range(doc, motion_path_targets(C), first, last)) {
        motion_path_range(doc, targets, first, last);
      }
      int moved = 0;
      for (const MotionPathTarget &t : targets) {
        moved += motion_path_smooth_arc(doc, t, first, last);
      }
      if (moved == 0) {
        report(ReportType::Info, "No keys inside the path's range to smooth");
        return OpStatus::Cancelled;
      }
      report(ReportType::Info, "Smoothed " + std::to_string(moved) + (moved == 1 ? " key" : " keys"));
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_handle";
    ot.name = "Move Motion Path Handle";
    ot.description = "Move a key's path handle (Alt: break the pair)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets) || targets_locked(doc, targets)) {
        return OpStatus::Cancelled;
      }
      const int frame = op_arg_int(C, "frame", doc.frame_current);
      if (path_edit_refused(doc, {targets.front()})) {
        return OpStatus::Cancelled;
      }
      path_edit_prepare(doc, targets, frame);
      animation_sync(doc);
      const float2 at = {op_arg_float(C, "x", 0.0f), op_arg_float(C, "y", 0.0f)};
      if (!motion_path_handle_set(doc, targets.front(), frame, op_arg(C, "side") != "IN", at, op_arg_bool(C, "broken")))
      {
        report(ReportType::Warning, "No position key there with path handles (a bone's tip turns, so has none)");
        return OpStatus::Cancelled;
      }
      animation_evaluate(doc, doc.frame_current);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_handles_auto";
    ot.name = "Auto Handles";
    ot.description = "Reset the selected keys' path handles to Auto";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets)) {
        return OpStatus::Cancelled;
      }
      if (path_loops_left_out(doc, targets)) {
        return OpStatus::Cancelled;
      }
      path_edit_prepare(doc, targets);
      animation_sync(doc);
      int changed = 0;
      for (const MotionPathTarget &t : targets) {
        changed += motion_path_handles_auto(doc, t);
      }
      if (changed == 0) {
        report(ReportType::Info, "No selected key has dragged handles");
        return OpStatus::Cancelled;
      }
      animation_evaluate(doc, doc.frame_current);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_brush_set";
    ot.name = "Set Motion Path Brush";
    ot.description = "Pick the Motion Path tool's brush and its settings";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.wm != nullptr; };
    ot.exec = [](Context &C) {
      ToolSettings &ts = C.wm->tool_settings;
      if (op_has_arg(C, "brush")) {
        PathBrush brush;
        if (!path_brush_from_id(op_arg(C, "brush"), &brush)) {
          report(ReportType::Error, "Unknown path brush '" + op_arg(C, "brush") + "'");
          return OpStatus::Cancelled;
        }
        /* Dots are Edit Timing's: Edit Path lets go of those picked (it neither shows nor picks them). */
        if (brush == PathBrush::Edit && ts.path_brush != PathBrush::Edit && !C.wm->path_dots.empty()) {
          C.wm->path_dots.clear();
          if (C.undo) {
            C.undo->mark_selection_changed();
          }
        }
        ts.path_brush = brush;
      }
      /* Edit Path and Edit Timing have no circle of their own: their settings are Shift's brush's. */
      const PathBrush sized = path_brush_has_radius(ts.path_brush) ? ts.path_brush : path_brush_shifted(ts.path_brush);
      PathBrushSettings &bs = ts.path_brush_settings(sized);
      if (op_has_arg(C, "radius")) {
        bs.radius = std::clamp(op_arg_float(C, "radius", bs.radius), 2.0f, 1000.0f);
      }
      if (op_has_arg(C, "strength")) {
        bs.strength = std::clamp(op_arg_float(C, "strength", bs.strength), 0.0f, 1.0f);
      }
      if (op_has_arg(C, "proportional")) {
        ts.proportional = op_arg_bool(C, "proportional");
      }
      if (path_brush_is_sculpt(sized) && op_has_arg(C, "brush_falloff") &&
          !sculpt_falloff_from_id(op_arg(C, "brush_falloff"), &bs.falloff))
      {
        report(ReportType::Error, "brush_falloff= is one of SMOOTH, SPHERE, CONSTANT");
        return OpStatus::Cancelled;
      }
      if (sized == PathBrush::SurfaceSmooth && op_has_arg(C, "sensitivity")) {
        bs.sensitivity = std::max(op_arg_float(C, "sensitivity", bs.sensitivity), 0.0f);
      }
      if (op_has_arg(C, "edit_layer")) {
        if (ts.path_edit_layer != op_arg_bool(C, "edit_layer")) {
          ts.path_edit_layer = !ts.path_edit_layer;
          /* Other paths now: the dots and handles picked on the old ones let go. */
          C.wm->path_dots.clear();
          C.wm->path_handle_picks.clear();
        }
      }
      if (op_has_arg(C, "chart_size")) {
        ts.path_chart_size = std::clamp(op_arg_float(C, "chart_size", ts.path_chart_size), 0.0f, 100.0f);
      }
      if (op_has_arg(C, "graph_size")) {
        ts.path_graph_size = std::clamp(op_arg_float(C, "graph_size", ts.path_graph_size), 0.0f, 100.0f);
      }
      if (op_has_arg(C, "proportional_size")) {
        ts.path_proportional_size =
            std::clamp(op_arg_float(C, "proportional_size", ts.path_proportional_size), 1.0f, 500.0f);
      }
      if (op_has_arg(C, "falloff") && !proportional_falloff_from_identifier(op_arg(C, "falloff"), &ts.proportional_falloff)) {
        report(ReportType::Error, "Unknown falloff '" + op_arg(C, "falloff") + "'");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  for (const char *which : {"radius", "strength"}) {
    OperatorType ot;
    const bool radius = std::string(which) == "radius";
    ot.idname = radius ? "anim.motion_path_radius_adjust" : "anim.motion_path_strength_adjust";
    ot.name = radius ? "Adjust Path Brush Radius" : "Adjust Path Brush Strength";
    ot.description = radius ? "Size the Motion Path brush with the mouse (F)"
                            : "Set the Motion Path brush's strength with the mouse (Shift F)";
    ot.flag = 0;
    /* With Edit: Shift's brush's (Blend Speed). */
    ot.poll = [](Context &C) { return C.wm && C.wm->tool_settings.tool == Tool::MotionPath; };
    ot.exec = [radius](Context &C) {
      C.wm->path_adjust_request = radius ? 'R' : 'S';
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_stroke";
    ot.name = "Motion Path Brush Stroke";
    ot.description = "Stroke a path brush along points";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    /* Only the timing brushes retime: a shape brush keeps the timing (its Custom speeds are the old timing kept), so
     * the linked channels stay as they are. */
    ot.timing = [](Context &C) {
      PathBrush brush;
      return stroke_brush(C, brush) && path_brush_is_timing(brush);
    };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const ToolSettings &ts = C.wm->tool_settings;
      PathBrush brush;
      if (!stroke_brush(C, brush)) {
        report(ReportType::Error, "Unknown path brush '" + op_arg(C, "brush") + "'");
        return OpStatus::Cancelled;
      }
      if (!path_brush_has_radius(brush)) {
        report(ReportType::Warning, std::string(path_brush_name(brush)) + " isn't a brush: drag the path's dots");
        return OpStatus::Cancelled;
      }
      std::vector<float2> points;
      const std::string text = op_arg(C, "points");
      for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find(';', at), text.size());
        const std::string pair = text.substr(at, end - at);
        char *rest = nullptr;
        const float x = std::strtof(pair.c_str(), &rest);
        if (rest != pair.c_str() && *rest == ',') {
          char *end_y = nullptr;
          const float y = std::strtof(rest + 1, &end_y);
          if (end_y != rest + 1 && std::isfinite(x) && std::isfinite(y)) {
            points.push_back({x, y});
          }
        }
        at = end + 1;
      }
      std::vector<MotionPathTarget> targets;
      if (points.empty() || !op_targets(C, targets)) {
        return OpStatus::Cancelled;
      }
      if (!path_brush_is_timing(brush)) {
        if (path_loops_left_out(doc, targets)) {
          return OpStatus::Cancelled;
        }
        path_edit_prepare(doc, targets);
      }
      if (path_brush_is_sculpt(brush)) {
        /* A drawing's path is its points' timing, not a place of its own: there is nothing there to reshape. */
        std::erase_if(targets, [](const MotionPathTarget &t) { return t.drawing; });
        if (targets.empty()) {
          return OpStatus::Cancelled;
        }
      }
      int first = 0, last = 0;
      if (!motion_path_range(doc, motion_path_targets(C), first, last) &&
          !motion_path_range(doc, targets, first, last))
      {
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      PathDab dab;
      dab.radius = std::max(op_arg_float(C, "radius", 0.1f), 0.0f);
      /* As the brush's own setting (brush_set) is. */
      dab.strength = std::clamp(op_arg_float(C, "strength", ts.path_brush_settings(brush).strength), 0.0f, 1.0f);
      dab.invert = op_arg_bool(C, "invert");
      int changed = 0;
      if (path_brush_is_sculpt(brush)) {
        /* The Sculpt tool's stroke along the points on the paths that can take it; the others (a bone turning its
         * tip) by their keys, as before. */
        PathBrushSettings bs = ts.path_brush_settings(brush);
        bs.strength = dab.strength;
        if (op_has_arg(C, "brush_falloff") && !sculpt_falloff_from_id(op_arg(C, "brush_falloff"), &bs.falloff)) {
          report(ReportType::Error, "brush_falloff= is one of SMOOTH, SPHERE, CONSTANT");
          return OpStatus::Cancelled;
        }
        if (op_has_arg(C, "sensitivity")) {
          bs.sensitivity = op_arg_float(C, "sensitivity", bs.sensitivity);
        }
        std::vector<MotionPathTarget> own, other;
        for (const MotionPathTarget &t : targets) {
          (motion_path_sculptable(doc, t) ? own : other).push_back(t);
        }
        SculptDab sd = motion_path_sculpt_dab_make(brush, bs, points.front(), dab.radius);
        sd.amount = op_arg_float(C, "amount", 1.0f);
        PathSculptStroke stroke = motion_path_sculpt_begin(doc, own, first, last, sd);
        const std::vector<PathGrabKey> keys = brush == PathBrush::Grab ? motion_path_grab_keys(
                                                                             doc, other, first, last, points.front(), dab.radius)
                                                                       : std::vector<PathGrabKey>();
        for (size_t i = 0; i < points.size(); i++) {
          sd.move = i > 0 ? points[i] - points[i - 1] : float2();
          sd.center = points[i];
          if (brush == PathBrush::Grab && i == 0) {
            continue;
          }
          changed = std::max(changed, motion_path_sculpt_dab(doc, stroke, sd));
          if (brush == PathBrush::Smooth && !other.empty()) {
            dab.center = points[i];
            changed += motion_path_smooth_dab(doc, other, first, last, dab);
          }
        }
        if (!keys.empty()) {
          changed += motion_path_grab(doc, keys, points.back() - points.front(), dab.strength);
        }
      }
      else if (brush == PathBrush::Slide) {
        /* The dot nearest the first point slides to the last, the dots inside the circle going with it. */
        MotionPathTarget t;
        int frame = 0, reach = 1;
        float2 offset;
        if (motion_path_slide_pick(doc, targets, first, last, points.front(), dab.radius, t, frame, reach, offset)) {
          PathSlide slide;
          slide.proportional = true;
          slide.size = float(reach);
          changed = motion_path_slide(doc, t, frame, points.back() - offset, slide) ? 1 : 0;
        }
      }
      else {
        for (const float2 p : points) {
          dab.center = p;
          changed += brush == PathBrush::Smooth ? motion_path_smooth_dab(doc, targets, first, last, dab)
                                                : motion_path_speed_dab(doc, targets, first, last, brush, dab);
        }
      }
      if (changed == 0) {
        report(ReportType::Info, "Nothing under the brush");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_slide";
    ot.name = "Slide Motion Path Dot";
    ot.description = "Slide a dot along its path, the keys staying on their frames";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const ToolSettings &ts = C.wm->tool_settings;
      std::vector<MotionPathTarget> targets;
      /* (progress= is timing alone: a channel's too.) */
      if (!op_targets(C, targets, op_has_arg(C, "progress"))) {
        return OpStatus::Cancelled;
      }
      if (path_edit_refused(doc, {targets.front()})) {
        return OpStatus::Cancelled;
      }
      path_edit_prepare(doc, targets);
      PathSlide slide;
      slide.proportional = op_has_arg(C, "proportional") ? op_arg_bool(C, "proportional") : ts.proportional;
      slide.size = std::max(op_arg_float(C, "size", ts.path_proportional_size), 1.0f);
      slide.falloff = ts.proportional_falloff;
      if (op_has_arg(C, "falloff") && !proportional_falloff_from_identifier(op_arg(C, "falloff"), &slide.falloff)) {
        report(ReportType::Error, "Unknown falloff '" + op_arg(C, "falloff") + "'");
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      const float2 at = {op_arg_float(C, "x", 0.0f), op_arg_float(C, "y", 0.0f)};
      const int frame = op_arg_int(C, "frame", doc.frame_current);
      /* progress= (the timing chart's): how far along its stretch, instead of a place to be nearest. */
      const bool slid = op_has_arg(C, "progress")
                            ? motion_path_slide_progress(doc, targets.front(), frame, op_arg_float(C, "progress", 0.5f),
                                                         slide)
                            : motion_path_slide(doc, targets.front(), frame, at, slide);
      if (!slid) {
        report(ReportType::Warning, "Only a dot between keys slides (not a key, a held frame or a stepped stretch)");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_dots_slide";
    ot.name = "Slide Path Dots";
    ot.description = "Slide the picked dots along their paths";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    /* The dots of the path shown only: asking for the paths lets go of those picked on one now hidden. */
    ot.poll = [](Context &C) {
      if (!C.document || !C.wm) {
        return false;
      }
      (void)motion_path_targets(C);
      return !motion_path_dots_on_paths(*C.wm).empty();
    };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const ToolSettings &ts = C.wm->tool_settings;
      PathSlide slide;
      slide.proportional = op_has_arg(C, "proportional") ? op_arg_bool(C, "proportional") : ts.proportional;
      slide.size = std::max(op_arg_float(C, "size", ts.path_proportional_size), 1.0f);
      slide.falloff = ts.proportional_falloff;
      if (op_has_arg(C, "falloff") && !proportional_falloff_from_identifier(op_arg(C, "falloff"), &slide.falloff)) {
        report(ReportType::Error, "Unknown falloff '" + op_arg(C, "falloff") + "'");
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      std::vector<MotionPathTarget> targets;
      for (const auto &[t, f] : motion_path_dots_on_paths(*C.wm)) {
        if (std::none_of(targets.begin(), targets.end(), [&](const MotionPathTarget &o) { return o.same(t); })) {
          targets.push_back(t);
        }
      }
      if (path_edit_refused(doc, targets)) {
        return OpStatus::Cancelled;
      }
      path_edit_prepare(doc, targets);
      const float2 offset{op_arg_float(C, "x", 0.0f), op_arg_float(C, "y", 0.0f)};
      std::vector<PathDotTo> to;
      for (const auto &[t, f] : motion_path_dots_on_paths(*C.wm)) {
        float2 own;
        if (layer_find(doc, t.layer) && motion_path_position_at(doc, t, f, own)) {
          to.push_back({t, f, own + offset});
        }
      }
      if (motion_path_dots_slide(doc, to, slide) == 0) {
        report(ReportType::Warning, "Only dots between keys slide (not a key, a held frame or a stepped stretch)");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_dots_grab";
    ot.name = "Slide Path Dots";
    ot.description = "Slide the picked dots along their paths with the mouse (G)";
    ot.flag = 0;
    ot.poll = [](Context &C) {
      return path_edit_poll(C) && C.wm->tool_settings.path_brush == PathBrush::EditTiming &&
             !motion_path_dots_on_paths(*C.wm).empty();
    };
    ot.exec = [](Context &C) {
      C.wm->path_dots_request = true;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_select_box";
    ot.name = "Box Select Path Dots";
    ot.description = "Box-pick dots between keys (Shift: add, Ctrl: remove)";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      float box[4];
      const std::string text = op_arg(C, "box");
      const char *at = text.data(), *end = text.data() + text.size();
      int read = 0;
      for (; read < 4; read++) {
        const std::from_chars_result r = number_from_text(at, end, box[read]);
        if (r.ec != std::errc()) {
          break;
        }
        at = r.ptr;
        if (read < 3) {
          if (at == end || *at != ',') {
            break;
          }
          at++;
        }
      }
      if (read != 4 || at != end) {
        report(ReportType::Warning, "box= is \"x0,y0,x1,y1\"");
        return OpStatus::Cancelled;
      }
      PathToolSync sync{C};
      const std::vector<MotionPathTarget> targets = motion_path_targets(C);
      std::vector<std::pair<MotionPathTarget, int>> inside;
      int first = 0, last = 0;
      if (motion_path_range(doc, targets, first, last)) {
        for (const auto &[t, f] : motion_path_dots_in_box(motion_paths_make(doc, targets, first, last),
                                                          float2{box[0], box[1]}, float2{box[2], box[3]}))
        {
          int s = 0, e = 0;
          if (motion_path_stretch_at(doc, t, f, s, e)) {
            inside.push_back({t, f});
          }
        }
      }
      std::vector<std::pair<MotionPathTarget, int>> &dots = C.wm->path_dots;
      const bool extend = op_arg_bool(C, "extend"), deselect = op_arg_bool(C, "deselect");
      const auto has = [&](const MotionPathTarget &t, int f) {
        return std::find_if(dots.begin(), dots.end(), [&](const auto &d) { return d.first.same(t) && d.second == f; });
      };
      /* Dots are never picked with path handles. */
      C.wm->path_handle_picks.clear();
      if (!extend && !deselect) {
        timeline_keys_deselect(doc);
        dots.clear();
      }
      for (const auto &[t, f] : inside) {
        const auto it = has(t, f);
        if (deselect) {
          if (it != dots.end()) {
            dots.erase(it);
          }
          continue;
        }
        if (it == dots.end()) {
          dots.push_back({t, f});
        }
      }
      if (!deselect && !inside.empty()) {
        /* The Path Timing panel shows the stretch of the first. */
        const MotionPathTarget owner = motion_path_timing_owner(doc, inside.front().first);
        C.wm->path_timing_target = owner;
        C.wm->path_timing_frame = doc.frame_current;
        for (const MotionPathStretch &s : motion_path_stretches(doc, owner)) {
          if (inside.front().second > s.start && inside.front().second < s.end) {
            C.wm->path_timing_end = s.end;
            C.wm->path_timing_stepped = false;
          }
        }
      }
      C.undo->mark_selection_changed();
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_even_spacing";
    ot.name = "Even Spacing";
    ot.description = "Give a stretch an even speed along its path";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets, true)) {
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      int changed = 0;
      if (op_has_arg(C, "frame")) {
        changed += motion_path_even_spacing(doc, targets.front(), op_arg_int(C, "frame", doc.frame_current)) ? 1 : 0;
      }
      else {
        for (const auto &[t, f] : C.wm->path_dots) {
          changed += motion_path_even_spacing(doc, t, f) ? 1 : 0;
        }
      }
      if (changed == 0) {
        report(ReportType::Warning, "Only between keys");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_stretch_shape";
    ot.name = "Path Timing Shape";
    ot.description = "Ease a stretch in, out or both, the keys staying on their frames";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      PathShape shape = PathShape::Even;
      if (!path_shape_from_identifier(op_arg(C, "shape", "EVEN"), shape)) {
        report(ReportType::Warning, "shape= is EVEN, EASE_IN, EASE_OUT or EASE_IN_OUT");
        return OpStatus::Cancelled;
      }
      if (!op_targets(C, targets, true)) {
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      if (!motion_path_stretch_shape(doc, targets.front(), op_arg_int(C, "frame", doc.frame_current), shape)) {
        report(ReportType::Warning, "Only between keys");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.timing_interpolation_copy";
    ot.name = "Copy Interpolation";
    ot.description = "Copy a stretch's interpolation";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets, true)) {
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      KeySettings settings;
      TimingCurve curve;
      if (!motion_path_stretch_interp(doc, targets.front(), op_arg_int(C, "frame", doc.frame_current), settings,
                                      curve))
      {
        report(ReportType::Warning, "Only between keys");
        return OpStatus::Cancelled;
      }
      InterpClipboard &clip = interp_clipboard();
      clip.settings = settings;
      clip.timing = std::move(curve);
      clip.copied = true;
      report(ReportType::Info, "Copied " + interp_clipboard_text());
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.timing_interpolation_paste";
    ot.name = "Paste Interpolation";
    ot.description = "Paste the copied interpolation onto a stretch";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr && interp_clipboard().copied; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const InterpClipboard &clip = interp_clipboard();
      if (!clip.copied) {
        report(ReportType::Warning, "Copy an interpolation first");
        return OpStatus::Cancelled;
      }
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets, true)) {
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      const int frame = op_arg_int(C, "frame", doc.frame_current);
      if (motion_path_stretch_interp_set(doc, targets.front(), frame, op_arg_int(C, "end", frame), clip.settings,
                                         clip.timing) == 0)
      {
        report(ReportType::Warning, "Only between keys");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  /* The Path Timing graph's Edit and Sculpt modes: the curve of the stretch frame=N is strictly inside (of its first
   * traced thing, or layer=, bone=, point=, drawing=1), straight while even. */
  const auto timing_curve_of = [](Context &C, MotionPathTarget &r_target, int &r_frame, TimingCurve &r_curve,
                                  int *r_start, int *r_frames) {
    std::vector<MotionPathTarget> targets;
    if (!op_targets(C, targets, true)) {
      return false;
    }
    Document &doc = *C.document;
    animation_sync(doc);
    r_target = targets.front();
    r_frame = op_arg_int(C, "frame", doc.frame_current);
    if (!motion_path_timing_curve(doc, r_target, r_frame, r_curve, r_start, r_frames)) {
      report(ReportType::Warning, "Only between keys");
      return false;
    }
    if (r_curve.empty()) {
      r_curve = timing_even();
    }
    return true;
  };
  const auto timing_point_of = [](Context &C, const TimingCurve &curve, bool ends, size_t &r_index) {
    const int i = op_arg_int(C, "index", -1);
    if (i < 0 || size_t(i) >= curve.points.size()) {
      report(ReportType::Warning,
             "index= is one of the curve's points, 0 to " + std::to_string(curve.points.size() - 1));
      return false;
    }
    if (!ends && (i == 0 || size_t(i) + 1 == curve.points.size())) {
      report(ReportType::Warning, "The curve's ends are the keys");
      return false;
    }
    r_index = size_t(i);
    return true;
  };
  {
    OperatorType ot;
    ot.idname = "anim.timing_point_move";
    ot.name = "Move Timing Point";
    ot.description = "Move a point of the timing curve";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [timing_curve_of, timing_point_of](Context &C) {
      MotionPathTarget t;
      int frame = 0;
      TimingCurve curve;
      size_t i = 0;
      if (!timing_curve_of(C, t, frame, curve, nullptr, nullptr) || !timing_point_of(C, curve, false, i)) {
        return OpStatus::Cancelled;
      }
      const float2 was = curve.points[i].co;
      timing_point_move(curve, i, {op_arg_float(C, "x", was.x), op_arg_float(C, "y", was.y)});
      if (!motion_path_timing_curve_set(*C.document, t, frame, curve)) {
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.timing_handle_move";
    ot.name = "Move Timing Handle";
    ot.description = "Move a timing curve point's handle (Alt: break the pair)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [timing_curve_of, timing_point_of](Context &C) {
      MotionPathTarget t;
      int frame = 0;
      TimingCurve curve;
      size_t i = 0;
      if (!timing_curve_of(C, t, frame, curve, nullptr, nullptr) || !timing_point_of(C, curve, true, i)) {
        return OpStatus::Cancelled;
      }
      const std::string side = op_arg(C, "side", "OUT");
      if (side != "IN" && side != "OUT") {
        report(ReportType::Warning, "side= is IN or OUT");
        return OpStatus::Cancelled;
      }
      const bool out = side == "OUT";
      if (out ? i + 1 == curve.points.size() : i == 0) {
        report(ReportType::Warning,
               out ? "The last point has only its in handle" : "The first point has only its out handle");
        return OpStatus::Cancelled;
      }
      const float2 was = out ? curve.points[i].out : curve.points[i].in;
      timing_handle_set(curve, i, out, {op_arg_float(C, "x", was.x), op_arg_float(C, "y", was.y)},
                        op_arg_bool(C, "free"));
      if (!motion_path_timing_curve_set(*C.document, t, frame, curve)) {
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.timing_point_add";
    ot.name = "Add Timing Point";
    ot.description = "Add a point to the timing curve (Ctrl click)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [timing_curve_of](Context &C) {
      MotionPathTarget t;
      int frame = 0;
      TimingCurve curve;
      if (!timing_curve_of(C, t, frame, curve, nullptr, nullptr)) {
        return OpStatus::Cancelled;
      }
      const int i = timing_point_insert(curve, op_arg_float(C, "x", -1.0f));
      if (i < 0) {
        report(ReportType::Warning, "x= is between the curve's points, inside 0-1");
        return OpStatus::Cancelled;
      }
      if (op_has_arg(C, "y") || op_has_arg(C, "to_x")) {
        /* A y= or to_x= that isn't a number leaves the point on the curve there, as without one. */
        const float2 on = curve.points[size_t(i)].co;
        timing_point_move(curve, size_t(i), {op_arg_float(C, "to_x", on.x), op_arg_float(C, "y", on.y)});
      }
      if (!motion_path_timing_curve_set(*C.document, t, frame, curve)) {
        return OpStatus::Cancelled;
      }
      if (C.wm) {
        /* The new point picked, alone. */
        int start = 0, n = 0;
        TimingCurve now;
        motion_path_timing_curve(*C.document, t, frame, now, &start, &n);
        C.wm->path_timing_point_target = t;
        C.wm->path_timing_point_end = start + n;
        C.wm->path_timing_picks = {{i, 0}};
        C.wm->path_timing_point = i;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.timing_point_delete";
    ot.name = "Delete Timing Point";
    ot.description = "Delete timing curve points (X)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [timing_curve_of, timing_point_of](Context &C) {
      MotionPathTarget t;
      int frame = 0;
      TimingCurve curve;
      size_t i = 0;
      WindowManager &wm = *C.wm;
      std::vector<size_t> gone;
      if (!op_has_arg(C, "index")) {
        /* X over the graph: the points picked there (the ends are the keys: never). */
        Document &doc = *C.document;
        animation_sync(doc);
        (void)motion_path_targets(C);
        t = wm.path_timing_point_target;
        frame = wm.path_timing_point_end - 1;
        if (!wm.path_timing_picks.empty() && path_edit_locked_refused(doc, t)) {
          return OpStatus::Cancelled;
        }
        if (!timing_picks_stretch(wm, doc, curve, nullptr) || curve.empty()) {
          report(ReportType::Warning, "Pick a point of the timing curve first");
          return OpStatus::Cancelled;
        }
        for (const TimingPick &k : wm.path_timing_picks) {
          if (k.part == 0 && k.point > 0 && size_t(k.point) + 1 < curve.points.size()) {
            gone.push_back(size_t(k.point));
          }
        }
        if (gone.empty()) {
          report(ReportType::Warning, wm.path_timing_picks.empty() ? "Pick a point of the timing curve first"
                                                                    : "The curve's ends are the keys");
          return OpStatus::Cancelled;
        }
      }
      else if (!timing_curve_of(C, t, frame, curve, nullptr, nullptr) || !timing_point_of(C, curve, false, i)) {
        return OpStatus::Cancelled;
      }
      else {
        gone.push_back(i);
      }
      std::sort(gone.begin(), gone.end());
      gone.erase(std::unique(gone.begin(), gone.end()), gone.end());
      for (size_t g = gone.size(); g-- > 0;) {
        timing_point_remove(curve, gone[g]);
      }
      if (!motion_path_timing_curve_set(*C.document, t, frame, curve)) {
        return OpStatus::Cancelled;
      }
      wm.path_timing_point = -1;
      wm.path_timing_picks.clear();
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.timing_decimate";
    ot.name = "Decimate";
    ot.description = "Thin out the timing curve's points, keeping its shape";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [timing_curve_of](Context &C) {
      ToolSettings &ts = C.wm->tool_settings;
      const float ratio = op_arg_float(C, "ratio", ts.timing_decimate_ratio);
      if (!(ratio >= 0.0f && ratio <= 1.0f)) {
        report(ReportType::Error, "ratio= is the share of the curve's points to keep, 0 to 1");
        return OpStatus::Cancelled;
      }
      char used[32];
      std::snprintf(used, sizeof(used), "%g", double(ratio));
      op_arg_used(C, "ratio", used);
      MotionPathTarget t;
      int frame = 0, start = 0, n = 0;
      TimingCurve curve;
      if (!timing_curve_of(C, t, frame, curve, &start, &n)) {
        return OpStatus::Cancelled;
      }
      const int inside = curve.empty() ? 0 : int(curve.points.size()) - 2;
      if (inside <= 0) {
        report(ReportType::Warning, "The curve has no points between its ends to take out");
        return OpStatus::Cancelled;
      }
      ts.timing_decimate_ratio = ratio;
      /* Finished even when nothing goes (a Ratio of 1), so raising it in the Adjust Last Operation panel puts back the
       * points a lower one took out. */
      const int gone = timing_decimate(curve, n, ratio);
      if (gone > 0 && !motion_path_timing_curve_set(*C.document, t, frame, curve)) {
        return OpStatus::Cancelled;
      }
      C.wm->path_timing_point = -1;
      C.wm->path_timing_picks.clear();
      const std::string count = std::to_string(gone) + " of " + std::to_string(inside) +
                                (inside == 1 ? " point" : " points") + " removed";
      op_note(count);
      report(ReportType::Info, "Decimate: " + count);
      return OpStatus::Finished;
    };
    ot.props = {op_float_property("ratio", "Ratio",
                                  "The share of the curve's points to keep: 1 keeps them all",
                                  "0.5", 0.0f, 1.0f, 0.01f)};
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.timing_select";
    ot.name = "Select Timing Points";
    ot.description = "Pick timing curve points or handles";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [timing_curve_of](Context &C) {
      WindowManager &wm = *C.wm;
      MotionPathTarget t;
      int frame = 0, start = 0, n = 0;
      TimingCurve curve;
      const bool given = op_has_arg(C, "frame") || op_has_arg(C, "layer") || op_has_arg(C, "bone") ||
                         op_has_arg(C, "point") || op_has_arg(C, "drawing") || op_has_arg(C, "channel");
      if (given) {
        if (!timing_curve_of(C, t, frame, curve, &start, &n)) {
          return OpStatus::Cancelled;
        }
      }
      else {
        animation_sync(*C.document);
        t = wm.path_graph_target;
        frame = wm.path_graph_end - 1;
        if (!motion_path_timing_curve(*C.document, t, frame, curve, &start, &n)) {
          report(ReportType::Warning, "Over the Path Timing graph only");
          return OpStatus::Cancelled;
        }
        if (curve.empty()) {
          curve = timing_even();
        }
      }
      const std::string action = op_arg(C, "action", "");
      if (!action.empty() && action != "ALL" && action != "NONE") {
        report(ReportType::Warning, "action= is ALL or NONE");
        return OpStatus::Cancelled;
      }
      const std::string part_id = op_arg(C, "part", "POINT");
      if (part_id != "POINT" && part_id != "IN" && part_id != "OUT") {
        report(ReportType::Warning, "part= is POINT, IN or OUT");
        return OpStatus::Cancelled;
      }
      const std::string mode = op_arg(C, "mode", "SET");
      if (mode != "SET" && mode != "ADD" && mode != "SUB") {
        report(ReportType::Warning, "mode= is SET, ADD or SUB");
        return OpStatus::Cancelled;
      }
      float box[4];
      bool has_box = false;
      if (op_has_arg(C, "box")) {
        const std::string text = op_arg(C, "box");
        const char *at = text.data(), *end = text.data() + text.size();
        int read = 0;
        for (; read < 4; read++) {
          const std::from_chars_result r = number_from_text(at, end, box[read]);
          if (r.ec != std::errc()) {
            break;
          }
          at = r.ptr;
          if (read < 3) {
            if (at == end || *at != ',') {
              break;
            }
            at++;
          }
        }
        has_box = read == 4 && at == end;
        if (!has_box) {
          report(ReportType::Warning, "box= is \"x0,y0,x1,y1\"");
          return OpStatus::Cancelled;
        }
      }
      const int index = op_arg_int(C, "index", -1);
      if (action.empty() && !has_box && (index < 0 || size_t(index) >= curve.points.size())) {
        report(ReportType::Warning,
               "index= is one of the curve's points, 0 to " + std::to_string(curve.points.size() - 1));
        return OpStatus::Cancelled;
      }
      timing_select_apply(wm, t, start + n, curve, action, index, part_id == "IN" ? -1 : part_id == "OUT" ? 1 : 0,
                          op_arg_bool(C, "extend"), has_box ? box : nullptr, mode);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  for (const bool all : {true, false}) {
    OperatorType ot;
    ot.idname = all ? "anim.timing_select_all" : "anim.timing_deselect_all";
    ot.name = all ? "Select All Timing Points" : "Deselect All Timing Points";
    ot.description = all ? "Select every timing curve point (A)" : "Deselect every timing curve point (Alt A)";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) {
      return C.document && C.wm && C.wm->path_graph_hovered && !C.wm->tool_settings.path_graph_sculpt;
    };
    ot.exec = [all](Context &C) {
      WindowManager &wm = *C.wm;
      animation_sync(*C.document);
      TimingCurve curve;
      int start = 0, n = 0;
      if (!motion_path_timing_curve(*C.document, wm.path_graph_target, wm.path_graph_end - 1, curve, &start, &n)) {
        return OpStatus::Cancelled;
      }
      if (curve.empty()) {
        curve = timing_even();
      }
      timing_select_apply(wm, wm.path_graph_target, start + n, curve, all ? "ALL" : "NONE", -1, 0, false, nullptr,
                          "SET");
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.timing_transform";
    ot.name = "Transform Timing Points";
    ot.description = "Move, turn or scale the picked timing curve points (G R S)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [](Context &C) {
      const std::string mode = op_arg(C, "mode", "MOVE");
      if (mode != "MOVE" && mode != "ROTATE" && mode != "SCALE") {
        report(ReportType::Warning, "mode= is MOVE, ROTATE or SCALE");
        return OpStatus::Cancelled;
      }
      const std::string axis = op_arg(C, "axis", "");
      if (!axis.empty() && axis != "X" && axis != "Y") {
        report(ReportType::Warning, "axis= is X or Y");
        return OpStatus::Cancelled;
      }
      MotionPathTarget t;
      int frame = 0, n = 0;
      TimingCurve curve;
      std::vector<TimingPick> picks;
      if (!timing_picked(C, t, frame, curve, n, picks)) {
        return OpStatus::Cancelled;
      }
      const float aspect = std::max(op_arg_float(C, "aspect", float(n)), 1e-3f);
      const float f = op_arg_float(C, "factor", 1.0f);
      const float2 factor{axis == "Y" ? 1.0f : f, axis == "X" ? 1.0f : f};
      const float2 offset{op_arg_float(C, "x", 0.0f) / float(std::max(n, 1)), op_arg_float(C, "y", 0.0f)};
      timing_transform(curve, picks, mode == "MOVE" ? 'G' : mode == "ROTATE" ? 'R' : 'S', offset,
                       op_arg_float(C, "angle", 0.0f) * 3.14159265f / 180.0f, factor, n, aspect);
      if (!motion_path_timing_curve_set(*C.document, t, frame, curve)) {
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.timing_handles_type";
    ot.name = "Timing Handle Type";
    ot.description = "Set the picked timing curve points' handle type (V)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [](Context &C) {
      const std::string type = op_arg(C, "type", "ALIGNED");
      if (type != "ALIGNED" && type != "BROKEN" && type != "FLAT") {
        report(ReportType::Warning, "type= is ALIGNED, BROKEN or FLAT");
        return OpStatus::Cancelled;
      }
      MotionPathTarget t;
      int frame = 0, n = 0;
      TimingCurve curve;
      std::vector<TimingPick> picks;
      if (!timing_picked(C, t, frame, curve, n, picks)) {
        return OpStatus::Cancelled;
      }
      std::vector<int> points;
      for (const TimingPick &k : picks) {
        if (std::find(points.begin(), points.end(), k.point) == points.end()) {
          points.push_back(k.point);
        }
      }
      timing_handles_type(curve, points,
                          type == "ALIGNED"  ? TimingHandles::Aligned
                          : type == "BROKEN" ? TimingHandles::Broken
                                             : TimingHandles::Flat,
                          n, std::max(op_arg_float(C, "aspect", float(n)), 1e-3f));
      if (!motion_path_timing_curve_set(*C.document, t, frame, curve)) {
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  for (const char kind : {'G', 'R', 'S'}) {
    OperatorType ot;
    ot.idname = kind == 'G' ? "anim.timing_grab" : kind == 'R' ? "anim.timing_rotate" : "anim.timing_scale";
    ot.name = kind == 'G' ? "Move Timing Points" : kind == 'R' ? "Rotate Timing Handles" : "Scale Timing Points";
    ot.description = kind == 'G'   ? "Move the picked timing points with the mouse (G); Ctrl snaps"
                     : kind == 'R' ? "Turn the picked timing points' handles with the mouse (R); Ctrl snaps"
                                   : "Scale the picked timing points with the mouse (S); Ctrl snaps";
    ot.flag = 0;
    ot.poll = timing_picks_here;
    ot.exec = [kind](Context &C) {
      C.wm->path_graph_transform_request = kind;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.timing_handles_menu";
    ot.name = "Timing Handle Type Menu";
    ot.description = "Timing curve handle types menu (V)";
    ot.flag = 0;
    ot.poll = timing_picks_here;
    ot.exec = [](Context &C) {
      C.wm->menu_request = "timing_handles";
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.timing_sculpt";
    ot.name = "Sculpt Timing";
    ot.description = "Sculpt the timing curve with a brush stroke";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [timing_curve_of](Context &C) {
      const std::string brush_id = op_arg(C, "brush", "GRAB");
      if (brush_id != "GRAB" && brush_id != "SMOOTH") {
        report(ReportType::Warning, "brush= is GRAB or SMOOTH");
        return OpStatus::Cancelled;
      }
      const TimingBrush brush = brush_id == "GRAB" ? TimingBrush::Grab : TimingBrush::Smooth;
      MotionPathTarget t;
      int frame = 0, start = 0, n = 0;
      TimingCurve curve;
      if (!timing_curve_of(C, t, frame, curve, &start, &n)) {
        return OpStatus::Cancelled;
      }
      const std::vector<float2> path = timing_stroke_parse(op_arg(C, "path"), float(start));
      if (path.empty()) {
        report(ReportType::Warning, "path= is the stroke's places, \"frame,along;frame,along\"");
        return OpStatus::Cancelled;
      }
      const ToolSettings &ts = C.wm->tool_settings;
      const int b = int(brush);
      const TimingCurve sculpted = timing_sculpt(
          curve, n, brush, path, std::max(op_arg_float(C, "radius", ts.path_timing_radius[b]), 0.01f),
          std::clamp(op_arg_float(C, "strength", ts.path_timing_strength[b]), 0.0f, 1.0f),
          std::max(op_arg_float(C, "aspect", float(n)), 1e-3f),
          op_has_arg(C, "lock_x") ? op_arg_bool(C, "lock_x") : ts.path_timing_lock_x,
          op_has_arg(C, "dyntopo") ? op_arg_bool(C, "dyntopo") : ts.path_timing_dyntopo);
      /* A stroke that moved nothing (a click, no strength, off the curve) is no edit: the stretch keeps its shape. */
      if (sculpted == curve || (curve.empty() && sculpted == timing_even())) {
        return OpStatus::Cancelled;
      }
      if (!motion_path_timing_curve_set(*C.document, t, frame, sculpted)) {
        return OpStatus::Cancelled;
      }
      if (sculpted.points.size() != curve.points.size()) {
        C.wm->path_timing_picks.clear();
        C.wm->path_timing_point = -1;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.timing_graph_set";
    ot.name = "Set Path Timing Graph";
    ot.description = "Set the Path Timing graph's mode and brush";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.wm != nullptr; };
    ot.exec = [](Context &C) {
      ToolSettings &ts = C.wm->tool_settings;
      if (op_has_arg(C, "mode")) {
        const std::string mode = op_arg(C, "mode");
        if (mode != "EDIT" && mode != "SCULPT") {
          report(ReportType::Warning, "mode= is EDIT or SCULPT");
          return OpStatus::Cancelled;
        }
        ts.path_graph_sculpt = mode == "SCULPT";
      }
      if (op_has_arg(C, "brush")) {
        const std::string brush = op_arg(C, "brush");
        if (brush != "GRAB" && brush != "SMOOTH") {
          report(ReportType::Warning, "brush= is GRAB or SMOOTH");
          return OpStatus::Cancelled;
        }
        ts.path_timing_brush = brush == "GRAB" ? TimingBrush::Grab : TimingBrush::Smooth;
      }
      const int b = int(ts.path_timing_brush);
      if (op_has_arg(C, "radius")) {
        ts.path_timing_radius[b] = std::clamp(op_arg_float(C, "radius", ts.path_timing_radius[b]), 0.1f, 500.0f);
      }
      if (op_has_arg(C, "strength")) {
        ts.path_timing_strength[b] = std::clamp(op_arg_float(C, "strength", ts.path_timing_strength[b]), 0.0f, 1.0f);
      }
      if (op_has_arg(C, "lock_x")) {
        ts.path_timing_lock_x = op_arg_bool(C, "lock_x");
      }
      if (op_has_arg(C, "dyntopo")) {
        ts.path_timing_dyntopo = op_arg_bool(C, "dyntopo");
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.timing_radius_adjust";
    ot.name = "Adjust Timing Brush Radius";
    ot.description = "Size the Path Timing graph's Sculpt brush with the mouse (F)";
    ot.flag = 0;
    ot.poll = [](Context &C) { return C.wm && C.wm->tool_settings.path_graph_sculpt; };
    ot.exec = [](Context &C) {
      C.wm->path_graph_resize_request = true;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_key_interp";
    ot.name = "Path Key Interpolation";
    ot.description = "Set the interpolation of a key in the timing chart";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets, true)) {
        return OpStatus::Cancelled;
      }
      animation_record(doc);
      bool ok = true;
      std::string what;
      const int frame = op_arg_int(C, "frame", doc.frame_current);
      const int count = motion_path_key_settings(doc, targets.front(), frame,
                                                 [&](KeySettings &s) { ok &= interp_args_apply(C, s, &what); });
      if (!ok) {
        return OpStatus::Cancelled;
      }
      if (count == 0) {
        report(ReportType::Warning, "No key on frame " + std::to_string(frame));
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      /* The frame shown takes the place its new interpolation gives it. */
      animation_evaluate(doc, doc.frame_current);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_key_delete";
    ot.name = "Delete Path Key";
    ot.description = "Delete a path's key on a frame";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets, true)) {
        return OpStatus::Cancelled;
      }
      animation_record(doc);
      const int frame = op_arg_int(C, "frame", doc.frame_current);
      if (motion_path_key_delete(doc, targets.front(), frame) == 0) {
        report(ReportType::Warning, "No key on frame " + std::to_string(frame));
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      animation_evaluate(doc, doc.frame_current);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_timing_blend";
    ot.name = "Blend Timing";
    ot.description = "Even out the spacing around a frame (Shift click or drag)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      ToolSettings &ts = C.wm->tool_settings;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets, true)) {
        return OpStatus::Cancelled;
      }
      /* Each setting given is kept for the next click; each left out is the last one's (and shown as used). */
      ts.path_blend_smoothing = std::clamp(op_arg_float(C, "smoothing", ts.path_blend_smoothing), 0.0f, 1.0f);
      ts.path_blend_repeat = std::clamp(op_arg_int(C, "repeat", ts.path_blend_repeat), 1, 100);
      ts.path_blend_radius = std::clamp(op_arg_float(C, "radius", ts.path_blend_radius), 0.0f, 100.0f);
      op_arg_used(C, "smoothing", std::to_string(ts.path_blend_smoothing));
      op_arg_used(C, "repeat", std::to_string(ts.path_blend_repeat));
      op_arg_used(C, "radius", std::to_string(ts.path_blend_radius));
      animation_sync(doc);
      /* A Shift drag's stroke gives its frames, a blend on each in turn; a click one frame. */
      std::vector<int> frames = path_frames_parse(op_arg(C, "frames"));
      if (frames.empty()) {
        frames.push_back(op_arg_int(C, "frame", doc.frame_current));
      }
      if (motion_path_timing_blend_stroke(doc, targets.front(), frames, ts.path_blend_smoothing,
                                          ts.path_blend_repeat, ts.path_blend_radius) == 0)
      {
        report(ReportType::Warning, "No dots between keys there");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    ot.props = {op_float_property("smoothing", "Smoothing", "How far each dot moves toward the midpoint of its "
                                  "neighbours each time", "0.5", 0.0f, 1.0f, 0.01f),
                op_float_property("repeat", "Repeat", "How many times", "1", 1.0f, 100.0f, 1.0f),
                op_float_property("radius", "Radius", "How many frames either side of the click it reaches", "3",
                                  0.0f, 100.0f, 0.1f)};
    ot.props[1].kind = OpProperty::Kind::Int;
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_dot_speed";
    ot.name = "Path Dot Speed";
    ot.description = "Set a dot's speed, the rest of its stretch making up the time";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets, true)) {
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      if (!motion_path_dot_speed_set(doc, targets.front(), op_arg_int(C, "frame", doc.frame_current),
                                     op_arg_float(C, "speed", 1.0f)))
      {
        report(ReportType::Warning, "Only between keys");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_timing_step";
    ot.name = "Previous/Next Stretch";
    ot.description = "Show the next or previous stretch in Path Timing";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      WindowManager &wm = *C.wm;
      MotionPathTarget t;
      MotionPathStretch shown;
      MotionPathPicks picks;
      if (!motion_path_timing_shown(C, t, shown, &picks)) {
        return OpStatus::Cancelled;
      }
      const int step = op_arg_int(C, "step", 1) < 0 ? -1 : 1;
      if (picks.spans > 1) {
        /* Shown one by one, round and round; what is picked stays. */
        const int n = int(picks.stretches.size());
        const MotionPathPickedStretch &p = picks.stretches[size_t(((picks.shown + step) % n + n) % n)];
        wm.path_timing_target = p.target;
        wm.path_timing_end = p.end;
        wm.path_timing_stepped = false;
        wm.path_timing_frame = doc.frame_current;
        return OpStatus::Finished;
      }
      const std::vector<MotionPathStretch> stretches = motion_path_stretches(doc, t);
      for (size_t i = 0; i < stretches.size(); i++) {
        const int j = int(i) + step;
        if (stretches[i].end != shown.end || j < 0 || j >= int(stretches.size())) {
          continue;
        }
        const MotionPathStretch &next = stretches[size_t(j)];
        if (picks.spans == 1) {
          /* Kept in step with the rest: the stretch beside is picked, at its middle (a dot), else its end key. */
          const int frame = next.end - next.start >= 2 ? (next.start + next.end) / 2 : next.end;
          motion_path_pick_at(C, {t}, frame, false);
          return OpStatus::Finished;
        }
        wm.path_timing_target = t;
        wm.path_timing_end = next.end;
        wm.path_timing_stepped = true;
        wm.path_timing_frame = doc.frame_current;
        return OpStatus::Finished;
      }
      return OpStatus::Cancelled;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_scale_spacing";
    ot.name = "Scale Path Spacing";
    ot.description = "Scale the timing around a frame (Alt S)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr && C.wm != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const ToolSettings &ts = C.wm->tool_settings;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets, true)) {
        return OpStatus::Cancelled;
      }
      PathSlide slide;
      /* Soft unless told otherwise, whatever O says (as Alt S is). */
      slide.proportional = op_has_arg(C, "proportional") ? op_arg_bool(C, "proportional") : true;
      slide.size = std::max(op_arg_float(C, "size", ts.path_proportional_size), 1.0f);
      slide.falloff = ts.proportional_falloff;
      if (op_has_arg(C, "falloff") && !proportional_falloff_from_identifier(op_arg(C, "falloff"), &slide.falloff)) {
        report(ReportType::Error, "Unknown falloff '" + op_arg(C, "falloff") + "'");
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      /* Around frame=, or else around each dot and key selected. */
      std::vector<std::pair<MotionPathTarget, int>> pivots;
      if (op_has_arg(C, "frame")) {
        pivots.push_back({targets.front(), op_arg_int(C, "frame", doc.frame_current)});
      }
      else {
        pivots = path_selection(C);
      }
      int changed = 0;
      for (const auto &[t, f] : pivots) {
        changed += motion_path_scale_spacing(doc, t, f, op_arg_float(C, "factor", 1.0f), slide);
      }
      if (changed == 0)
      {
        report(ReportType::Warning, "No moving stretch there to scale");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_scale_spacing_modal";
    ot.name = "Scale Path Spacing";
    ot.description = "Scale the timing around the selected dots and keys (Alt S)";
    ot.flag = 0;
    ot.poll = [](Context &C) {
      return path_edit_poll(C) && (!motion_path_dots_on_paths(*C.wm).empty() || !path_selected_keys(C).empty());
    };
    ot.exec = [](Context &C) {
      C.wm->path_scale_request = true;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.timeline_scale_spacing_modal";
    ot.name = "Scale Path Spacing";
    ot.description = "Scale the timing around the picked ticks and keys (Alt S)";
    ot.flag = 0;
    ot.poll = [](Context &C) {
      return C.document && C.wm && motion_paths_shown(C) && !path_selection(C).empty();
    };
    ot.exec = [](Context &C) {
      C.wm->path_chart_scale_request = true;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  for (const char kind : {'G', 'R', 'S'}) {
    OperatorType ot;
    ot.idname = kind == 'G' ? "anim.motion_path_keys_grab" : kind == 'R' ? "anim.motion_path_keys_rotate"
                                                                         : "anim.motion_path_keys_scale";
    ot.name = kind == 'G' ? "Move Path Keys" : kind == 'R' ? "Rotate Path Keys" : "Scale Path Keys";
    ot.description = kind == 'G'   ? "Move the selected path keys with the mouse (G)"
                     : kind == 'R' ? "Turn the selected path keys or their handles with the mouse (R)"
                                   : "Scale the selected path keys or their handles with the mouse (S)";
    ot.flag = 0;
    ot.poll = [](Context &C) {
      return path_shape_poll(C) && (path_handles_picked(C) || !path_selected_keys(C).empty());
    };
    ot.exec = [kind](Context &C) {
      C.wm->path_keys_request = kind;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_keys_transform";
    ot.name = "Transform Path Keys";
    ot.description = "Move, turn or scale the selected path keys";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const std::string kind = op_arg(C, "kind");
      if (kind != "G" && kind != "R" && kind != "S") {
        report(ReportType::Error, "kind= is G, R or S");
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      std::vector<MotionPathTarget> moved;
      for (const auto &[t, f] : path_selected_keys(C)) {
        moved.push_back(t);
      }
      for (const MotionPathHandlePick &p : C.wm->path_handle_picks) {
        moved.push_back(p.target);
      }
      if (path_edit_refused(doc, moved)) {
        return OpStatus::Cancelled;
      }
      path_edit_prepare(doc, motion_path_targets(C));
      const float2 offset{op_arg_float(C, "x", 0.0f), op_arg_float(C, "y", 0.0f)};
      /* Path handles picked: they alone, each about its key; control points picked with keys: together, about the
       * middle of them all. */
      std::vector<MotionPathHandlePick> picks;
      for (const MotionPathHandlePick &p : C.wm->path_handle_picks) {
        if (motion_path_pick_valid(doc, p)) {
          picks.push_back(p);
        }
      }
      const int changed = motion_path_picks_transform(doc, path_selected_keys(C), picks, kind[0], offset,
                                                      op_arg_float(C, "angle", 0.0f), op_arg_float(C, "factor", 1.0f));
      if (changed == 0) {
        report(ReportType::Info, "No keys selected on the paths");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_handles_type";
    ot.name = "Set Path Handle Type";
    ot.description = "Set the selected keys' path handles: Auto, Aligned or Broken";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      PathHandles mode;
      if (!path_handles_from_identifier(op_arg(C, "mode"), &mode)) {
        report(ReportType::Error, "mode= is AUTO, ALIGNED or BROKEN");
        return OpStatus::Cancelled;
      }
      animation_sync(*C.document);
      const bool fitted = ik_fk_prepare_picked(C, *C.document);
      /* Path handles picked: their keys; only control points picked (with keys): the keys selected. */
      const bool handles = path_handles_picked(C) && !motion_path_picks_with_keys(C.wm->path_handle_picks);
      if ((handles ? motion_path_handles_type_at(*C.document, C.wm->path_handle_picks, mode)
                   : motion_path_handles_type(*C.document, motion_path_targets(C), mode)) == 0 &&
          !fitted)
      {
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_use_handles";
    ot.name = "Use Handles";
    ot.description = "Turn Use Handles on or off for the picked stretches";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      animation_sync(doc);
      const std::vector<MotionPathTarget> targets = motion_path_targets(C);
      const std::vector<MotionPathPickedStretch> picked = motion_path_picks(C).stretches;
      int on_now = 0, locked = 0;
      const int count = motion_path_use_handles_count(doc, targets, picked, &on_now, &locked);
      if (count == 0) {
        report(ReportType::Info, "No keys or stretches picked on the paths");
        return OpStatus::Cancelled;
      }
      const std::string arg = op_arg(C, "on");
      const bool on = arg.empty() ? on_now < count : op_arg_bool(C, "on");
      /* On, an FK IK path's stretches there start from the arcs they showed (their handles then on already). */
      const bool fitted = on && ik_fk_prepare_picked(C, doc);
      if (motion_path_use_handles(doc, targets, picked, on) == 0 && !fitted) {
        if (!on && locked > 0) {
          report(ReportType::Info, "Stretches with control points keep Use Handles on");
        }
        return OpStatus::Cancelled;
      }
      if (fitted) {
        animation_evaluate(doc, doc.frame_current);
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_handles_menu";
    ot.name = "Path Handle Type";
    ot.description = "Handle types menu for the selected path keys (V)";
    ot.flag = 0;
    ot.poll = [](Context &C) { return path_shape_poll(C) && (path_handles_picked(C) || !path_selected_keys(C).empty()); };
    ot.exec = [](Context &C) {
      C.wm->menu_request = "motion_path_handles";
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_keys_delete";
    ot.name = "Delete Path Keys";
    ot.description = "Delete the selected path keys (X); the setup frame's stay";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return path_shape_poll(C) && !path_selected_keys(C).empty(); };
    ot.exec = [](Context &C) {
      animation_record(*C.document);
      if (motion_path_keys_delete(*C.document, motion_path_targets(C)) == 0) {
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_key_add";
    ot.name = "Add Motion Path Key";
    ot.description = "Key a path on a frame where it is now (Alt click)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_targets(C, targets) || targets_keyless(doc, targets)) {
        return OpStatus::Cancelled;
      }
      if (path_edit_refused(doc, {targets.front()})) {
        return OpStatus::Cancelled;
      }
      path_edit_prepare(doc, targets);
      int frame = op_arg_int(C, "frame", doc.frame_current);
      /* Never past the last frame a scene can have (frame_end's most): the path would run on to it. */
      if (frame < 1 || frame > 1048574) {
        report(ReportType::Error, "frame is 1 to 1048574 (the setup frame has its own key)");
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      KeyType type = KeyType::Breakdown;
      if (op_has_arg(C, "type") && !key_type_from_identifier(op_arg(C, "type"), &type)) {
        report(ReportType::Error, "type is KEYFRAME or BREAKDOWN");
        return OpStatus::Cancelled;
      }
      if (!motion_path_key_add(doc, targets.front(), frame, type, &frame)) {
        report(ReportType::Info, "A key is there already");
        return OpStatus::Cancelled;
      }
      motion_path_key_type_set(doc, targets.front(), frame, type);
      timeline_keys_deselect(doc);
      C.wm->path_dots.clear();
      layers_select_keys(motion_path_key_layers(doc, targets.front()), frame, frame, true,
                         motion_path_key_filter(doc, targets.front()));
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_copy";
    ot.name = "Copy Path";
    ot.description = "Copy a path, or its picked keys, to paste onto another";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = op_path_target_poll;
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<MotionPathTarget> targets;
      if (!op_path_target(C, targets)) {
        return OpStatus::Cancelled;
      }
      animation_sync(doc);
      std::string why;
      if (!motion_path_copy(doc, targets.front(), &why)) {
        report(ReportType::Warning, why);
        return OpStatus::Cancelled;
      }
      report(ReportType::Info, "Copied the path of " + motion_path_copied_label());
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.motion_path_paste";
    ot.name = "Paste Path";
    ot.description = "Paste the copied path, its shape or its timing onto another";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = op_path_target_poll;
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const std::string how_text = op_arg(C, "how", "WHOLE");
      PathPaste how = PathPaste::Whole;
      if (how_text == "SHAPE") {
        how = PathPaste::Shape;
      }
      else if (how_text == "TIMING") {
        how = PathPaste::Timing;
      }
      else if (how_text != "WHOLE") {
        report(ReportType::Error, "how is WHOLE, SHAPE or TIMING");
        return OpStatus::Cancelled;
      }
      std::vector<MotionPathTarget> targets;
      if (!op_path_target(C, targets)) {
        return OpStatus::Cancelled;
      }
      /* A path clicked among those traced: all of them, a paste going onto everything picked. */
      const std::vector<MotionPathTarget> traced = motion_path_targets(C);
      if (std::any_of(traced.begin(), traced.end(), [&](const MotionPathTarget &t) { return t.same(targets[0]); })) {
        targets = traced;
      }
      animation_sync(doc);
      int set = 0;
      std::string why;
      for (const MotionPathTarget &t : targets) {
        if (motion_path_paste_allowed(doc, t, how, &why)) {
          set += motion_path_paste(doc, t, how, op_arg_bool(C, "flipped"));
        }
      }
      if (set == 0) {
        report(ReportType::Warning, why.empty() ? std::string("Nothing to paste onto") : why);
        return OpStatus::Cancelled;
      }
      animation_evaluate(doc, doc.frame_current);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  for (const char *idname :
       {"anim.motion_path_control_add",
        "anim.motion_path_control_move",
        "anim.motion_path_control_handle_move",
        "anim.motion_path_move",
        "anim.motion_path_breakdown",
        "anim.motion_path_stretch_reset",
        "anim.motion_path_handle",
        "anim.motion_path_slide",
        "anim.motion_path_stretch_shape",
        "anim.motion_path_key_interp",
        "anim.motion_path_key_delete",
        "anim.motion_path_key_add",
        "anim.motion_path_timing_blend",
        "anim.motion_path_dot_speed",
        "anim.motion_path_paste",
        "anim.timing_interpolation_paste",
        "anim.timing_point_move",
        "anim.timing_handle_move",
        "anim.timing_point_add",
        "anim.timing_point_delete",
        "anim.timing_decimate",
        "anim.timing_transform",
        "anim.timing_handles_type",
        "anim.timing_sculpt"})
  {
    path_edit_leaves_locked(idname, PathEdit::One);
  }
  for (const char *idname : {"anim.motion_path_smooth_arc", "anim.motion_path_stroke"}) {
    path_edit_leaves_locked(idname, PathEdit::Every);
  }
  for (const char *idname :
       {"anim.motion_path_handles_reset",
        "anim.motion_path_controls_align",
        "anim.motion_path_straighten",
        "anim.motion_path_key_to_control",
        "anim.motion_path_control_to_key",
        "anim.motion_path_handles_auto",
        "anim.motion_path_dots_slide",
        "anim.motion_path_dots_grab",
        "anim.motion_path_even_spacing",
        "anim.motion_path_scale_spacing",
        "anim.motion_path_scale_spacing_modal",
        "anim.timeline_scale_spacing_modal",
        "anim.motion_path_keys_grab",
        "anim.motion_path_keys_rotate",
        "anim.motion_path_keys_scale",
        "anim.motion_path_keys_transform",
        "anim.motion_path_handles_type",
        "anim.motion_path_use_handles",
        "anim.motion_path_keys_delete"})
  {
    path_edit_leaves_locked(idname, PathEdit::Picked);
  }
  for (const char *idname :
       {"anim.motion_path_control_add",
        "anim.motion_path_move",
        "anim.motion_path_breakdown",
        "anim.motion_path_smooth_arc",
        "anim.motion_path_handle",
        "anim.motion_path_handles_auto",
        "anim.motion_path_stroke",
        "anim.motion_path_slide",
        "anim.motion_path_dots_slide",
        "anim.motion_path_keys_transform",
        "anim.motion_path_handles_type",
        "anim.motion_path_use_handles",
        "anim.motion_path_key_add"})
  {
    refused_puts_paths_back(idname);
  }
}

}  // namespace oanim
