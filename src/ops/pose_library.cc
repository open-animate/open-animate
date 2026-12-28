/* The pose library: poses kept in the file and shown on the Asset Shelf's Poses (editors/asset_shelf.cc). A
 * pose is Copy Pose's record (ops/pose_clipboard.cc) of the bones and points selected when it was saved, filed under one of the document's collections: the shelf shows it while anything
 * in that collection is selected. Applying it is Paste Pose as Keys onto the bones and points it was saved from,
 * wherever they are in the file and whatever is active; Auto Keying keys it. */

#include "ops/pose_library.hh"

#include <algorithm>
#include <functional>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>

#include <nlohmann/json.hpp>

#include "anim/animation.hh"
#include "anim/controller.hh"
#include "anim/controller_preview.hh"
#include "anim/deform.hh"
#include "anim/merge.hh"
#include "core/log.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "ops/operator.hh"
#include "ops/pose_apply.hh"
#include "wm/context.hh"

namespace oanim {

using json = nlohmann::ordered_json;

PoseAsset *pose_asset_find(Document &doc, uint64_t id)
{
  for (PoseAsset &p : doc.poses) {
    if (p.id == id) {
      return &p;
    }
  }
  return nullptr;
}

const PoseAsset *pose_asset_find(const Document &doc, uint64_t id)
{
  return pose_asset_find(const_cast<Document &>(doc), id);
}

namespace {

std::string trimmed(const std::string &s)
{
  const auto first = s.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) {
    return {};
  }
  return s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
}

std::string lower(std::string s)
{
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return s;
}

/* A saved pose's pairs of numbers, as Copy Pose writes them. */
float2 pair_of(const json &j, const char *name)
{
  const auto it = j.find(name);
  return it != j.end() && it->is_array() && it->size() == 2 && (*it)[0].is_number() && (*it)[1].is_number() ?
             float2{(*it)[0].get<float>(), (*it)[1].get<float>()} :
             float2();
}

void pair_set(json &j, const char *name, float2 v)
{
  j[name] = json::array({v.x, v.y});
}

float number_of(const json &j, const char *name)
{
  const auto it = j.find(name);
  return it != j.end() && it->is_number() ? it->get<float>() : 0.0f;
}

/* Whether `lj`, a layer in a saved pose, is `layer`: by id, or by name where its own is gone. */
bool pose_layer_is(const Document &doc, const json &lj, const Layer &layer)
{
  const uint64_t id = lj.value("id", uint64_t(0));
  return id == layer.id || (!layer_find(doc, id) && lj.value("name", std::string()) == layer.name);
}

/* What saving a pose takes, as Copy Pose: the selected bones of the bone layer and its sub bone groups (each with its
 * bone layer), and the drawings with points selected. */
void selection(Context &C, std::vector<std::pair<Layer *, Bone *>> &r_bones, std::vector<Layer *> &r_drawings)
{
  for (Layer *rig : pose_rigs(C)) {
    for (Bone &b : rig->bones) {
      if (b.selected) {
        r_bones.push_back({rig, &b});
      }
    }
  }
  for (Layer *l : pose_drawings(C)) {
    if (std::any_of(l->drawing.points.begin(), l->drawing.points.end(),
                    [](const MeshPoint &p) { return p.selected; }))
    {
      r_drawings.push_back(l);
    }
  }
}

/* `name`, or with .001, .002... after it while another pose in the same collection has it. */
std::string unique_pose_name(const Document &doc, uint64_t collection, const std::string &name, uint64_t skip)
{
  const auto taken = [&](const std::string &n) {
    return std::any_of(doc.poses.begin(), doc.poses.end(),
                       [&](const PoseAsset &p) { return p.id != skip && p.collection == collection && p.name == n; });
  };
  if (!taken(name)) {
    return name;
  }
  for (int i = 1;; i++) {
    char suffix[16];
    std::snprintf(suffix, sizeof(suffix), ".%03d", i);
    if (!taken(name + suffix)) {
      return name + suffix;
    }
  }
}

/* The pose the operator's `pose` argument names (its id), warning when there is none. */
PoseAsset *pose_arg(Context &C)
{
  const std::string text = op_arg(C, "pose");
  PoseAsset *pose = text.empty() ? nullptr : pose_asset_find(*C.document, std::strtoull(text.c_str(), nullptr, 10));
  if (!pose) {
    report(ReportType::Warning, text.empty() ? "Which pose? (pose=<its id>)" : "No pose " + text);
  }
  return pose;
}

json pose_json(const PoseAsset &pose)
{
  json j = json::parse(pose.pose, nullptr, false);
  return j.is_object() ? j : json();
}

/* A collection by name ("" none, 0), else false (warned). */
bool collection_arg(Context &C, const char *name, uint64_t *r_id)
{
  const std::string text = trimmed(op_arg(C, name));
  *r_id = 0;
  if (text.empty()) {
    return true;
  }
  const Collection *c = collection_find_by_name(*C.document, text);
  if (!c) {
    report(ReportType::Warning, "No collection named " + text);
    return false;
  }
  *r_id = c->id;
  return true;
}

std::string what_text(int bones, int points)
{
  std::string what;
  if (bones > 0) {
    what = std::to_string(bones) + (bones == 1 ? " bone" : " bones");
  }
  if (points > 0) {
    what += (what.empty() ? "" : " and ") + std::to_string(points) + (points == 1 ? " point" : " points");
  }
  return what;
}

/* A copy of `doc` posed off frame 0 (frame 1 for frame 0, where poses don't go), and a Context on it. */
void off_setup_copy(const Document &doc, Document &r_copy)
{
  r_copy = doc;
  if (r_copy.frame_current == 0) {
    r_copy.frame_current = 1;
    animation_evaluate(r_copy, 1);
  }
}

/* Puts `pose` on a copy (flipped or not) and records exactly what it posed there: the pose, flipped. */
json pose_flipped_record(const Document &doc, const json &pose, int *r_bones, int *r_points)
{
  Document copy;
  off_setup_copy(doc, copy);
  Context C;
  C.document = &copy;
  std::vector<std::pair<uint64_t, uint64_t>> bones;
  std::vector<std::pair<uint64_t, size_t>> points;
  PoseApplyOptions options;
  options.anywhere = true;
  options.quiet = true;
  options.r_bones = &bones;
  options.r_points = &points;
  *r_bones = *r_points = 0;
  if (pose_apply(C, pose, true, options) != OpStatus::Finished) {
    return json();
  }
  /* Selected there: just what it posed. */
  std::vector<Layer *> rigs;
  for (const auto &[layer, bone] : bones) {
    Layer *rig = layer_find(copy, layer);
    if (std::find(rigs.begin(), rigs.end(), rig) == rigs.end()) {
      rigs.push_back(rig);
    }
  }
  for (Layer *rig : rigs) {
    for (Bone &b : rig->bones) {
      b.selected = std::find(bones.begin(), bones.end(), std::pair{rig->id, b.id}) != bones.end();
    }
  }
  std::vector<Layer *> drawings;
  for (const auto &[layer, i] : points) {
    Layer *l = layer_find(copy, layer);
    if (std::find(drawings.begin(), drawings.end(), l) == drawings.end()) {
      for (MeshPoint &p : l->drawing.points) {
        p.selected = false;
      }
      drawings.push_back(l);
    }
  }
  for (const auto &[layer, i] : points) {
    layer_find(copy, layer)->drawing.points[i].selected = true;
  }
  return pose_record(copy, rigs, drawings, r_bones, r_points);
}

/* Registers an undoable poselib operator. */
void poselib_operator(const char *idname, const char *name, const char *description, bool (*poll)(Context &),
                      OpStatus (*exec)(Context &), std::vector<OpProperty> props = {})
{
  OperatorType ot;
  ot.idname = idname;
  ot.name = name;
  ot.description = description;
  ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  ot.poll = poll;
  ot.exec = exec;
  ot.props = std::move(props);
  operators().add(std::move(ot));
}

bool has_document(Context &C)
{
  return C.document != nullptr;
}

bool has_selection(Context &C)
{
  return C.document && pose_anything_selected(C);
}

}  // namespace

