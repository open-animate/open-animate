/* Copy Pose and Paste Pose: Ctrl C over the viewport off the setup frame, Ctrl V on any
 * (frame 0 is where the drawing and the rig are made, as Edit Mode; every other frame poses, as Pose Mode). The
 * selected bones' and points' pose on the frame shown goes back on the same bones (by name) and points (by id, or by
 * their order in a drawing with as many points) on another frame, in another action or in another file.
 *
 * What is copied is what their keys hold: each value's change from the setup, less what action bone actions add;
 * beside it what those actions added, and where each point and handle showed through the bones. Paste As picks what
 * a paste gives: Keys (the keys; the actions playing where it is pasted add theirs on top), Same Look (as it looked,
 * moving with the bones here: what the actions added where it was copied kept, what they add here taken out) or Same
 * Place (where it showed, whatever the bones and actions do here). The pose travels on the system clipboard, as copied layers do. A paste is an
 * edit like any other: Auto Keying keys it. */

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include <nlohmann/json.hpp>

#include "anim/animation.hh"
#include "anim/bone_curve.hh"
#include "anim/bone_family.hh"
#include "anim/controller.hh"
#include "anim/deform.hh"
#include "anim/keep_poses.hh"
#include "core/log.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "data/layer_mirror.hh"
#include "data/vector.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "ops/pose_apply.hh"
#include "wm/context.hh"

