/* Keyframe operators: I and Alt I, and jumping between keys. */

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <map>
#include <memory>
#include <set>

#include "anim/switch.hh"
#include "anim/animation.hh"
#include "anim/drivers.hh"
#include "anim/edit_pose.hh"
#include "anim/bone_family.hh"
#include "anim/controller.hh"
#include "anim/keep_poses.hh"
#include "anim/motion_path.hh"
#include "assets/asset_library.hh"
#include "core/log.hh"
#include "data/bones.hh"
#include "data/camera.hh"
#include "data/document.hh"
#include "data/media_layer.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "wm/context.hh"

namespace oanim {

/* The bone layer of action `name`: `layer` when given (the action menu lists the bone layers around the active layer too),
 * else the one being edited if it's that action, else the active layer's. */
static Layer *named_action_owner(Context &C, const std::string &name)
{
  Document &doc = *C.document;
  if (op_has_arg(C, "layer")) {
    return layer_find(doc, std::strtoull(op_arg(C, "layer").c_str(), nullptr, 10));
  }
  return !doc.action.empty() && doc.action == name ? layer_find(doc, doc.action_layer) : action_owner(doc, doc.active_layer);
}

std::vector<Layer *> keyed_layers(Context &C)
{
  std::vector<Layer *> layers;
  if (!C.document) {
    return layers;
  }
  Document &doc = *C.document;
  for (const Layer *layer : document_layers_flat(doc)) {
    if ((layer->id == doc.active_layer || layer->selected) && !layer->locked && layer_keys_editable(doc, layer->id)) {
      layers.push_back(layer_find(doc, layer->id));
    }
  }
  return layers;
}

/* The layers inside `group` keyed with it while it has Edit Descendants on: every one, however deep,
 * that shows and isn't locked (nor inside a hidden group). */
/* "a, b,c" as its parts, trimmed, empty ones left out. */
static std::vector<std::string> split_list(const std::string &text)
{
  std::vector<std::string> parts;
  size_t start = 0;
  while (start <= text.size()) {
    const size_t end = std::min(text.find(',', start), text.size());
    std::string part = text.substr(start, end - start);
    part.erase(0, part.find_first_not_of(" \t"));
    part.erase(part.find_last_not_of(" \t") + 1);
    if (!part.empty()) {
      parts.push_back(part);
    }
    start = end + 1;
  }
  return parts;
}

static std::vector<Layer *> group_descendants(Layer &group)
{
  std::vector<Layer *> found;
  if (!group.is_group() || !group.edit_descendants) {
    return found;
  }
  const auto walk = [&](auto &&self, Layer &parent) -> void {
    for (Layer &child : parent.children) {
      if (!child.shown()) {
        continue;
      }
      if (!child.locked) {
        found.push_back(&child);
      }
      self(self, child);
    }
  };
  walk(walk, group);
  return found;
}

/* What I and Alt I key: the picked layers and what picked groups with Edit Descendants hold. */
static std::vector<Layer *> keying_layers(Context &C)
{
  std::vector<Layer *> layers = keyed_layers(C);
  for (size_t i = 0, n = layers.size(); i < n; i++) {
    for (Layer *inside : group_descendants(*layers[i])) {
      if (std::find(layers.begin(), layers.end(), inside) == layers.end()) {
        layers.push_back(inside);
      }
    }
  }
  return layers;
}

/* The layers an operator's `layers` argument names (comma-separated ids) among those being
 * animated; all of them when it is empty. */
static std::vector<Layer *> op_layers(Context &C)
{
  std::vector<Layer *> all = timeline_layers(C);
  const std::string list = op_arg(C, "layers");
  if (list.empty()) {
    return all;
  }
  std::set<uint64_t> ids;
  size_t at = 0;
  while (at <= list.size()) {
    const size_t comma = std::min(list.find(',', at), list.size());
    const std::string part = list.substr(at, comma - at);
    if (!part.empty()) {
      ids.insert(std::strtoull(part.c_str(), nullptr, 10));
    }
    at = comma + 1;
  }
  std::erase_if(all, [&](const Layer *l) { return !ids.count(l->id); });
  return all;
}

const std::vector<uint64_t> &timeline_pinned_layer_ids(Context &C)
{
  /* Looking for pins visits every channel of every layer, tens of milliseconds on a big rig, and the timeline
   * asks every frame; pins only change through operators, which push undo, so the answer is kept until the
   * next change. */
  static const Document *pinned_doc = nullptr;
  static uint64_t pinned_changes = 0;
  static std::string pinned_action;
  static uint64_t pinned_action_layer = 0;
  static std::vector<uint64_t> pinned_ids;
  if (!C.document) {
    pinned_ids.clear();
    pinned_doc = nullptr;
    return pinned_ids;
  }
  const Document &doc = *C.document;
  if (!C.undo || pinned_doc != C.document || pinned_changes != C.undo->change_count() || pinned_action != doc.action ||
      pinned_action_layer != doc.action_layer)
  {
    const KeyFilter pins{KEY_ALL, false, "", true};
    pinned_ids.clear();
    pinned_action = doc.action;
    pinned_action_layer = doc.action_layer;
    for (const Layer *flat : document_layers_flat(*C.document)) {
      if (layer_keys_editable(doc, flat->id) && !layer_filtered_channels(*const_cast<Layer *>(flat), pins).empty()) {
        pinned_ids.push_back(flat->id);
      }
    }
    pinned_doc = C.document;
    pinned_changes = C.undo ? C.undo->change_count() : 0;
  }
  return pinned_ids;
}

/* A timeline row's channels as the row operators take them: layers' channels of kinds= (KeyKind bits), selected_only=
 * (only selected points' and bones'), picked_bones= (bones' only for the picked bones; with
 * picked_bones_or_all=, all of them in a layer with none picked), path= (one channel, or ending in
 * '.' those under it), pinned= (only pinned ones) and summary= (the Summary's: only what the rows shown hold). */
static KeyFilter op_key_filter(Context &C)
{
  KeyFilter filter;
  filter.kinds = uint32_t(op_arg_int(C, "kinds", int(KEY_ALL)));
  filter.selected_only = op_arg_bool(C, "selected_only");
  filter.picked_bones_only = op_arg_bool(C, "picked_bones");
  filter.picked_bones_or_all = op_arg_bool(C, "picked_bones_or_all");
  filter.point_layers = editable_layer_ids(*C.document);
  filter.path = op_arg(C, "path");
  filter.pinned_only = op_arg_bool(C, "pinned");
  if (op_has_arg(C, "pins_of")) {
    auto of = std::make_shared<std::set<uint64_t>>();
    const std::string list = op_arg(C, "pins_of");
    for (size_t at = 0; at < list.size();) {
      const size_t comma = std::min(list.find(',', at), list.size());
      of->insert(std::strtoull(list.substr(at, comma - at).c_str(), nullptr, 10));
      at = comma + 1;
    }
    filter.pins_of = std::move(of);
  }
  if (op_arg_bool(C, "summary")) {
    filter.channels = timeline_summary_channels(C);
  }
  return filter;
}

/* Leaves out the layers whose keys can't be edited now (outside the bone layer of the action being edited). */
static void keys_editable_only(const Document &doc, std::vector<Layer *> &layers)
{
  if (!doc.action.empty()) {
    std::erase_if(layers, [&](const Layer *l) {
      return l == &doc.camera || l == &doc.simulation || !layer_keys_editable(doc, l->id);
    });
  }
}

void timeline_hidden_keys_let_go(Context &C)
{
  const Document &doc = *C.document;
  const bool filtered = doc.timeline_show == TIMELINE_SHOW_CHANGED || !doc.timeline_search.empty() ||
                        (doc.timeline_kinds & TIMELINE_KIND_ALL) != TIMELINE_KIND_ALL;
  /* Only Selected: a bone's keys are listed while it is picked, or, locked, while none in its rig is. (A script may work
   * on any bone's.) */
  const bool picked_bones = doc.timeline_only_selected && !C.by_script;
  const std::vector<Layer *> layers = timeline_layers(C), rows = timeline_shown_layers(C);
  /* The layers here for their pinned channels alone: the rest of their keys have no row. */
  std::set<const Layer *> pins_of;
  if (!C.by_script) {
    std::copy_if(layers.begin(), layers.end(), std::inserter(pins_of, pins_of.end()),
                 [&](const Layer *l) { return std::find(rows.begin(), rows.end(), l) == rows.end(); });
  }
  if (!filtered && !picked_bones && pins_of.empty()) {
    return;
  }
  KeyFilter listed;
  if (filtered) {
    listed.channels = timeline_summary_channels(C);
  }
  std::set<const void *> shown;
  for (Layer *layer : layers) {
    const auto show = [&](const ChannelRef &ref) {
      shown.insert(ref.scalar ? static_cast<const void *>(ref.scalar) : static_cast<const void *>(ref.vector));
    };
    if (pins_of.contains(layer)) {
      for (const ChannelRef &ref : layer_filtered_channels(*layer, KeyFilter{KEY_ALL, false, "", true})) {
        show(ref);
      }
      continue;
    }
    std::vector<std::string> unlisted;
    for (const Bone &bone : layer->bones) {
      if (picked_bones && !timeline_bone_listed(*layer, bone)) {
        unlisted.push_back("bones[\"" + bone.name + "\"]");
      }
    }
    if (doc.timeline_lock && unlisted.size() == layer->bones.size()) {
      unlisted.clear();
    }
    for (const ChannelRef &ref : layer_filtered_channels(*layer, listed)) {
      if (std::none_of(unlisted.begin(), unlisted.end(), [&](const std::string &b) { return ref.path.rfind(b, 0) == 0; })) {
        show(ref);
      }
    }
    if (!unlisted.empty()) {
      for (const ChannelRef &ref : layer_filtered_channels(*layer, KeyFilter{KEY_ALL, false, "", true})) {
        show(ref); /* (Pinned, always listed.) */
      }
    }
  }
  layers_deselect_keys(layers, &shown);
}

/* `channels` (null: every one of `layers`) without those of the bones that have no row where others of their rig are picked and listed (pinned ones have
 * a row of their own). */
static std::shared_ptr<const std::set<const void *>> timeline_channels_without_unlisted(
    const std::vector<Layer *> &layers, const std::shared_ptr<const std::set<const void *>> &channels)
{
  const auto id = [](const ChannelRef &ref) {
    return ref.scalar ? static_cast<const void *>(ref.scalar) : static_cast<const void *>(ref.vector);
  };
  auto kept = channels ? std::make_shared<std::set<const void *>>(*channels) : std::make_shared<std::set<const void *>>();
  for (Layer *layer : layers) {
    if (!channels) {
      for (const ChannelRef &ref : layer_filtered_channels(*layer, KeyFilter())) {
        kept->insert(id(ref));
      }
    }
    std::vector<std::string> unlisted;
    for (const Bone &bone : layer->bones) {
      if (!timeline_bone_listed(*layer, bone)) {
        unlisted.push_back("bones[\"" + bone.name + "\"]");
      }
    }
    if (unlisted.empty() || unlisted.size() == layer->bones.size()) {
      continue;
    }
    for (const ChannelRef &ref : layer_filtered_channels(*layer, KeyFilter{KEY_ALL & ~uint32_t(KEY_POINTS)})) {
      if (!(ref.scalar ? ref.scalar->pinned : ref.vector->pinned) &&
          std::any_of(unlisted.begin(), unlisted.end(), [&](const std::string &b) { return ref.path.rfind(b, 0) == 0; }))
      {
        kept->erase(id(ref));
      }
    }
  }
  return kept;
}

/* timeline_layers for a tool that works on the picked keys: those not listed now (picked before another layer or bone
 * was) are let go of first. */
static std::vector<Layer *> timeline_picked_layers(Context &C)
{
  timeline_hidden_keys_let_go(C);
  return timeline_layers(C);
}

std::vector<Layer *> timeline_layers(Context &C)
{
  /* What the rows show, and the layers of pinned channels (listed under Pinned, whatever layer is
   * picked): key tools work on all of them. */
  std::vector<Layer *> layers = timeline_shown_layers(C);
  const auto pins = [](Layer &l) { return !layer_filtered_channels(l, KeyFilter{KEY_ALL, false, "", true}).empty(); };
  if (C.document) {
    for (const uint64_t id : timeline_pinned_layer_ids(C)) {
      Layer *l = layer_find(*C.document, id);
      if (l && !l->locked && std::find(layers.begin(), layers.end(), l) == layers.end()) {
        layers.push_back(l);
      }
    }
    for (Layer *own : {&document_simulation(*C.document), &document_camera(*C.document)}) {
      if (pins(*own) && std::find(layers.begin(), layers.end(), own) == layers.end()) {
        layers.push_back(own);
      }
    }
    keys_editable_only(*C.document, layers);
  }
  return layers;
}

/* What Only Selected shows: the layers picked in the Layers editor (the active one unless deselected there),
 * those whose points or bones are picked while they are being edited, and those with something picked on their
 * paths with the Motion Path tool (a key, dot or handle). Nothing picked, nothing shown. */
static std::vector<Layer *> timeline_selected_layers(Context &C)
{
  std::vector<Layer *> layers;
  Document &doc = *C.document;
  const std::shared_ptr<const std::set<uint64_t>> edited = editable_layer_ids(doc);
  const std::set<uint64_t> on_paths = motion_path_picked_owners(C).layers;
  /* The bone layers worked in from the active one: its sub bone groups' bones are picked from it too. */
  std::set<uint64_t> family;
  if (const Layer *active = layer_find(doc, doc.active_layer); active && active->is_bone_layer()) {
    for (const Layer *l : armature_family(doc, active->id)) {
      family.insert(l->id);
    }
  }
  for (const Layer *flat : document_layers_flat(doc)) {
    if (flat->locked) {
      continue;
    }
    const bool picked = flat->selected || (flat->id == doc.active_layer && doc.active_unpicked != flat->id);
    /* Points count in the layers being edited, bones in those and the active bone layer and its family (where they
     * are picked), as the timeline's red rows count them. */
    const bool edits = edited->contains(flat->id) || flat->id == doc.active_layer || family.contains(flat->id);
    const bool holds = (edited->contains(flat->id) &&
                        std::any_of(flat->drawing.points.begin(), flat->drawing.points.end(),
                                    [](const MeshPoint &p) { return p.selected; })) ||
                       (edits && std::any_of(flat->bones.begin(), flat->bones.end(), [](const Bone &b) {
                          return b.selected || b.select_head || b.select_tail;
                        }));
    if (picked || holds || on_paths.contains(flat->id)) {
      layers.push_back(layer_find(doc, flat->id));
    }
  }
  return layers;
}

static std::vector<Layer *> timeline_shown_layers_all(Context &C);

std::vector<Layer *> timeline_shown_layers(Context &C)
{
  std::vector<Layer *> layers = timeline_shown_layers_all(C);
  if (C.document) {
    keys_editable_only(*C.document, layers);
  }
  return layers;
}

static std::vector<Layer *> timeline_shown_layers_all(Context &C)
{
  std::vector<Layer *> picked = C.document && C.document->timeline_only_selected ? timeline_selected_layers(C)
                                                                                  : keyed_layers(C);
  if (C.document && C.document->timeline_lock) {
    /* Locked: the layers shown when it was turned on, whatever is picked now. */
    picked.clear();
    for (const uint64_t id : C.document->timeline_locked) {
      if (Layer *l = layer_find(*C.document, id); l && !l->locked) {
        picked.push_back(l);
      }
    }
  }
  std::vector<Layer *> layers;
  const auto add = [&](Layer *l) {
    if (std::find(layers.begin(), layers.end(), l) == layers.end()) {
      layers.push_back(l);
    }
  };
  /* A selected bone layer, or a group with Edit Descendants (whose drawings are edited with it), brings
   * the animated layers inside it, listed right after it, as a summary
   * of its children. */
  /* Whether a layer has keys, asked of every layer in a big group each frame (twice): kept until a key is set
   * or removed, the next change or another action (not every frame change: playing records nothing new). */
  static const Document *keys_doc = nullptr;
  static uint64_t keys_changes = 0;
  static uint64_t keys_generation = 0;
  static std::string keys_action;
  static std::map<uint64_t, bool> has_keys;
  if (C.document && (!C.undo || keys_doc != C.document || keys_changes != C.undo->change_count() ||
                     keys_generation != channel_keys_generation() || keys_action != C.document->action))
  {
    has_keys.clear();
    keys_doc = C.document;
    keys_changes = C.undo ? C.undo->change_count() : 0;
    keys_generation = channel_keys_generation();
    keys_action = C.document->action;
  }
  const auto keyed = [&](const Layer &l) {
    const auto [it, added] = has_keys.try_emplace(l.id, false);
    if (added) {
      it->second = layer_has_keys(l);
    }
    return it->second;
  };
  const auto add_inside = [&](auto &&self, Layer &group) -> void {
    for (Layer &child : group.children) {
      if (!child.locked && keyed(child)) {
        add(&child);
      }
      self(self, child);
    }
  };
  /* A group with Edit Descendants brings its animated layers (they are edited with it, as if picked). With Only
   * Selected, a bone layer's come only when picked themselves; off or locked, a
   * picked bone layer brings them too. */
  const bool sel_only = C.document && C.document->timeline_only_selected && !C.document->timeline_lock;
  for (Layer *l : picked) {
    add(l);
    if ((l->is_group() && l->edit_descendants) || (!sel_only && l->is_bone_layer())) {
      add_inside(add_inside, *l);
    }
  }
  /* Only Selected off: every animated layer, in the Layers editor's order. */
  if (C.document && !C.document->timeline_only_selected && !C.document->timeline_lock) {
    for (const Layer *flat : document_layers_flat(*C.document)) {
      Layer *l = layer_find(*C.document, flat->id);
      if (l && !l->locked && keyed(*l)) {
        add(l);
      }
    }
  }
  /* The switches a picked layer sits in, once keyed: picking a switch's drawing (which makes it the
   * active layer) shows the Switch row that keyed it. */
  if (C.document) {
    for (Layer *l : picked) {
      for (Layer *p = layer_parent(*C.document, l->id); p; p = layer_parent(*C.document, p->id)) {
        if (p->is_switch() && keyed(*p)) {
          add(p);
        }
        /* Linked by name: the group's keys are on its lead. */
        const SwitchLink *link = p->is_switch() ? switch_link_of(*C.document, *p) : nullptr;
        if (Layer *lead = link ? layer_find(*C.document, link->lead) : nullptr; lead && keyed(*lead)) {
          add(lead);
        }
      }
    }
  }
  /* Only Selected with nothing picked: no rows (Pinned aside, which the timeline adds itself). */
  if (C.document && C.document->timeline_only_selected && !C.document->timeline_lock && picked.empty() &&
      !document_camera(*C.document).selected)
  {
    return layers;
  }
  /* The document's animated gravity and wind (a Simulation row). */
  if (C.document && layer_has_keys(document_simulation(*C.document))) {
    add(&C.document->simulation);
  }
  /* The camera's keys, while it is picked or once it has any (a Camera row). */
  if (C.document) {
    Layer &camera = document_camera(*C.document);
    if (camera.selected || layer_has_keys(camera)) {
      add(&camera);
    }
  }
  return layers;
}

/* The number in the first "[n]" of `path` from `from` (-1 when there is none); `r_end`: just past it. */
static int path_index(const std::string &path, size_t from, size_t *r_end = nullptr)
{
  const size_t open = path.find('[', from);
  if (open == std::string::npos) {
    return -1;
  }
  const char *start = path.c_str() + open + 1;
  char *end = nullptr;
  const long n = std::strtol(start, &end, 10);
  if (end == start || *end != ']') {
    return -1;
  }
  if (r_end) {
    *r_end = size_t(end - path.c_str()) + 1;
  }
  return int(n);
}

static void anim_operator_add(const char *idname, const char *name, const char *description, unsigned flag,
                              std::function<OpStatus(Context &C)> exec, std::vector<OpProperty> props = {})
{
  OperatorType ot;
  ot.idname = idname;
  ot.name = name;
  ot.description = description;
  ot.flag = flag;
  ot.poll = [](Context &C) { return !keyed_layers(C).empty(); };
  ot.exec = std::move(exec);
  ot.props = std::move(props);
  operators().add(std::move(ot));
}

/* Ignore Bones, for Duplicate and Paste Keys: kept from the last time it was set, as an
 * operator's options are. */
static bool g_ignore_bones = false;

static bool ignore_bones_arg(Context &C)
{
  if (op_has_arg(C, "ignore_bones")) {
    g_ignore_bones = op_arg_bool(C, "ignore_bones");
  }
  op_arg_used(C, "ignore_bones", g_ignore_bones ? "1" : "0");
  return g_ignore_bones;
}

/* Keep Place, for Duplicate and Paste Keys: kept as Ignore Bones is. */
static bool g_keep_place = false;

static bool keep_place_arg(Context &C)
{
  if (op_has_arg(C, "keep_place")) {
    g_keep_place = op_arg_bool(C, "keep_place");
  }
  op_arg_used(C, "keep_place", g_keep_place ? "1" : "0");
  return g_keep_place;
}

static OpProperty keep_place_property()
{
  return op_bool_property("keep_place", "Keep Place",
                          "Copy the shape only, its centre keeping its place on the new frame",
                          "0");
}

static OpProperty ignore_bones_property()
{
  OpProperty p = op_bool_property(
      "ignore_bones", "Ignore Bones",
      "Keep each point where it showed, whatever the bones do on the new frame",
      "0");
  p.enabled = [](Context &C) {
    for (const Layer *l : timeline_layers(C)) {
      if (layer_bones_move_points(*C.document, *l)) {
        return true;
      }
    }
    return false;
  };
  p.disabled_why = "No bones move these layers' points";
  return p;
}

/* The next (dir > 0) or previous key frame of the layers being animated, or -1. */
static int key_frame_beside(Context &C, int dir)
{
  std::set<int> frames;
  for (Layer *layer : timeline_layers(C)) {
    for (const int f : layer_key_frames(*layer)) {
      frames.insert(f);
    }
  }
  const int now = document_frame(*C.document);
  if (dir > 0) {
    const auto it = frames.upper_bound(now);
    return it == frames.end() ? -1 : *it;
  }
  const auto it = frames.lower_bound(now);
  return it == frames.begin() ? -1 : *std::prev(it);
}

/* The settings an operator's arguments name, over `s`: only those given change. False (and a
 * report) for an unknown mode or strength. */
void keys_moved_report(int followed)
{
  if (followed > 0) {
    report(ReportType::Info, "Time Together: re-timed " + std::to_string(followed) + " channel" +
                                 (followed == 1 ? "" : "s") + " with it");
    channel_keys_changed();
  }
}

bool interp_args_apply(Context &C, KeySettings &r_settings, std::string *r_what)
{
  /* Worked out on a copy: an argument refused changes nothing. */
  KeySettings s = r_settings;
  if (op_has_arg(C, "interp")) {
    Interp interp;
    if (!interp_from_identifier(op_arg(C, "interp"), &interp)) {
      report(ReportType::Error, "Unknown interpolation '" + op_arg(C, "interp") + "'");
      return false;
    }
    s.interp = interp;
    *r_what = interp_name(interp);
  }
  if (op_has_arg(C, "type")) {
    KeyType type;
    if (!key_type_from_identifier(op_arg(C, "type"), &type)) {
      report(ReportType::Error, "Unknown key type '" + op_arg(C, "type") + "' (KEYFRAME or BREAKDOWN)");
      return false;
    }
    s.type = type;
    if (r_what->empty()) {
      *r_what = std::string("Key Type ") + key_type_name(type);
    }
  }
  if (op_has_arg(C, "ease")) {
    Ease ease;
    if (!ease_from_identifier(op_arg(C, "ease"), &ease)) {
      report(ReportType::Error, "Unknown ease strength '" + op_arg(C, "ease") + "'");
      return false;
    }
    s.ease = ease;
    if (r_what->empty()) {
      *r_what = std::string("Ease Strength ") + ease_name(ease);
    }
  }
  const auto number = [&](const char *name, auto &r_value) {
    if (op_has_arg(C, name)) {
      using T = std::decay_t<decltype(r_value)>;
      float v = op_arg_float(C, name, float(r_value));
      if constexpr (std::is_integral_v<T>) {
        /* Past what an int holds the cast is undefined. */
        v = std::clamp(v, -1e9f, 1e9f);
      }
      r_value = T(v);
      if (r_what->empty()) {
        *r_what = "Interpolation Settings";
      }
    }
  };
  number("hold", s.hold);
  number("interval", s.interval);
  number("overshoot", s.overshoot);
  number("elastic_amplitude", s.elastic_amplitude);
  number("elastic_period", s.elastic_period);
  number("noise_amplitude", s.noise_amplitude);
  number("noise_frequency", s.noise_frequency);
  number("cycle_back", s.cycle_back);
  if (op_has_arg(C, "bezier")) {
    /* "x1,y1,x2,y2"; giving the handles makes the keys Bezier. */
    BezierHandles h{};
    const std::string text = op_arg(C, "bezier");
    const char *at = text.c_str();
    int read = 0;
    for (; read < 4; read++) {
      char *end = nullptr;
      h[size_t(read)] = std::strtof(at, &end);
      if (end == at) {
        break;
      }
      at = end;
      while (*at == ',' || *at == ' ') {
        at++;
      }
    }
    if (read != 4) {
      report(ReportType::Error, "bezier takes four numbers: x1,y1,x2,y2");
      return false;
    }
    s.bezier = bezier_clamped(h);
    s.interp = Interp::Bezier;
    if (r_what->empty()) {
      *r_what = "Bezier Handles";
    }
  }
  s.hold = std::max(0, s.hold);
  s.interval = std::clamp(s.interval, 1, 3);
  s.cycle_back = std::max(0, s.cycle_back);
  s.elastic_period = std::max(0.02f, s.elastic_period);
  r_settings = s;
  return true;
}

/* The timing a timeline row holds with no motion path: its one channel's, or its whole drawing's. False, saying `r_why`,
 * for a row of several timings or one that only holds its values. */
static bool stretch_row_timing(const std::vector<Layer *> &layers, const KeyFilter &filter, MotionPathTarget &r_target,
                               std::string &r_why)
{
  const Layer *layer = layers.size() == 1 ? layers.front() : nullptr;
  const bool whole = layer && layer->key_whole_drawing && layer->has_drawing();
  const bool one = layer && !filter.path.empty() && filter.path.back() != '.';
  r_target = {};
  if (whole && (one ? channel_kind(filter.path) == KEY_POINTS : filter.path.empty() && filter.kinds == KEY_POINTS)) {
    r_target.layer = layer->id;
    r_target.drawing = true;
  }
  else if (one) {
    r_target.layer = layer->id;
    r_target.channel = filter.path;
    const PathChannelKind kind = motion_path_channel_kind(*layer, filter.path);
    if (kind != PathChannelKind::Timed) {
      r_why = kind == PathChannelKind::None ? "Nothing to pick in this row" :
                                              "Nothing to shape here: it holds each key until the next";
      return false;
    }
  }
  else {
    r_why = "Open this row and pick a stretch in one of the rows inside";
    return false;
  }
  return true;
}

/* I on one number of a pair linked both ways keyed the side read too: a key where nothing was edited, so it is told. */
static void linked_keyed_report(const std::string &names)
{
  if (!names.empty()) {
    report(ReportType::Info, "Keyed " + names + " too: linked both ways, its keys are what the link plays");
  }
}

void anim_operators_register()
{
  {
    OperatorType ot;
    ot.idname = "anim.keys_interpolation_set";
    ot.name = "Set Interpolation";
    ot.description =
        "Set the selected keys' interpolation (none selected: new keys')";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      animation_record(doc);
      const std::vector<Layer *> layers = timeline_picked_layers(C);
      std::string what;
      if (layers_selected_keys(layers).count == 0) {
        /* Nothing selected: the mode for new keys. */
        KeySettings &s = new_key_settings().settings;
        KeySettings changed = s;
        if (!interp_args_apply(C, changed, &what)) {
          return OpStatus::Cancelled;
        }
        if (changed.interp == Interp::Cycle) {
          report(ReportType::Warning, NO_NEW_CYCLES);
          return OpStatus::Cancelled;
        }
        s = changed;
        preferences_save();
        const bool type_only = op_has_arg(C, "type") && !op_has_arg(C, "interp");
        report(ReportType::Info, "New keys: " + (type_only ? what : std::string(interp_name(s.interp))));
        return OpStatus::Finished;
      }
      bool ok = true;
      const int count = layers_change_selected_keys(
          doc, layers, [&](KeySettings &s) { ok &= interp_args_apply(C, s, &what); });
      if (!ok || count == 0) {
        return OpStatus::Cancelled;
      }
      animation_evaluate_kept(doc);
      report(ReportType::Info, what + ": " + std::to_string(count) + (count == 1 ? " key" : " keys"));
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    /* T over the timeline: the Interpolation menu at the mouse. */
    OperatorType ot;
    ot.idname = "anim.interpolation_menu";
    ot.name = "Interpolation Mode";
    ot.description = "How the selected keys move on to the next (none selected: new keys)";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      C.wm->menu_request = "key_interpolation";
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.interpolation_settings";
    ot.name = "Interpolation Settings";
    ot.description = "Show the selected keys' interpolation settings (none selected: new keys')";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      C.wm->menu_request = "key_interpolation_settings";
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  anim_operator_add("anim.interpolation_copy", "Copy Interpolation",
                    "Copy the first selected key's interpolation and settings",
                    OPTYPE_REGISTER, [](Context &C) {
                      animation_record(*C.document);
                      const SelectedKeys sel = layers_selected_keys(timeline_picked_layers(C));
                      if (sel.count == 0) {
                        report(ReportType::Warning, "Select a key to copy its interpolation");
                        return OpStatus::Cancelled;
                      }
                      InterpClipboard &clip = interp_clipboard();
                      clip.settings = sel.first;
                      clip.timing = sel.first_timing;
                      clip.copied = true;
                      report(ReportType::Info, "Copied " + interp_clipboard_text());
                      return OpStatus::Finished;
                    });
  anim_operator_add("anim.interpolation_paste", "Paste Interpolation",
                    "Paste the copied interpolation onto the selected keys",
                    OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_TIMING, [](Context &C) {
                      const InterpClipboard &clip = interp_clipboard();
                      if (!clip.copied) {
                        report(ReportType::Warning, "Copy a key's interpolation first");
                        return OpStatus::Cancelled;
                      }
                      Document &doc = *C.document;
                      animation_record(doc);
                      /* Interpolation only: each keeps its key type. A Custom curve fits any stretch. */
                      const int count = layers_change_selected_keys(
                          doc, timeline_picked_layers(C),
                          [&clip](KeySettings &s) {
                            const KeyType type = s.type;
                            s = clip.settings;
                            s.type = type;
                          },
                          &clip.timing);
                      if (count == 0) {
                        report(ReportType::Warning, "Select keys to paste the interpolation onto");
                        return OpStatus::Cancelled;
                      }
                      animation_evaluate_kept(doc);
                      return OpStatus::Finished;
                    });
  anim_operator_add("anim.interpolation_use_for_new_keys", "Use for New Keys",
                    "New keys get the first selected key's interpolation and settings",
                    OPTYPE_REGISTER, [](Context &C) {
                      animation_record(*C.document);
                      const SelectedKeys sel = layers_selected_keys(timeline_picked_layers(C));
                      if (sel.count == 0) {
                        report(ReportType::Warning, "Select a key whose interpolation new keys should get");
                        return OpStatus::Cancelled;
                      }
                      /* Interpolation only: the new-key type stays as it was set. */
                      const KeyType type = new_key_settings().settings.type;
                      new_key_settings().settings = sel.first;
                      new_key_settings().settings.type = type;
                      const bool cycle = sel.first.interp == Interp::Cycle;
                      if (cycle) {
                        new_key_settings().settings.interp = KeySettings().interp;
                      }
                      preferences_save();
                      report(ReportType::Info, std::string("New keys: ") + interp_name(new_key_settings().settings.interp) +
                                                   (cycle ? ". A Cycle is only for a key made already" : ""));
                      return OpStatus::Finished;
                    });
  {
    OperatorType ot;
    ot.idname = "anim.interpolation_copy_previous";
    ot.name = "Copy Previous Key";
    ot.description = "New keys copy the interpolation of the key before them";
    ot.flag = OPTYPE_REGISTER;
    ot.exec = [](Context &C) {
      bool &on = new_key_settings().copy_previous;
      on = op_has_arg(C, "enable") ? op_arg_bool(C, "enable") : !on;
      preferences_save();
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "screen.stepped_preview";
    ot.name = "Stepped Preview";
    ot.description = "Play everything as Step to judge the timing; keys don't change";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      animation_record(doc);
      stepped_preview_set(op_has_arg(C, "enable") ? op_arg_bool(C, "enable") : !stepped_preview());
      animation_evaluate_kept(doc);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.action_new";
    ot.name = "New Action";
    ot.description = "Add an action to the bone layer and start editing it";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document && action_owner(*C.document, C.document->active_layer); };
    ot.exec = [](Context &C) {
      Layer *owner = op_has_arg(C, "layer") ? layer_find(*C.document, std::strtoull(op_arg(C, "layer").c_str(), nullptr, 10))
                                            : action_owner(*C.document, C.document->active_layer);
      if (!owner || !owner->is_bone_layer()) {
        return OpStatus::Cancelled;
      }
      std::string name = op_arg(C, "name", "Action");
      if (op_arg_bool(C, "action_bone")) {
        /* An action bone action is named after its bone; a second one (" 2") turns the other way. A name a bone layer
         * around this one or inside it has is taken too: their keys would mix. */
        const auto has = [&](const std::string &n) {
          return std::find(owner->actions.begin(), owner->actions.end(), n) != owner->actions.end() ||
                 action_name_nested_owner(*C.document, *owner, n) != nullptr;
        };
        if (!bone_find_by_name(*owner, name)) {
          report(ReportType::Warning, "No bone named " + name);
          return OpStatus::Cancelled;
        }
        if (has(name)) {
          name += " 2";
        }
        if (has(name)) {
          report(ReportType::Warning, "That bone has both action bone actions already");
          return OpStatus::Cancelled;
        }
        owner->actions.push_back(name);
        document_set_action(*C.document, owner->id, name);
        return OpStatus::Finished;
      }
      name = document_action_new(*C.document, owner->id, name);
      return name.empty() ? OpStatus::Cancelled : OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.action_delete";
    ot.name = "Delete Action";
    ot.description = "Delete the action and its keys";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document && action_owner(*C.document, C.document->active_layer); };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const std::string name = op_arg(C, "name");
      /* The action being edited may belong to another bone layer than the active one. */
      Layer *owner = named_action_owner(C, name);
      if (!owner || !document_action_delete(doc, owner->id, name)) {
        report(ReportType::Warning, "No action named " + name);
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.action_rename";
    ot.name = "Rename Action";
    ot.description = "Rename the action (an action bone's action: rename its bone)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document && action_owner(*C.document, C.document->active_layer); };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const std::string name = op_arg(C, "name"), to = op_arg(C, "to");
      Layer *owner = named_action_owner(C, name);
      if (!owner) {
        return OpStatus::Cancelled;
      }
      if (controller_dial_of_action(*owner, name)) {
        report(ReportType::Warning, "An action bone action is named after its bone: rename the bone");
        return OpStatus::Cancelled;
      }
      if (to.empty() || controller_dial_of_action(*owner, to)) {
        report(ReportType::Warning, to.empty() ? "Give it a name" : "That name is a bone's: it would make an action bone action");
        return OpStatus::Cancelled;
      }
      /* Refused where every rename is (a name a bone layer around or inside has: their keys would mix), said here. */
      if (!document_action_rename(doc, owner->id, name, to)) {
        if (const Layer *other = action_name_nested_owner(doc, *owner, to)) {
          report(ReportType::Warning, "\"" + to + "\" is an action of " + other->name +
                                          ", a bone group around or inside this one: their keys would mix");
        }
        else {
          report(ReportType::Warning, "Can't rename it to " + to + " (taken?)");
        }
        return OpStatus::Cancelled;
      }
      /* Named by hand: a fix that follows bones keeps it. */
      if (const BoneFix *fix = bone_fix_find(*owner, to)) {
        const_cast<BoneFix *>(fix)->auto_name = false;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.action_set";
    ot.name = "Edit Action";
    ot.description = "Edit the action in the timeline";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const std::string name = op_arg(C, "name");
      const bool frame_given = op_has_arg(C, "frame");
      const Layer *on = op_has_arg(C, "layer") && !name.empty() ? named_action_owner(C, name) : nullptr;
      const bool same = name == doc.action && (!on || on->id == doc.action_layer);
      if (same && !(frame_given && !name.empty())) {
        return OpStatus::Cancelled;
      }
      const int frame = frame_given ? op_arg_int(C, "frame", doc.frame_current) : -1;
      if (!same && !(on ? document_set_action(doc, on->id, name) : document_set_action_by_name(doc, name))) {
        report(ReportType::Warning, "No action named " + name);
        return OpStatus::Cancelled;
      }
      if (frame >= 0) {
        document_frame_go(doc, frame);
        animation_evaluate(doc, doc.frame_current);
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.action_play_set";
    ot.name = "Set Action";
    ot.description = "Set how the action plays: its frame, mute and loop";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const std::string name = op_arg(C, "name");
      Layer *owner = named_action_owner(C, name);
      if (!owner || std::find(owner->actions.begin(), owner->actions.end(), name) == owner->actions.end()) {
        report(ReportType::Warning, "No action named " + name);
        return OpStatus::Cancelled;
      }
      /* Set as it already is, nothing changes: no undo step, and no entry kept for an action left at rest. */
      const std::vector<Layer> was = doc.layers;
      const bool listed = action_play_find(*owner, name) != nullptr;
      if (op_has_arg(C, "loop")) {
        const std::string loop = op_arg(C, "loop");
        if (loop != "AUTO" && loop != "ON" && loop != "OFF") {
          report(ReportType::Warning, "Loop is AUTO, ON or OFF");
          return OpStatus::Cancelled;
        }
        action_play_ensure(*owner, name).loop = loop == "ON" ? ActionLoop::On : loop == "OFF" ? ActionLoop::Off : ActionLoop::Auto;
      }
      if (op_has_arg(C, "mute")) {
        action_play_ensure(*owner, name).mute = op_arg_bool(C, "mute");
      }
      if (op_has_arg(C, "frame")) {
        /* Frame 0 is the setup pose, where nothing plays. */
        if (doc.frame_current == 0) {
          report(ReportType::Warning, "Nothing plays on frame 0: set it on another frame");
          return OpStatus::Cancelled;
        }
        /* Outside the action being edited, its bone layer holds its setup, where nothing plays. */
        if (layer_keys_refused(doc, *owner)) {
          return OpStatus::Cancelled;
        }
        const std::string text = op_arg(C, "frame");
        char *end = nullptr;
        const float frame = std::strtof(text.c_str(), &end);
        if (text.empty() || *end != '\0' || !std::isfinite(frame)) {
          report(ReportType::Warning, "Frame is a number");
          return OpStatus::Cancelled;
        }
        if (!action_frame_set(*owner, name, frame)) {
          report(ReportType::Warning, bone_fix_find(*owner, name) ? "A fix plays as its bones move"
                                                                   : "Its bone has no keys in it yet to say how far");
          return OpStatus::Cancelled;
        }
      }
      if (!listed) {
        ActionPlay at_rest;
        at_rest.name = name;
        at_rest.frame_keys.last = 0.0f;
        at_rest.frame_keys.has_last = true;
        auto &plays = owner->action_plays;
        plays.erase(std::remove(plays.begin(), plays.end(), at_rest), plays.end());
      }
      if (doc.layers == was) {
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.action_move";
    ot.name = "Move Action";
    ot.description = "Move the action up or down the list; earlier actions win on a switch";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      const std::string name = op_arg(C, "name");
      Layer *owner = named_action_owner(C, name);
      if (!owner) {
        return OpStatus::Cancelled;
      }
      std::vector<std::string> &list = owner->actions;
      const auto it = std::find(list.begin(), list.end(), name);
      const bool up = op_arg(C, "direction", "UP") == "UP";
      if (it == list.end() || (up ? it == list.begin() : it + 1 == list.end())) {
        return OpStatus::Cancelled;
      }
      std::iter_swap(it, up ? it - 1 : it + 1);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.action_frames_clear";
    ot.name = "Clear Frames";
    ot.description = "Set every action of the bone layer back to Frame 0 on this frame";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document && action_owner(*C.document, C.document->active_layer); };
    ot.exec = [](Context &C) {
      Layer *owner = op_has_arg(C, "layer") ? layer_find(*C.document, std::strtoull(op_arg(C, "layer").c_str(), nullptr, 10))
                                            : action_owner(*C.document, C.document->active_layer);
      if (!owner || C.document->frame_current == 0) {
        return OpStatus::Cancelled;
      }
      bool any = false;
      for (ActionPlay &a : owner->action_plays) {
        if (action_frame_by(*owner, a.name) == ActionFrameBy::Own && a.frame != 0.0f) {
          a.frame = 0.0f;
          any = true;
        }
      }
      return any ? OpStatus::Finished : OpStatus::Cancelled;
    };
    operators().add(std::move(ot));
  }
  anim_operator_add("anim.keyframe_insert", "Insert Keyframe",
                    "Key the active and selected layers at the current frame",
                    OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                      /* Edits not yet recorded belong to the frame they were made at. */
                      animation_record(*C.document);
                      int keys = 0;
                      Document &doc = *C.document;
                      const int frame = doc.frame_current;
                      std::set<uint64_t> switches;
                      std::string linked;
                      const std::vector<IKWays> ways = ik_ways_before_keys(doc, keying_layers(C));
                      const std::shared_ptr<IKPosesKeep> poses = ik_poses_before_keys(doc, keying_layers(C));
                      for (Layer *layer : keying_layers(C)) {
                        keys += layer_insert_keys(*layer, frame);
                        if (const std::string too = driver_two_way_halves_start(doc, layer->id); !too.empty()) {
                          linked += (linked.empty() ? "" : ", ") + too;
                        }
                        /* A switch it sits in with a pick not keyed (Auto Keying off): that pick is keyed too. */
                        for (Layer *p = layer_parent(doc, layer->id); p && frame != 0; p = layer_parent(doc, p->id)) {
                          /* A linked switch's keys are its group lead's. */
                          const SwitchLink *link = p->is_switch() ? switch_link_of(doc, *p) : nullptr;
                          Layer *keyed = link && layer_find(doc, link->lead) ? layer_find(doc, link->lead) : p;
                          Channel<float> &ch = keyed->switch_keys;
                          if (p->is_switch() && switches.insert(keyed->id).second && ch.animated() &&
                              layer_keys_editable(doc, keyed->id) && std::fabs(keyed->switch_value - ch.evaluate(frame)) > 0.5f)
                          {
                            ch.set_key(frame, keyed->switch_value).interp = Interp::Step;
                            ch.last = keyed->switch_value;
                            keys++;
                          }
                        }
                      }
                      ik_frame_hold(doc, poses.get());
                      for (const IKWays &was : ways) {
                        ik_ways_hold(doc, was);
                      }
                      ik_poses_hold(doc, poses.get());
                      /* A hand in a bone layer of its own, keyed to point as it did now that the arm stands by its keys, shows so. */
                      if (!ways.empty()) {
                        animation_evaluate_kept(doc);
                      }
                      linked_keyed_report(linked);
                      return keys > 0 ? OpStatus::Finished : OpStatus::Cancelled;
                    });
  anim_operator_add("anim.keyframe_delete", "Delete Keyframe",
                    "Remove the active and selected layers' keys at the current frame",
                    OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                      animation_record(*C.document);
                      int removed = 0;
                      for (Layer *layer : keying_layers(C)) {
                        removed += layer_delete_keys(*layer, C.document->frame_current);
                      }
                      if (removed == 0) {
                        report(ReportType::Info, "No keys on this frame");
                        return OpStatus::Cancelled;
                      }
                      /* Without those keys the frame shows the values around it. */
                      animation_evaluate_kept(*C.document);
                      return OpStatus::Finished;
                    });

  /* --- Keys in the timeline ------------------------------------------------------------ */
  {
    OperatorType ot;
    ot.idname = "anim.keyframe_toggle";
    ot.name = "Toggle Keyframe";
    ot.description = "Key properties at the current frame, or remove their keys there";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      Layer *layer = layer_find(doc, std::strtoull(op_arg(C, "layer").c_str(), nullptr, 10));
      if (!layer) {
        layer = document_active_layer(doc);
      }
      if (!layer) {
        return OpStatus::Cancelled;
      }
      if (!layer_keys_editable(doc, layer->id)) {
        report(ReportType::Warning, layer->name + " is outside the bone layer of the action being edited: its keys can't "
                                                  "be edited there");
        return OpStatus::Cancelled;
      }
      std::vector<std::string> paths;
      const std::string list = op_arg(C, "paths");
      for (size_t at = 0; at <= list.size();) {
        const size_t bar = std::min(list.find('|', at), list.size());
        if (bar > at) {
          paths.push_back(list.substr(at, bar - at));
        }
        at = bar + 1;
      }
      animation_record(doc);
      /* A group with Edit Descendants keys (or unkeys) the same properties of the layers inside it,
       * all the way the group's own button goes. */
      /* A 2-Way Linked field's keys are those of the property it is linked with. */
      if (paths.size() == 1) {
        uint64_t home = layer->id;
        if (std::string path = paths.front(); driver_two_way_keys_home(doc, home, path) && layer_find(doc, home)) {
          if (!layer_keys_editable(doc, home)) {
            report(ReportType::Warning, layer_find(doc, home)->name + " is outside the bone layer of the action being "
                                                                      "edited: its keys can't be edited there");
            return OpStatus::Cancelled;
          }
          layer = layer_find(doc, home);
          paths = {path};
        }
      }
      for (const std::string &path : paths) {
        if (const std::string why = layer_color_keys_refused(*layer, path); !why.empty()) {
          report(ReportType::Warning, why);
          return OpStatus::Cancelled;
        }
      }
      const bool adding = layer_key_state(*layer, paths, doc.frame_current) != 2;
      const std::vector<IKWays> ways = adding ? ik_ways_before_keys(doc, {layer}) : std::vector<IKWays>();
      const std::shared_ptr<IKPosesKeep> poses = adding ? ik_poses_before_keys(doc, {layer}) : nullptr;
      const IKKeysBefore before = adding ? IKKeysBefore() : ik_keys_before_delete(doc, {layer});
      int changed = layer_toggle_keys(*layer, paths, doc.frame_current);
      ik_keys_deleted(doc, before);
      ik_frame_hold(doc, poses.get());
      for (const IKWays &was : ways) {
        ik_ways_hold(doc, was);
      }
      ik_poses_hold(doc, poses.get());
      for (Layer *inside : group_descendants(*layer)) {
        changed += std::abs(layer_toggle_keys(*inside, paths, doc.frame_current, adding ? 1 : -1));
      }
      if (adding) {
        linked_keyed_report(driver_two_way_halves_start(doc, layer->id, &paths));
      }
      if (changed == 0) {
        if (doc.frame_current == 0) {
          report(ReportType::Warning, "Frame 0 is the setup key: delete the later keys first");
        }
        return OpStatus::Cancelled;
      }
      animation_evaluate_kept(doc);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  anim_operator_add("anim.keys_insert", "Insert Keys in Row",
                    "Key a timeline row's channels on a frame",
                    OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                      Document &doc = *C.document;
                      /* Edits not yet recorded belong to the frame they were made at. */
                      animation_record(doc);
                      /* Past the last frame a key, or the playhead, wraps round the int on the next move. */
                      const int asked = std::clamp(op_arg_int(C, "frame", document_frame(doc)), 0, KEY_FRAME_LAST);
                      const KeyFilter filter = op_key_filter(C);
                      if (asked != document_frame(doc)) {
                        /* Only a row with something to key moves the playhead. */
                        int would = 0;
                        for (const Layer *layer : op_layers(C)) {
                          Layer tried = *layer;
                          would += layer_insert_filtered_keys(tried, filter, asked);
                        }
                        if (would == 0) {
                          report(ReportType::Info, "Nothing in this row to key");
                          return OpStatus::Cancelled;
                        }
                        doc.frame_current = asked;
                        C.wm->playing = false;
                        animation_evaluate(doc, asked);
                      }
                      const int frame = doc.frame_current;
                      int keys = 0;
                      const std::vector<IKWays> ways = ik_ways_before_keys(doc, op_layers(C));
                      const std::shared_ptr<IKPosesKeep> poses = ik_poses_before_keys(doc, op_layers(C));
                      for (Layer *layer : op_layers(C)) {
                        keys += layer_insert_filtered_keys(*layer, filter, frame);
                        std::vector<std::string> paths;
                        for (const ChannelRef &ref : layer_filtered_channels(*layer, filter)) {
                          paths.push_back(ref.path);
                        }
                        linked_keyed_report(driver_two_way_halves_start(doc, layer->id, &paths));
                      }
                      ik_frame_hold(doc, poses.get());
                      for (const IKWays &was : ways) {
                        ik_ways_hold(doc, was);
                      }
                      ik_poses_hold(doc, poses.get());
                      if (keys == 0) {
                        report(ReportType::Info, "Nothing in this row to key");
                        return OpStatus::Cancelled;
                      }
                      animation_evaluate_kept(doc);
                      return OpStatus::Finished;
                    });
  anim_operator_add(
      "anim.timeline_stretch_pick", "Pick Stretch in Row",
      "Pick the row's stretch at this frame (Shift: add)",
      OPTYPE_REGISTER, [](Context &C) {
        Document &doc = *C.document;
        const int frame = std::clamp(op_arg_int(C, "frame", document_frame(doc)), 0, KEY_FRAME_LAST);
        const bool extend = op_arg_bool(C, "extend");
        const KeyFilter filter = op_key_filter(C);
        const std::vector<Layer *> layers = op_layers(C);
        if (C.wm && C.wm->tool_settings.tool == Tool::MotionPath) {
          /* The paths whose dots this row's channels move. */
          const std::set<const void *> row = layers_filtered_channel_set(layers, filter);
          const auto in_row = [&](const MotionPathTarget &t) {
            const std::shared_ptr<const std::set<const void *>> moving = motion_path_dot_channels(doc, t);
            return std::any_of(moving->begin(), moving->end(), [&](const void *ch) { return row.count(ch) > 0; });
          };
          const auto row_targets = [&] {
            std::vector<MotionPathTarget> out;
            for (const MotionPathTarget &t : motion_path_timing_targets(C)) {
              if (in_row(t)) {
                out.push_back(t);
              }
            }
            return out;
          };
          std::vector<MotionPathTarget> targets = row_targets();
          if (targets.empty() && !doc.path_show_all) {
            /* The row's path traced but another shown (one at a time): show it, the one its name shows first (a
             * bone's Transform row its head), and pick there. Left as it was when none of the row's is traced. */
            std::vector<MotionPathTarget> want;
            MotionPathTarget named;
            for (const Layer *layer : layers) {
              if (!filter.path.empty() && motion_path_of_channel(C, *layer, filter.path, named)) {
                want.push_back(named);
              }
            }
            for (const MotionPathTarget &t : motion_path_targets_all(C)) {
              want.push_back(t);
            }
            WindowManager &wm = *C.wm;
            const bool was_set = wm.path_active_set;
            const MotionPathTarget was = wm.path_active;
            const uint64_t was_layer = wm.path_active_layer, was_bone = wm.path_active_bone;
            const std::vector<MotionPathTarget> was_also = wm.path_also_shown;
            /* Shift adds: the paths shown now stay shown beside it, their picks kept. */
            const std::vector<MotionPathTarget> before = extend ? motion_path_targets(C)
                                                               : std::vector<MotionPathTarget>{};
            for (const MotionPathTarget &t : want) {
              if (in_row(t)) {
                motion_path_active_choose(C, t);
                wm.path_also_shown = before;
                targets = row_targets();
                if (!targets.empty()) {
                  break;
                }
              }
            }
            if (targets.empty()) {
              wm.path_active_set = was_set;
              wm.path_active = was;
              wm.path_active_layer = was_layer;
              wm.path_active_bone = was_bone;
              wm.path_also_shown = was_also;
            }
          }
          int at = frame;
          if (targets.empty()) {
            /* No path: the row's own timing picked, for the Path Timing graph; the path shown stays as it is. */
            MotionPathTarget t;
            std::string why;
            if (!stretch_row_timing(layers, filter, t, why)) {
              report(ReportType::Info, why);
              return OpStatus::Cancelled;
            }
            /* (Frame 0 is the setup's key: the stretch leaving it.) */
            at = std::max(frame, 1);
            int start = 0, end = 0;
            if (!motion_path_stretch_at(doc, t, at, start, end)) {
              report(ReportType::Info, "No stretch in this row at frame " + std::to_string(at));
              return OpStatus::Cancelled;
            }
            targets = {t};
          }
          C.wm->playing = false;
          motion_path_pick_at(C, targets, at, extend);
          return OpStatus::Finished;
        }
        const std::set<int> frames = layers_filtered_key_frames(layers, filter);
        const auto end = frames.lower_bound(frame);
        if (end == frames.end()) {
          report(ReportType::Info, "No key after this frame in the row");
          return OpStatus::Cancelled;
        }
        animation_record(doc);
        if (!extend) {
          layers_deselect_keys(timeline_layers(C));
        }
        layers_select_keys(layers, *end, *end, true, filter);
        document_frame_go(doc, frame);
        if (C.wm) {
          C.wm->playing = false;
        }
        animation_evaluate(doc, doc.frame_current);
        C.undo->mark_changed();
        return OpStatus::Finished;
      });
  anim_operator_add("anim.keys_select", "Select Keys",
                    "Select the keys in a frame range",
                    OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                      const std::vector<Layer *> layers = op_layers(C);
                      const int first = op_arg_int(C, "frame_start", 0);
                      const int last = op_arg_int(C, "frame_end", first);
                      const bool deselect = op_arg_bool(C, "deselect");
                      if (!op_arg_bool(C, "extend") && !deselect) {
                        layers_deselect_keys(timeline_layers(C));
                      }
                      if (!deselect) {
                        /* Clips picked go too: X deletes what was picked last. */
                        media_clips_deselect(*C.document);
                      }
                      const KeyFilter filter = op_key_filter(C);
                      layers_select_keys(layers, std::min(first, last), std::max(first, last), !deselect, filter);
                      return OpStatus::Finished;
                    });
  {
    OperatorType ot;
    ot.idname = "anim.channel_pin";
    ot.name = "Pin to Timeline";
    ot.description = "Pin channels to the timeline, listed under Pinned even with no keys";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      Layer *layer = layer_find(doc, std::strtoull(op_arg(C, "layer").c_str(), nullptr, 10));
      if (!layer) {
        return OpStatus::Cancelled;
      }
      if (layer->id == SIMULATION_LAYER_ID) {
        document_simulation(doc);
      }
      std::vector<std::string> paths;
      const std::string list = op_arg(C, "paths");
      for (size_t at = 0; at <= list.size();) {
        const size_t bar = std::min(list.find('|', at), list.size());
        if (bar > at) {
          paths.push_back(list.substr(at, bar - at));
        }
        at = bar + 1;
      }
      if (paths.empty()) {
        return OpStatus::Cancelled;
      }
      const std::string how = op_arg(C, "pinned", "1");
      const bool pin = how == "TOGGLE" ? !layer_channel_pinned(*layer, paths.front()) : how != "0";
      if (const std::string why = layer_color_keys_refused(*layer, paths.front()); pin && !why.empty()) {
        report(ReportType::Warning, why);
        return OpStatus::Cancelled;
      }
      return layer_pin_channels(*layer, paths, pin) > 0 ? OpStatus::Finished : OpStatus::Cancelled;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.pins_clear";
    ot.name = "Clear Pins";
    ot.description = "Unpin every channel pinned to the timeline";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      return document_clear_pins(*C.document) > 0 ? OpStatus::Finished : OpStatus::Cancelled;
    };
    operators().add(std::move(ot));
  }
  anim_operator_add("anim.keys_select_all", "Select All Keys", "Select every key",
                    OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                      const std::vector<Layer *> layers = timeline_layers(C);
                      media_clips_deselect(*C.document);
                      if (op_arg(C, "action", "SELECT") == "DESELECT") {
                        layers_deselect_keys(layers);
                      }
                      else {
                        /* The keys the rows show: with Only Selected (not locked) an unpicked bone's are on no row, and
                         * picked there they went with the next Delete; so did the channels the filters take away (the
                         * Summary's channels are the rows shown). */
                        KeyFilter filter;
                        filter.picked_bones_only = C.document->timeline_only_selected && !C.document->timeline_lock;
                        filter.channels = timeline_summary_channels(C, &filter.pins_of);
                        /* Locked, a rig with bones picked lists those alone, though its own row sums up every bone's. */
                        if (C.document->timeline_only_selected && C.document->timeline_lock) {
                          filter.channels = timeline_channels_without_unlisted(layers, filter.channels);
                        }
                        layers_select_keys(layers, 0, 1 << 30, true, filter);
                      }
                      return OpStatus::Finished;
                    });
  anim_operator_add("anim.keys_deselect_all", "Deselect All Keys", "Deselect every key (Alt A)",
                    OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                      layers_deselect_keys(timeline_layers(C));
                      media_clips_deselect(*C.document);
                      return OpStatus::Finished;
                    });
  anim_operator_add("anim.keys_offset", "Move Keys", "Move the selected keys (Ctrl: the keys after go along)",
                    OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                      timeline_hidden_keys_let_go(C);
                      const bool ripple = op_arg(C, "ripple", "0") == "1";
                      /* Past every frame there is, f + frames wraps round the int (INT_MAX moved keys left). */
                      const int asked = std::clamp(op_arg_int(C, "frames", 0), -KEY_FRAME_LAST, KEY_FRAME_LAST);
                      const int frames = op_arg_bool(C, "slide") ? keys_offset_clamp(timeline_layers(C), asked, ripple) :
                                                                   asked;
                      if (frames == 0) {
                        return OpStatus::Cancelled;
                      }
                      animation_record(*C.document);
                      /* Refused (onto the setup frame, say), nothing moves: no undo step, since nothing changed. */
                      const std::vector<Layer> was = C.document->layers;
                      const Layer was_camera = C.document->camera, was_simulation = C.document->simulation;
                      const int followed = keys_move_selected(*C.document, timeline_layers(C),
                                                              [frames](int f) { return f + frames; }, ripple,
                                                              op_arg(C, "together", "1") != "0");
                      if (C.document->layers == was && C.document->camera == was_camera &&
                          C.document->simulation == was_simulation)
                      {
                        return OpStatus::Cancelled;
                      }
                      keys_moved_report(followed);
                      animation_evaluate_kept(*C.document);
                      return OpStatus::Finished;
                    });
  anim_operator_add("anim.span_frames_add", "Add Frames to Stretch",
                    "Add or remove a frame in the stretch under the playhead (+ / -)",
                    OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                      Document &doc = *C.document;
                      Layer *layer = document_active_layer(doc);
                      const int amount = op_arg_int(C, "amount", 1);
                      if (!layer || amount == 0) {
                        return OpStatus::Cancelled;
                      }
                      animation_record(doc);
                      const auto [changed, followed] = keys_span_frames_add(
                          doc, *layer, doc.frame_current, amount, op_arg(C, "together", "1") != "0");
                      if (changed == 0) {
                        report(ReportType::Warning, amount < 0 ? "No stretch here to take a frame from (one frame "
                                                                 "long, or no keys either side)" :
                                                               "No keys either side of the current frame");
                        return OpStatus::Cancelled;
                      }
                      keys_moved_report(followed);
                      animation_evaluate_kept(doc);
                      return OpStatus::Finished;
                    });
  /* + and - in the timeline (keymap entries take no arguments). */
  for (const auto &[idname, label, amount] :
       {std::tuple{"anim.span_frame_insert", "Insert Frame", "1"}, std::tuple{"anim.span_frame_remove", "Remove Frame", "-1"}})
  {
    const std::string by = amount;
    anim_operator_add(idname, label,
                      by == "1" ? "One frame more in the stretch under the playhead" :
                                  "One frame fewer in the stretch under the playhead",
                      OPTYPE_REGISTER | OPTYPE_UNDO, [by](Context &C) {
                        OpArgs args{{"amount", by}};
                        if (C.op_args) {
                          for (const auto &[k, v] : *C.op_args) {
                            args.try_emplace(k, v);
                          }
                        }
                        return operator_call(C, "anim.span_frames_add", args);
                      });
  }
  {
    OperatorType ot;
    ot.idname = "anim.timeline_filter";
    ot.name = "Timeline Filters";
    ot.description = "Set the timeline's filters";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      /* Set once all of it is known to be right: refused, nothing has changed. */
      auto shown = doc.timeline_show;
      auto kinds_shown = doc.timeline_kinds;
      const bool clear = op_arg_bool(C, "clear");
      if (clear) {
        shown = TIMELINE_SHOW_ANIMATED;
        kinds_shown = TIMELINE_KIND_ALL;
      }
      if (op_has_arg(C, "show")) {
        const std::string show = op_arg(C, "show");
        if (show == "ANIMATED" || show == "CHANGED" || show == "ALL") {
          shown = show == "ALL" ? TIMELINE_SHOW_ALL : show == "CHANGED" ? TIMELINE_SHOW_CHANGED : TIMELINE_SHOW_ANIMATED;
        }
        else {
          report(ReportType::Error, "show is ANIMATED, CHANGED or ALL, not " + show);
          return OpStatus::Cancelled;
        }
      }
      if (op_has_arg(C, "kinds")) {
        static const std::pair<const char *, uint32_t> KINDS[] = {
            {"TRANSFORM", TIMELINE_KIND_TRANSFORM}, {"BONES", TIMELINE_KIND_BONES},   {"POINTS", TIMELINE_KIND_POINTS},
            {"OPACITY", TIMELINE_KIND_OPACITY},     {"SWITCH", TIMELINE_KIND_SWITCH}, {"MEDIA", TIMELINE_KIND_MEDIA},
            {"OTHER", TIMELINE_KIND_OTHER},         {"ALL", TIMELINE_KIND_ALL}};
        uint32_t kinds = 0;
        for (const std::string &part : split_list(op_arg(C, "kinds"))) {
          const auto it = std::find_if(std::begin(KINDS), std::end(KINDS), [&](const auto &k) { return part == k.first; });
          if (it == std::end(KINDS)) {
            report(ReportType::Error, "Not a kind of channel: " + part);
            return OpStatus::Cancelled;
          }
          kinds |= it->second;
        }
        kinds_shown = kinds;
      }
      doc.timeline_show = shown;
      doc.timeline_kinds = kinds_shown;
      if (clear) {
        doc.timeline_search.clear();
      }
      if (op_has_arg(C, "search")) {
        doc.timeline_search = op_arg(C, "search");
      }
      if (op_has_arg(C, "only_selected")) {
        doc.timeline_only_selected = op_arg_bool(C, "only_selected");
      }
      timeline_hidden_keys_let_go(C);
      C.undo->mark_changed();
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.timeline_lock";
    ot.name = "Lock Timeline";
    ot.description = "Keep the timeline's layers whatever is picked, or follow the picks again";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const bool lock = op_has_arg(C, "lock") ? op_arg_bool(C, "lock") : !doc.timeline_lock;
      doc.timeline_locked.clear();
      if (lock) {
        doc.timeline_lock = false;
        for (const Layer *l : timeline_shown_layers(C)) {
          if (l->id != CAMERA_LAYER_ID && l->id != SIMULATION_LAYER_ID) {
            doc.timeline_locked.push_back(l->id);
          }
        }
      }
      doc.timeline_lock = lock;
      C.undo->mark_changed();
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    /* Ctrl Alt P: with frame_start= and frame_end= sets the Preview Range and turns it on; without them, a drag in
     * the timeline sets it. */
    OperatorType ot;
    ot.idname = "anim.previewrange_set";
    ot.name = "Set Preview Range";
    ot.description = "Play, loop and jump within these frames, keeping Start and End";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      if (!op_has_arg(C, "frame_start") && !op_has_arg(C, "frame_end")) {
        C.wm->timeline_preview_request = true;
        return OpStatus::Cancelled;
      }
      int first = std::clamp(op_arg_int(C, "frame_start", doc.frame_preview_start), 0, KEY_FRAME_LAST);
      int last = std::clamp(op_arg_int(C, "frame_end", doc.frame_preview_end), 0, KEY_FRAME_LAST);
      if (first > last) {
        std::swap(first, last);
      }
      if (doc.use_preview_range && doc.frame_preview_start == first && doc.frame_preview_end == last) {
        return OpStatus::Cancelled;
      }
      doc.use_preview_range = true;
      doc.frame_preview_start = first;
      doc.frame_preview_end = last;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    /* Alt P: Start and End play again (the preview's frames are kept for turning it back on). */
    OperatorType ot;
    ot.idname = "anim.previewrange_clear";
    ot.name = "Clear Preview Range";
    ot.description = "Turn the Preview Range off, so Start and End play again";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr && C.document->use_preview_range; };
    ot.exec = [](Context &C) {
      C.document->use_preview_range = false;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    /* The stopwatch: on=1 or on=0, else turned over. Turned on for the first time, it starts as Start to End. */
    OperatorType ot;
    ot.idname = "anim.previewrange_toggle";
    ot.name = "Preview Range";
    ot.description = "Play, loop and jump within a range of its own, keeping Start and End";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const bool on = op_has_arg(C, "on") ? op_arg_bool(C, "on") : !doc.use_preview_range;
      if (on == doc.use_preview_range) {
        return OpStatus::Cancelled;
      }
      if (on && doc.frame_preview_start == 0 && doc.frame_preview_end == 0) {
        doc.frame_preview_start = doc.frame_start;
        doc.frame_preview_end = std::max(doc.frame_start, doc.frame_end);
      }
      doc.use_preview_range = on;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "anim.key_whole_drawing_set";
    ot.name = "Key Whole Drawing";
    ot.description = "Key the layer's drawing as one, or its points apart";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Layer *layer = layer_find(*C.document, uint64_t(std::strtoull(op_arg(C, "layer", "0").c_str(), nullptr, 10)));
      if (!layer || layer->type != LayerType::Vector) {
        report(ReportType::Warning, "Key Whole Drawing is for vector layers");
        return OpStatus::Cancelled;
      }
      if (layer->frame_by_frame) {
        report(ReportType::Warning, "Frame by Frame drawings have no keys");
        return OpStatus::Cancelled;
      }
      const bool on = op_has_arg(C, "on") ? op_arg_bool(C, "on") : !layer->key_whole_drawing;
      if (layer->key_whole_drawing == on) {
        return OpStatus::Cancelled;
      }
      layer->key_whole_drawing = on;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  anim_operator_add("anim.match_timing", "Match Timing",
                    "Key the other selected layers and bones on the active layer's frames",
                    OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                      Document &doc = *C.document;
                      Layer *layer = document_active_layer(doc);
                      if (!layer) {
                        return OpStatus::Cancelled;
                      }
                      animation_record(doc);
                      const auto [matched, merged] = keys_match_timing(doc, *layer);
                      if (matched == 0) {
                        report(ReportType::Warning, "Nothing to match: select animated layers or bones besides the "
                                                    "active layer, which needs two keys or more");
                        return OpStatus::Cancelled;
                      }
                      report(ReportType::Info, "Match Timing: " + std::to_string(matched) + " channel" +
                                                   (matched == 1 ? "" : "s") + " keyed on " + layer->name +
                                                   "'s frames" +
                                                   (merged > 0 ? " (" + std::to_string(merged) + " keys merged)" :
                                                                 std::string()));
                      channel_keys_changed();
                      animation_evaluate_kept(doc);
                      return OpStatus::Finished;
                    });
  anim_operator_add("anim.keys_scale", "Scale Keys",
                    "Scale the spacing of the selected keys around the current frame, how many frames back a Cycle goes with it",
                    OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                      const float factor = op_arg_float(C, "factor", 1.0f);
                      const int center = document_frame(*C.document);
                      /* By 1 nothing moves: no undo step, as Move Keys by 0 (Time Together's widening picked keys). */
                      if (factor == 1.0f) {
                        return OpStatus::Cancelled;
                      }
                      animation_record(*C.document);
                      const std::vector<Layer> was = C.document->layers;
                      const Layer was_camera = C.document->camera, was_simulation = C.document->simulation;
                      const auto scaled = [&](int f) {
                        /* In double and held to twice the frames there are: a big factor wrapped round the int. */
                        const double to = double(center) + double(f - center) * double(factor);
                        return int(std::lround(std::clamp(to, -2.0 * KEY_FRAME_LAST, 2.0 * KEY_FRAME_LAST)));
                      };
                      selected_cycles_scale(timeline_picked_layers(C), scaled);
                      const int followed = keys_move_selected(
                          *C.document, timeline_picked_layers(C), scaled,
                          op_arg(C, "ripple", "0") == "1", op_arg(C, "together", "1") != "0");
                      if (C.document->layers == was && C.document->camera == was_camera &&
                          C.document->simulation == was_simulation)
                      {
                        return OpStatus::Cancelled;
                      }
                      keys_moved_report(followed);
                      animation_evaluate_kept(*C.document);
                      return OpStatus::Finished;
                    });
  anim_operator_add("anim.timeline_clear", "Clear Timeline",
                    "Delete every key of the timeline being edited; frame 0's setup pose stays",
                    OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                      Document &doc = *C.document;
                      animation_record(doc);
                      const int went = timeline_clear(doc);
                      if (went == 0) {
                        report(ReportType::Info, timeline_edited_name(doc) + " has no keys to clear");
                        return OpStatus::Cancelled;
                      }
                      animation_evaluate(doc, doc.frame_current);
                      report(ReportType::Info, "Cleared " + std::to_string(went) + (went == 1 ? " key" : " keys") +
                                                   " from " + timeline_edited_name(doc));
                      return OpStatus::Finished;
                    });
  anim_operator_add("anim.pose_clear", "Clear Pose on Frame 0",
                    "Take the pose on frame 0 off the selected layers, back to the artwork and rig at rest; other keys stay",
                    OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                      Document &doc = *C.document;
                      animation_record(doc);
                      std::vector<Layer *> layers;
                      if (op_has_arg(C, "layer")) {
                        if (Layer *layer = layer_find(doc, std::strtoull(op_arg(C, "layer", "0").c_str(), nullptr, 10))) {
                          layers.push_back(layer);
                        }
                      }
                      else {
                        for (const Layer *layer : document_layers_flat(doc)) {
                          if (layer->selected || layer->id == doc.active_layer) {
                            layers.push_back(layer_find(doc, layer->id));
                          }
                        }
                      }
                      if (layers_pose_clear(layers) == 0) {
                        report(ReportType::Info, "No pose on frame 0 to clear");
                        return OpStatus::Cancelled;
                      }
                      animation_evaluate(doc, doc.frame_current);
                      return OpStatus::Finished;
                    });
  anim_operator_add("anim.timeline_copy", "Copy Timeline",
                    "Copy every key of the timeline being edited, for Paste Timeline",
                    OPTYPE_REGISTER, [](Context &C) {
                      Document &doc = *C.document;
                      animation_record(doc);
                      const int copied = timeline_copy(doc);
                      if (copied == 0) {
                        report(ReportType::Warning, timeline_edited_name(doc) + " has no keys to copy");
                        return OpStatus::Cancelled;
                      }
                      report(ReportType::Info, "Copied " + std::to_string(copied) + (copied == 1 ? " key" : " keys") +
                                                   " from " + timeline_edited_name(doc));
                      return OpStatus::Finished;
                    });
  anim_operator_add("anim.timeline_paste", "Paste Timeline",
                    "Replace the edited timeline's keys with the copied ones; frame 0 stays",
                    OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                      Document &doc = *C.document;
                      if (timeline_clipboard_empty()) {
                        report(ReportType::Warning, "Copy a timeline first (Copy Timeline)");
                        return OpStatus::Cancelled;
                      }
                      animation_record(doc);
                      /* Put back as it was if nothing pastes here (none of the copied layers is in this timeline):
                       * clearing alone isn't what was asked. */
                      const Document was = doc;
                      const int pasted = timeline_paste(doc);
                      if (pasted == 0) {
                        document_restore(doc, Document(was));
                        report(ReportType::Warning, "None of " + timeline_clipboard_name() + "'s layers are in " +
                                                        timeline_edited_name(doc));
                        return OpStatus::Cancelled;
                      }
                      animation_evaluate(doc, doc.frame_current);
                      report(ReportType::Info, "Pasted " + std::to_string(pasted) + (pasted == 1 ? " key" : " keys") +
                                                   " from " + timeline_clipboard_name() + " into " +
                                                   timeline_edited_name(doc));
                      return OpStatus::Finished;
                    });
  anim_operator_add("anim.keys_delete", "Delete Keys", "Delete the selected keys (frame-0 setup keys stay)",
                    OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                      animation_record(*C.document);
                      const std::vector<Layer *> layers = timeline_picked_layers(C);
                      const IKKeysBefore before = ik_keys_before_delete(*C.document, layers);
                      if (layers_delete_selected_keys(layers) == 0) {
                        return OpStatus::Cancelled;
                      }
                      ik_keys_deleted(*C.document, before);
                      animation_evaluate_kept(*C.document);
                      return OpStatus::Finished;
                    });
  {
    OpProperty offset;
    offset.name = "frames";
    offset.label = "Offset";
    offset.description = "How many frames later the copies go (earlier when negative)";
    offset.kind = OpProperty::Kind::Int;
    offset.fallback = "1";
    offset.min = -100000.0f;
    offset.max = 100000.0f;
    anim_operator_add(
        "anim.keys_duplicate", "Duplicate Keys",
        "Copy the selected keys some frames later and select the copies",
        OPTYPE_REGISTER | OPTYPE_UNDO,
        [](Context &C) {
          Document &doc = *C.document;
          const std::vector<Layer *> layers = timeline_picked_layers(C);
          if (!layers_any_key_selected(layers)) {
            return OpStatus::Cancelled;
          }
          animation_record(doc);
          const int offset = keys_duplicate_offset(layers, op_arg_int(C, "frames", 1));
          const bool ignore = ignore_bones_arg(C);
          const bool keep_place = keep_place_arg(C);
          /* What the copies come from, for Ignore Bones and Keep Place: the frames and the document as
           * they were. */
          std::vector<std::pair<int, int>> frames;
          std::vector<std::pair<uint64_t, uint64_t>> ids;
          std::unique_ptr<Document> before;
          if (ignore || keep_place) {
            for (const auto &[frame, s] : layers_key_summary(layers)) {
              if (s.selected > 0) {
                frames.push_back({frame, std::max(1, frame + offset)});
              }
            }
            for (const Layer *l : layers) {
              ids.push_back({l->id, l->id});
            }
            before = std::make_unique<Document>(doc);
          }
          layers_duplicate_selected_keys(doc, layers, offset);
          if (ignore) {
            keys_ignore_bones(doc, *before, ids, frames);
          }
          if (keep_place) {
            std::vector<uint64_t> placed;
            for (const auto &[id, source] : ids) {
              placed.push_back(id);
            }
            keys_keep_place(doc, *before, placed, frames);
          }
          animation_evaluate(doc, doc.frame_current);
          return OpStatus::Finished;
        },
        {offset, ignore_bones_property(), keep_place_property()});
  }
  /* A property picked from the timeline's Keyed Here list. */
  anim_operator_add(
      "anim.keyed_go", "Go to Keyed Property",
      "Show a keyed property: go to its frame and select or flash it",
      OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
        Document &doc = *C.document;
        const std::string id_arg = op_arg(C, "layer");
        const uint64_t id = id_arg.empty() ? 0 : std::strtoull(id_arg.c_str(), nullptr, 10);
        Layer &simulation = document_simulation(doc);
        Layer *layer = id != 0 && id == simulation.id ? &simulation : layer_find(doc, id);
        std::vector<std::string> paths;
        const std::string all_paths = op_arg(C, "paths");
        for (size_t at = 0; !all_paths.empty();) {
          const size_t bar = all_paths.find('|', at);
          paths.push_back(all_paths.substr(at, bar == std::string::npos ? std::string::npos : bar - at));
          if (bar == std::string::npos) {
            break;
          }
          at = bar + 1;
        }
        if (!layer || paths.empty() || paths.front().empty()) {
          return OpStatus::Cancelled;
        }
        const int frame = op_arg_int(C, "frame", -1);
        if (frame >= 0) {
          document_frame_go(doc, frame);
        }
        const bool extend = op_arg(C, "extend") == "1";
        const std::string &path = paths.front();
        WindowManager &wm = *C.wm;
        const auto show = [&](int tab, const char *panel) {
          wm.properties_tab_request = tab;
          wm.properties_flash = {};
          wm.properties_flash.layer = layer->id;
          wm.properties_flash.path = path;
          wm.properties_flash.panel = panel;
        };
        /* The document's Simulation settings: the Document tab. */
        if (layer == &simulation) {
          show(0, "Simulation");
          return OpStatus::Finished;
        }
        /* The camera's: pick it, and show its tab. */
        if (layer->id == CAMERA_LAYER_ID) {
          layer->selected = true;
          show(7, "Camera");
          return OpStatus::Finished;
        }
        /* A bone's: select the bone (its constraint settings also show in Bone Constraints). */
        if (path.rfind("bones[\"", 0) == 0) {
          const size_t close = bone_path_name_end(path);
          const std::string name = close == std::string::npos ? std::string() : path.substr(7, close - 7);
          Bone *bone = nullptr;
          for (Bone &b : layer->bones) {
            bone = b.name == name ? &b : bone;
          }
          if (!bone) {
            return OpStatus::Cancelled;
          }
          doc.active_layer = layer->id;
          if (!extend) {
            armature_deselect_all(*layer);
          }
          bone_select(*bone, true);
          layer->active_bone = bone->id;
          if (const size_t c = path.find(".constraints[", close); c != std::string::npos) {
            const size_t index = size_t(std::atoi(path.c_str() + c + 13));
            if (index < bone->constraints.size()) {
              bone->constraints[index].expanded = true;
            }
            show(4, "");
          }
          return OpStatus::Finished;
        }
        /* Points, curve points and handles: select them, staying in the layer worked in when they
         * can be edited from it, else going to theirs. */
        if (path.rfind("points[", 0) == 0 || path.rfind("curves[", 0) == 0) {
          std::vector<Layer *> editing = editable_layers(C);
          if (std::find(editing.begin(), editing.end(), layer) == editing.end()) {
            doc.active_layer = layer->id;
            editing = editable_layers(C);
          }
          if (!extend) {
            for (Layer *l : editing) {
              for (MeshPoint &p : l->drawing.points) {
                p.selected = false;
              }
              for (Curve &curve : l->drawing.curves) {
                for (CurvePoint &cp : curve.points) {
                  cp.select_in = cp.select_out = false;
                }
              }
            }
          }
          wm.tool_settings.select_mode = SelectMode::Point;
          VectorDrawing &d = layer->drawing;
          for (const std::string &p : paths) {
            size_t after = 0;
            const int a = path_index(p, 0, &after);
            const int b = p.rfind("curves[", 0) == 0 ? path_index(p, after) : -1;
            if (p.rfind("points[", 0) == 0 && a >= 0 && a < int(d.points.size())) {
              d.points[a].selected = true;
            }
            else if (p.rfind("curves[", 0) == 0 && a >= 0 && a < int(d.curves.size()) && b >= 0 &&
                     b < int(d.curves[a].points.size()))
            {
              CurvePoint &cp = d.curves[a].points[b];
              if (p.find(".handle_in") != std::string::npos) {
                cp.select_in = true;
              }
              else if (p.find(".handle_out") != std::string::npos) {
                cp.select_out = true;
              }
              else if (cp.point >= 0 && cp.point < int(d.points.size())) {
                d.points[cp.point].selected = true;
              }
            }
          }
          return OpStatus::Finished;
        }
        /* A shape's color: its points picked, so the Shape card with it shows. */
        if (const Shape *shape = layer_color_shape(*layer, path)) {
          doc.active_layer = layer->id;
          VectorDrawing &d = layer->drawing;
          for (MeshPoint &p : d.points) {
            p.selected = p.selected && extend;
          }
          for (const int p : shape_points(d, *shape)) {
            d.points[size_t(p)].selected = true;
          }
          show(10, "");
          return OpStatus::Finished;
        }
        /* The layer's own settings: the Layer tab. */
        doc.active_layer = layer->id;
        show(1, path == "visible"                                               ? "Layer"
                : path == "opacity"                                             ? "Compositing"
                : path == "position" || path == "rotation" || path == "scale" || path == "shear" ? "Transform"
                                                                                : "");
        return OpStatus::Finished;
      });
  anim_operator_add("anim.keys_copy", "Copy Keys",
                    "Copy the selected keys, to paste in any action",
                    OPTYPE_REGISTER, [](Context &C) {
                      animation_record(*C.document);
                      const int copied = layers_copy_selected_keys(*C.document, timeline_picked_layers(C));
                      if (copied == 0) {
                        report(ReportType::Warning, "Select keys to copy");
                        return OpStatus::Cancelled;
                      }
                      key_clipboard_set_source(*C.document);
                      report(ReportType::Info, "Copied " + std::to_string(copied) + (copied == 1 ? " key" : " keys"));
                      return OpStatus::Finished;
                    });
  anim_operator_add("anim.keys_paste", "Paste Keys",
                    "Paste the copied keys here; on frame 0 they set the setup pose",
                    OPTYPE_REGISTER | OPTYPE_UNDO, [](Context &C) {
                      if (key_clipboard_empty()) {
                        report(ReportType::Warning, "Copy keys first (Ctrl C in the timeline)");
                        return OpStatus::Cancelled;
                      }
                      Document &doc = *C.document;
                      animation_record(doc);
                      /* On frame 0 the first copied key becomes the setup pose, as a move there with
                       * Keep Poses: every other frame keeps the pose it had. */
                      SetupSnapshot before;
                      if (doc.frame_current == 0) {
                        std::vector<uint64_t> ids;
                        for (const Layer *l : timeline_layers(C)) {
                          ids.push_back(l->id);
                        }
                        before = setup_snapshot(doc, ids);
                      }
                      const bool ignore = ignore_bones_arg(C);
                      const bool keep_place = keep_place_arg(C);
                      std::vector<std::pair<uint64_t, uint64_t>> ids;
                      std::vector<std::pair<int, int>> frames;
                      std::vector<PastedChannel> channels;
                      std::unique_ptr<Document> was;
                      if (keep_place) {
                        was = std::make_unique<Document>(doc);
                      }
                      const int pasted = layers_paste_keys(doc, timeline_layers(C), doc.frame_current, &ids, &frames, &channels);
                      if (pasted == 0) {
                        report(ReportType::Warning, "The copied keys' layers aren't selected");
                        return OpStatus::Cancelled;
                      }
                      /* What was pasted is what is picked. */
                      media_clips_deselect(doc);
                      if (ignore && key_clipboard_source()) {
                        keys_ignore_bones(doc, *key_clipboard_source(), ids, frames);
                      }
                      if (keep_place) {
                        std::vector<uint64_t> placed;
                        for (const auto &[id, source] : ids) {
                          placed.push_back(id);
                        }
                        keys_keep_place(doc, *was, placed, frames);
                      }
                      if (const std::string went = driver_two_way_pasted(doc, channels); !went.empty()) {
                        report(ReportType::Info, went);
                      }
                      if (doc.frame_current == 0) {
                        animation_record(doc);
                        keep_poses(doc, before);
                        C.undo_name = "Paste Keys as the Setup Pose";
                      }
                      animation_evaluate(doc, doc.frame_current);
                      return OpStatus::Finished;
                    },
                    {ignore_bones_property(), keep_place_property()});
  /* G, S and Shift D over the timeline: ask the timeline to move, scale or duplicate-and-move the
   * selected keys by mouse. */
  {
    /* B over the timeline: the next drag there picks keys with a box, even from a key or the ruler. */
    OperatorType ot;
    ot.idname = "anim.keys_select_box";
    ot.name = "Box Select Keys";
    ot.description = "Drag a box to select keys, starting anywhere (Shift: add, Ctrl: remove)";
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      C.wm->timeline_box_request = true;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  for (const char kind : {'G', 'S', 'D'}) {
    OperatorType ot;
    ot.idname = kind == 'G' ? "anim.keys_transform_move"
                : kind == 'S' ? "anim.keys_transform_scale"
                              : "anim.keys_duplicate_move";
    ot.name = kind == 'G' ? "Grab Keys" : kind == 'S' ? "Scale Keys" : "Duplicate Keys";
    ot.description = kind == 'G'   ? "Move the selected keys with the mouse"
                     : kind == 'S' ? "Scale the selected keys with the mouse"
                                   : "Copy the selected keys and move the copies with the mouse";
    ot.poll = [](Context &C) { return layers_any_key_selected(timeline_layers(C)); };
    ot.exec = [kind](Context &C) {
      if (!layers_any_key_selected(timeline_picked_layers(C))) {
        return OpStatus::Cancelled;
      }
      C.wm->timeline_transform_request = kind;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }

  for (const int dir : {1, -1}) {
    OperatorType ot;
    ot.idname = dir > 0 ? "screen.keyframe_jump_next" : "screen.keyframe_jump_prev";
    ot.name = dir > 0 ? "Jump to Next Keyframe" : "Jump to Previous Keyframe";
    ot.description = dir > 0 ? "Jump to the next keyframe of the active and selected layers"
                             : "Jump to the previous keyframe of the active and selected layers";
    ot.exec = [dir](Context &C) {
      const int frame = key_frame_beside(C, dir);
      if (frame < 0) {
        report(ReportType::Info, "No more keyframes to jump to in this direction");
        return OpStatus::Cancelled;
      }
      C.document->frame_current = frame;
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
}

}  // namespace oanim