PosesCarried::PosesCarried(Document &doc, const std::vector<uint64_t> &drawings)
    : doc_(doc), drawings_(drawings), shown_(doc.poses.size()), changed_(doc.poses.size(), 0)
{
  for (const PoseAsset &pose : doc.poses) {
    poses_.push_back(json::parse(pose.pose, nullptr, false));
  }
  for (size_t n = 0; n < poses_.size(); n++) {
    posed(n, [&](json &, const Layer &layer, const std::vector<Transform2D> &skins) {
      Drawing &at = shown_[n][layer.id];
      const VectorDrawing &d = layer.drawing;
      for (size_t i = 0; i < d.points.size(); i++) {
        at.points[d.points[i].id] = skins[i].apply(d.points[i].pos);
      }
      for (size_t c = 0; c < d.curves.size(); c++) {
        for (size_t j = 0; j < d.curves[c].points.size(); j++) {
          const CurvePoint &cp = d.curves[c].points[j];
          at.handles[{c, j}] = {skins[size_t(cp.point)].apply_vector(cp.handle_in),
                                skins[size_t(cp.point)].apply_vector(cp.handle_out)};
        }
      }
    });
  }
}

/* `f` for each of the drawings pose `n` holds points of, with the pose on (in a copy). */
void PosesCarried::posed(size_t n, const std::function<void(json &, const Layer &, const std::vector<Transform2D> &)> &f)
{
  if (!poses_[n].is_object() || !poses_[n].contains("layers")) {
    return;
  }
  Document copy;
  for (json &lj : poses_[n]["layers"]) {
    if (!lj.contains("points")) {
      continue;
    }
    for (const uint64_t id : drawings_) {
      const Layer *layer = layer_find(doc_, id);
      if (!layer || !pose_layer_is(doc_, lj, *layer)) {
        continue;
      }
      if (copy.layers.empty()) {
        off_setup_copy(doc_, copy);
        copy.springs_still = true;
        Context C;
        C.document = &copy;
        PoseApplyOptions options;
        options.anywhere = true;
        options.quiet = true;
        options.warn = false;
        if (pose_apply(C, poses_[n], false, options) != OpStatus::Finished) {
          return;
        }
        animation_refresh_action_bones(copy);
      }
      const Layer &with = *layer_find(copy, id);
      std::vector<Transform2D> skins = layer_point_skins(copy, with);
      skins.resize(with.drawing.points.size());
      f(lj, with, skins);
      break;
    }
  }
}