namespace oanim {

using json = nlohmann::ordered_json;

static json json_of(float2 v)
{
  return json::array({v.x, v.y});
}

static float2 float2_of(const json &j)
{
  if (!j.is_array() || j.size() != 2 || !j[0].is_number() || !j[1].is_number()) {
    return {};
  }
  return {j[0].get<float>(), j[1].get<float>()};
}

static float float_of(const json &j, const char *name)
{
  const auto it = j.find(name);
  return it != j.end() && it->is_number() ? it->get<float>() : 0.0f;
}

static bool invertible(const Transform2D &t)
{
  return std::fabs(t.a * t.d - t.b * t.c) > 1e-8f;
}

/* The points curve `c`'s point `j` reaches for, its in handle toward the one before and its out handle toward the one
 * after (-1 at an open end). */
static void curve_neighbours(const Curve &curve, size_t j, int &before, int &after)
{
  const size_t n = curve.points.size();
  before = j > 0 ? curve.points[j - 1].point : (curve.closed && n > 1 ? curve.points[n - 1].point : -1);
  after = j + 1 < n ? curve.points[j + 1].point : (curve.closed && n > 1 ? curve.points[0].point : -1);
}

/* The drawings whose points are being edited, and the bone layer whose bones are (the active layer, a bone layer). */
std::vector<Layer *> pose_drawings(Context &C)
{
  std::vector<Layer *> out;
  for (Layer *l : editable_layers(C)) {
    if (l->type == LayerType::Vector && !l->is_reference()) {
      out.push_back(l);
    }
  }
  return out;
}

Layer *pose_rig(Context &C)
{
  Layer *active = document_active_layer(*C.document);
  return active && active->is_bone_layer() ? active : nullptr;
}

std::vector<Layer *> pose_rigs(Context &C)
{
  Layer *rig = pose_rig(C);
  return rig ? armature_family(*C.document, rig->id) : std::vector<Layer *>();
}

static Bone *bone_named(Layer &rig, const std::string &name)
{
  for (Bone &b : rig.bones) {
    if (b.name == name) {
      return &b;
    }
  }
  return nullptr;
}

/* What Ctrl C finds to copy: the selected bones and points. */
bool pose_anything_selected(Context &C)
{
  for (const Layer *rig : pose_rigs(C)) {
    if (std::any_of(rig->bones.begin(), rig->bones.end(), [](const Bone &b) { return b.selected; })) {
      return true;
    }
  }
  for (const Layer *l : pose_drawings(C)) {
    for (const MeshPoint &p : l->drawing.points) {
      if (p.selected) {
        return true;
      }
    }
  }
  return false;
}

json pose_record(Document &doc, const std::vector<Layer *> &rigs, const std::vector<Layer *> &drawings, int *r_bones,
                 int *r_points)
{
  json layers = json::array();
  *r_bones = *r_points = 0;
  for (Layer *rig : rigs) {
    json bones = json::array();
    /* A pinned end holds its chain apart from what its keys say between them: the chain's own values bent to where it
     * shows. */
    Layer bent = *rig;
    for (size_t i = 0; i < rig->bones.size() && doc.frame_current != 0; i++) {
      const BoneConstraint *c = bone_ik_end(rig->bones[i]);
      /* Exactly there: Soft would draw it in from where it shows, and again at each paste. */
      IKReach how;
      how.soft = false;
      if (c && (c->pin_keys.animated() ? c->pin_keys.evaluate(doc.frame_current) : c->pin) != IK_PIN_NONE) {
        armature_ik_reach(bent, i, BoneConstraintType::IKEnd,
                          armature_ik_point(*rig, armature_pose(*rig, false), i, BoneConstraintType::IKEnd), how);
      }
    }
    for (Bone b : bent.bones) {
      if (!b.selected) {
        continue;
      }
      bone_changes_from_values(b);
      json bj = {{"name", b.name},
                 {"transform", json_of(b.transform - b.position_keys.from_action_bones)},
                 {"turn", b.turn - b.angle_keys.from_action_bones},
                 {"scale", json_of(b.scale - b.scale_keys.from_action_bones)},
                 {"transform_add", json_of(b.position_keys.from_action_bones)},
                 {"turn_add", b.angle_keys.from_action_bones},
                 {"scale_add", json_of(b.scale_keys.from_action_bones)},
                 /* The setup its change is from: pasted back on its own bone layer's setup frame the pose becomes the
                  * setup, so a second paste there changes nothing. */
                 {"setup_position", json_of(b.setup_position)},
                 {"setup_angle", b.setup_angle}};
      /* A knob's place is a distance, its frames times its box's size: kept with it, so it goes back on the same
       * frames of a knob whose size is another (its other side's, or its own after the box is zoomed). */
      if (bone_is_controller(b)) {
        bj["frame_size"] = controller_unit(b);
      }
      /* A bendy bone's bend, as its curve's handles are here. */
      if (b.bendy) {
        json bend = json::object(), bend_add = json::object();
        bone_curve_channels(b, [&](std::string_view name, const float &value, const Channel<float> &keys) {
          bend[std::string(name)] = value - keys.from_action_bones;
          bend_add[std::string(name)] = keys.from_action_bones;
        });
        bj["bend"] = std::move(bend);
        bj["bend_add"] = std::move(bend_add);
      }
      bones.push_back(std::move(bj));
    }
    if (!bones.empty()) {
      *r_bones += int(bones.size());
      layers.push_back({{"id", rig->id}, {"name", rig->name}, {"bones", std::move(bones)}});
    }
  }
  for (Layer *l : drawings) {
    VectorDrawing d = l->drawing;
    drawing_changes_from_values(d);
    std::vector<Transform2D> skins = layer_point_skins(doc, *l);
    skins.resize(d.points.size());
    json points = json::array(), curve_points = json::array();
    std::set<int> picked;
    for (size_t i = 0; i < d.points.size(); i++) {
      const MeshPoint &p = d.points[i];
      if (!p.selected) {
        continue;
      }
      picked.insert(int(i));
      points.push_back({{"id", p.id},
                        {"index", i},
                        {"key", json_of(p.transform - p.pos_keys.from_action_bones)},
                        {"radius", p.radius - p.radius_keys.from_action_bones},
                        {"shown", json_of(skins[i].apply(p.pos))},
                        {"key_add", json_of(p.pos_keys.from_action_bones)},
                        {"radius_add", p.radius_keys.from_action_bones},
                        {"setup", json_of(p.setup_pos)}});
    }
    for (size_t c = 0; c < d.curves.size(); c++) {
      for (size_t j = 0; j < d.curves[c].points.size(); j++) {
        const CurvePoint &cp = d.curves[c].points[j];
        if (!picked.count(cp.point)) {
          continue;
        }
        json h = {{"curve", c},
                  {"index", j},
                  {"point", d.points[size_t(cp.point)].id},
                  {"curvature", cp.curvature - cp.curvature_keys.from_action_bones},
                  {"curvature_add", cp.curvature_keys.from_action_bones}};
        /* What each handle reaches for, so a flipped paste finds the mirror image's handle that reaches for its image. */
        int before = -1, after = -1;
        curve_neighbours(d.curves[c], j, before, after);
        if (before >= 0) {
          h["in_to"] = d.points[size_t(before)].id;
        }
        if (after >= 0) {
          h["out_to"] = d.points[size_t(after)].id;
        }
        /* A handle the curve works out for itself follows the points it is worked out from. */
        if (cp.handles_set) {
          const Transform2D &skin = skins[size_t(cp.point)];
          h["in"] = json_of(cp.change_in - cp.handle_in_keys.from_action_bones);
          h["out"] = json_of(cp.change_out - cp.handle_out_keys.from_action_bones);
          h["in_add"] = json_of(cp.handle_in_keys.from_action_bones);
          h["out_add"] = json_of(cp.handle_out_keys.from_action_bones);
          h["setup_in"] = json_of(cp.setup_in);
          h["setup_out"] = json_of(cp.setup_out);
          h["in_shown"] = json_of(skin.apply_vector(cp.handle_in));
          h["out_shown"] = json_of(skin.apply_vector(cp.handle_out));
        }
        curve_points.push_back(std::move(h));
      }
    }
    if (!points.empty()) {
      *r_points += int(points.size());
      layers.push_back({{"id", l->id},
                        {"name", l->name},
                        {"count", d.points.size()},
                        {"points", std::move(points)},
                        {"curve_points", std::move(curve_points)}});
    }
  }
  return {{"frame", doc.frame_current}, {"layers", std::move(layers)}};
}

json pose_copy_json(Context &C, int *r_bones, int *r_points)
{
  Document &doc = *C.document;
  json pose = pose_record(doc, pose_rigs(C), pose_drawings(C), r_bones, r_points);
  /* Where each layer was, for Same Place on a frame where it is elsewhere. */
  for (json &l : pose["layers"]) {
    if (l.contains("points")) {
      const Transform2D w = layer_world_transform(doc, l["id"].get<uint64_t>());
      l["world"] = {w.a, w.b, w.c, w.d, w.tx, w.ty};
    }
  }
  return pose;
}

/* Every drawing a pose kept in the file can go back on, being edited or not. */
static std::vector<Layer *> pose_all_drawings(Document &doc)
{
  std::vector<Layer *> out;
  for (const Layer *l : document_layers_flat(doc)) {
    if (l->type == LayerType::Vector && !l->is_reference() && !l->locked) {
      out.push_back(layer_find(doc, l->id));
    }
  }
  return out;
}

/* Paste As (a pick-one) and Keep Place, kept from the last time they were set, as the timeline's Paste Keys keeps
 * them. */
/* Same Place: a point or handle showing this close to where it was copied is already there. */
static constexpr float SAME_PLACE_HAIR = 1e-5f;
static PasteAs g_paste_as = PasteAs::Keys;
static bool g_pose_keep_place = false;
static bool g_pose_keep_poses = false;

static const char *paste_as_id(PasteAs as)
{
  return as == PasteAs::Look ? "LOOK" : as == PasteAs::Place ? "PLACE" : "KEYS";
}

/* Paste As from the operator's arguments, kept for the next paste; ignore_bones=1 (Ignore Bones, its old name) is Same
 * Place, 0 Keys. */
static PasteAs paste_as_take(Context &C)
{
  if (op_has_arg(C, "paste_as")) {
    const std::string as = op_arg(C, "paste_as");
    g_paste_as = as == "LOOK" ? PasteAs::Look : as == "PLACE" ? PasteAs::Place : PasteAs::Keys;
  }
  else if (op_has_arg(C, "ignore_bones")) {
    g_paste_as = op_arg_bool(C, "ignore_bones") ? PasteAs::Place : PasteAs::Keys;
  }
  op_arg_used(C, "paste_as", paste_as_id(g_paste_as));
  return g_paste_as;
}

static const char *paste_as_name(PasteAs as)
{
  return as == PasteAs::Look ? "Same Look" : as == PasteAs::Place ? "Same Place" : "Keys";
}

/* A copied value: its keys' change, with what the actions added where it was copied when `look` (Same Look, Same
 * Place). */
static float2 copied2(const json &j, const char *key, const char *add, bool look)
{
  return float2_of(j[key]) + (look && j.contains(add) ? float2_of(j[add]) : float2());
}

static float copied1(const json &j, const char *key, const char *add, bool look)
{
  return float_of(j, key) + (look ? float_of(j, add) : 0.0f);
}

/* What the actions add here, put back into the value pasted (Keys), or not (Same Look: the value is how it looked, and
 * recording takes what they add here out of its key). */
template<typename T> static T added_here(const Channel<T> &ch, bool look)
{
  return look ? T{} : ch.from_action_bones;
}

static bool remembered_arg(Context &C, const char *name, bool &kept)
{
  if (op_has_arg(C, name)) {
    kept = op_arg_bool(C, name);
  }
  op_arg_used(C, name, kept ? "1" : "0");
  return kept;
}

/* Each copied drawing's points matched with a drawing being edited here: by id, else by order in one with as many
 * points. */
struct PoseTarget {
  Layer *layer;
  const json *copied;
  std::map<uint64_t, size_t> points;
  /* Flipped: the drawing the pose was copied from (the target is its partner, _L for _R, or itself), every one of its
   * points' image in the target (by id; -1 for none), and its space reflected into the target's. */
  Layer *source = nullptr;
  std::map<uint64_t, int> image;
  Transform2D to;
};

/* Whether a copied layer's pose is from another file, or another copy of the app (Copy Pose says which it was). */
static bool copied_elsewhere(const json &lj)
{
  return lj.contains("from") && lj["from"] != document_stamp();
}

/* Flipped: a copied drawing's pose goes on its partner (by _L and _R name, else itself), each point on its mirror image
 * (where it is in the setup pose reflected, as mirror editing pairs them). The copied drawing must be in this file. */
static bool pose_target_flipped(Document &doc, const std::vector<Layer *> &drawings, const json &lj, PoseTarget &t)
{
  const uint64_t id = lj.value("id", uint64_t(0));
  const std::string name = lj.value("name", std::string());
  Layer *source = layer_find(doc, id);
  if (!source || source->name != name) {
    source = nullptr;
    for (const Layer *l : document_layers_flat(doc)) {
      if (l->name == name && l->type == LayerType::Vector && !l->is_reference()) {
        source = layer_find(doc, l->id);
        break;
      }
    }
  }
  if (!source || source->type != LayerType::Vector) {
    return false;
  }
  const auto partner_of = [&](Layer *of) {
    Layer *other = layer_mirror_partner(doc, of->id);
    return other && other->type == LayerType::Vector && !other->is_reference() ? other : of;
  };
  const auto edited = [&](const Layer *l) { return std::find(drawings.begin(), drawings.end(), l) != drawings.end(); };
  Layer *partner = partner_of(source);
  if (!edited(source) && !edited(partner)) {
    /* Another character's is being edited: its drawing of that name stands for the one copied from, or its other side does. */
    const std::string other = bone_mirror_name(name);
    Layer *same = nullptr;
    for (Layer *l : drawings) {
      if (l->name == name || (l->name == other && partner_of(l)->name == name)) {
        same = l->name == name ? l : partner_of(l);
        break;
      }
    }
    if (!same || same->drawing.points.size() != source->drawing.points.size() ||
        same->drawing.curves.size() != source->drawing.curves.size())
    {
      return false;
    }
    source = same;
    partner = partner_of(source);
  }
  if (partner->locked) {
    return false;
  }
  t.layer = partner;
  t.source = source;
  t.to = layer_mirror_to_partner(doc, source->id, partner->id);
  std::vector<int> all(source->drawing.points.size());
  for (size_t i = 0; i < all.size(); i++) {
    all[i] = int(i);
  }
  const std::vector<int> images = layer_mirror_images(doc, *source, *partner, all);
  for (size_t i = 0; i < all.size() && i < images.size(); i++) {
    t.image[source->drawing.points[i].id] = images[i];
  }
  /* (A character's like it can have points of other ids: by their order.) */
  for (const json &pj : lj["points"]) {
    const size_t at = pj.value("index", size_t(0));
    if (const uint64_t pid = pj.value("id", uint64_t(0)); !t.image.contains(pid) && at < images.size()) {
      t.image[pid] = images[at];
    }
  }
  for (const json &pj : lj["points"]) {
    const auto it = t.image.find(pj.value("id", uint64_t(0)));
    if (it != t.image.end() && it->second >= 0) {
      t.points[it->first] = size_t(it->second);
    }
  }
  return true;
}

static std::vector<PoseTarget> pose_targets(Document &doc, const std::vector<Layer *> &drawings, const json &copied,
                                            bool flipped = false)
{
  std::vector<PoseTarget> targets;
  for (const json &lj : copied) {
    if (!lj.contains("points")) {
      continue;
    }
    if (flipped) {
      PoseTarget t{nullptr, &lj, {}};
      if (!pose_target_flipped(doc, drawings, lj, t)) {
        continue;
      }
      if (!t.points.empty()) {
        targets.push_back(std::move(t));
      }
      continue;
    }
    const uint64_t id = lj.value("id", uint64_t(0));
    const std::string name = lj.value("name", std::string());
    /* (Copied in another file, an id is some other drawing's, unless it has the name too.) */
    const bool elsewhere = copied_elsewhere(lj);
    auto it = std::find_if(drawings.begin(), drawings.end(),
                           [&](const Layer *l) { return l->id == id && (!elsewhere || l->name == name); });
    if (it == drawings.end()) {
      it = std::find_if(drawings.begin(), drawings.end(), [&](const Layer *l) { return l->name == name; });
    }
    if (it == drawings.end()) {
      continue;
    }
    PoseTarget t{*it, &lj, {}};
    std::map<uint64_t, size_t> here;
    for (size_t i = 0; i < t.layer->drawing.points.size(); i++) {
      here[t.layer->drawing.points[i].id] = i;
    }
    for (const json &pj : lj["points"]) {
      const auto found = here.find(pj.value("id", uint64_t(0)));
      if (found != here.end()) {
        t.points[pj.value("id", uint64_t(0))] = found->second;
      }
    }
    if (t.points.empty() && lj.value("count", size_t(0)) == t.layer->drawing.points.size()) {
      for (const json &pj : lj["points"]) {
        t.points[pj.value("id", uint64_t(0))] = pj.value("index", size_t(0));
      }
    }
    if (!t.points.empty()) {
      targets.push_back(std::move(t));
    }
  }
  return targets;
}

/* The bone layer a copied one's bones paste onto: among the active one and its sub bone groups the one copied from (by
 * id, else name), else the active one (a pose copied from another character); `anywhere`, the one it was copied from
 * found anywhere (by id, else name). `flipped`: the partner of the one copied from (a hand's bones in a layer of their
 * own), by _L and _R name, where it has one; `r_from` then gets the one copied from. */
static Layer *pose_rig_for(Context &C, const json &lj, bool anywhere, bool flipped, Layer **r_from = nullptr)
{
  Layer *active_rig = pose_rig(C);
  if (!anywhere && active_rig) {
    const std::vector<Layer *> family = pose_rigs(C);
    const auto same = [&](auto pred) { return std::find_if(family.begin(), family.end(), pred); };
    const std::string name = lj.value("name", std::string());
    auto it = same([&](const Layer *l) {
      return l->id == lj.value("id", uint64_t(0)) && (l->name == name || !copied_elsewhere(lj));
    });
    if (it == family.end()) {
      it = same([&](const Layer *l) { return l->name == name; });
    }
    if (it != family.end()) {
      active_rig = *it;
    }
  }
  if (anywhere) {
    Document &doc = *C.document;
    Layer *by_id = layer_find(doc, lj.value("id", uint64_t(0)));
    active_rig = by_id && by_id->is_bone_layer() ? by_id : nullptr;
    const std::string name = lj.value("name", std::string());
    for (const Layer *l : document_layers_flat(doc)) {
      if (!active_rig && l->is_bone_layer() && l->name == name) {
        active_rig = layer_find(doc, l->id);
      }
    }
  }
  if (!active_rig) {
    return nullptr;
  }
  const auto has_bones = [&](Layer &rig) {
    return std::any_of(lj["bones"].begin(), lj["bones"].end(), [&](const json &bj) {
      const std::string name = bj.value("name", std::string());
      return bone_named(rig, name) || (&rig != active_rig && bone_named(rig, bone_mirror_name(name)));
    });
  };
  if (r_from) {
    *r_from = active_rig;
  }
  if (const std::string other = bone_mirror_name(active_rig->name);
      flipped && other != active_rig->name && active_rig->name == lj.value("name", std::string()))
  {
    /* (Beside it first: another character can have a layer of that name.) */
    Document &doc = *C.document;
    const Layer *beside = layer_parent(doc, active_rig->id);
    Layer *partner = nullptr;
    for (const Layer *l : document_layers_flat(doc)) {
      if (l->is_bone_layer() && l->name == other && !l->is_reference() && has_bones(*layer_find(doc, l->id)) &&
          (!partner || (layer_parent(doc, l->id) == beside && layer_parent(doc, partner->id) != beside)))
      {
        partner = layer_find(doc, l->id);
      }
    }
    if (partner) {
      return partner;
    }
  }
  return has_bones(*active_rig) ? active_rig : nullptr;
}

/* Whether a copied pose has bones or points here to paste onto: else Ctrl V pastes the shapes copied with it. */
static bool pose_has_target(Context &C, const json &pose, bool flipped)
{
  const json &copied = pose["layers"];
  if (!copied.is_array()) {
    return false;
  }
  if (!pose_targets(*C.document, pose_drawings(C), copied, flipped).empty()) {
    return true;
  }
  return std::any_of(copied.begin(), copied.end(),
                     [&](const json &lj) { return lj.contains("bones") && pose_rig_for(C, lj, false, flipped); });
}

/* A flipped paste's handles and curvature: each copied handle goes on its point's image's handle that reaches for the
 * image of what it reached for (mirrored, a curve can run the other way), reflected. */
static void pose_paste_handles_flipped(PoseTarget &t, const VectorDrawing &from, const VectorDrawing &to_was,
                                       const std::vector<Transform2D> &skins, bool ignore, bool look, float factor)
{
  VectorDrawing &d = t.layer->drawing;
  const auto image_of = [&](const json &cj, const char *name) {
    if (!cj.contains(name)) {
      return -1;
    }
    const auto it = t.image.find(cj.value(name, uint64_t(0)));
    return it == t.image.end() ? -1 : it->second;
  };
  for (const json &cj : (*t.copied)["curve_points"]) {
    const auto m = t.points.find(cj.value("point", uint64_t(0)));
    const size_t c = cj.value("curve", size_t(0)), j = cj.value("index", size_t(0));
    if (m == t.points.end() || c >= from.curves.size() || j >= from.curves[c].points.size()) {
      continue;
    }
    const CurvePoint &was = from.curves[c].points[j];
    const int reach_in = image_of(cj, "in_to"), reach_out = image_of(cj, "out_to");
    bool curvature_done = false;
    for (size_t ci = 0; ci < d.curves.size(); ci++) {
      Curve &curve = d.curves[ci];
      for (size_t k = 0; k < curve.points.size(); k++) {
        CurvePoint &cp = curve.points[k];
        const CurvePoint &cp_was = k < to_was.curves[ci].points.size() ? to_was.curves[ci].points[k] : cp;
        if (size_t(cp.point) != m->second) {
          continue;
        }
        int before = -1, after = -1;
        curve_neighbours(curve, k, before, after);
        /* Which copied handle each of this one's goes from: the one reaching for the image of its neighbour. */
        const auto source_side = [&](int neighbour) -> int {
          if (neighbour < 0) {
            return -1;
          }
          return neighbour == reach_in ? 1 : neighbour == reach_out ? 0 : -1;
        };
        const int for_in = source_side(before), for_out = source_side(after);
        if (for_in < 0 && for_out < 0) {
          continue;
        }
        if (!curvature_done) {
          const float curvature = copied1(cj, "curvature", "curvature_add", look) + added_here(cp.curvature_keys, look);
          cp.curvature = cp.curvature + (curvature - cp.curvature) * factor;
          curvature_done = true;
        }
        if (!cj.contains("in") || !cp.handles_set) {
          continue;
        }
        const Transform2D &skin = skins[m->second];
        for (const bool in : {true, false}) {
          const int side = in ? for_in : for_out;
          if (side < 0) {
            continue;
          }
          const bool from_in = side == 1;
          float2 handle;
          if (ignore && invertible(skin)) {
            handle = skin.inverted().apply_vector(t.to.apply_vector(float2_of(cj[from_in ? "in_shown" : "out_shown"])));
          }
          else {
            const float2 reflected = t.to.apply_vector(
                handle_from_change(from_in ? was.setup_in : was.setup_out,
                                   copied2(cj, from_in ? "in" : "out", from_in ? "in_add" : "out_add", look), from_in));
            const float2 setup = in ? cp_was.setup_in : cp_was.setup_out;
            const Channel<float2> &ch = in ? cp.handle_in_keys : cp.handle_out_keys;
            const float2 change = handle_change(setup, reflected, (in ? cp.change_in : cp.change_out).x, in);
            handle = handle_from_change(setup, change + added_here(ch, look), in);
          }
          float2 &h = in ? cp.handle_in : cp.handle_out;
          h = h + (handle - h) * factor;
        }
      }
    }
  }
}

OpStatus pose_apply(Context &C, const json &pose, bool flipped, const PoseApplyOptions &options)
{
  Document &doc = *C.document;
  if (doc.frame_current == 0 && !options.setup_frame) {
    report(ReportType::Warning, options.anywhere ? "Poses go on frame 0 in Pose (press `), or on other frames"
                                                 : "Paste Pose poses: press ` for Pose, or go to another frame");
    return OpStatus::Cancelled;
  }
  const bool selected_only = options.selected_only;
  const float factor = options.factor;
  const bool ignore = options.as == PasteAs::Place;
  const bool look = options.as != PasteAs::Keys;
  /* Same Place puts each point where it was: there is no place of its own to keep. */
  const bool keep_place = options.keep_place && !ignore;
  const auto copied_it = pose.find("layers");
  if (copied_it == pose.end() || !copied_it->is_array()) {
    return OpStatus::Cancelled;
  }
  const json &copied = *copied_it;
  /* A second pass on the setup frame keeps the first's targets: the first moved the setup, by which a flipped paste
   * finds each point's mirror image. */
  std::vector<PoseTarget> targets;
  if (options.targets_kept && *options.targets_kept) {
    targets = *std::static_pointer_cast<std::vector<PoseTarget>>(*options.targets_kept);
  }
  else {
    targets = pose_targets(doc, options.anywhere ? pose_all_drawings(doc) : pose_drawings(C), copied, flipped);
    if (options.targets_kept) {
      *options.targets_kept = std::make_shared<std::vector<PoseTarget>>(targets);
    }
  }
  /* What it pastes against: each bone's and point's setup as it was before a first pass on the setup frame (which
   * moved it), else as it is. */
  const auto was_layer = [&](const Layer &l) -> const Layer & {
    if (options.setup_was) {
      const auto it = options.setup_was->find(l.id);
      if (it != options.setup_was->end()) {
        return it->second;
      }
    }
    return l;
  };
  /* On its own layer's setup frame the copied pose becomes the setup: its changes from the setup they were copied
   * from (so a second paste there changes nothing; Paste Keys does the same). */
  const bool own_setup = options.setup_frame && doc.frame_current == 0 && !flipped;
  const auto own = [&](const Layer &l, const json &lj) { return own_setup && l.id == lj.value("id", uint64_t(0)); };
  const auto was_drawing = [&](const Layer &l) -> const VectorDrawing & {
    const VectorDrawing &d = was_layer(l).drawing;
    return d.points.size() == l.drawing.points.size() && d.curves.size() == l.drawing.curves.size() ? d : l.drawing;
  };

  /* The bones each copied bone layer's go onto. */
  struct Onto {
    Layer *rig;
    /* The one the pose was copied from, or stands for it (flipped, `rig` may be its partner). */
    Layer *from;
    const json *copied;
    std::vector<std::pair<Bone *, const json *>> bones;
  };
  std::vector<Onto> ontos;
  for (const json &lj : copied) {
    if (!lj.contains("bones")) {
      continue;
    }
    Layer *from = nullptr;
    Layer *rig = pose_rig_for(C, lj, options.anywhere, flipped, &from);
    if (!rig) {
      continue;
    }
    Onto o{rig, from, &lj, {}};
    for (const json &bj : lj["bones"]) {
      const std::string name = bj.value("name", std::string());
      Bone *b = flipped ? bone_named(*rig, bone_mirror_name(name)) : nullptr;
      if (Bone *same = bone_named(*rig, name); !b) {
        b = same;
      }
      if (b) {
        o.bones.push_back({b, &bj});
      }
    }
    ontos.push_back(std::move(o));
  }
  /* A hand's bones can go onto a character with no bone layer for it, but not onto a bone that another copied bone layer
   * has a pose for: its own first (the bone layer of that name), else the first copied. */
  const auto by_name = [](const Onto &o) { return o.from->name == o.copied->value("name", std::string()); };
  std::map<const Bone *, const Onto *> takes;
  for (const bool named : {true, false}) {
    for (const Onto &o : ontos) {
      for (const auto &[b, bj] : o.bones) {
        if (by_name(o) == named) {
          takes.emplace(b, &o);
        }
      }
    }
  }
  for (Onto &o : ontos) {
    std::erase_if(o.bones, [&](const auto &b) { return takes[b.first] != &o; });
  }
  /* On Selected Only: onto the copied bones and points selected now, or all of them if none is, the
   * selection counted across every bone layer and drawing (the teeth's sub bone group with the face's), not one at a
   * time. */
  if (selected_only) {
    bool any = false;
    for (const Onto &o : ontos) {
      any = any || std::any_of(o.bones.begin(), o.bones.end(), [](const auto &b) { return b.first->selected; });
    }
    for (const PoseTarget &t : targets) {
      any = any || std::any_of(t.points.begin(), t.points.end(),
                               [&](const auto &m) { return t.layer->drawing.points[m.second].selected; });
    }
    if (any) {
      for (Onto &o : ontos) {
        std::erase_if(o.bones, [](const auto &b) { return !b.first->selected; });
      }
      for (PoseTarget &t : targets) {
        std::erase_if(t.points, [&](const auto &m) { return !t.layer->drawing.points[m.second].selected; });
      }
      std::erase_if(targets, [](const PoseTarget &t) { return t.points.empty(); });
    }
  }

  /* Keep Place: where the pasted points' centre shows now, before anything moves (the bones pasted too). */
  float2 centre_was;
  int centre_count = 0;
  if (keep_place) {
    for (PoseTarget &t : targets) {
      std::vector<Transform2D> skins = layer_point_skins(doc, *t.layer);
      skins.resize(t.layer->drawing.points.size());
      const Transform2D world = layer_world_transform(doc, t.layer->id);
      for (const auto &[pid, i] : t.points) {
        centre_was += (world * skins[i]).apply(t.layer->drawing.points[i].pos);
        centre_count++;
      }
    }
  }

  /* The bones first: the points' skins, for Ignore Bones and Keep Place, are the pasted pose's. */
  int bones_pasted = 0;
  for (Onto &o : ontos) {
    Layer *rig = o.rig;
    /* A chain IK holds between its keys stands as they have it once a bone of it is keyed: keyed as it shows first, its
     * other keyed poses held, the paste goes onto the pose seen. */
    if (options.key_chains && doc.frame_current != 0 && doc.auto_key && doc.auto_key_mode == AutoKeyMode::AddReplace &&
        !layer_keys_refused(doc, *rig))
    {
      std::set<const void *> pasted;
      for (const auto &[b, bj] : o.bones) {
        pasted.insert({&b->position_keys, &b->angle_keys, &b->scale_keys});
      }
      layer_ik_shown_keys(*rig, *rig, doc.frame_current, [&](const void *ch) { return pasted.contains(ch); });
    }
    const Layer &rig_was = was_layer(*rig);
    /* Flipped: each copied bone's pose goes on its other side (by _L and _R name, else itself), reflected across the
     * bone layer's vertical axis: its Transform through both bones' setups, its turn the other way. */
    /* (Posed: each pose's `setup` is then its setup pose, not this frame's pose shown as one.) */
    const std::vector<BonePose> setups = flipped ? armature_pose(rig_was, false) : std::vector<BonePose>();
    const std::vector<BonePose> from_setups = flipped && o.from != rig ? armature_pose(was_layer(*o.from), false) : setups;
    const Transform2D flip = flipped && o.from != rig ? layer_mirror_to_partner(doc, o.from->id, rig->id) :
                                                        Transform2D{-1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    for (auto &[b, bj] : o.bones) {
      bone_changes_from_values(*b);
      float2 copied_transform = copied2(*bj, "transform", "transform_add", look);
      float copied_turn = copied1(*bj, "turn", "turn_add", look);
      if (bone_is_controller(*b) && float_of(*bj, "frame_size") > 0.0f) {
        copied_transform = copied_transform * (controller_unit(*b) / float_of(*bj, "frame_size"));
      }
      if (flipped) {
        const Bone *from_bone = bone_named(*o.from, bj->value("name", std::string()));
        const BonePose *from = from_bone ? bone_pose_find(from_setups, from_bone->id) : nullptr;
        const BonePose *to = bone_pose_find(setups, b->id);
        /* A knob's box mirrors with Left and Right swapped (as Symmetrize's). */
        if (bone_is_controller(*b) && from_bone && bone_is_controller(*from_bone)) {
          copied_transform.x = -copied_transform.x;
        }
        else if (from && to) {
          copied_transform = (to->setup.inverted() * flip * from->setup).apply_vector(copied_transform);
        }
        copied_turn = -copied_turn;
      }
      float2 transform = copied_transform + added_here(b->position_keys, look);
      float turn = copied_turn + added_here(b->angle_keys, look);
      /* Against the setup as it was (its change put on once), worked into the setup as it is now. */
      const Bone *was = bone_find(rig_was, b->id);
      Bone copied_setup;
      if (own(*rig, *o.copied) && bj->contains("setup_angle")) {
        copied_setup = *b;
        copied_setup.setup_position = float2_of((*bj)["setup_position"]);
        copied_setup.setup_angle = float_of(*bj, "setup_angle");
        was = &copied_setup;
      }
      if (was && was != b) {
        transform = bone_transform_from_position(*b, bone_position_from_transform(*was, transform));
        turn += was->setup_angle - b->setup_angle;
      }
      const float2 scale = copied2(*bj, "scale", "scale_add", look) + added_here(b->scale_keys, look);
      b->transform = b->transform + (transform - b->transform) * factor;
      b->turn = b->turn + (turn - b->turn) * factor;
      b->scale = b->scale + (scale - b->scale) * factor;
      /* Its bend, where both bend (a pose saved before it was taken along leaves the bend as it is). Flipped, the other way. */
      if (const auto bend = bj->find("bend"); b->bendy && bend != bj->end() && bend->is_object()) {
        const json none = json::object();
        const auto add = bj->find("bend_add");
        const json &added = add != bj->end() && add->is_object() ? *add : none;
        bone_curve_channels(*b, [&](std::string_view channel, float &value, Channel<float> &keys) {
          const std::string name(channel);
          if (!bend->contains(name)) {
            return;
          }
          const float copied = float_of(*bend, name.c_str()) + (look ? float_of(added, name.c_str()) : 0.0f);
          const float to = (flipped && bone_curve_channel_is_angle(channel) ? -copied : copied) + added_here(keys, look);
          value += (to - value) * factor;
        });
      }
      bone_values_from_changes(*b);
      bones_pasted++;
      if (options.r_bones) {
        options.r_bones->push_back({rig->id, b->id});
      }
    }
  }

  /* Then the points: each where its key puts it here, or with Ignore Bones where it showed when copied. */
  struct Placed {
    Layer *layer;
    size_t point;
    float2 pos;
  };
  std::vector<Placed> placed;
  std::map<Layer *, std::vector<Transform2D>> skins_of;
  for (PoseTarget &t : targets) {
    VectorDrawing &d = t.layer->drawing;
    drawing_changes_from_values(d);
    std::vector<Transform2D> &skins = skins_of[t.layer];
    /* Same Place, the layer itself elsewhere than when copied: from its space then into its space now. */
    Transform2D then;
    if (const auto w = t.copied->find("world"); ignore && !flipped && w != t.copied->end() && w->is_array() && w->size() == 6 &&
                                                std::all_of(w->begin(), w->end(), [](const json &n) { return n.is_number(); }))
    {
      const Transform2D was{(*w)[0].get<float>(), (*w)[1].get<float>(), (*w)[2].get<float>(),
                            (*w)[3].get<float>(), (*w)[4].get<float>(), (*w)[5].get<float>()};
      const Transform2D now = layer_world_transform(doc, t.layer->id);
      if (invertible(now)) {
        then = now.inverted() * was;
      }
    }
    skins = layer_point_skins(doc, *t.layer);
    skins.resize(d.points.size());
    for (const json &pj : (*t.copied)["points"]) {
      const auto m = t.points.find(pj.value("id", uint64_t(0)));
      if (m == t.points.end()) {
        continue;
      }
      MeshPoint &p = d.points[m->second];
      const Transform2D &skin = skins[m->second];
      /* Flipped: the change and where it showed reflected into the target (`to` is the identity otherwise). */
      const float2 shown = t.to.apply(then.apply(float2_of(pj["shown"])));
      const float2 key = t.to.apply_vector(copied2(pj, "key", "key_add", look));
      /* Same Place, already showing there (pasted on the frame it was copied on), stays as it is: worked back through
       * its skin it came out a hair off, and recording took the hair for an edit (keys on what never moved). */
      const float2 pos = ignore && invertible(skin) ?
                             (distance(skin.apply(p.pos), shown) < SAME_PLACE_HAIR ? p.pos : skin.inverted().apply(shown)) :
                             (own(*t.layer, *t.copied) && pj.contains("setup") ?
                                  float2_of(pj["setup"]) :
                                  was_drawing(*t.layer).points[m->second].setup_pos) +
                                 key + added_here(p.pos_keys, look);
      placed.push_back({t.layer, m->second, pos});
      const float radius = copied1(pj, "radius", "radius_add", look) + added_here(p.radius_keys, look);
      p.radius = p.radius + (radius - p.radius) * factor;
    }
    if (t.source) {
      pose_paste_handles_flipped(t, was_drawing(*t.source), was_drawing(*t.layer), skins, ignore, look, factor);
      continue;
    }
    for (const json &cj : (*t.copied)["curve_points"]) {
      const auto m = t.points.find(cj.value("point", uint64_t(0)));
      const size_t c = cj.value("curve", size_t(0)), j = cj.value("index", size_t(0));
      if (m == t.points.end() || c >= d.curves.size() || j >= d.curves[c].points.size() ||
          size_t(d.curves[c].points[j].point) != m->second)
      {
        continue;
      }
      CurvePoint &cp = d.curves[c].points[j];
      const CurvePoint &cp_was = was_drawing(*t.layer).curves[c].points[j];
      const float curvature = copied1(cj, "curvature", "curvature_add", look) + added_here(cp.curvature_keys, look);
      cp.curvature = cp.curvature + (curvature - cp.curvature) * factor;
      if (!cj.contains("in") || !cp.handles_set) {
        continue;
      }
      const Transform2D &skin = skins[m->second];
      for (const bool in : {true, false}) {
        float2 handle;
        if (ignore && invertible(skin)) {
          const float2 shown = then.apply_vector(float2_of(cj[in ? "in_shown" : "out_shown"]));
          const float2 now = in ? cp.handle_in : cp.handle_out;
          handle = distance(skin.apply_vector(now), shown) < SAME_PLACE_HAIR ? now : skin.inverted().apply_vector(shown);
        }
        else {
          const Channel<float2> &ch = in ? cp.handle_in_keys : cp.handle_out_keys;
          const char *setup_key = in ? "setup_in" : "setup_out";
          handle = handle_from_change(own(*t.layer, *t.copied) && cj.contains(setup_key) ? float2_of(cj[setup_key]) :
                                      in                                                  ? cp_was.setup_in :
                                                                                            cp_was.setup_out,
                                      copied2(cj, in ? "in" : "out", in ? "in_add" : "out_add", look) + added_here(ch, look),
                                      in);
        }
        float2 &h = in ? cp.handle_in : cp.handle_out;
        h = h + (handle - h) * factor;
      }
    }
  }
  /* Keep Place: the pasted shape moved as one, its centre showing where the points' centre did. */
  if (keep_place && centre_count > 0 && !placed.empty()) {
    float2 centre_now;
    for (const Placed &p : placed) {
      centre_now += (layer_world_transform(doc, p.layer->id) * skins_of[p.layer][p.point]).apply(p.pos);
    }
    const float2 shift = centre_was / float(centre_count) - centre_now / float(placed.size());
    for (Placed &p : placed) {
      const Transform2D to_shown = layer_world_transform(doc, p.layer->id) * skins_of[p.layer][p.point];
      if (invertible(to_shown)) {
        p.pos = to_shown.inverted().apply(to_shown.apply(p.pos) + shift);
      }
    }
  }
  for (const Placed &p : placed) {
    MeshPoint &mp = p.layer->drawing.points[p.point];
    mp.pos = mp.pos + (p.pos - mp.pos) * factor;
    if (options.r_points) {
      options.r_points->push_back({p.layer->id, p.point});
    }
  }
  for (PoseTarget &t : targets) {
    drawing_changes_from_values(t.layer->drawing);
  }
  const int points_pasted = int(placed.size());
  if (bones_pasted + points_pasted == 0) {
    if (options.warn) {
      report(ReportType::Warning, options.anywhere ? "None of the pose's bones and points is here"
                                                   : "The copied pose's bones and points aren't being edited here");
    }
    return OpStatus::Cancelled;
  }
  std::string note;
  if (bones_pasted > 0) {
    note = std::to_string(bones_pasted) + (bones_pasted == 1 ? " bone" : " bones");
  }
  if (points_pasted > 0) {
    note += (note.empty() ? "" : ", ") + std::to_string(points_pasted) + (points_pasted == 1 ? " point" : " points");
  }
  if (!options.quiet) {
    op_note("Pasted onto " + note + " as " + paste_as_name(options.as));
    report(ReportType::Info, "Pasted onto " + note + " as " + paste_as_name(options.as));
  }
  return OpStatus::Finished;
}

/* A chain held by an IK End or Base stands as its own keys around a frame have it: a bone of it pasted as it was already,
 * which auto-keying leaves alone, would leave the chain standing otherwise than copied. Those get their key too. */
static void pasted_chains_key(Document &doc, const std::vector<std::pair<uint64_t, uint64_t>> &bones)
{
  if (doc.frame_current == 0 || !doc.auto_key || doc.auto_key_mode != AutoKeyMode::AddReplace) {
    return;
  }
  animation_record(doc);
  std::map<uint64_t, std::set<uint64_t>> pasted;
  for (const auto &[layer, bone] : bones) {
    pasted[layer].insert(bone);
  }
  bool keyed = false;
  for (const auto &[id, picked] : pasted) {
    Layer *rig = layer_find(doc, id);
    if (!rig || layer_keys_refused(doc, *rig)) {
      continue;
    }
    std::set<size_t> held;
    for (size_t i = 0; i < rig->bones.size(); i++) {
      for (const BoneConstraint &c : rig->bones[i].constraints) {
        if (c.enabled && (c.type == BoneConstraintType::IKEnd || c.type == BoneConstraintType::IKBase)) {
          for (const size_t j : armature_ik_chain(*rig, i, c.type)) {
            held.insert(j);
          }
        }
      }
    }
    for (const size_t j : held) {
      const Bone &b = rig->bones[j];
      if (picked.count(b.id) && b.angle_keys.animated() && !b.angle_keys.key_at(doc.frame_current)) {
        keyed |= layer_insert_filtered_keys(*rig, KeyFilter{KEY_BONE_ANGLE, false, "bones[\"" + b.name + "\"].angle", false},
                                            doc.frame_current, true) > 0;
      }
    }
  }
  if (keyed) {
    animation_evaluate(doc, doc.frame_current);
  }
}

static OpStatus pose_paste(Context &C, const json &pose, bool flipped)
{
  /* Same Look and Same Place take out of each value what the action bone actions add here, and the paste moves the
   * bones that drive them (a knob): worked out again with what they add once it is pasted, one press gives the look
   * (it took two). With a factor below 1 a second pass would blend twice: one, as before. */
  PoseApplyOptions options;
  options.key_chains = true;
  options.as = paste_as_take(C);
  options.selected_only = op_arg_bool(C, "selected_mask");
  options.factor = op_arg_float(C, "factor", 1.0f);
  options.keep_place = remembered_arg(C, "keep_place", g_pose_keep_place);
  /* On the setup frame the pose becomes the setup pose, as a move there does; Keep Poses as a move's: the other frames'
   * keyed poses stay where they are, the change taken off their keys. */
  Document &doc = *C.document;
  options.setup_frame = true;
  const bool setup = doc.frame_current == 0;
  op_arg_used(C, "setup", setup ? "1" : "0");
  const bool keep = remembered_arg(C, "keep_poses", g_pose_keep_poses) && setup;
  SetupSnapshot before;
  if (keep) {
    std::vector<uint64_t> ids;
    for (const Layer *l : pose_rigs(C)) {
      ids.push_back(l->id);
    }
    for (const Layer *l : pose_drawings(C)) {
      ids.push_back(l->id);
    }
    before = setup_snapshot(doc, ids);
  }
  std::vector<std::pair<uint64_t, uint64_t>> bones;
  options.r_bones = &bones;
  const auto kept = [&](OpStatus status) {
    if (status == OpStatus::Finished) {
      pasted_chains_key(doc, bones);
    }
    if (status == OpStatus::Finished && !before.empty()) {
      animation_record(doc);
      keep_poses(doc, before);
    }
    return status;
  };
  const bool again = options.as != PasteAs::Keys && options.factor >= 1.0f;
  options.quiet = again;
  /* On the setup frame the first pass's recording moves the setup: the second pastes against the setup as it was
   * (its change put on once, not twice) onto the first's targets. */
  std::map<uint64_t, Layer> setup_was;
  std::shared_ptr<void> targets_kept;
  if (again && setup) {
    for (Layer *l : pose_rigs(C)) {
      setup_was.emplace(l->id, *l);
    }
    /* Flipped, the drawings copied from and their partners anywhere. */
    for (const Layer *l : document_layers_flat(doc)) {
      if (l->type == LayerType::Vector && !l->is_reference()) {
        setup_was.emplace(l->id, *l);
      }
    }
    options.targets_kept = &targets_kept;
  }
  /* What the actions add to the bones on the frame shown. */
  const auto added = [&] {
    std::vector<float> all;
    for (const Layer *l : document_layers_flat(doc)) {
      for (const Bone &b : l->bones) {
        const float2 move = b.position_keys.from_action_bones, size = b.scale_keys.from_action_bones;
        all.insert(all.end(), {move.x, move.y, b.angle_keys.from_action_bones, size.x, size.y});
      }
    }
    return all;
  };
  const auto same = [](const std::vector<float> &a, const std::vector<float> &b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](float x, float y) { return std::fabs(x - y) < 1e-6f; });
  };
  std::vector<float> adding = again ? added() : std::vector<float>();
  const OpStatus status = pose_apply(C, pose, flipped, options);
  if (status != OpStatus::Finished || !again) {
    return kept(status);
  }
  /* What this pass moved, and what the actions add from there. With Auto Keying off nothing pasted is a key to come back
   * to: the actions follow the pose as it stands, as while it is dragged (recorded in between, each pass went into the
   * setup on top of the one before). */
  const auto follow = [&] {
    if (doc.auto_key || setup) {
      animation_record(doc);
      animation_evaluate(doc, doc.frame_current);
    }
    else {
      animation_sync(doc);
    }
  };
  follow();
  /* A bone an action moves can drive another (a fix that follows it), which is worked out from where this pass left it:
   * again until what they add stays as it was. */
  std::vector<float> now = added();
  for (int more = 0; more < 6 && !setup && !same(now, adding); more++) {
    bones.clear();
    pose_apply(C, pose, flipped, options);
    follow();
    adding = std::exchange(now, added());
  }
  bones.clear();
  options.quiet = false;
  if (setup) {
    options.setup_was = &setup_was;
  }
  return kept(pose_apply(C, pose, flipped, options));
}

