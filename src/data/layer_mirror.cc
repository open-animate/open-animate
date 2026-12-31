#include "data/layer_mirror.hh"

#include <set>
#include <algorithm>
#include <cfloat>
#include <climits>
#include <cmath>
#include <functional>
#include <map>
#include <optional>

#include "anim/animation.hh"
#include "assets/brushes.hh"
#include "data/bones.hh"

namespace oanim {

/* A patch shape is named after a layer ("Lower_L Patch Shape"): the side is that name's. */
static size_t patch_shape_suffix(const Layer &layer)
{
  return layer.patch_shape ? layer.name.rfind(" Patch Shape") : std::string::npos;
}

std::string layer_other_side_name(const Layer &layer)
{
  const size_t at = patch_shape_suffix(layer);
  return at != std::string::npos ? bone_mirror_name(layer.name.substr(0, at)) + layer.name.substr(at) :
                                   bone_mirror_name(layer.name);
}

static int layer_name_side(const Layer &layer)
{
  return bone_name_side(layer.name.substr(0, patch_shape_suffix(layer)));
}

/* A name without the number added to one taken ("Eye_R 1", document_layer_unique_name), the last of them only. */
static std::string name_number_off(const std::string &name)
{
  const size_t space = name.rfind(' ');
  const bool number = space != std::string::npos && space > 0 && space + 1 < name.size() &&
                      name.find_first_not_of("0123456789", space + 1) == std::string::npos;
  return number ? name.substr(0, space) : name;
}

/* Without any of them: one numbered already whose name is taken gets another ("Eye_R 1 1"). */
std::string layer_name_unnumbered(const std::string &name)
{
  std::string now = name, less = name_number_off(name);
  while (less != now) {
    now = less;
    less = name_number_off(now);
  }
  return now;
}

bool layer_names_match(const std::string &a, const std::string &b, int numbers)
{
  return numbers == 0 ? a == b :
         numbers == 1 ? a == b || name_number_off(a) == b || a == name_number_off(b) :
                        layer_name_unnumbered(a) == layer_name_unnumbered(b);
}

/* Only a layer of the same kind is another's other side: a drawing never replaces a group. */
static bool same_kind(const Layer &a, const Layer &b)
{
  return a.is_group() == b.is_group() && a.has_drawing() == b.has_drawing();
}

static const std::vector<Layer> &layers_in(const Document &doc, uint64_t group)
{
  const Layer *g = group ? layer_find(doc, group) : nullptr;
  return g ? g->children : doc.layers;
}

static uint64_t parent_id(const Document &doc, uint64_t id)
{
  const Layer *p = layer_parent(doc, id);
  return p ? p->id : 0;
}

static bool in_tree_of(const Document &doc, uint64_t id, uint64_t top)
{
  for (const Layer *l = layer_find(doc, id); l; l = layer_parent(doc, l->id)) {
    if (l->id == top) {
      return true;
    }
  }
  return false;
}

/* `layer`'s other side among `there`, `here` being the layers it is among: the one of that name, else, of those there with
 * none of their own, one numbered once more than it, else, leaving out all the numbers added to names taken, the first
 * (second...) left there for the first (second...) here. */
static const Layer *other_side_among(const Layer &layer, const std::vector<Layer> &here, const std::vector<Layer> &there,
                                     const std::set<uint64_t> &avoid)
{
  const auto exact = [](const Layer &l, const std::vector<Layer> &list) -> const Layer * {
    const std::string other = layer_other_side_name(l);
    for (const Layer &o : list) {
      if (o.id != l.id && o.name == other && same_kind(o, l)) {
        return &o;
      }
    }
    return nullptr;
  };
  if (const Layer *found = exact(layer, there); found && !avoid.count(found->id)) {
    return found;
  }
  const std::string stem = layer_name_unnumbered(layer.name), other = layer_name_unnumbered(layer_other_side_name(layer));
  std::vector<const Layer *> left, right;
  for (const Layer &l : here) {
    if (l.id == layer.id || (same_kind(l, layer) && layer_name_unnumbered(l.name) == stem && !exact(l, there))) {
      left.push_back(&l);
    }
  }
  for (const Layer &o : there) {
    if (o.id != layer.id && same_kind(o, layer) && layer_name_unnumbered(o.name) == other && !avoid.count(o.id) && !exact(o, here)) {
      right.push_back(&o);
    }
  }
  for (int numbers = 1; numbers < LAYER_NAMES_NUMBERS; numbers++) {
    for (const Layer *&l : left) {
      for (const Layer *&o : right) {
        if (l && o && layer_names_match(layer_other_side_name(*l), o->name, numbers)) {
          if (l->id == layer.id) {
            return o;
          }
          l = o = nullptr;
        }
      }
    }
  }
  return nullptr;
}

/* Whether two groups of one name each hold both sides (a head turned left and one turned right, both with two ears) rather
 * than a side each: at least a third of what has a side in them is of the other than `side`, `here`'s. */
static bool each_holds_both(const std::vector<Layer> &here, const std::vector<Layer> &there, int side)
{
  int own = 0, across = 0;
  for (const Layer &l : here) {
    const int s = layer_name_side(l);
    own += s == side;
    across += s == -side;
  }
  for (const Layer &l : there) {
    const int s = layer_name_side(l);
    own += s == -side;
    across += s == side;
  }
  return across > 0 && across * 2 >= own;
}

/* The groups around a layer that have a side, nearest first, their names as on its other side with `across`. */
static std::vector<std::string> sided_groups_around(const Document &doc, uint64_t id, bool across)
{
  std::vector<std::string> names;
  for (const Layer *p = layer_parent(doc, id); p; p = layer_parent(doc, p->id)) {
    if (layer_name_side(*p) != 0) {
      names.push_back(layer_name_unnumbered(across ? layer_other_side_name(*p) : p->name));
    }
  }
  return names;
}

/* The other side of a layer in groups that don't match its own (one arm in front of the body, one behind it): the nearest
 * of its name, in no sided group or in the same ones as it is, some left out. Not one that is another layer's: of that
 * name beside it, or in the groups of the other names. */
static const Layer *other_side_elsewhere(const Document &doc, const Layer &layer, const std::set<uint64_t> &avoid)
{
  const std::string other = layer_other_side_name(layer);
  const std::vector<std::string> groups = sided_groups_around(doc, layer.id, true);
  const auto some_of = [](const std::vector<std::string> &few, const std::vector<std::string> &all) {
    size_t i = 0;
    for (const std::string &name : all) {
      i += i < few.size() && few[i] == name;
    }
    return i == few.size();
  };
  const auto path = [&](const Layer &l, bool across) {
    std::vector<std::string> names;
    for (const Layer *p = &l; p; p = layer_parent(doc, p->id)) {
      const bool sided = layer_name_side(*p) != 0;
      names.push_back(!sided ? p->name : layer_name_unnumbered(across ? layer_other_side_name(*p) : p->name));
    }
    return names;
  };
  const std::vector<const Layer *> flat = document_layers_flat(doc);
  const auto anothers = [&](const Layer &found) {
    const uint64_t in = parent_id(doc, found.id);
    const std::vector<std::string> there = path(found, false);
    return std::any_of(flat.begin(), flat.end(), [&](const Layer *l) {
      return l->id != layer.id && l->name == layer.name && same_kind(*l, layer) &&
             (parent_id(doc, l->id) == in || path(*l, true) == there);
    });
  };
  std::vector<uint64_t> around;
  for (const Layer *p = layer_parent(doc, layer.id); p; p = layer_parent(doc, p->id)) {
    around.push_back(p->id);
  }
  const Layer *best = nullptr;
  size_t nearest = around.size() + 1;
  for (const Layer *l : flat) {
    if (l->name != other || !same_kind(*l, layer) || avoid.count(l->id) || in_tree_of(doc, l->id, layer.id) ||
        in_tree_of(doc, layer.id, l->id))
    {
      continue;
    }
    size_t shared = 0;
    while (shared < around.size() && !in_tree_of(doc, l->id, around[shared])) {
      shared++;
    }
    const std::vector<std::string> its = sided_groups_around(doc, l->id, false);
    if (shared < nearest && (some_of(groups, its) || some_of(its, groups)) && !anothers(*l)) {
      best = l;
      nearest = shared;
    }
  }
  return best;
}

LayerOtherSide layer_other_side(const Document &doc, uint64_t id, const std::set<uint64_t> &avoid)
{
  LayerOtherSide r;
  const Layer *layer = layer_find(doc, id);
  if (!layer) {
    return r;
  }
  const uint64_t own = parent_id(doc, id);
  const int side = layer_name_side(*layer);
  r.parent = own;
  /* Its other side is where the group around it has its own, when that group is on the layer's side (a drawing of the other
   * side in there belongs with those beside it), or has a group around it that is and the layer no side. */
  int around = 0;
  for (const Layer *p = layer_parent(doc, id); p && around == 0; p = layer_parent(doc, p->id)) {
    around = layer_name_side(*p);
  }
  if (around != 0 && (side == 0 || side == around)) {
    const LayerOtherSide group = layer_other_side(doc, own);
    if (group.partner == 0) {
      r.missing = !group.missing.empty() ? group.missing : layer_other_side_name(*layer_find(doc, own));
    }
    else if (side == 0 || !each_holds_both(layers_in(doc, own), layers_in(doc, group.partner), side)) {
      r.parent = group.partner;
    }
  }
  if (side == 0 && r.parent == own) {
    r.partner = r.missing.empty() ? id : 0;
    return r;
  }
  const std::vector<Layer> &here = layers_in(doc, own);
  const auto found = [&](const Layer *l) {
    r.partner = l ? l->id : 0;
    if (l) {
      r.missing.clear();
    }
    return l != nullptr;
  };
  if (found(other_side_among(*layer, here, layers_in(doc, r.parent), avoid)) || side == 0) {
    return r;
  }
  if (r.parent != own && found(other_side_among(*layer, here, here, avoid))) {
    r.moves = true;
    return r;
  }
  if (const Layer *l = other_side_elsewhere(doc, *layer, avoid); found(l)) {
    r.parent = parent_id(doc, l->id);
  }
  return r;
}

int layer_other_side_index(const Document &doc, uint64_t id, uint64_t group)
{
  const std::vector<Layer> &here = layers_in(doc, parent_id(doc, id)), &there = layers_in(doc, group);
  const auto index_of = [](const std::vector<Layer> &list, uint64_t of) {
    for (size_t i = 0; i < list.size(); i++) {
      if (list[i].id == of) {
        return int(i);
      }
    }
    return -1;
  };
  const auto across = [&](int i) { return index_of(there, layer_other_side(doc, here[size_t(i)].id).partner); };
  const int own = index_of(here, id);
  int at = -1;
  for (int i = own + 1; at < 0 && i < int(here.size()); i++) {
    at = across(i);
  }
  for (int i = own - 1; at < 0 && i >= 0; i--) {
    const int above = across(i);
    at = above >= 0 ? above + 1 : -1;
  }
  at = std::max(at, 0);
  /* Not between a layer and what is clipped to it, but under what is clipped to this one on its own side. */
  std::set<uint64_t> clipped;
  for (int i = own - 1; i >= 0 && here[size_t(i)].clip_to_below; i--) {
    clipped.insert(layer_other_side(doc, here[size_t(i)].id).partner);
  }
  while (own >= 0 && !here[size_t(own)].clip_to_below && at > 0 && at < int(there.size()) &&
         there[size_t(at - 1)].clip_to_below && !clipped.count(there[size_t(at - 1)].id))
  {
    at--;
  }
  return at;
}

bool layer_other_side_fits(const Document &doc, uint64_t group)
{
  const Layer *g = group ? layer_find(doc, group) : nullptr;
  for (const Layer *l = g; l; l = layer_parent(doc, l->id)) {
    if (l->is_reference()) {
      return false;
    }
  }
  return !g || !g->frame_by_frame;
}

std::string layer_symmetrize_tells(const Document &doc, uint64_t id)
{
  const Layer *layer = layer_find(doc, id);
  if (!layer || layer_name_side(*layer) == 0) {
    return "";
  }
  const LayerOtherSide other = layer_other_side(doc, id);
  const Layer *group = other.parent ? layer_find(doc, other.parent) : nullptr;
  const std::string in = group ? " in " + group->name : "";
  if ((!other.partner || other.moves) && other.parent != parent_id(doc, id) && !layer_other_side_fits(doc, other.parent)) {
    const Layer *beside = other.partner ? layer_find(doc, other.partner) : nullptr;
    return (beside ? "Replaces " + beside->name : std::string("Makes a new one")) + " beside " + layer->name + ": " + group->name +
           " can't hold it";
  }
  if (const Layer *partner = other.partner ? layer_find(doc, other.partner) : nullptr) {
    return other.moves ? "Moves " + partner->name + " to " + group->name + " and replaces it there" :
                         "Replaces " + partner->name + in;
  }
  return !other.missing.empty() ? "Makes a new one beside " + layer->name + ": there is no " + other.missing :
                                  "Makes a new one" + in;
}

Layer *layer_mirror_partner(Document &doc, uint64_t id)
{
  const Layer *layer = layer_find(std::as_const(doc), id);
  if (!layer || !layer->has_drawing() || bone_mirror_name(layer->name) == layer->name) {
    return nullptr;
  }
  const uint64_t partner = layer_other_side(doc, id).partner;
  return partner ? layer_find(doc, partner) : nullptr;
}

/* `base` named for a side the way `group` is (its suffix, prefix or Left / Right word); `base` itself
 * when the group's name has no side. */
static std::string sided_like(const std::string &base, const std::string &group)
{
  static const char *const suffixes[] = {"_L", "_R", ".L", ".R", "-L", "-R", " L", " R",
                                         "_l", "_r", ".l", ".r", "-l", "-r", " l", " r"};
  for (const char *t : suffixes) {
    const std::string s = t;
    if (group.size() > s.size() && group.compare(group.size() - s.size(), s.size(), s) == 0) {
      return base + s;
    }
  }
  static const char *const prefixes[] = {"L_", "R_", "L.", "R.", "L-", "R-", "L ", "R ",
                                         "l_", "r_", "l.", "r.", "l-", "r-", "l ", "r "};
  for (const char *t : prefixes) {
    const std::string s = t;
    if (group.size() > s.size() && group.compare(0, s.size(), s) == 0) {
      return s + base;
    }
  }
  for (const char *w : {"Left", "Right", "left", "right", "LEFT", "RIGHT"}) {
    if (group.find(w) != std::string::npos) {
      return base + " " + w;
    }
  }
  return base;
}

/* The group on `group`'s other side (null: none, or a name without a side). */
static Layer *group_mirror_partner(Document &doc, const Layer &group)
{
  if (bone_mirror_name(group.name) == group.name) {
    return nullptr;
  }
  const uint64_t partner = layer_other_side(doc, group.id).partner;
  return partner ? layer_find(doc, partner) : nullptr;
}

bool layer_mirror_x_set(Document &doc, uint64_t id, bool on)
{
  Layer *layer = layer_find(doc, id);
  if (!layer) {
    return false;
  }
  bool changed = layer->mirror_x != on;
  layer->mirror_x = on;
  if (Layer *partner = layer->is_group() ? group_mirror_partner(doc, *layer) : layer_mirror_partner(doc, id)) {
    changed |= partner->mirror_x != on;
    partner->mirror_x = on;
  }
  return changed;
}

void layers_mirror_x_set_all(Document &doc, bool on)
{
  const auto set = [&](const auto &self, std::vector<Layer> &layers) -> void {
    for (Layer &layer : layers) {
      layer.mirror_x = on;
      self(self, layer.children);
    }
  };
  set(set, doc.layers);
}

Layer &document_add_layer_mirrored(Document &doc, LayerType type)
{
  const Layer *from = layer_find(doc, doc.active_layer);
  const bool from_on = from && from->mirror_x;
  const uint64_t id = document_add_layer(doc, type, "").id;
  Layer *group = layer_parent(doc, id);
  if (!group || !(from_on || group->mirror_x)) {
    return *layer_find(doc, id);
  }
  Layer *partner_group = group_mirror_partner(doc, *group);
  if (!partner_group) {
    return *layer_find(doc, id);
  }
  /* Numbered so neither side's name is taken (Layer 2_L when Layer 1_L and _R are). */
  const auto taken = [&](const std::string &n) {
    for (const Layer *flat : document_layers_flat(doc)) {
      if (flat->name == n && flat->id != id) {
        return true;
      }
    }
    return false;
  };
  const std::string word = type == LayerType::Group ? "Group" : "Layer";
  if (sided_like(word, group->name) == word) {
    return *layer_find(doc, id); /* A side its name gives no way of writing (Arm_L.001): just the one. */
  }
  std::string name;
  for (int i = 1;; i++) {
    name = sided_like(word + " " + std::to_string(i), group->name);
    if (!taken(name) && !taken(bone_mirror_name(name))) {
      break;
    }
  }
  Layer &added = *layer_find(doc, id);
  added.name = name;
  added.mirror_x = true;
  Layer twin;
  twin.id = doc.next_layer_id++;
  twin.type = type;
  twin.mirror_x = true;
  twin.name = bone_mirror_name(name);
  int index = 0;
  for (int i = 0; i < int(group->children.size()); i++) {
    if (group->children[i].id == id) {
      index = i;
    }
  }
  std::vector<Layer> &into = partner_group->children;
  into.insert(into.begin() + std::min(index, int(into.size())), std::move(twin));
  doc.active_layer = id;
  return *layer_find(doc, id);
}

void document_mirror_layer_names(Document &doc, const Document &previous)
{
  const std::vector<const Layer *> flat = document_layers_flat(doc);
  const auto taken = [&](const std::string &name) {
    for (const Layer *l : document_layers_flat(doc)) {
      if (l->name == name) {
        return true;
      }
    }
    return false;
  };
  std::vector<std::pair<uint64_t, std::string>> renames;
  for (const Layer *l : flat) {
    const Layer *was = layer_find(previous, l->id);
    if (!was || !l->mirror_x || was->name == l->name) {
      continue;
    }
    const std::string old_other = bone_mirror_name(was->name), new_other = bone_mirror_name(l->name);
    if (old_other == was->name || new_other == l->name) {
      continue;
    }
    /* The old partner: its other side then, its name unchanged now. */
    if (const Layer *p = layer_find(previous, layer_other_side(previous, l->id).partner)) {
      const Layer *now = layer_find(doc, p->id);
      if (now && now->name == p->name && !taken(new_other)) {
        renames.push_back({p->id, new_other});
      }
    }
  }
  for (const auto &[id, name] : renames) {
    if (Layer *l = layer_find(doc, id)) {
      l->name = name;
    }
  }
}

static std::vector<uint64_t> child_ids(const Layer *group)
{
  std::vector<uint64_t> ids;
  if (group) {
    for (const Layer &l : group->children) {
      ids.push_back(l.id);
    }
  }
  return ids;
}

void document_mirror_layer_order(Document &doc, const Document &previous)
{
  std::vector<uint64_t> groups;
  for (const Layer *flat : document_layers_flat(doc)) {
    if (flat->is_group() && flat->mirror_x && bone_mirror_name(flat->name) != flat->name) {
      groups.push_back(flat->id);
    }
  }
  for (const uint64_t id : groups) {
    Layer *group = layer_find(doc, id);
    Layer *partner = group_mirror_partner(doc, *group);
    if (!partner) {
      continue;
    }
    const std::vector<uint64_t> now = child_ids(group), before = child_ids(layer_find(previous, id));
    const std::vector<uint64_t> partner_now = child_ids(partner), partner_before = child_ids(layer_find(previous, partner->id));
    /* Only a reorder (the same layers), and only on this side. */
    std::vector<uint64_t> a = now, b = before;
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    if (now == before || a != b || partner_now != partner_before) {
      continue;
    }
    /* Each partner layer with a counterpart here, by where that counterpart now is. */
    std::vector<std::pair<int, int>> ranked; /* (counterpart's place, partner index) */
    for (int j = 0; j < int(partner->children.size()); j++) {
      const uint64_t counterpart = layer_other_side(doc, partner->children[j].id).partner;
      for (int i = 0; i < int(group->children.size()); i++) {
        if (group->children[i].id == counterpart) {
          ranked.push_back({i, j});
          break;
        }
      }
    }
    if (ranked.size() < 2) {
      continue;
    }
    std::vector<int> slots;
    for (const auto &[place, j] : ranked) {
      slots.push_back(j);
    }
    std::sort(ranked.begin(), ranked.end());
    std::vector<Layer> children = partner->children;
    for (size_t k = 0; k < ranked.size(); k++) {
      children[slots[k]] = partner->children[ranked[k].second];
    }
    partner->children = std::move(children);
  }
}

bool layer_mirror_x_self(Document &doc, uint64_t id)
{
  const Layer *layer = layer_find(doc, id);
  return layer && layer->mirror_x && !layer_mirror_partner(doc, id);
}

/* Layer space in the setup pose -> the space the pair mirrors across: the bone layer's, inside one,
 * else the document's. */
static Transform2D mirror_space(Document &doc, uint64_t id)
{
  Transform2D axis;
  for (const Layer *p = layer_parent(doc, id); p; p = layer_parent(doc, p->id)) {
    if (p->is_bone_layer()) {
      axis = layer_setup_world_transform(doc, p->id);
      break;
    }
  }
  return axis.inverted() * layer_setup_world_transform(doc, id);
}

PartnerMirror layer_mirror_partners_begin(Document &doc, const std::vector<uint64_t> &ids, int force)
{
  PartnerMirror m;
  if (force == 0) {
    return m;
  }
  m.editing = ids;
  for (const uint64_t id : ids) {
    const Layer *layer = layer_find(doc, id);
    if (layer && (force > 0 || layer->mirror_x) && layer->type == LayerType::Vector && layer_mirror_partner(doc, id)) {
      m.before.push_back({id, layer->drawing});
    }
  }
  return m;
}

/* A point's neighbours along each curve it is on: (curve index, place, before, after). */
struct Slot {
  int curve, index, prev, next;
};

static std::vector<Slot> slots_of(const VectorDrawing &d, int point)
{
  std::vector<Slot> slots;
  for (int c = 0; c < int(d.curves.size()); c++) {
    const Curve &curve = d.curves[c];
    const int n = int(curve.points.size());
    for (int i = 0; i < n; i++) {
      if (curve.points[i].point != point) {
        continue;
      }
      const auto at = [&](int k) {
        if (!curve.closed && (k < 0 || k >= n)) {
          return -1;
        }
        return curve.points[(k % n + n) % n].point;
      };
      slots.push_back({c, i, at(i - 1), at(i + 1)});
    }
  }
  return slots;
}

Transform2D layer_mirror_to_partner(Document &doc, uint64_t id, uint64_t partner)
{
  const Transform2D flip{-1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
  return mirror_space(doc, partner).inverted() * flip * mirror_space(doc, id);
}

/* How near a reflected setup point must land on a partner's: 2% of the partner's size. */
static float partner_tolerance(const VectorDrawing &dst)
{
  float2 lo(FLT_MAX, FLT_MAX), hi(-FLT_MAX, -FLT_MAX);
  for (const MeshPoint &p : dst.points) {
    const float2 s = point_setup_pos(p);
    lo = float2(std::min(lo.x, s.x), std::min(lo.y, s.y));
    hi = float2(std::max(hi.x, s.x), std::max(hi.y, s.y));
  }
  return std::max(1e-3f, 0.02f * distance(lo, hi));
}

static int partner_image(const VectorDrawing &src, int point, const VectorDrawing &dst, const Transform2D &to_partner,
                         float tolerance)
{
  const float2 target = to_partner.apply(point_setup_pos(src.points[point]));
  int best = -1;
  float best_d = tolerance;
  for (int j = 0; j < int(dst.points.size()); j++) {
    const float dd = distance(point_setup_pos(dst.points[j]), target);
    if (dd <= best_d) {
      best = j;
      best_d = dd;
    }
  }
  return drawing_image_among(src, point, dst, to_partner, best, tolerance);
}

std::vector<int> layer_mirror_images(Document &doc, const Layer &layer, const Layer &partner,
                                     const std::vector<int> &points)
{
  const Transform2D to_partner = layer_mirror_to_partner(doc, layer.id, partner.id);
  const float tolerance = partner_tolerance(partner.drawing);
  std::vector<int> images;
  for (const int p : points) {
    images.push_back(partner_image(layer.drawing, p, partner.drawing, to_partner, tolerance));
  }
  return images;
}

int layer_mirror_partners_end(Document &doc, const PartnerMirror &mirror)
{
  int changed = 0;
  for (const auto &[id, before] : mirror.before) {
    const Layer *layer = layer_find(doc, id);
    Layer *partner = layer_mirror_partner(doc, id);
    /* (A locked one stays as it is, the edit its layer's alone.) */
    if (!layer || !partner || partner->locked || partner->type != LayerType::Vector ||
        (partner->is_reference() && !partner->reference.edit_points))
    {
      continue;
    }
    const VectorDrawing &now = layer->drawing;
    VectorDrawing &dst = partner->drawing;
    const bool partner_edited = std::find(mirror.editing.begin(), mirror.editing.end(), partner->id) !=
                                mirror.editing.end();
    if (now.points.size() != before.points.size() || dst.points.empty()) {
      continue;
    }
    const Transform2D to_partner = layer_mirror_to_partner(doc, id, partner->id);
    const float tolerance = partner_tolerance(dst);
    const auto image = [&](int src) { return partner_image(before, src, dst, to_partner, tolerance); };
    /* What the edit changed: a point's place, or a handle of it. */
    std::vector<bool> moved(now.points.size(), false);
    /* (Its corner alone, made sharp or smooth.) */
    std::vector<bool> bent(now.points.size(), false);
    for (size_t i = 0; i < now.points.size(); i++) {
      moved[i] = now.points[i].pos != before.points[i].pos;
    }
    for (size_t c = 0; c < now.curves.size() && c < before.curves.size(); c++) {
      for (size_t i = 0; i < now.curves[c].points.size() && i < before.curves[c].points.size(); i++) {
        const CurvePoint &a = now.curves[c].points[i], &b = before.curves[c].points[i];
        if (a.handle_in != b.handle_in || a.handle_out != b.handle_out || a.aligned != b.aligned) {
          moved[a.point] = true;
        }
        else if (a.curvature != b.curvature) {
          bent[a.point] = true;
        }
      }
    }
    for (int src = 0; src < int(now.points.size()); src++) {
      if (!moved[src] && !bent[src]) {
        continue;
      }
      const int j = image(src);
      /* A selected image in a partner being edited too moves by itself, unless this point is on the
       * +x side: then the image follows it, reflected (the -x side follows). */
      if (j < 0 || (partner_edited && dst.points[j].selected &&
                    !(mirror_space(doc, id).apply(point_setup_pos(before.points[src])).x > 0.0f)))
      {
        continue;
      }
      dst.points[j].pos = to_partner.apply(now.points[src].pos);
      changed++;
      /* The handles, reflected: in and out swap where the partner's curve runs the other way (its
       * point before is the image of this one's point after). */
      for (const Slot &from : slots_of(now, src)) {
        for (const Slot &to : slots_of(dst, j)) {
          const auto is_image = [&](int mine, int theirs) { return mine >= 0 && theirs >= 0 && image(mine) == theirs; };
          bool swap;
          if (is_image(from.prev, to.prev) || is_image(from.next, to.next)) {
            swap = false;
          }
          else if (is_image(from.prev, to.next) || is_image(from.next, to.prev)) {
            swap = true;
          }
          else {
            continue;
          }
          const Curve &curve = now.curves[from.curve];
          const CurvePoint &a = curve.points[from.index];
          CurvePoint &b = dst.curves[to.curve].points[to.index];
          if (!moved[src] && !a.handles_set) {
            /* Worked out from its curvature there as here. */
            b.curvature = a.curvature;
            b.handles_set = false;
            continue;
          }
          /* As they show (worked out from the neighbours while not set yet), stored from now on. */
          const float2 here = now.points[src].pos;
          const float2 in = curve_handle(now, curve, from.index, true) - here;
          const float2 out = curve_handle(now, curve, from.index, false) - here;
          b.handle_in = to_partner.apply_vector(swap ? out : in);
          b.handle_out = to_partner.apply_vector(swap ? in : out);
          b.handles_set = true;
          b.aligned = a.aligned;
          b.curvature = a.curvature;
        }
      }
    }
  }
  return changed;
}


bool layer_selection_on_right(Document &doc, const Layer &layer)
{
  const Transform2D to_axis = mirror_space(doc, layer.id);
  float sum = 0.0f;
  for (const MeshPoint &p : layer.drawing.points) {
    sum += p.selected ? to_axis.apply(point_setup_pos(p)).x : 0.0f;
  }
  return sum >= 0.0f;
}

const Layer *layer_symmetrize_source(Document &doc)
{
  const Layer *top = layer_find(doc, doc.active_layer);
  for (const Layer *p = top ? layer_parent(doc, top->id) : nullptr; p; p = layer_parent(doc, p->id)) {
    if (p->selected) {
      top = p;
    }
  }
  return top && bone_name_side(top->name) != 0 ? top : nullptr;
}

SymmetrizeResult layer_symmetrize_with_partner(Document &doc, Layer &layer, Layer &partner, SymmetrizeFrom from,
                                               float threshold, bool setup_frame,
                                               const std::map<uint64_t, uint64_t> *weight_flip,
                                               std::vector<int> *r_unmatched, const SymmetrizeMatch *match,
                                               const SymmetrizeMatch *partner_match)
{
  /* Both drawings as one, in the space the pair mirrors across, so the in-layer Symmetrize does it. */
  const Transform2D to_axis[2] = {mirror_space(doc, layer.id), mirror_space(doc, partner.id)};
  const VectorDrawing *parts[2] = {&layer.drawing, &partner.drawing};
  const int n = int(layer.drawing.points.size());
  VectorDrawing both;
  for (int k = 0; k < 2; k++) {
    const Transform2D &t = to_axis[k];
    for (MeshPoint p : parts[k]->points) {
      p.pos = t.apply(p.pos);
      p.setup_pos = t.apply(p.setup_pos);
      p.selected = k == 0 && p.selected;
      both.points.push_back(std::move(p));
    }
    for (Curve curve : parts[k]->curves) {
      for (CurvePoint &cp : curve.points) {
        cp.point += k == 0 ? 0 : n;
        cp.handle_in = t.apply_vector(cp.handle_in);
        cp.handle_out = t.apply_vector(cp.handle_out);
      }
      both.curves.push_back(std::move(curve));
    }
  }
  /* Matching the shape: each layer's skins in that space, and the axis worked out here, as the partner's
   * points aren't picked yet. */
  SymmetrizeMatch shared;
  if (match) {
    for (int k = 0; k < 2; k++) {
      const std::vector<Transform2D> &skins = k == 0 ? match->skins : partner_match->skins;
      const Transform2D &t = to_axis[k], back = t.inverted();
      for (size_t i = 0; i < parts[k]->points.size(); i++) {
        shared.skins.push_back(i < skins.size() ? t * skins[i] * back : Transform2D());
      }
    }
    if (match->middle) {
      float lo = FLT_MAX, hi = -FLT_MAX;
      for (size_t i = 0; i < both.points.size(); i++) {
        const float x = shared.skins[i].apply(both.points[i].pos).x;
        lo = std::min(lo, x);
        hi = std::max(hi, x);
      }
      shared.axis = lo <= hi ? (lo + hi) * 0.5f : 0.0f;
    }
  }
  const auto place = [&](int i) {
    return match ? shared.skins[size_t(i)].apply(both.points[i].pos) : point_setup_pos(both.points[i]);
  };
  /* The partner's points that take part: the nearest to each selected point's reflection, one each. */
  struct Candidate {
    float d;
    int a, b;
  };
  std::vector<Candidate> candidates;
  const float thr = std::max(threshold, 0.0f);
  for (int a = 0; a < n; a++) {
    const float2 here = place(a);
    if (!both.points[a].selected) {
      continue;
    }
    const bool on_axis = std::fabs(here.x - shared.axis) <= thr;
    for (int b = n; b < int(both.points.size()); b++) {
      if (!on_axis || symmetrize_near_pair(here, place(b), shared.axis, thr)) {
        candidates.push_back({distance(float2(2.0f * shared.axis - here.x, here.y), place(b)), a, b});
      }
    }
  }
  std::sort(candidates.begin(), candidates.end(), [](const Candidate &x, const Candidate &y) { return x.d < y.d; });
  std::vector<bool> taken(both.points.size(), false);
  for (const Candidate &c : candidates) {
    if (!taken[c.a] && !taken[c.b]) {
      taken[c.a] = taken[c.b] = true;
      both.points[c.b].selected = true;
    }
  }
  /* Copying the layer: its own points give, and the side they are mostly on says for what has no pair (the handles of
   * points on the axis). */
  bool right_to_left = from == SymmetrizeFrom::Right;
  std::vector<bool> gives(both.points.size(), false);
  if (from == SymmetrizeFrom::Layer) {
    float sum = 0.0f;
    for (int i = 0; i < n; i++) {
      gives[size_t(i)] = true;
      sum += both.points[size_t(i)].selected ? place(i).x - shared.axis : 0.0f;
    }
    right_to_left = sum >= 0.0f;
  }
  const VectorDrawing was = both;
  SymmetrizeResult result = drawing_symmetrize(both, right_to_left, threshold, setup_frame, weight_flip,
                                               match ? &shared : nullptr,
                                               from == SymmetrizeFrom::Layer ? &gives : nullptr);
  if (!result.done) {
    if (r_unmatched) {
      for (const int i : result.unmatched) {
        if (i < n) {
          r_unmatched->push_back(i);
        }
      }
    }
    return result;
  }
  /* The looks of the copied side's shapes, onto their images on the other. */
  std::map<int, int> to_partner, to_layer;
  for (const auto &[src, dst] : result.copied) {
    if (src < n && dst >= n) {
      to_partner[src] = dst - n;
    }
    else if (src >= n && dst < n) {
      to_layer[src - n] = dst;
    }
  }
  /* Back into each layer: what changed. */
  for (int k = 0; k < 2; k++) {
    VectorDrawing &d = k == 0 ? layer.drawing : partner.drawing;
    const Transform2D back = to_axis[k].inverted();
    const int base = k == 0 ? 0 : n;
    for (int i = 0; i < int(d.points.size()); i++) {
      const MeshPoint &now = both.points[base + i], &before = was.points[base + i];
      if (now.pos != before.pos) {
        d.points[i].pos = back.apply(now.pos);
      }
      d.points[i].radius = now.radius;
      d.points[i].opacity = now.opacity;
      d.points[i].weights = now.weights;
    }
    const int c0 = k == 0 ? 0 : int(layer.drawing.curves.size());
    for (int c = 0; c < int(d.curves.size()); c++) {
      for (int i = 0; i < int(d.curves[c].points.size()); i++) {
        const CurvePoint &now = both.curves[c0 + c].points[i], &before = was.curves[c0 + c].points[i];
        CurvePoint &to = d.curves[c].points[i];
        if (now.handle_in != before.handle_in || now.handle_out != before.handle_out ||
            now.handles_set != before.handles_set)
        {
          to.handle_in = back.apply_vector(now.handle_in);
          to.handle_out = back.apply_vector(now.handle_out);
          to.handles_set = now.handles_set;
        }
        to.weight_in = now.weight_in;
        to.weight_out = now.weight_out;
        to.offset_in = now.offset_in;
        to.offset_out = now.offset_out;
        to.curvature = now.curvature;
        to.aligned = now.aligned;
      }
    }
  }
  if (!match) {
    drawing_copy_shape_looks(layer.drawing, partner.drawing, to_partner);
    drawing_copy_shape_looks(partner.drawing, layer.drawing, to_layer);
  }
  return result;
}


bool layer_mirror_shape(Document &doc, Layer &layer, int shape, Layer **r_layer, int *r_shape)
{
  if (layer.type != LayerType::Vector || shape < 0 || shape >= int(layer.drawing.shapes.size())) {
    return false;
  }
  const std::vector<int> points = shape_points(layer.drawing, layer.drawing.shapes[shape]);
  if (points.empty()) {
    return false;
  }
  Layer *other = layer_mirror_partner(doc, layer.id);
  std::vector<int> images;
  if (other) {
    if (other->type != LayerType::Vector) {
      return false;
    }
    images = layer_mirror_images(doc, layer, *other, points);
  }
  else {
    other = &layer;
    for (const int p : points) {
      images.push_back(drawing_find_mirror_point(layer.drawing, p, true, false));
    }
  }
  if (std::find(images.begin(), images.end(), -1) != images.end()) {
    return false;
  }
  std::sort(images.begin(), images.end());
  images.erase(std::unique(images.begin(), images.end()), images.end());
  for (int s = 0; s < int(other->drawing.shapes.size()); s++) {
    if (other == &layer && s == shape) {
      continue;
    }
    std::vector<int> mine = shape_points(other->drawing, other->drawing.shapes[s]);
    std::sort(mine.begin(), mine.end());
    mine.erase(std::unique(mine.begin(), mine.end()), mine.end());
    if (mine == images) {
      *r_layer = other;
      *r_shape = s;
      return true;
    }
  }
  return false;
}

/* Whether two colours have the same keys, whichever of them are picked. `renamed`: an action called something else since (a
 * fix takes the names of what it plays with) has the same ones. */
static bool same_color_keys(const ColorKeys &a, const ColorKeys &b, bool renamed = false)
{
  if (a.blank() || b.blank()) {
    return a.blank() == b.blank();
  }
  const auto alike = [](std::vector<Key<float>> x, const std::vector<Key<float>> &y) {
    for (size_t i = 0; i < x.size() && i < y.size(); i++) {
      x[i].selected = y[i].selected;
      /* (A setup worked out on another frame, less what an action added there, is a hair off.) */
      x[i].value = std::abs(x[i].value - y[i].value) < 1e-5f ? y[i].value : x[i].value;
      x[i].rest = std::abs(x[i].rest - y[i].rest) < 1e-5f ? y[i].rest : x[i].rest;
    }
    return x == y;
  };
  const auto lists = [](const Channel<float> &ch) {
    std::vector<std::vector<Key<float>>> all;
    for (const auto &[name, keys] : ch.actions) {
      all.push_back(keys);
    }
    return all;
  };
  for (size_t i = 0; i < COLOR_PARTS; i++) {
    if (!alike(a[i].keys, b[i].keys)) {
      return false;
    }
    if (a[i].actions == b[i].actions) {
      continue;
    }
    const auto x = lists(a[i]), y = lists(b[i]);
    if (!renamed || x.size() != y.size() || !std::is_permutation(x.begin(), x.end(), y.begin())) {
      return false;
    }
  }
  return true;
}

/* Whether `color`, one with keys, was changed by hand on the frame shown, not recorded yet: it isn't what they gave. */
static bool color_edited(const ColorKeys &keys, Color color)
{
  for (size_t i = 0; i < COLOR_PARTS && !keys.blank(); i++) {
    if (color_part(color, i) != keys[i].last) {
      return true;
    }
  }
  return false;
}

/* Whether two colours are their own the same: with keys, less what the actions add to each, which changes as a bone turns. */
static bool same_own_color(const ColorKeys &keys_a, Color a, const ColorKeys &keys_b, Color b)
{
  const auto own = [](const ColorKeys &keys, Color color, size_t i) {
    return color_part(color, i) - (keys.made() ? keys[i].from_action_bones + keys[i].fix_between : 0.0f);
  };
  for (size_t i = 0; i < COLOR_PARTS; i++) {
    if (std::abs(own(keys_a, a, i) - own(keys_b, b, i)) > 1e-5f) {
      return false;
    }
  }
  return true;
}

/* A shape as it was on another timeline (`from`: the action its layer's keys were of, "" the main one), as it would have
 * been with its colours' keys those of `to`: changing timelines changes no look. */
static Shape shape_on_timeline(Shape shape, const std::string &from, const std::string &to)
{
  shape.style.fill = shape_setup_color(shape, true);
  shape.style.line = shape_setup_color(shape, false);
  shape_each_color(shape, [&](ColorKeys &keys, Color &color, bool /*fill*/) {
    for (size_t i = 0; i < COLOR_PARTS && keys.made(); i++) {
      channel_timeline_swap(keys[i], color_part(color, i), from, "");
      channel_timeline_swap(keys[i], color_part(color, i), "", to);
      keys[i].from_action_bones = keys[i].fix_between = 0.0f;
    }
  });
  return shape;
}

/* (`elsewhere`: `b` is as it was on another frame or timeline, where a colour with keys is another without having been
 * changed.) */
static bool same_look(const Shape &a, const Shape &b, bool elsewhere)
{
  if (a.has_fill != b.has_fill || a.has_outline != b.has_outline || a.material != b.material ||
      !same_color_keys(a.fill_color_keys, b.fill_color_keys, true) || !same_color_keys(a.line_color_keys, b.line_color_keys, true))
  {
    return false;
  }
  if (!shape_colors_keyed(a)) {
    return a.style == b.style;
  }
  Style style = a.style;
  if (elsewhere ? color_edited(a.fill_color_keys, style.fill) || color_edited(a.line_color_keys, style.line) :
                  !same_own_color(a.fill_color_keys, style.fill, b.fill_color_keys, b.style.fill) ||
                      !same_own_color(a.line_color_keys, style.line, b.line_color_keys, b.style.line))
  {
    return false;
  }
  style.fill = a.fill_color_keys.blank() ? style.fill : b.style.fill;
  style.line = a.line_color_keys.blank() ? style.line : b.style.line;
  return style == b.style;
}

BrushSettings brush_mirrored(const BrushSettings &brush)
{
  BrushSettings b = brush;
  /* Reflected, a stamp's picture is flipped across and turned the other way. One turned with the line (or the pen's lean)
   * turns to half a turn less that, so it is flipped the other way instead. A plain round tip has nothing to turn. */
  const bool plain = (b.name.empty() || b.name == BRUSH_ROUND_TIP) && std::abs(b.roundness - 1.0f) < 1e-4f;
  if (!plain) {
    const int axis = brush_aligned(b) || b.draw_follow_pen ? 1 : 0;
    const int flip = axis == 1 ? b.flip_y_mode : b.flip_x_mode;
    brush_flip_set(b, axis,
                   flip == int(BrushFlip::Off)      ? int(BrushFlip::Always) :
                   flip == int(BrushFlip::Always) ? int(BrushFlip::Off) :
                                                    flip);
    b.tip_angle = b.tip_angle == 0.0f ? 0.0f : -b.tip_angle;
    b.draw_pen_offset = b.draw_pen_offset == 0.0f ? 0.0f : -b.draw_pen_offset;
  }
  for (BrushSettings &tip : b.dual.tip) {
    tip = brush_mirrored(tip);
  }
  return b;
}

/* The same shape in another state of the layer: by id, or by place while it has none yet. */
static const Shape *shape_before(const Layer *layer, const Shape &shape, int index)
{
  if (!layer) {
    return nullptr;
  }
  if (shape.id == 0) {
    return index < int(layer->drawing.shapes.size()) && layer->drawing.shapes[index].id == 0 ?
               &layer->drawing.shapes[index] :
               nullptr;
  }
  for (const Shape &s : layer->drawing.shapes) {
    if (s.id == shape.id) {
      return &s;
    }
  }
  return nullptr;
}

/* A frame-by-frame layer as `previous` had it, with the drawing `now` shows in place of the one shown then: what is
 * new is new on that drawing. A drawing made since (one just begun on an empty frame has no id yet) is compared with
 * the one it is a copy of, else with nothing.
 * `r_made` keeps the layer returned where it had to be made. */
static const Layer *layer_before(const Document &previous, const Layer &now, std::optional<Layer> &r_made)
{
  const Layer *was = layer_find(previous, now.id);
  if (!was || !now.frame_by_frame || was->frame_loaded == now.frame_loaded) {
    return was;
  }
  if (was->type == LayerType::Switch) {
    /* Converted from a switch: its drawings were its layers', nothing in them new. */
    r_made.emplace(*was);
    r_made->drawing = now.drawing;
    r_made->frame_loaded = now.frame_loaded;
    return &*r_made;
  }
  const VectorDrawing *before = nullptr;
  bool there = false;
  for (const FrameDrawing &d : was->frame_drawings) {
    if (d.id == now.frame_loaded) {
      before = d.vector.get();
      there = true;
    }
  }
  const auto copied = [&](const VectorDrawing &d) {
    if (d.points.empty() || d.points.size() > now.drawing.points.size()) {
      return false;
    }
    /* By its points' ids, and most of them where they were: each drawing's ids start at 1, so any two lines have the
     * same ones. (One just made frame by frame rests at its setup, away from where it showed: by the ids alone.) */
    size_t there_still = 0;
    for (size_t i = 0; i < d.points.size(); i++) {
      if (d.points[i].id == 0 || d.points[i].id != now.drawing.points[i].id) {
        return false;
      }
      there_still += d.points[i].pos == now.drawing.points[i].pos ? 1 : 0;
    }
    return !was->frame_by_frame || there_still * 2 >= d.points.size();
  };
  const auto look = [&](const VectorDrawing &d) {
    if ((!before || d.points.size() > before->points.size()) && copied(d)) {
      before = &d;
    }
  };
  if (!there) {
    look(was->drawing);
    for (const FrameDrawing &d : was->frame_drawings) {
      if (d.vector) {
        look(*d.vector);
      }
    }
  }
  VectorDrawing drawing = before ? *before : VectorDrawing();
  r_made.emplace(*was);
  r_made->drawing = std::move(drawing);
  r_made->frame_loaded = now.frame_loaded;
  return &*r_made;
}

void document_mirror_looks(Document &doc, const Document &previous)
{
  std::vector<uint64_t> ids;
  for (const Layer *flat : document_layers_flat(doc)) {
    if (flat->type == LayerType::Vector && flat->mirror_x && !flat->drawing.shapes.empty()) {
      ids.push_back(flat->id);
    }
  }
  /* The timeline a layer's keys are of. */
  const auto timeline = [](const Document &in, uint64_t id) {
    return layer_find(in, id) && layer_keys_editable(in, id) ? in.action : std::string();
  };
  const bool other_frame = doc.frame_current != previous.frame_current;
  for (const uint64_t id : ids) {
    Layer *layer = layer_find(doc, id);
    const std::string open = timeline(doc, id), open_then = timeline(previous, id);
    const bool elsewhere = other_frame || open != open_then;
    std::optional<Layer> made, other_made;
    const Layer *was = layer ? layer_before(previous, *layer, made) : nullptr;
    if (!was) {
      continue;
    }
    for (int s = 0; s < int(layer->drawing.shapes.size()); s++) {
      const Shape &shape = layer->drawing.shapes[s];
      const Shape *before = shape_before(was, shape, s);
      std::optional<Shape> before_here, to_before_here;
      if (before && open != open_then && shape_colors_keyed(*before)) {
        before = &before_here.emplace(shape_on_timeline(*before, open_then, open));
      }
      if (!before || same_look(shape, *before, elsewhere)) {
        continue;
      }
      Layer *other = nullptr;
      int image = -1;
      if (!layer_mirror_shape(doc, *layer, s, &other, &image)) {
        continue;
      }
      if (other != layer && other->locked) {
        continue;
      }
      Shape &to = other->drawing.shapes[image];
      const Shape *to_before = shape_before(layer_before(previous, *other, other_made), to, image);
      const std::string to_open = timeline(doc, other->id), to_open_then = timeline(previous, other->id);
      if (to_before && to_open != to_open_then && shape_colors_keyed(*to_before)) {
        to_before = &to_before_here.emplace(shape_on_timeline(*to_before, to_open_then, to_open));
      }
      if (to_before && !same_look(to, *to_before, other_frame || to_open != to_open_then)) {
        continue; /* Changed too (both sides edited): it keeps its own. */
      }
      to.has_fill = shape.has_fill;
      to.has_outline = shape.has_outline;
      /* Its brush reflected, where the two were each other's reflections. */
      const bool reflected = to.style.brush == brush_mirrored(before->style.brush);
      const Color own_fill = to.style.fill, own_line = to.style.line;
      const bool fill_with = same_color_keys(to.fill_color_keys, before->fill_color_keys);
      const bool line_with = same_color_keys(to.line_color_keys, before->line_color_keys);
      const auto edited = [&](const ColorKeys &keys, Color color, const ColorKeys &keys_then, Color then) {
        return elsewhere ? color_edited(keys, color) : !same_own_color(keys, color, keys_then, then);
      };
      const bool fill_edited = edited(shape.fill_color_keys, shape.style.fill, before->fill_color_keys, before->style.fill);
      const bool line_edited = edited(shape.line_color_keys, shape.style.line, before->line_color_keys, before->style.line);
      to.style = shape.style;
      /* Its colours' keys too, where the two had the same ones; keyed on its own, it takes only an edit made on the frame
       * shown, for its own keys to record. */
      if (fill_with) {
        to.fill_color_keys = shape.fill_color_keys;
      }
      else if (!fill_edited) {
        to.style.fill = own_fill;
      }
      if (line_with) {
        to.line_color_keys = shape.line_color_keys;
      }
      else if (!line_edited) {
        to.style.line = own_line;
      }
      if (reflected) {
        to.style.brush = brush_mirrored(shape.style.brush);
      }
      to.material = shape.material;
      to.material_last = shape.material_last;
    }
  }
}
/* --- New geometry ------------------------------------------------------------------------------ */

namespace {

/* Where a layer's new geometry is mirrored to: its partner, or itself across its own axis. */
struct MirrorTarget {
  Layer *layer = nullptr;
  Transform2D to;
  bool self = false;
  /* How many points it had before. */
  int points_before = 0;
};

float place_eps(float2 p)
{
  return 1e-4f + 1e-4f * (std::fabs(p.x) + std::fabs(p.y));
}

int point_at(const VectorDrawing &d, float2 pos, int first = 0)
{
  for (int i = first; i < int(d.points.size()); i++) {
    if (distance(d.points[i].pos, pos) <= place_eps(pos)) {
      return i;
    }
  }
  return -1;
}

/* The segment joining points a and b in some curve (`r_reversed`: it runs from b to a). */
bool segment_between(const VectorDrawing &d, int a, int b, ShapeEdge *r_edge, bool *r_reversed)
{
  for (int c = 0; c < int(d.curves.size()); c++) {
    for (int s = 0; s < d.curves[c].segment_count(); s++) {
      int f, t;
      curve_segment_points(d.curves[c], s, &f, &t);
      if ((f == a && t == b) || (f == b && t == a)) {
        *r_edge = {c, s};
        *r_reversed = f == b;
        return true;
      }
    }
  }
  return false;
}

/* How many segments join points a and b: a line can lie over another between the same two. */
int segments_between(const VectorDrawing &d, int a, int b)
{
  int found = 0;
  for (const Curve &curve : d.curves) {
    for (int s = 0; s < curve.segment_count(); s++) {
      int f, t;
      curve_segment_points(curve, s, &f, &t);
      found += (f == a && t == b) || (f == b && t == a);
    }
  }
  return found;
}

/* Those segments, in the drawing's order. */
std::vector<ShapeEdge> segments_joining(const VectorDrawing &d, int a, int b)
{
  std::vector<ShapeEdge> found;
  for (int c = 0; c < int(d.curves.size()); c++) {
    for (int s = 0; s < d.curves[size_t(c)].segment_count(); s++) {
      int f, t;
      curve_segment_points(d.curves[size_t(c)], s, &f, &t);
      if ((f == a && t == b) || (f == b && t == a)) {
        found.push_back({c, s});
      }
    }
  }
  return found;
}

/* The pairs of points a shape's segments join, in order: which lines it is drawn on, whichever of those lying over one
 * another. */
std::vector<std::pair<int, int>> shape_pairs(const VectorDrawing &d, const std::vector<ShapeEdge> &edges)
{
  std::vector<std::pair<int, int>> pairs;
  for (const ShapeEdge &e : edges) {
    int a, b;
    curve_segment_points(d.curves[size_t(e.curve)], e.segment, &a, &b);
    pairs.push_back({std::min(a, b), std::max(a, b)});
  }
  std::sort(pairs.begin(), pairs.end());
  return pairs;
}

/* The handles of point `i` of a curve as they show, as offsets. */
/* Whether they are in line: worked out from its neighbours, they are, though it isn't Align yet. */
bool shown_aligned(const CurvePoint &cp)
{
  return cp.handles_set ? cp.aligned : cp.curvature > 0.0f;
}

std::pair<float2, float2> shown_handles(const VectorDrawing &d, const Curve &curve, int i)
{
  const float2 here = d.points[curve.points[i].point].pos;
  return {curve_handle(d, curve, i, true) - here, curve_handle(d, curve, i, false) - here};
}

MeshPoint image_point(const MeshPoint &p, const Transform2D &to)
{
  MeshPoint q = p;
  q.pos = to.apply(p.pos);
  q.setup_pos = to.apply(p.setup_pos);
  /* What it does on other frames (a fill taking its lines' keys, a keyed shape pasted), turned over with it. */
  q.transform = to.apply_vector(p.transform);
  place_keys_carry(q.pos_keys, to);
  if (p.pos == p.setup_pos + p.transform) {
    q.pos = q.setup_pos + q.transform; /* (To the last digit, or it reads as moved, and is keyed.) */
  }
  /* The way the pen leaned, and the stamps' own turn, the other way round. */
  const float2 leans = to.apply_vector({std::cos(p.azimuth), std::sin(p.azimuth)});
  q.azimuth = p.tilt > 0.0f && length(leans) > 0.0f ? std::atan2(leans.y, leans.x) : p.azimuth;
  q.stamp_turn = -p.stamp_turn;
  q.selected = false;
  q.id = 0;
  /* Weighted afresh (automatic weights) where it lands. */
  q.weights.clear();
  return q;
}

/* The image of point `i` of `curve`, on point `point` of the target: its handles as they show, and their keys. */
CurvePoint image_curve_point(const VectorDrawing &d, const Curve &curve, int i, int point, const Transform2D &to)
{
  CurvePoint cp = curve.points[size_t(i)];
  const bool in_as_kept = cp.handles_set && cp.handle_in_keys.has_last &&
                          cp.handle_in == handle_from_change(cp.setup_in, cp.change_in, true);
  const bool out_as_kept = cp.handles_set && cp.handle_out_keys.has_last &&
                           cp.handle_out == handle_from_change(cp.setup_out, cp.change_out, false);
  Transform2D turn = to;
  turn.tx = turn.ty = 0.0f;
  handle_keys_carry(cp, true, turn);
  handle_keys_carry(cp, false, turn);
  const auto [in, out] = shown_handles(d, curve, i);
  cp.point = point;
  cp.handle_in = in_as_kept ? handle_from_change(cp.setup_in, cp.change_in, true) : to.apply_vector(in);
  cp.handle_out = out_as_kept ? handle_from_change(cp.setup_out, cp.change_out, false) : to.apply_vector(out);
  cp.aligned = shown_aligned(curve.points[size_t(i)]);
  cp.handles_set = true;
  cp.select_in = cp.select_out = false;
  return cp;
}

}  // namespace

/* An old point's mirror image in the target (-1 when it has none). */
static int old_image(Document &doc, Layer &layer, const MirrorTarget &target, int point)
{
  if (target.self) {
    return drawing_find_mirror_point(layer.drawing, point, true, false);
  }
  return layer_mirror_images(doc, layer, *target.layer, {point})[0];
}

/* The pairs of points a drawing's segments join, each both ways round. */
static std::set<std::pair<int, int>> joined_pairs(const VectorDrawing &d)
{
  std::set<std::pair<int, int>> out;
  for (const Curve &curve : d.curves) {
    for (int s = 0; s < curve.segment_count(); s++) {
      int a, b;
      curve_segment_points(curve, s, &a, &b);
      out.insert({a, b});
      out.insert({b, a});
    }
  }
  return out;
}

/* What an old line of `was` went on into in curve `now`, from its open ends: it is the `r_count` points from `r_first` on.
 * False where it didn't go on, or into another line (`joined`: the pairs of points joined before). */
static bool curve_grown_from(const VectorDrawing &was, const std::set<std::pair<int, int>> &joined, const Curve &now, int *r_first,
                             int *r_count)
{
  const int m = int(now.points.size());
  if (now.closed) {
    return false;
  }
  const auto joined_between = [&](int a, int b) {
    for (int i = a; i < b; i++) {
      if (joined.count({now.points[size_t(i)].point, now.points[size_t(i + 1)].point}) > 0) {
        return true;
      }
    }
    return false;
  };
  for (const Curve &before : was.curves) {
    const int n = int(before.points.size());
    if (before.closed || n == 0 || n >= m) {
      continue;
    }
    for (int first = 0; first + n <= m; first++) {
      bool forward = true, back = true;
      for (int i = 0; i < n && (forward || back); i++) {
        const int p = now.points[size_t(first + i)].point;
        forward = forward && p == before.points[size_t(i)].point;
        back = back && p == before.points[size_t(n - 1 - i)].point;
      }
      if ((forward || back) && !joined_between(0, first) && !joined_between(first + n - 1, m - 1)) {
        *r_first = first;
        *r_count = n;
        return true;
      }
    }
  }
  return false;
}

static bool curve_same_points(const Curve &a, const Curve &b)
{
  return a.closed == b.closed && std::equal(a.points.begin(), a.points.end(), b.points.begin(), b.points.end(),
                                            [](const CurvePoint &p, const CurvePoint &q) { return p.point == q.point; });
}

/* (A line between points that were there, the pen from one line's end to another's, is new too.) */
static bool drawing_curves_changed(const VectorDrawing &now, const VectorDrawing &was)
{
  return !std::equal(now.curves.begin(), now.curves.end(), was.curves.begin(), was.curves.end(), curve_same_points);
}

/* Whether anything may have been added to a drawing. */
static bool drawing_gained(const VectorDrawing &now, const VectorDrawing &was)
{
  return now.points.size() > was.points.size() || now.shapes.size() > was.shapes.size() || drawing_curves_changed(now, was);
}

static void mirror_new_geometry(Document &doc, Layer &layer, const Layer &was, const MirrorTarget &target, bool into_setup)
{
  VectorDrawing &src = layer.drawing;
  const int n0 = int(was.drawing.points.size());
  const int s0 = int(was.drawing.shapes.size());
  if (!drawing_gained(src, was.drawing)) {
    return;
  }
  const auto same_points = curve_same_points;
  const bool curves_changed = drawing_curves_changed(src, was.drawing);
  /* Only a step that added to what was there (the old points still first, in order): one that
   * rebuilt the drawing (a Boolean applied, levels rebuilt) isn't drawing new geometry. */
  for (int i = 0; i < n0; i++) {
    const uint64_t a = was.drawing.points[i].id, b = i < int(src.points.size()) ? src.points[i].id : 0;
    if (i >= int(src.points.size()) || (a != 0 && b != 0 && a != b)) {
      return;
    }
  }
  /* Work from a copy of this layer as it is, as the target may be the layer itself. */
  const VectorDrawing from = src;
  const auto is_new = [&](int p) { return p >= n0; };
  /* The shapes that weren't there: by their ids, as one can go in under the others (a Fill Bucket's), else those past the
   * ones there were. */
  std::vector<bool> shape_new(from.shapes.size(), false);
  {
    std::set<uint64_t> ids;
    for (const Shape &shape : was.drawing.shapes) {
      ids.insert(shape.id);
    }
    for (size_t s = 0; s < from.shapes.size(); s++) {
      shape_new[s] = ids.contains(0) || int(from.shapes.size()) <= s0 ? int(s) >= s0 : !ids.contains(from.shapes[s].id);
    }
  }
  /* The images of those that went in under what was there, kept to go under it on the other side too. */
  int old_from = 0;
  while (old_from < int(shape_new.size()) && shape_new[size_t(old_from)]) {
    old_from++;
  }
  const bool under = old_from > 0 && old_from < int(shape_new.size());
  std::vector<std::pair<int, size_t>> under_copies;
  using Pairs = std::set<std::pair<int, int>>;
  Pairs were_joined = curves_changed ? joined_pairs(was.drawing) : Pairs();
  const Pairs are_joined = curves_changed ? joined_pairs(from) : Pairs();
  /* (Two points a line was laid over another between are joined anew.) */
  std::erase_if(were_joined, [&](const std::pair<int, int> &pair) {
    return segments_between(from, pair.first, pair.second) > segments_between(was.drawing, pair.first, pair.second);
  });
  const auto as_it_was = [&](size_t c) { return c < was.drawing.curves.size() && same_points(from.curves[c], was.drawing.curves[c]); };
  /* A point's image: itself on the axis, where its copy went (point_image), or, one that was there, the one it had; else -1. */
  std::map<int, int> curve_image, point_image;
  const auto place_of = [&](int p) { return target.to.apply(from.points[size_t(p)].pos); };
  const auto image_of = [&](int p) {
    if (const auto it = point_image.find(p); it != point_image.end()) {
      return it->second;
    }
    if (target.self && distance(from.points[size_t(p)].pos, place_of(p)) <= place_eps(place_of(p))) {
      return p;
    }
    return is_new(p) ? -1 : old_image(doc, layer, target, p);
  };
  /* The same, made where there is none. */
  const auto image_made = [&](int p) {
    int image = image_of(p);
    if (image < 0) {
      target.layer->drawing.points.push_back(image_point(from.points[size_t(p)], target.to));
      image = int(target.layer->drawing.points.size()) - 1;
    }
    point_image[p] = image;
    return image;
  };
  /* Whether the image of segment a-b is there: between their images, or points where those would be (for a new one, a point
   * as new: one that was there is another's, whose place it was clicked at). A line begun or ended slowly has several points
   * in one place: any of them can be the one. */
  const auto images_at = [&](int p) {
    std::vector<int> images;
    const VectorDrawing &dst = target.layer->drawing;
    if (const int image = image_of(p); image >= 0) {
      images.push_back(image);
      return images;
    }
    for (int i = point_at(dst, place_of(p), is_new(p) ? target.points_before : 0); i >= 0; i = point_at(dst, place_of(p), i + 1)) {
      images.push_back(i);
    }
    return images;
  };
  const auto segment_there = [&](int a, int b) {
    std::set<std::pair<int, int>> pairs;
    for (const int ia : images_at(a)) {
      for (const int ib : images_at(b)) {
        pairs.insert({std::min(ia, ib), std::max(ia, ib)});
      }
    }
    int found = 0;
    for (const auto &[ia, ib] : pairs) {
      found += ia != ib || a == b ? segments_between(target.layer->drawing, ia, ib) : 0;
    }
    return !pairs.empty() && found >= segments_between(from, a, b);
  };
  /* The open curve through the images of `count` points of `curve` from `first` on, in either direction, or -1. */
  const auto image_curve = [&](const Curve &curve, int first, int count) {
    std::vector<int> images;
    for (int i = first; i < first + count; i++) {
      images.push_back(image_of(curve.points[size_t(i)].point));
    }
    const VectorDrawing &dst = target.layer->drawing;
    const auto same = [](const CurvePoint &cp, int image) { return cp.point == image; };
    for (int c = 0; c < int(dst.curves.size()); c++) {
      const std::vector<CurvePoint> &there = dst.curves[size_t(c)].points;
      if (!dst.curves[size_t(c)].closed && (std::equal(there.begin(), there.end(), images.begin(), images.end(), same) ||
                                            std::equal(there.rbegin(), there.rend(), images.begin(), images.end(), same)))
      {
        return c;
      }
    }
    return -1;
  };
  /* A curve that wasn't there, some of whose points were: a line drawn from another's end, or up to one, nothing cut for it.
   * (Not one that a line begun before went on into, which its image goes on into too.) */
  const auto drawn_on_old = [&](size_t c) {
    const Curve &curve = from.curves[c];
    if (as_it_was(c) || curve.segment_count() == 0) {
      return false;
    }
    for (int s = 0; s < curve.segment_count(); s++) {
      int a, b;
      curve_segment_points(curve, s, &a, &b);
      if (were_joined.count({a, b}) > 0) {
        return false;
      }
    }
    for (const CurvePoint &cp : curve.points) {
      for (auto it = were_joined.lower_bound({cp.point, INT_MIN}); it != were_joined.end() && it->first == cp.point; ++it) {
        if (are_joined.count(*it) == 0) {
          return false;
        }
      }
    }
    int first = 0, count = 0;
    return !curve_grown_from(was.drawing, were_joined, curve, &first, &count) || image_curve(curve, first, count) < 0;
  };
  /* Whether lines that were there before any image was made have as many segments between the images of points a and b as
   * there are between those two here, by place: over a line that was there with its image (a copy pasted in place, a fill
   * along it), that is its image, and the new one's is still to be made. */
  const size_t lines_there = target.layer->drawing.curves.size();
  const auto segments_at = [](const VectorDrawing &d, size_t lines, float2 from_place, float2 to_place) {
    int found = 0;
    for (size_t c = 0; c < lines; c++) {
      for (int s = 0; s < d.curves[c].segment_count(); s++) {
        int a, b;
        curve_segment_points(d.curves[c], s, &a, &b);
        const float2 pa = d.points[size_t(a)].pos, pb = d.points[size_t(b)].pos;
        const auto at = [](float2 p, float2 place) { return distance(p, place) <= place_eps(place); };
        found += (at(pa, from_place) && at(pb, to_place)) || (at(pa, to_place) && at(pb, from_place));
      }
    }
    return found;
  };
  const auto image_there = [&](int a, int b) {
    const int found = segments_at(target.layer->drawing, lines_there, place_of(a), place_of(b));
    return found > 0 &&
           found >= segments_at(from, from.curves.size(), from.points[size_t(a)].pos, from.points[size_t(b)].pos);
  };
  /* (a) New curves, of new points or joined to old ones too: a reflected copy, unless their image is there already. Its
   * points are its own but where a curve is joined to another here: on the axis, where a point is its own image, and on a
   * point both have. One that only happens to be at the place of another line's stays apart, as the two do on this side. */
  for (int c = 0; c < int(from.curves.size()); c++) {
    const Curve &curve = from.curves[c];
    if (curve.points.empty()) {
      continue;
    }
    VectorDrawing &dst = target.layer->drawing;
    bool there = true;
    if (std::all_of(curve.points.begin(), curve.points.end(), [&](const CurvePoint &cp) { return is_new(cp.point); })) {
      if (curve.segment_count() == 0) {
        there = point_at(dst, place_of(curve.points.front().point)) >= 0;
      }
      for (int s = 0; s < curve.segment_count() && there; s++) {
        int a, b;
        curve_segment_points(curve, s, &a, &b);
        there = image_there(a, b);
      }
    }
    else if (drawn_on_old(size_t(c))) {
      for (int s = 0; s < curve.segment_count() && there; s++) {
        int a, b;
        curve_segment_points(curve, s, &a, &b);
        there = segment_there(a, b);
      }
    }
    if (there) {
      continue;
    }
    Curve copy = curve;
    for (int i = 0; i < int(curve.points.size()); i++) {
      copy.points[size_t(i)] = image_curve_point(from, curve, i, image_made(curve.points[size_t(i)].point), target.to);
    }
    dst.curves.push_back(std::move(copy));
    curve_image[c] = int(dst.curves.size()) - 1;
  }
  std::vector<bool> shape_done(from.shapes.size(), false);
  const size_t first_copy = target.layer->drawing.shapes.size();
  std::vector<uint64_t> copied_from;
  for (int s = 0; s < int(from.shapes.size()); s++) {
    const Shape &shape = from.shapes[s];
    if (!shape_new[size_t(s)] || shape.edges.empty() || !std::all_of(shape.edges.begin(), shape.edges.end(),
                                            [&](const ShapeEdge &e) { return curve_image.count(e.curve) > 0; }))
    {
      continue;
    }
    Shape copy = shape;
    copy.id = 0;
    for (ShapeEdge &e : copy.edges) {
      e.curve = curve_image[e.curve];
    }
    copy.style.brush = brush_mirrored(shape.style.brush);
    copied_from.push_back(shape.id);
    under_copies.push_back({s, target.layer->drawing.shapes.size()});
    target.layer->drawing.shapes.push_back(std::move(copy));
    shape_done[s] = true;
  }

  /* A line drawn on from the middle of one that was there, by the shape that was there (Extrude): its image's shape goes on
   * into the copy too. */
  for (int s = 0; s < int(from.shapes.size()); s++) {
    const Shape &shape = from.shapes[size_t(s)];
    if (shape_new[size_t(s)] ||
        std::none_of(shape.edges.begin(), shape.edges.end(), [&](const ShapeEdge &e) { return curve_image.count(e.curve) > 0; }))
    {
      continue;
    }
    VectorDrawing &dst = target.layer->drawing;
    std::vector<ShapeEdge> gained;
    std::vector<int> on(first_copy, 0);
    for (const ShapeEdge &e : shape.edges) {
      if (const auto it = curve_image.find(e.curve); it != curve_image.end()) {
        gained.push_back({it->second, e.segment});
        continue;
      }
      int a, b;
      curve_segment_points(from.curves[size_t(e.curve)], e.segment, &a, &b);
      const int ia = image_of(a), ib = image_of(b);
      ShapeEdge image;
      bool reversed = false;
      if (ia < 0 || ib < 0 || !segment_between(dst, ia, ib, &image, &reversed)) {
        continue;
      }
      for (size_t k = 0; k < first_copy; k++) {
        const Shape &other = dst.shapes[k];
        if (other.has_fill == shape.has_fill && other.has_outline == shape.has_outline &&
            std::find(other.edges.begin(), other.edges.end(), image) != other.edges.end())
        {
          on[k]++;
        }
      }
    }
    if (const auto most = std::max_element(on.begin(), on.end()); most != on.end() && *most > 0) {
      std::vector<ShapeEdge> &edges = dst.shapes[size_t(most - on.begin())].edges;
      edges.insert(edges.end(), gained.begin(), gained.end());
    }
  }

  /* (b) Points added at the open end of a curve that was there (Extrude, the pen going on, or to another line's end) extend
   * the image curve's end. */
  for (int c = 0; c < int(from.curves.size()); c++) {
    const Curve &curve = from.curves[c];
    const int m = int(curve.points.size());
    int first = 0, count = 0;
    if (curve_image.count(c) || as_it_was(size_t(c)) || !curve_grown_from(was.drawing, were_joined, curve, &first, &count)) {
      continue;
    }
    VectorDrawing &dst = target.layer->drawing;
    for (const bool after : {true, false}) {
      const int step = after ? 1 : -1, end_i = after ? first + count - 1 : first;
      if (end_i + step < 0 || end_i + step >= m) {
        continue;
      }
      const int e = image_of(curve.points[size_t(end_i)].point);
      if (e < 0 || segment_there(curve.points[size_t(end_i)].point, curve.points[size_t(end_i + step)].point)) {
        continue; /* (Mirrored already.) */
      }
      /* The line's own image, or, where that is another shape, whichever line ends there. */
      CurveEnd end{image_curve(curve, first, count), false};
      if (end.curve >= 0) {
        end.at_end = dst.curves[size_t(end.curve)].points.back().point == e;
      }
      else {
        end = drawing_curve_end_at(dst, e);
      }
      /* Where none does (this line goes along the axis and then off it, both sides sharing it there), a line of its own from
       * that point on. */
      const bool branches = end.curve < 0;
      if (branches) {
        end = {int(dst.curves.size()), true};
        CurvePoint from_here;
        from_here.point = e;
        Curve branch;
        branch.points.push_back(from_here);
        dst.curves.push_back(std::move(branch));
      }
      if (!end.at_end) {
        drawing_reverse_curve(dst, end.curve);
      }
      const int segments_before = dst.curves[size_t(end.curve)].segment_count();
      /* Grown at its end, the image runs outward as this side does when this side grows at its end too. */
      const auto handles_put = [&](CurvePoint &cp, int k) {
        const CurvePoint image = image_curve_point(from, curve, k, cp.point, target.to);
        /* (With their keys; one that leads where it did stays as it is.) */
        const float2 in = after ? image.handle_in : image.handle_out;
        if (!cp.handles_set || distance(cp.handle_in, in) > 1e-4f) {
          cp.handle_in = in;
        }
        cp.handle_out = after ? image.handle_out : image.handle_in;
        cp.setup_out = after ? image.setup_out : image.setup_in;
        cp.change_out = after ? image.change_out : image.change_in;
        cp.handle_out_keys = after ? image.handle_out_keys : image.handle_in_keys;
        cp.handles_set = true;
        cp.curvature = curve.points[size_t(k)].curvature;
        cp.aligned = shown_aligned(curve.points[size_t(k)]);
      };
      /* The end it grows from bends to its new neighbour, as on this side. */
      handles_put(dst.curves[size_t(end.curve)].points.back(), end_i);
      for (int k = end_i + step; k >= 0 && k < m; k += step) {
        CurvePoint cp;
        cp.point = image_made(curve.points[size_t(k)].point);
        handles_put(cp, k);
        dst.curves[size_t(end.curve)].points.push_back(cp);
      }
      const int segments_after = dst.curves[size_t(end.curve)].segment_count();
      if (branches) {
        const ShapeEdge went_on{c, after ? end_i : end_i - 1};
        for (int s = 0; s < int(from.shapes.size()); s++) {
          const Shape &shape = from.shapes[size_t(s)];
          if (!shape_new[size_t(s)] && std::find(shape.edges.begin(), shape.edges.end(), went_on) != shape.edges.end()) {
            Shape copy = shape;
            copy.id = 0;
            copy.has_fill = false;
            copy.edges.clear();
            for (int sgm = 0; sgm < segments_after; sgm++) {
              copy.edges.push_back({end.curve, sgm});
            }
            copy.style.brush = brush_mirrored(shape.style.brush);
            copied_from.resize(dst.shapes.size() - first_copy, 0);
            copied_from.push_back(0);
            dst.shapes.push_back(std::move(copy));
          }
        }
        continue;
      }
      /* Lines along the whole curve grow with it, as Extrude grows them; not where the pen went on in another look here,
       * which is a line of its own on what is new. */
      const ShapeEdge grew{c, after ? end_i : end_i - 1};
      const bool new_look = std::none_of(from.shapes.begin(), from.shapes.end(), [&](const Shape &shape) {
        return !shape_new[size_t(&shape - from.shapes.data())] &&
               std::find(shape.edges.begin(), shape.edges.end(), grew) != shape.edges.end();
      });
      for (Shape &shape : dst.shapes) {
        if (new_look) {
          break;
        }
        int on_curve = 0;
        for (const ShapeEdge &edge : shape.edges) {
          on_curve += edge.curve == end.curve;
        }
        if (on_curve == segments_before && !shape.has_fill) {
          for (int sgm = segments_before; sgm < segments_after; sgm++) {
            shape.edges.push_back({end.curve, sgm});
          }
        }
      }
    }
  }

  /* New points in curves that were there: a knife's cut (one point between two old ones) cuts the image segment at the
   * reflected spot. */
  for (int c = 0; c < int(from.curves.size()); c++) {
    const Curve &curve = from.curves[c];
    const int m = int(curve.points.size());
    if (curve_image.count(c) || std::none_of(curve.points.begin(), curve.points.end(),
                                             [&](const CurvePoint &cp) { return !is_new(cp.point); }))
    {
      continue;
    }
    for (int i = 0; i < m; i++) {
      const int p = curve.points[i].point;
      if (!is_new(p)) {
        continue;
      }
      VectorDrawing &dst = target.layer->drawing;
      const float2 at = target.to.apply(from.points[p].pos);
      if (point_at(dst, at) >= 0) {
        continue; /* Mirrored already. */
      }
      const int prev_i = i > 0 ? i - 1 : (curve.closed ? m - 1 : -1);
      const int next_i = i + 1 < m ? i + 1 : (curve.closed ? 0 : -1);
      const int prev = prev_i >= 0 ? curve.points[prev_i].point : -1;
      const int next = next_i >= 0 ? curve.points[next_i].point : -1;
      const auto [in, out] = shown_handles(from, curve, i);
      if (prev >= 0 && next >= 0 && !is_new(prev) && !is_new(next)) {
        const int a = old_image(doc, layer, target, prev), b = old_image(doc, layer, target, next);
        ShapeEdge edge;
        bool reversed = false;
        if (a < 0 || b < 0 || !segment_between(dst, a, b, &edge, &reversed)) {
          continue;
        }
        /* Where along the image segment the reflected point is nearest. */
        float2 ctrl[4];
        curve_segment_bezier(dst, dst.curves[edge.curve], edge.segment, ctrl);
        float best_t = 0.5f, best_d = FLT_MAX;
        for (int k = 1; k < 256; k++) {
          const float t = float(k) / 256.0f;
          const float dd = distance(bezier_eval(ctrl, t), at);
          if (dd < best_d) {
            best_d = dd;
            best_t = t;
          }
        }
        /* On a segment that moves, it goes on as the one cut does: an exact cut of it, moved as it is on every frame. */
        for (float step = 1.0f / 512.0f; step > 1e-7f; step *= 0.5f) {
          for (const float t : {best_t - step, best_t + step}) {
            if (const float dd = distance(bezier_eval(ctrl, std::clamp(t, 0.0f, 1.0f)), at); dd < best_d) {
              best_d = dd;
              best_t = std::clamp(t, 0.0f, 1.0f);
            }
          }
        }
        if (best_d <= 4.0f * place_eps(at) && drawing_points_move(dst)) {
          const VectorDrawing uncut = dst;
          drawing_split_segment(dst, edge, best_t);
          drawing_splits_follow(dst, uncut, edge, {best_t}, doc.frame_current, into_setup);
          continue;
        }
        const int q = drawing_split_segment(dst, edge, best_t);
        dst.points[q].pos = at;
        dst.points[q].setup_pos = target.to.apply(from.points[p].setup_pos);
        /* Its handles, and the facing handles of its neighbours, as the cut left them on this side. */
        for (Curve &curve_t : dst.curves) {
          for (int j = 0; j < int(curve_t.points.size()); j++) {
            CurvePoint &cp = curve_t.points[j];
            if (cp.point == q) {
              cp.handle_in = target.to.apply_vector(reversed ? out : in);
              cp.handle_out = target.to.apply_vector(reversed ? in : out);
            }
          }
        }
        const auto [prev_in, prev_out] = shown_handles(from, curve, prev_i);
        const auto [next_in, next_out] = shown_handles(from, curve, next_i);
        for (Curve &curve_t : dst.curves) {
          const int mt = int(curve_t.points.size());
          for (int j = 0; j < mt; j++) {
            CurvePoint &cp = curve_t.points[j];
            const int before = j > 0 ? curve_t.points[j - 1].point : (curve_t.closed ? curve_t.points[mt - 1].point : -1);
            const int after = j + 1 < mt ? curve_t.points[j + 1].point : (curve_t.closed ? curve_t.points[0].point : -1);
            if (cp.point == a && after == q) {
              cp.handle_out = target.to.apply_vector(prev_out);
            }
            if (cp.point == a && before == q) {
              cp.handle_in = target.to.apply_vector(prev_out);
            }
            if (cp.point == b && before == q) {
              cp.handle_in = target.to.apply_vector(next_in);
            }
            if (cp.point == b && after == q) {
              cp.handle_out = target.to.apply_vector(next_in);
            }
          }
        }
        continue;
      }
    }
  }

  /* (d) A curve closed (Close Curve, F on its ends, the pen from one to the other, which can turn it round): the image
   * curve closes too. */
  for (int c = 0; c < int(from.curves.size()) && c < int(was.drawing.curves.size()); c++) {
    const Curve &now = from.curves[c], &before = was.drawing.curves[c];
    if (!now.closed || before.closed || now.points.size() < 2 || before.points.empty() ||
        (now.points.front().point != before.points.front().point && now.points.front().point != before.points.back().point))
    {
      continue;
    }
    VectorDrawing &dst = target.layer->drawing;
    const int a = image_of(now.points.front().point), b = image_of(now.points.back().point);
    /* The image as it is, another line between the same two ends or not. */
    if (const int image = a != b ? image_curve(now, 0, int(now.points.size())) : -1; image >= 0) {
      Curve &curve = dst.curves[size_t(image)];
      const bool same_way = curve.points.front().point == a;
      const int segments_before = curve.segment_count();
      curve.closed = true;
      curve.points.back().edge_hidden = false;
      for (const size_t i : {size_t(0), now.points.size() - 1}) {
        const auto [in, out] = shown_handles(from, now, int(i));
        CurvePoint &cp = (i == 0) == same_way ? curve.points.front() : curve.points.back();
        cp.handle_in = target.to.apply_vector(same_way ? in : out);
        cp.handle_out = target.to.apply_vector(same_way ? out : in);
        cp.handles_set = true;
        cp.curvature = now.points[i].curvature;
        cp.aligned = shown_aligned(now.points[i]);
      }
      const ShapeEdge closing{c, now.segment_count() - 1};
      const auto shape_on = std::find_if(from.shapes.begin(), from.shapes.end(), [&](const Shape &shape) {
        return std::find(shape.edges.begin(), shape.edges.end(), closing) != shape.edges.end();
      });
      if (shape_on != from.shapes.end()) {
        for (Shape &shape : dst.shapes) {
          if (std::count_if(shape.edges.begin(), shape.edges.end(), [&](const ShapeEdge &e) { return e.curve == image; }) ==
              segments_before)
          {
            shape.edges.push_back({image, segments_before});
            shape.has_fill = shape_on->has_fill;
          }
        }
      }
      continue;
    }
    ShapeEdge edge;
    bool reversed = false;
    if (a < 0 || b < 0 || a == b || segment_between(dst, a, b, &edge, &reversed) || !drawing_make_segment(dst, a, b, doc.frame_current) ||
        !segment_between(dst, a, b, &edge, &reversed))
    {
      continue;
    }
    /* The two ends bend into one another as on this side, where the new segment runs from the back to the front. */
    for (const size_t i : {size_t(0), now.points.size() - 1}) {
      const auto [in, out] = shown_handles(from, now, int(i));
      for (CurvePoint &cp : dst.curves[size_t(edge.curve)].points) {
        if (cp.point == (i == 0 ? a : b)) {
          cp.handle_in = target.to.apply_vector(reversed ? in : out);
          cp.handle_out = target.to.apply_vector(reversed ? out : in);
          cp.handles_set = true;
          cp.curvature = now.points[i].curvature;
          cp.aligned = shown_aligned(now.points[i]);
        }
      }
    }
  }

  /* (c) New shapes over curves that were there (Fill): the same over the image segments. */
  for (int s = 0; s < int(from.shapes.size()); s++) {
    if (shape_done[s] || !shape_new[size_t(s)]) {
      continue;
    }
    const Shape &shape = from.shapes[s];
    VectorDrawing &dst = target.layer->drawing;
    std::vector<ShapeEdge> edges;
    bool ok = !shape.edges.empty();
    for (const ShapeEdge &e : shape.edges) {
      if (!ok) {
        break;
      }
      int a, b;
      curve_segment_points(from.curves[e.curve], e.segment, &a, &b);
      int ia = image_of(a), ib = image_of(b);
      ia = ia < 0 && is_new(a) ? point_at(dst, place_of(a)) : ia;
      ib = ib < 0 && is_new(b) ? point_at(dst, place_of(b)) : ib;
      const std::vector<ShapeEdge> images = ia >= 0 && ib >= 0 ? segments_joining(dst, ia, ib) : std::vector<ShapeEdge>();
      ok = !images.empty();
      edges.push_back(ok ? images.front() : ShapeEdge());
    }
    if (!ok) {
      continue;
    }
    /* There already: as many shapes on those lines as there are here. */
    const auto shapes_on = [&](const VectorDrawing &d, const std::vector<std::pair<int, int>> &pairs) {
      return std::count_if(d.shapes.begin(), d.shapes.end(), [&](const Shape &other) {
        return other.has_fill == shape.has_fill && other.edges.size() == pairs.size() && shape_pairs(d, other.edges) == pairs;
      });
    };
    const bool there = shapes_on(dst, shape_pairs(dst, edges)) >= shapes_on(from, shape_pairs(from, shape.edges));
    if (there) {
      continue;
    }
    Shape copy = shape;
    copy.id = 0;
    copy.edges = edges;
    copied_from.push_back(shape.id);
    dst.shapes.push_back(std::move(copy));
  }
  /* Sub shapes copied with their parent go under its copy. */
  drawing_shapes_copied(target.layer->drawing, first_copy, copied_from, false);
  if (under) {
    /* Moved from the back of the list (the last of them first, so the places before stay). */
    std::vector<Shape> &shapes = target.layer->drawing.shapes;
    std::vector<Shape> back;
    for (size_t k = under_copies.size(); k-- > 0;) {
      const auto &[s, at] = under_copies[k];
      if (s < old_from && at < shapes.size()) {
        back.insert(back.begin(), std::move(shapes[at]));
        shapes.erase(shapes.begin() + std::ptrdiff_t(at));
      }
    }
    shapes.insert(shapes.begin(), std::make_move_iterator(back.begin()), std::make_move_iterator(back.end()));
  }
  drawing_ensure_ids(target.layer->drawing);
}

bool layer_mirror_line_to(const Document &const_doc, const Layer &layer, Transform2D &r_to)
{
  if (!layer.mirror_x) {
    return false;
  }
  Document &doc = const_cast<Document &>(const_doc);
  r_to = Transform2D::scaling({-1.0f, 1.0f});
  if (const Layer *partner = layer_mirror_partner(doc, layer.id)) {
    if (partner->locked || partner->type != LayerType::Vector || partner->is_reference()) {
      return false;
    }
    r_to = layer_world_transform(doc, layer.id).inverted() * layer_world_transform(doc, partner->id) *
           layer_mirror_to_partner(doc, layer.id, partner->id);
  }
  return true;
}

void drawing_shape_mirror_add(VectorDrawing &d, int s, const Transform2D &to)
{
  if (s < 0 || s >= int(d.shapes.size())) {
    return;
  }
  Shape copy = d.shapes[size_t(s)];
  copy.id = 0;
  copy.style.brush = brush_mirrored(copy.style.brush);
  std::map<int, int> curves, points;
  for (ShapeEdge &e : copy.edges) {
    const auto [it, first] = curves.emplace(e.curve, int(d.curves.size()));
    if (first) {
      const Curve from = d.curves[size_t(e.curve)];
      Curve curve = from;
      for (size_t i = 0; i < from.points.size(); i++) {
        const int p = from.points[i].point;
        const auto [at, made] = points.emplace(p, int(d.points.size()));
        const auto [in, out] = shown_handles(d, from, int(i));
        if (made) {
          d.points.push_back(image_point(MeshPoint(d.points[size_t(p)]), to));
        }
        curve.points[i].point = at->second;
        curve.points[i].handle_in = to.apply_vector(in);
        curve.points[i].handle_out = to.apply_vector(out);
        curve.points[i].handles_set = true;
        /* Their setup turned over with them: left as the line's own, the image's stamps were laid on a line bent another
         * way than the one shown and carried over from it, and moved once the line was finished. */
        const CurvePoint &own = from.points[i];
        curve.points[i].setup_in = own.handles_set ? to.apply_vector(own.setup_in) : curve.points[i].handle_in;
        curve.points[i].setup_out = own.handles_set ? to.apply_vector(own.setup_out) : curve.points[i].handle_out;
      }
      d.curves.push_back(std::move(curve));
    }
    e.curve = it->second;
  }
  d.shapes.push_back(std::move(copy));
}

VectorDrawing drawing_shape_mirrored(VectorDrawing d, int s, const Transform2D &to, int shapes_before)
{
  const size_t shapes = d.shapes.size(), curves = d.curves.size(), points = d.points.size();
  drawing_shape_mirror_add(d, s, to);
  d.shapes.erase(d.shapes.begin(), d.shapes.begin() + shapes);
  d.curves.erase(d.curves.begin(), d.curves.begin() + curves);
  d.points.erase(d.points.begin(), d.points.begin() + points);
  for (Shape &shape : d.shapes) {
    for (ShapeEdge &e : shape.edges) {
      e.curve -= int(curves);
    }
  }
  for (Curve &curve : d.curves) {
    for (CurvePoint &p : curve.points) {
      p.point -= int(points);
    }
  }
  d.shapes.insert(d.shapes.begin(), size_t(std::max(shapes_before, 0)), Shape());
  return d;
}

/* (By document: a stroke shown as it goes is mirrored on copies, which says nothing about the open one.) */
static std::set<std::pair<const Document *, uint64_t>> g_mirrored_layers;

void document_mirror_new_done(const Document &doc, uint64_t layer)
{
  g_mirrored_layers.insert({&doc, layer});
}

bool layer_mirror_new_geometry(Document &doc, uint64_t id, const Layer &previous, bool into_setup, int partner_points)
{
  Layer *layer = layer_find(doc, id);
  if (!layer || !layer->mirror_x) {
    return false;
  }
  const Transform2D flip{-1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
  MirrorTarget target{layer, flip, true, int(previous.drawing.points.size())};
  if (Layer *partner = layer_mirror_partner(doc, id)) {
    if (partner->locked || partner->type != LayerType::Vector || partner->is_reference()) {
      return false;
    }
    target = {partner, layer_mirror_to_partner(doc, id, partner->id), false,
              partner_points >= 0 ? partner_points : int(partner->drawing.points.size())};
  }
  mirror_new_geometry(doc, *layer, previous, target, into_setup);
  return true;
}

void document_mirror_new_geometry(Document &doc, const Document &previous, bool into_setup)
{
  std::set<uint64_t> done;
  for (const auto &[in, layer] : std::exchange(g_mirrored_layers, {})) {
    if (in == &doc) {
      done.insert(layer);
      if (const Layer *partner = layer_mirror_partner(doc, layer)) {
        done.insert(partner->id);
      }
    }
  }
  std::vector<uint64_t> ids;
  for (const Layer *flat : document_layers_flat(doc)) {
    if (flat->type == LayerType::Vector && flat->mirror_x && !flat->is_reference() && !done.contains(flat->id))
    {
      /* (One of a pair that gained nothing itself is left out: what its other side puts in it isn't mirrored back.) */
      std::optional<Layer> made;
      const Layer *was = layer_before(previous, *flat, made);
      if (!was || drawing_gained(flat->drawing, was->drawing)) {
        ids.push_back(flat->id);
      }
    }
  }
  for (const uint64_t id : ids) {
    const Layer *layer = layer_find(doc, id);
    std::optional<Layer> made;
    const Layer *was = layer ? layer_before(previous, *layer, made) : nullptr;
    const Layer *partner = layer_mirror_partner(doc, id);
    /* (Nothing is new in what was a live copy until now: its drawing was its original's.) */
    const Layer *partner_was = partner ? layer_find(previous, partner->id) : nullptr;
    if (was && !was->is_reference() && (!partner || partner_was)) {
      layer_mirror_new_geometry(doc, id, *was, into_setup, partner_was ? int(partner_was->drawing.points.size()) : -1);
    }
  }
}

}  // namespace oanim