void PosesCarried::bones(const SetupSnapshot &before)
{
  for (const SetupSnapshot::LayerSetup &s : before.layers) {
    const Layer *layer = layer_find(doc_, s.layer);
    for (size_t n = 0; layer && n < poses_.size(); n++) {
      if (!poses_[n].is_object() || !poses_[n].contains("layers")) {
        continue;
      }
      for (json &lj : poses_[n]["layers"]) {
        if (!lj.contains("bones") || !pose_layer_is(doc_, lj, *layer)) {
          continue;
        }
        for (json &bj : lj["bones"]) {
          const Bone *b = bone_find_by_name(*layer, bj.value("name", std::string()));
          const auto it = b ? s.bones.find(b->id) : s.bones.end();
          /* (A controller's pose is its knob's frames in its box, wherever the box is.) */
          if (it == s.bones.end() || bone_is_controller(*b)) {
            continue;
          }
          const SetupSnapshot::BoneSetup &was = it->second;
          const BoneCopyShift copied = bone_copy_shift(*layer, *b, s.bones);
          if (length(b->setup_position - was.position) <= 1e-9f && std::fabs(b->setup_angle - was.angle) <= 1e-9f &&
              was.hung == 0.0f && !copied.any())
          {
            continue;
          }
          /* As its keys are (keep_poses). */
          const float2 where = was.position + rotate(pair_of(bj, "transform"), was.angle) + copied.position;
          pair_set(bj, "transform", rotate(where - b->setup_position, -b->setup_angle));
          pair_set(bj, "transform_add", rotate(pair_of(bj, "transform_add"), was.angle - b->setup_angle));
          bj["turn"] = number_of(bj, "turn") + was.angle + was.hung - b->setup_angle + copied.angle;
          if (bj.contains("setup_angle")) {
            pair_set(bj, "setup_position", b->setup_position);
            bj["setup_angle"] = b->setup_angle;
          }
          changed_[n] = 1;
        }
      }
    }
  }
}

int PosesCarried::finish()
{
  int count = 0;
  for (size_t n = 0; n < poses_.size() && n < doc_.poses.size(); n++) {
    /* Each point by as much as puts it back where it showed, in the space its bones put it in now. */
    posed(n, [&](json &lj, const Layer &layer, const std::vector<Transform2D> &skins) {
      const Drawing &was = shown_[n][layer.id];
      const VectorDrawing &d = layer.drawing;
      std::map<uint64_t, size_t> points;
      for (size_t i = 0; i < d.points.size(); i++) {
        if (std::fabs(skins[i].a * skins[i].d - skins[i].b * skins[i].c) > 1e-6f) {
          points[d.points[i].id] = i;
        }
      }
      for (json &pj : lj["points"]) {
        const auto it = points.find(pj.value("id", uint64_t(0)));
        const auto at = it != points.end() ? was.points.find(it->first) : was.points.end();
        if (at == was.points.end()) {
          continue;
        }
        const MeshPoint &p = d.points[it->second];
        const float2 by = skins[it->second].inverted().apply(at->second) - p.pos;
        if (length(by) > 1e-5f) {
          pair_set(pj, "key", pair_of(pj, "key") + by);
          changed_[n] = 1;
        }
        if (pj.contains("setup")) {
          pair_set(pj, "setup", p.setup_pos);
        }
      }
      if (!lj.contains("curve_points")) {
        return;
      }
      for (json &cj : lj["curve_points"]) {
        const size_t c = cj.value("curve", size_t(0)), j = cj.value("index", size_t(0));
        const auto it = points.find(cj.value("point", uint64_t(0)));
        const auto at = was.handles.find({c, j});
        if (it == points.end() || at == was.handles.end() || !cj.contains("in") ||
            size_t(d.curves[c].points[j].point) != it->second)
        {
          continue;
        }
        const CurvePoint &cp = d.curves[c].points[j];
        for (const bool in : {true, false}) {
          const float2 now = in ? cp.handle_in : cp.handle_out, setup = in ? cp.setup_in : cp.setup_out;
          const float2 wanted = skins[it->second].inverted().apply_vector(in ? at->second.first : at->second.second);
          const char *name = in ? "in" : "out", *setup_name = in ? "setup_in" : "setup_out";
          if (distance(now, wanted) > 1e-5f) {
            const float near = (in ? cp.change_in : cp.change_out).x;
            pair_set(cj, name, pair_of(cj, name) + handle_change(setup, wanted, near, in) - handle_change(setup, now, near, in));
            changed_[n] = 1;
          }
          if (cj.contains(setup_name)) {
            pair_set(cj, setup_name, setup);
          }
        }
      }
    });
    if (changed_[n]) {
      doc_.poses[n].pose = poses_[n].dump();
      count++;
    }
  }
  return count;
}