/* The pose on the clipboard (null json if none). */
static json clipboard_pose()
{
  const std::string text = clipboard_text();
  if (text.find(POSE_CLIPBOARD_KEY) == std::string::npos) {
    return json();
  }
  json root = json::parse(text, nullptr, false);
  if (root.is_discarded() || !root.is_object() || !root.contains("pose")) {
    return json();
  }
  return std::move(root["pose"]);
}

/* Paste As: what a paste gives, one of three (Keys, Same Look, Same Place), kept for the next paste. */
static OpProperty paste_as_property()
{
  OpProperty p;
  p.name = "paste_as";
  p.label = "Paste As";
  p.description = "What the paste gives: the keys copied, the look, or the place it had";
  p.items = {{"KEYS", "Keys"}, {"LOOK", "Same Look"}, {"PLACE", "Same Place"}};
  p.item_descriptions = {
      "Keys: the keys you copied, with actions still adding on top",
      "Same Look: looks as copied and moves with the bones here",
      "Same Place: stays where it was on screen when copied"};
  p.fallback = "KEYS";
  p.expand = true;
  return p;
}

/* Keep Poses, shown for a paste on the setup frame (setup=1): as a move's there. */
static OpProperty keep_poses_property()
{
  OpProperty p = op_bool_property("keep_poses", "Keep Poses",
                                  "Change only the setup pose; other frames' keyed poses stay",
                                  "0");
  p.visible = [](const OpArgs &args) {
    const auto it = args.find("setup");
    return it != args.end() && it->second == "1";
  };
  return p;
}