std::vector<uint64_t> pose_selection_collections(Context &C)
{
  std::vector<uint64_t> out;
  if (!C.document) {
    return out;
  }
  std::vector<std::pair<Layer *, Bone *>> bones;
  std::vector<Layer *> drawings;
  selection(C, bones, drawings);
  std::set<uint64_t> held;
  for (const auto &[rig, b] : bones) {
    held.insert(b->collections.begin(), b->collections.end());
  }
  for (const Layer *l : drawings) {
    held.insert(l->collections.begin(), l->collections.end());
  }
  /* The layers picked in the Layers editor (the active one too), whether or not any of their points are. */
  for (const Layer *l : document_layers_flat(*C.document)) {
    if (l->selected || l->id == C.document->active_layer) {
      held.insert(l->collections.begin(), l->collections.end());
    }
  }
  for (const Collection &c : C.document->collections) {
    if (held.count(c.id)) {
      out.push_back(c.id);
    }
  }
  return out;
}

/* The rows the selection or the search gives, before the pinned ones go first. */
static std::vector<PoseShelfRow> pose_shelf_rows_found(const Document &doc, Context &C, const std::string &needle,
                                                       const std::function<std::vector<uint64_t>(uint64_t, bool)> &poses_in)
{
  std::vector<PoseShelfRow> rows;
  /* A typed search looks through every pose (Unsorted too), so one tagged with nothing picked can still be found. */
  if (!needle.empty()) {
    for (const Collection &c : doc.collections) {
      PoseShelfRow row{c.id, c.name, poses_in(c.id, false)};
      if (!row.poses.empty()) {
        rows.push_back(std::move(row));
      }
    }
    if (PoseShelfRow row{0, "Unsorted", poses_in(0, true)}; !row.poses.empty()) {
      rows.push_back(std::move(row));
    }
    return rows;
  }
  /* Only the collections the selected bones and layers are tagged with that have poses (a tag with none, such as the
   * rig's bones', is no row: Save Pose in the header saves into one); nothing tagged picked, no rows. */
  for (const uint64_t id : pose_selection_collections(C)) {
    PoseShelfRow row{id, collection_name(doc, id), poses_in(id, false)};
    if (!row.poses.empty()) {
      rows.push_back(std::move(row));
    }
  }
  return rows;
}

std::vector<PoseShelfRow> pose_shelf_rows(Context &C, const std::string &search, const std::vector<uint64_t> &pinned)
{
  std::vector<PoseShelfRow> rows;
  if (!C.document) {
    return rows;
  }
  const Document &doc = *C.document;
  const std::string needle = lower(search);
  const auto poses_in = [&](uint64_t collection, bool unsorted) {
    std::vector<uint64_t> ids;
    for (const PoseAsset &p : doc.poses) {
      const bool in = unsorted ? !collection_find(doc, p.collection) : p.collection == collection;
      if (in && (needle.empty() || lower(p.name).find(needle) != std::string::npos)) {
        ids.push_back(p.id);
      }
    }
    return ids;
  };
  /* The pinned rows first, a collection gone read as Unsorted, each once. */
  std::vector<uint64_t> shown;
  for (const uint64_t id : pinned) {
    const bool unsorted = id == 0 || !collection_find(doc, id);
    const uint64_t key = unsorted ? 0 : id;
    if (std::find(shown.begin(), shown.end(), key) != shown.end()) {
      continue;
    }
    shown.push_back(key);
    PoseShelfRow row{key, unsorted ? "Unsorted" : collection_name(doc, id), poses_in(id, unsorted)};
    if (needle.empty() || !row.poses.empty()) {
      rows.push_back(std::move(row));
    }
  }
  for (PoseShelfRow &row : pose_shelf_rows_found(doc, C, needle, poses_in)) {
    if (std::find(shown.begin(), shown.end(), row.collection) == shown.end()) {
      rows.push_back(std::move(row));
    }
  }
  return rows;
}

/* Where every drawing drawn shows its points (document space), by layer: not one hidden by a group above it or
 * switched out. */
static std::map<uint64_t, std::vector<float2>> points_shown(const Document &doc)
{
  std::map<uint64_t, std::vector<float2>> out;
  for (const Layer *l : document_layers_flat(doc)) {
    if (l->type != LayerType::Vector || l->is_reference() || !layer_shown_in_document(doc, l->id)) {
      continue;
    }
    std::vector<Transform2D> skins = layer_point_skins(doc, *l);
    skins.resize(l->drawing.points.size());
    const Transform2D world = layer_world_transform(doc, l->id);
    std::vector<float2> &shown = out[l->id];
    for (size_t i = 0; i < l->drawing.points.size(); i++) {
      shown.push_back((world * skins[i]).apply(l->drawing.points[i].pos));
    }
  }
  return out;
}

bool pose_posed_copy(const Document &doc, const PoseAsset &pose, Document &r_copy, float2 *r_lo, float2 *r_hi,
                     std::vector<uint64_t> *r_layers)
{
  controller_document_generation();
  off_setup_copy(doc, r_copy);
  const json j = pose_json(pose);
  Context C;
  C.document = &r_copy;
  std::vector<std::pair<uint64_t, uint64_t>> bones;
  std::vector<std::pair<uint64_t, size_t>> points;
  PoseApplyOptions options;
  options.anywhere = true;
  options.quiet = true;
  options.warn = false;
  options.r_bones = &bones;
  options.r_points = &points;
  /* Framed on what the pose moves from the setup pose (whatever frame it is shown on): the same bones and points at
   * their setup places (no change from setup), against the pose. */
  std::map<uint64_t, std::vector<float2>> before;
  if (j.is_object() && j.contains("layers") && j["layers"].is_array()) {
    json rest_pose = j;
    for (json &lj : rest_pose["layers"]) {
      if (lj.contains("bones")) {
        for (json &bj : lj["bones"]) {
          bj["transform"] = json::array({0.0f, 0.0f});
          bj["turn"] = 0.0f;
        }
      }
      if (lj.contains("points")) {
        for (json &pj : lj["points"]) {
          pj["key"] = json::array({0.0f, 0.0f});
        }
      }
    }
    Document rest = r_copy;
    Context R;
    R.document = &rest;
    PoseApplyOptions quiet;
    quiet.anywhere = true;
    quiet.quiet = true;
    quiet.warn = false;
    if (pose_apply(R, rest_pose, false, quiet) == OpStatus::Finished) {
      animation_refresh_action_bones(rest);
    }
    before = points_shown(rest);
  }
  const bool posed = j.is_object() && pose_apply(C, j, false, options) == OpStatus::Finished;
  r_layers->clear();
  bool any = false;
  const auto add = [&](float2 q) {
    *r_lo = any ? float2(std::min(r_lo->x, q.x), std::min(r_lo->y, q.y)) : q;
    *r_hi = any ? float2(std::max(r_hi->x, q.x), std::max(r_hi->y, q.y)) : q;
    any = true;
  };
  const auto show = [&](uint64_t layer) {
    /* Shown inside the bone layer it is in (all of it, the pose seen on the character), or on its own. */
    const Layer *owner = layer_armature(r_copy, layer);
    const uint64_t id = owner ? owner->id : layer;
    if (std::find(r_layers->begin(), r_layers->end(), id) == r_layers->end()) {
      r_layers->push_back(id);
    }
  };
  if (posed) {
    /* What the bones it moved drive (a knob's actions) plays as they are now. */
    animation_refresh_action_bones(r_copy);
    for (const auto &[layer, bone] : bones) {
      if (std::find(r_layers->begin(), r_layers->end(), layer) == r_layers->end()) {
        r_layers->push_back(layer);
      }
    }
    /* Framed on what it moves (a bone's drawing, say, not the bone, which may sit anywhere). */
    const std::map<uint64_t, std::vector<float2>> after = points_shown(r_copy);
    for (const auto &[layer, now] : after) {
      const auto was = before.find(layer);
      if (was == before.end() || was->second.size() != now.size()) {
        continue;
      }
      bool moved = false;
      for (size_t i = 0; i < now.size(); i++) {
        if (distance(now[i], was->second[i]) > 1e-5f) {
          add(now[i]);
          moved = true;
        }
      }
      if (moved) {
        show(layer);
      }
    }
    /* Frame to Selected: its points where they show, in front of all else (any of them still in the file). */
    if (!pose.frame_points.empty()) {
      bool found = false;
      float2 lo, hi;
      for (const auto &[layer, shown] : after) {
        const Layer *l = layer_find(r_copy, layer);
        if (!l) {
          continue;
        }
        bool here = false;
        for (size_t i = 0; i < shown.size() && i < l->drawing.points.size(); i++) {
          const std::pair<uint64_t, uint64_t> key(layer, l->drawing.points[i].id);
          if (std::find(pose.frame_points.begin(), pose.frame_points.end(), key) == pose.frame_points.end()) {
            continue;
          }
          const float2 q = shown[i];
          lo = found ? float2(std::min(lo.x, q.x), std::min(lo.y, q.y)) : q;
          hi = found ? float2(std::max(hi.x, q.x), std::max(hi.y, q.y)) : q;
          found = here = true;
        }
        if (here) {
          show(layer);
        }
      }
      if (found) {
        *r_lo = lo;
        *r_hi = hi;
        any = true;
      }
    }
    /* Nothing it moves shows (the setup pose, a controller's box turned): the whole character. */
    if (!any) {
      for (const auto &[layer, shown] : after) {
        const Layer *owner = layer_armature(r_copy, layer);
        const bool in_rig = owner && std::find(r_layers->begin(), r_layers->end(), owner->id) != r_layers->end();
        const bool posed_drawing = std::any_of(points.begin(), points.end(), [&](const auto &p) { return p.first == layer; });
        if (in_rig || posed_drawing) {
          for (const float2 q : shown) {
            add(q);
          }
          show(layer);
        }
      }
    }
  }
  controller_document_generation_settle();
  return any;
}