static OpProperty keep_place_property()
{
  OpProperty p = op_bool_property("keep_place", "Keep Place",
                                  "Paste the shape only, keeping its centre where it is on this frame",
                                  "0");
  p.active = [](const OpArgs &args) {
    const auto it = args.find("paste_as");
    return it == args.end() || it->second != "PLACE";
  };
  return p;
}

void pose_clipboard_operators_register()
{
  {
    OperatorType ot;
    ot.idname = "pose.copy";
    ot.name = "Copy Pose";
    ot.description = "Copy the selected bones' and points' pose, a bendy bone's bend with it (Ctrl C off the setup frame)";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document && C.document->frame_current != 0 && pose_anything_selected(C); };
    ot.exec = [](Context &C) {
      int bones = 0, points = 0;
      json pose = pose_copy_json(C, &bones, &points);
      for (json &lj : pose["layers"]) {
        lj["from"] = document_stamp();
      }
      if (bones + points == 0) {
        report(ReportType::Warning, "Select bones or points to copy their pose");
        return OpStatus::Cancelled;
      }
      /* With it the shapes, as Copy Shapes would copy them, for Ctrl V where these bones and points aren't. */
      json root;
      if (shapes_copy_to_clipboard(C) > 0) {
        root = json::parse(clipboard_text(), nullptr, false);
      }
      if (!root.is_object()) {
        root = json::object();
      }
      root[POSE_CLIPBOARD_KEY] = 1;
      root["pose"] = std::move(pose);
      clipboard_text_set(root.dump());
      std::string what;
      if (bones > 0) {
        what = std::to_string(bones) + (bones == 1 ? " bone" : " bones");
      }
      if (points > 0) {
        what += (what.empty() ? "" : " and ") + std::to_string(points) + (points == 1 ? " point" : " points");
      }
      report(ReportType::Info, "Copied the pose of " + what);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  /* Paste Pose, and Paste Pose Flipped (Ctrl Shift V): the same with Flipped on. */
  for (const bool flipped : {false, true}) {
    OperatorType ot;
    ot.idname = flipped ? "pose.paste_flipped" : "pose.paste";
    ot.name = flipped ? "Paste Pose Flipped" : "Paste Pose";
    ot.description =
        flipped ? "Paste the copied pose mirrored left to right (Ctrl Shift V)"
                : "Paste the copied pose on this frame (Ctrl V); on frame 0 it sets the setup pose";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    /* Only where the copied bones or points are (else Ctrl V pastes the shapes copied with them). On the setup frame
     * too: the pose becomes the setup pose. */
    ot.poll = [flipped](Context &C) {
      if (!C.document) {
        return false;
      }
      const json pose = clipboard_pose();
      return pose.is_object() && pose_has_target(C, pose, flipped);
    };
    ot.props = {
        op_bool_property("flipped", "Flipped on X-Axis",
                         "Mirrored left to right: _L and _R bones and drawings swap poses",
                         flipped ? "1" : "0"),
        op_bool_property("selected_mask", "On Selected Only",
                         "Paste only onto the selected bones and points", "0"),
        op_float_property("factor", "Factor", "How far from the pose shown to the copied one (0.5: halfway)", "1",
                          0.0f, 1.0f, 0.01f),
        paste_as_property(),
        keep_place_property(),
        keep_poses_property(),
    };
    ot.exec = [flipped](Context &C) {
      const json pose = clipboard_pose();
      if (!pose.is_object()) {
        report(ReportType::Warning, "Copy a pose first (Ctrl C over the viewport off the setup frame)");
        return OpStatus::Cancelled;
      }
      const bool flip = op_has_arg(C, "flipped") ? op_arg_bool(C, "flipped") : flipped;
      return pose_paste(C, pose, flip);
    };
    operators().add(std::move(ot));
  }
}

}  // namespace oanim