/* Pose `asset`'s Frame to Selected points set to `points` (none: framed on what it moves), with collection=1 every pose
 * in its collection's. Cancelled when none changes. */
static OpStatus frame_points_set(Context &C, const PoseAsset &asset, const std::vector<std::pair<uint64_t, uint64_t>> &points)
{
  const uint64_t id = asset.id, collection = asset.collection;
  const bool all = op_arg_bool(C, "collection");
  bool changed = false;
  for (PoseAsset &p : C.document->poses) {
    if ((p.id == id || (all && p.collection == collection)) && p.frame_points != points) {
      p.frame_points = points;
      changed = true;
    }
  }
  return changed ? OpStatus::Finished : OpStatus::Cancelled;
}

void pose_thumbnail_square(float2 lo, float2 hi, float2 *r_center, float *r_side)
{
  *r_center = (lo + hi) * 0.5f;
  *r_side = std::max(std::max(hi.x - lo.x, hi.y - lo.y) * 1.4f, 0.05f);
}

void pose_library_operators_register()
{
  poselib_operator(
      "poselib.pose_new", "Save Pose",
      "Save the selected bones' and points' pose in the file",
      has_selection, [](Context &C) {
        Document &doc = *C.document;
        const std::string name = trimmed(op_arg(C, "name"));
        if (name.empty()) {
          report(ReportType::Warning, "Enter a name");
          return OpStatus::Cancelled;
        }
        int bones = 0, points = 0;
        const json pose = pose_copy_json(C, &bones, &points);
        if (bones + points == 0) {
          report(ReportType::Warning, "Select bones or points to save a pose");
          return OpStatus::Cancelled;
        }
        uint64_t collection = 0;
        if (op_has_arg(C, "new_collection")) {
          const std::string text = trimmed(op_arg(C, "new_collection"));
          if (text.empty()) {
            report(ReportType::Warning, "Name the new collection");
            return OpStatus::Cancelled;
          }
          collection = collection_new(doc, text).id;
          /* The selection put in it, so the pose shows while any of it is selected; on the panel of the bone layer
           * it is in. */
          std::vector<std::pair<Layer *, Bone *>> picked_bones;
          std::vector<Layer *> picked_drawings;
          selection(C, picked_bones, picked_drawings);
          std::set<uint64_t> panels;
          for (auto &[rig, b] : picked_bones) {
            b->collections.push_back(collection);
            panels.insert(rig->id);
          }
          for (Layer *d : picked_drawings) {
            d->collections.push_back(collection);
            if (const Layer *owner = layer_armature(doc, d->id)) {
              panels.insert(owner->id);
            }
          }
          for (const uint64_t id : panels) {
            bone_collection_ensure(*layer_find(doc, id), collection);
          }
        }
        else if (!collection_arg(C, "collection", &collection)) {
          return OpStatus::Cancelled;
        }
        PoseAsset asset;
        asset.id = doc.next_pose_id++;
        asset.name = unique_pose_name(doc, collection, name, 0);
        asset.collection = collection;
        asset.pose = pose.dump();
        doc.poses.push_back(asset);
        report(ReportType::Info, "Saved the pose " + asset.name + " (" + what_text(bones, points) + ")");
        return OpStatus::Finished;
      });

  poselib_operator(
      "poselib.apply", "Apply Pose",
      "Apply the pose to the bones and points it was saved from",
      has_document,
      [](Context &C) {
        PoseAsset *asset = pose_arg(C);
        if (!asset) {
          return OpStatus::Cancelled;
        }
        const json pose = pose_json(*asset);
        if (pose.is_null()) {
          report(ReportType::Warning, "The pose " + asset->name + " can't be read");
          return OpStatus::Cancelled;
        }
        const std::string name = asset->name;
        const bool flipped = op_arg_bool(C, "flipped");
        std::vector<std::pair<uint64_t, uint64_t>> bones;
        std::vector<std::pair<uint64_t, size_t>> points;
        PoseApplyOptions options;
        options.anywhere = true;
        options.quiet = true;
        options.key_chains = true;
        options.selected_only = op_arg_bool(C, "selected_only");
        options.r_bones = &bones;
        options.r_points = &points;
        const OpStatus status = pose_apply(C, pose, flipped, options);
        if (status == OpStatus::Finished) {
          const std::string what = "Applied " + name + (flipped ? " flipped" : "") + " to " +
                                   what_text(int(bones.size()), int(points.size()));
          op_note(what);
          report(ReportType::Info, what);
          C.undo_name = "Apply Pose " + name;
        }
        return status;
      },
      {op_bool_property("flipped", "Flipped", "Mirrored left to right", "0"),
       op_bool_property("selected_only", "Selected Only",
                        "Apply only onto the selected bones and points", "0")});

  poselib_operator(
      "poselib.replace", "Replace with Current Pose",
      "Save the selected pose over this pose",
      has_selection, [](Context &C) {
        PoseAsset *asset = pose_arg(C);
        if (!asset) {
          return OpStatus::Cancelled;
        }
        int bones = 0, points = 0;
        const json pose = pose_copy_json(C, &bones, &points);
        if (bones + points == 0) {
          report(ReportType::Warning, "Select bones or points to save a pose");
          return OpStatus::Cancelled;
        }
        asset->pose = pose.dump();
        report(ReportType::Info, "Replaced " + asset->name + " with the pose of " + what_text(bones, points));
        return OpStatus::Finished;
      });

  poselib_operator(
      "poselib.frame_selected", "Frame to Selected",
      "Frame the pose's thumbnail on the selected points",
      has_document,
      [](Context &C) {
        const PoseAsset *asset = pose_arg(C);
        if (!asset) {
          return OpStatus::Cancelled;
        }
        std::vector<std::pair<uint64_t, uint64_t>> picked;
        for (const Layer *l : pose_drawings(C)) {
          for (const MeshPoint &p : l->drawing.points) {
            if (p.selected) {
              picked.emplace_back(l->id, p.id);
            }
          }
        }
        if (picked.empty()) {
          report(ReportType::Warning, "Select the points its thumbnail should show");
          return OpStatus::Cancelled;
        }
        /* In one order whichever drawing is active, so the same points are the same frame. */
        std::sort(picked.begin(), picked.end());
        return frame_points_set(C, *asset, picked);
      },
      {op_bool_property("collection", "Whole Collection", "Every pose in its collection", "0")});

  poselib_operator(
      "poselib.frame_pose", "Frame to Pose",
      "Frame the pose's thumbnail on what it moves again",
      has_document,
      [](Context &C) {
        const PoseAsset *asset = pose_arg(C);
        return asset ? frame_points_set(C, *asset, {}) : OpStatus::Cancelled;
      },
      {op_bool_property("collection", "Whole Collection", "Every pose in its collection", "0")});

  poselib_operator("poselib.rename", "Rename Pose", "Rename the pose", has_document, [](Context &C) {
    PoseAsset *asset = pose_arg(C);
    if (!asset) {
      return OpStatus::Cancelled;
    }
    const std::string name = trimmed(op_arg(C, "name"));
    if (name.empty()) {
      report(ReportType::Warning, "Enter a name");
      return OpStatus::Cancelled;
    }
    const std::string unique = unique_pose_name(*C.document, asset->collection, name, asset->id);
    if (unique == asset->name) {
      return OpStatus::Cancelled;
    }
    asset->name = unique;
    return OpStatus::Finished;
  });

  poselib_operator("poselib.move", "Move to Collection",
                   "Move the pose to another collection", has_document,
                   [](Context &C) {
                     PoseAsset *asset = pose_arg(C);
                     uint64_t collection = 0;
                     if (!asset || !collection_arg(C, "collection", &collection)) {
                       return OpStatus::Cancelled;
                     }
                     if (collection == asset->collection) {
                       return OpStatus::Cancelled;
                     }
                     asset->name = unique_pose_name(*C.document, collection, asset->name, asset->id);
                     asset->collection = collection;
                     report(ReportType::Info, "Moved " + asset->name + " to " +
                                                  (collection ? collection_name(*C.document, collection) : "no collection"));
                     return OpStatus::Finished;
                   });

  poselib_operator("poselib.duplicate", "Duplicate Pose", "Duplicate the pose in the same collection",
                   has_document, [](Context &C) {
                     Document &doc = *C.document;
                     PoseAsset *asset = pose_arg(C);
                     if (!asset) {
                       return OpStatus::Cancelled;
                     }
                     PoseAsset copy = *asset;
                     copy.id = doc.next_pose_id++;
                     copy.name = unique_pose_name(doc, copy.collection, copy.name, 0);
                     const auto at = std::find_if(doc.poses.begin(), doc.poses.end(),
                                                  [&](const PoseAsset &p) { return p.id == asset->id; });
                     doc.poses.insert(at + 1, copy);
                     report(ReportType::Info, "Duplicated as " + copy.name);
                     return OpStatus::Finished;
                   });

  poselib_operator(
      "poselib.flip_copy", "Save Flipped Copy",
      "Make a mirrored copy of the pose for the other side",
      has_document, [](Context &C) {
        Document &doc = *C.document;
        PoseAsset *asset = pose_arg(C);
        if (!asset) {
          return OpStatus::Cancelled;
        }
        int bones = 0, points = 0;
        const json pose = pose_json(*asset);
        const json flipped = pose.is_null() ? json() : pose_flipped_record(doc, pose, &bones, &points);
        if (bones + points == 0) {
          report(ReportType::Warning, "None of the pose's bones and points is here to flip");
          return OpStatus::Cancelled;
        }
        PoseAsset copy;
        copy.id = doc.next_pose_id++;
        copy.collection = asset->collection;
        if (const std::string other = bone_mirror_name(collection_name(doc, asset->collection));
            asset->collection && other != collection_name(doc, asset->collection))
        {
          if (const Collection *c = collection_find_by_name(doc, other)) {
            copy.collection = c->id;
          }
        }
        const std::string mirrored = bone_mirror_name(asset->name);
        copy.name = unique_pose_name(doc, copy.collection, mirrored != asset->name ? mirrored : asset->name + " Flipped",
                                     0);
        copy.pose = flipped.dump();
        /* Its bones and drawings put in its collection, so it shows while they are selected (Ears made from Ear_L
         * then holds Ear_R too). */
        if (copy.collection) {
          for (const json &lj : flipped["layers"]) {
            Layer *l = layer_find(doc, lj.value("id", uint64_t(0)));
            if (!l) {
              continue;
            }
            const auto join = [&](std::vector<uint64_t> &ids) {
              if (std::find(ids.begin(), ids.end(), copy.collection) == ids.end()) {
                ids.push_back(copy.collection);
              }
            };
            if (lj.contains("bones")) {
              for (const json &bj : lj["bones"]) {
                for (Bone &b : l->bones) {
                  if (b.name == bj.value("name", std::string())) {
                    join(b.collections);
                  }
                }
              }
              bone_collection_ensure(*l, copy.collection);
            }
            if (lj.contains("points")) {
              join(l->collections);
              if (const Layer *owner = layer_armature(doc, l->id)) {
                bone_collection_ensure(*layer_find(doc, owner->id), copy.collection);
              }
            }
          }
        }
        const auto at = std::find_if(doc.poses.begin(), doc.poses.end(),
                                     [&](const PoseAsset &p) { return p.id == asset->id; });
        doc.poses.insert(at + 1, copy);
        report(ReportType::Info, "Saved " + copy.name + ", flipped (" + what_text(bones, points) + ")");
        return OpStatus::Finished;
      });

  poselib_operator("poselib.delete", "Delete Pose", "Delete the pose from the file", has_document, [](Context &C) {
    PoseAsset *asset = pose_arg(C);
    if (!asset) {
      return OpStatus::Cancelled;
    }
    const std::string name = asset->name;
    const uint64_t id = asset->id;
    std::erase_if(C.document->poses, [&](const PoseAsset &p) { return p.id == id; });
    report(ReportType::Info, "Deleted the pose " + name);
    return OpStatus::Finished;
  });
}

}  // namespace oanim
