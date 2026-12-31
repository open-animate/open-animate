/* The layer tree inside a document: finding, adding, moving, copying and referencing layers. */

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <random>
#include <unordered_map>

#include "anim/frame_by_frame.hh"
#include "anim/reference.hh"
#include "anim/switch.hh"
#include "data/document.hh"

#include "data/bones.hh"
#include "data/camera.hh"

namespace oanim {

template<typename LayerT, typename ListT> static LayerT *find_in(ListT &list, uint64_t id)
{
  for (auto &layer : list) {
    if (layer.id == id) {
      return &layer;
    }
    if (LayerT *found = find_in<LayerT>(layer.children, id)) {
      return found;
    }
  }
  return nullptr;
}

/* The index of a LayerIndexScope: the document it is for and its layers by id. Ids are small whole numbers, so
 * they index arrays (kept from one scope to the next: a big document is indexed several times a frame, and
 * filling arrays allocates nothing); one too big for that goes in a map. */
struct LayerIndex {
  static constexpr uint64_t DENSE_MAX = 1u << 20;
  const Document *doc = nullptr;
  std::vector<const Layer *> layers;
  /* Each layer's group (null at the top). */
  std::vector<const Layer *> parents;
  std::unordered_map<uint64_t, std::pair<const Layer *, const Layer *>> sparse;
  /* The ids filled in, to empty them again. */
  std::vector<uint64_t> used;
  /* Whether any layer has a Boolean modifier (what merge_takes_from looks for). */
  /* The layers Boolean modifiers take shapes from, on or off (few: looked through one by one). */
  std::vector<uint64_t> boolean_from;

  void add(const Layer &layer, const Layer *parent)
  {
    if (layer.id >= DENSE_MAX) {
      sparse[layer.id] = {&layer, parent};
      return;
    }
    if (layer.id >= layers.size()) {
      layers.resize(size_t(layer.id) + 1, nullptr);
      parents.resize(size_t(layer.id) + 1, nullptr);
    }
    layers[size_t(layer.id)] = &layer;
    parents[size_t(layer.id)] = parent;
    used.push_back(layer.id);
  }
  const Layer *find(uint64_t id) const
  {
    if (id < layers.size()) {
      return layers[size_t(id)];
    }
    const auto it = sparse.find(id);
    return it == sparse.end() ? nullptr : it->second.first;
  }
  /* The layer's group (null at the top, or for a layer not in the document). */
  const Layer *parent(uint64_t id) const
  {
    if (id < parents.size()) {
      return parents[size_t(id)];
    }
    const auto it = sparse.find(id);
    return it == sparse.end() ? nullptr : it->second.second;
  }
  void clear()
  {
    for (const uint64_t id : used) {
      layers[size_t(id)] = nullptr;
      parents[size_t(id)] = nullptr;
    }
    used.clear();
    sparse.clear();
    boolean_from.clear();
    doc = nullptr;
  }
};
static thread_local LayerIndex g_layer_index_storage;
static thread_local LayerIndex *g_layer_index = nullptr;

static void index_layers(const std::vector<Layer> &list, const Layer *parent, LayerIndex &index)
{
  for (const Layer &layer : list) {
    index.add(layer, parent);
    for (const Modifier &m : layer.modifiers) {
      if (m.type == ModifierType::Boolean) {
        for (const MergeTarget &t : m.merge_targets) {
          index.boolean_from.push_back(t.layer);
        }
      }
    }
    index_layers(layer.children, &layer, index);
  }
}

static LayerIndex *index_for(const Document &doc)
{
  return g_layer_index && g_layer_index->doc == &doc ? g_layer_index : nullptr;
}

static std::atomic<uint64_t> g_revision_next{1};

uint64_t revision_next()
{
  return g_revision_next++;
}

uint64_t revision_latest()
{
  return g_revision_next - 1;
}

void layer_touch(Layer &layer)
{
  layer.revision.value = revision_next();
}

void document_restore(Document &doc, Document &&before)
{
  std::unordered_map<uint64_t, uint64_t> now;
  const auto gather = [&](auto &&self, const std::vector<Layer> &layers) -> void {
    for (const Layer &layer : layers) {
      now[layer.id] = layer.revision.value;
      self(self, layer.children);
    }
  };
  gather(gather, doc.layers);
  const uint64_t simulation = doc.simulation.revision.value, camera = doc.camera.revision.value;
  const uint64_t tree = doc.tree_revision.value;
  doc = std::move(before);
  bool changed = doc.tree_revision.value != tree;
  size_t count = 0;
  const auto touch = [&](auto &&self, std::vector<Layer> &layers) -> void {
    for (Layer &layer : layers) {
      count++;
      const auto it = now.find(layer.id);
      if (it == now.end() || it->second != layer.revision.value) {
        layer_touch(layer);
        changed = true;
      }
      self(self, layer.children);
    }
  };
  touch(touch, doc.layers);
  if (doc.simulation.revision.value != simulation) {
    layer_touch(doc.simulation);
    changed = true;
  }
  if (doc.camera.revision.value != camera) {
    layer_touch(doc.camera);
    changed = true;
  }
  if (changed || count != now.size()) {
    doc.tree_revision.value = revision_next();
  }
}

void document_touch_all(Document &doc)
{
  const auto touch = [](auto &&self, std::vector<Layer> &layers) -> void {
    for (Layer &layer : layers) {
      layer_touch(layer);
      self(self, layer.children);
    }
  };
  touch(touch, doc.layers);
  layer_touch(doc.simulation);
  layer_touch(doc.camera);
  doc.tree_revision.value = revision_next();
}

bool layer_index_active(const Document &doc)
{
  return index_for(doc) != nullptr;
}

bool layer_index_no_boolean_from(const Document &doc, uint64_t layer)
{
  const LayerIndex *index = index_for(doc);
  return index && std::find(index->boolean_from.begin(), index->boolean_from.end(), layer) == index->boolean_from.end();
}

LayerIndexScope::LayerIndexScope(const Document &doc)
{
  if (g_layer_index) {
    return;
  }
  g_layer_index = &g_layer_index_storage;
  g_layer_index->doc = &doc;
  index_layers(doc.layers, nullptr, *g_layer_index);
  owner_ = true;
}

LayerIndexScope::~LayerIndexScope()
{
  if (owner_) {
    g_layer_index->clear();
    g_layer_index = nullptr;
  }
}

const void *layer_index_current()
{
  return g_layer_index;
}

LayerIndexBorrow::LayerIndexBorrow(const void *index)
{
  if (!g_layer_index && index) {
    g_layer_index = const_cast<LayerIndex *>(static_cast<const LayerIndex *>(index));
    set_ = true;
  }
}

LayerIndexBorrow::~LayerIndexBorrow()
{
  if (set_) {
    g_layer_index = nullptr;
  }
}

static const Layer *indexed(const Document &doc, uint64_t id, bool *r_used)
{
  *r_used = g_layer_index && g_layer_index->doc == &doc;
  if (!*r_used) {
    return nullptr;
  }
  return g_layer_index->find(id);
}

static uint64_t g_documents_opened = 0;

uint64_t documents_opened()
{
  return g_documents_opened;
}

void document_opened_add()
{
  g_documents_opened++;
}

std::string document_stamp()
{
  static const std::string app = [] {
    std::random_device random;
    return std::to_string(random()) + std::to_string(random());
  }();
  return app + "." + std::to_string(g_documents_opened);
}

CopiedLayers CopiedLayers::of(const Document &doc)
{
  CopiedLayers out;
  out.opened = g_documents_opened;
  const auto add = [&](const auto &self, const std::vector<Layer> &layers) -> void {
    for (const Layer &l : layers) {
      out.names[l.id] = l.name;
      self(self, l.children);
    }
  };
  add(add, doc.layers);
  return out;
}

bool CopiedLayers::holds(const Document &doc, uint64_t id) const
{
  if (id == SIMULATION_LAYER_ID || id == CAMERA_LAYER_ID) {
    return true;
  }
  const Layer *layer = layer_find(doc, id);
  if (!layer || opened == g_documents_opened) {
    return layer != nullptr;
  }
  const auto was = names.find(id);
  return was != names.end() && was->second == layer->name;
}

Layer *layer_find(Document &doc, uint64_t id)
{
  if (id == SIMULATION_LAYER_ID) {
    return &doc.simulation;
  }
  if (id == CAMERA_LAYER_ID) {
    return &document_camera(doc);
  }
  if (!id) {
    return nullptr;
  }
  bool used = false;
  if (const Layer *found = indexed(doc, id, &used); used) {
    return const_cast<Layer *>(found);
  }
  return find_in<Layer>(doc.layers, id);
}

const Layer *layer_find(const Document &doc, uint64_t id)
{
  if (id == SIMULATION_LAYER_ID) {
    return &doc.simulation;
  }
  if (id == CAMERA_LAYER_ID) {
    return &doc.camera;
  }
  if (!id) {
    return nullptr;
  }
  bool used = false;
  if (const Layer *found = indexed(doc, id, &used); used) {
    return found;
  }
  return find_in<const Layer>(doc.layers, id);
}

static std::vector<Layer> *container_in(std::vector<Layer> &list, uint64_t id, int *r_index)
{
  for (size_t i = 0; i < list.size(); i++) {
    if (list[i].id == id) {
      *r_index = int(i);
      return &list;
    }
    if (std::vector<Layer> *found = container_in(list[i].children, id, r_index)) {
      return found;
    }
  }
  return nullptr;
}

std::vector<Layer> *layer_container(Document &doc, uint64_t id, int *r_index)
{
  return container_in(doc.layers, id, r_index);
}

static Layer *parent_in(std::vector<Layer> &list, Layer *parent, uint64_t id)
{
  for (Layer &layer : list) {
    if (layer.id == id) {
      return parent;
    }
    if (Layer *found = parent_in(layer.children, &layer, id)) {
      return found;
    }
  }
  return nullptr;
}

Layer *layer_parent(Document &doc, uint64_t id)
{
  if (const LayerIndex *index = index_for(doc)) {
    return const_cast<Layer *>(index->parent(id));
  }
  return parent_in(doc.layers, nullptr, id);
}

Layer *document_active_layer(Document &doc)
{
  return layer_find(doc, doc.active_layer);
}

/* `armature` is the nearest bone layer above `list` (with its world transform), for layers
 * bound to one of its bones: such a layer moves with the bone's change from the setup pose. */
static bool layers_hold(const std::vector<Layer> &list, uint64_t id)
{
  for (const Layer &layer : list) {
    if (layer.id == id || layers_hold(layer.children, id)) {
      return true;
    }
  }
  return false;
}

/* What moves a layer following a bone as a whole: the bone's skin, or only an end of it (Attached To). */
static Transform2D layer_follow_skin(const Layer &armature, const std::vector<BonePose> &poses, const BonePose &bone,
                                     const Layer &layer)
{
  return bone_follow_skin(armature, poses, bone, layer.attach_moving(), layer.parent_bone_turn);
}

/* On the way down to a layer: whose Parent Bone moves it as a whole (null: none does), given the group above whose
 * Parent Bone overrides those inside (`binder`). A group bending the drawings inside (Deform: Curve) carries
 * whole what has no points to bend (a picture, a video). */
static const Layer *whole_binder(const Layer *armature, const Layer *binder, const Layer &layer)
{
  if (!armature) {
    return nullptr;
  }
  if (!binder) {
    return layer.followed_bone() != 0 ? &layer : nullptr;
  }
  return binder->points_follow_bone() && !layer.is_group() && !layer.has_drawing() ? binder : nullptr;
}

/* The group whose Parent Bone overrides those of the layers inside (layer_binding_group), once past `layer`. */
static const Layer *binder_below(const Layer *armature, const Layer *binder, const Layer &layer)
{
  if (layer.is_bone_layer()) {
    return nullptr;
  }
  if (binder) {
    return binder;
  }
  return armature && layer.is_group() && layer.bound_bone() != 0 && !(layer.is_reference() && layer.reference.match_original)
             ? &layer
             : nullptr;
}

/* `transform` (the layer's, world) moved by `by`'s Parent Bone as a whole. */
static Transform2D whole_bone_moved(const Layer &armature, const Transform2D &armature_world, bool setup_frame,
                                    const Layer &by, const Transform2D &transform)
{
  std::vector<BonePose> made;
  const std::vector<BonePose> &poses = armature_pose_ref(armature, setup_frame, made);
  if (const BonePose *bone = bone_pose_find(poses, by.parent_bone)) {
    return armature_world * layer_follow_skin(armature, poses, *bone, by) * armature_world.inverted() * transform;
  }
  return transform;
}

/* `own_local`: the layer's own transform instead of its values' (layer_world_transform_with). */
static bool world_transform_in(const std::vector<Layer> &list, const Transform2D &parent, const Layer *armature,
                               const Transform2D &armature_world, bool setup_frame, uint64_t id,
                               Transform2D *r_transform, const Layer *binder = nullptr,
                               const Transform2D *own_local = nullptr)
{
  for (const Layer &layer : list) {
    /* Only the way down to the layer: the bones' pose is costly to work out. */
    if (layer.id != id && !layers_hold(layer.children, id)) {
      continue;
    }
    Transform2D transform = parent * (own_local && layer.id == id ? *own_local : layer.local_transform());
    /* `binder`: a group above has a Parent Bone, and its bone overrides this layer's. */
    if (const Layer *by = whole_binder(armature, binder, layer)) {
      transform = whole_bone_moved(*armature, armature_world, setup_frame, *by, transform);
    }
    if (layer.id == id) {
      *r_transform = transform;
      return true;
    }
    const bool bones = layer.is_bone_layer();
    if (world_transform_in(layer.children, transform, bones ? &layer : armature, bones ? transform : armature_world,
                           setup_frame, id, r_transform, binder_below(armature, binder, layer), own_local))
    {
      return true;
    }
  }
  return false;
}

/* The transforms kept while a LayerTransformScope is in effect: each layer's, with what its children's start from. */
namespace {
struct LayerTransforms {
  struct Place {
    Transform2D world, armature_world;
    const Layer *armature = nullptr, *binder = nullptr;
  };
  const Document *doc = nullptr;
  std::unordered_map<uint64_t, Place> places[2];
};
}  // namespace
static thread_local LayerTransforms *t_layer_transforms = nullptr;

LayerTransformScope::LayerTransformScope(const Document &doc)
{
  if (!t_layer_transforms && index_for(doc)) {
    t_layer_transforms = new LayerTransforms;
    t_layer_transforms->doc = &doc;
    owner_ = true;
  }
}

LayerTransformScope::~LayerTransformScope()
{
  if (owner_) {
    delete t_layer_transforms;
    t_layer_transforms = nullptr;
  }
}

/* Where `layer` is and what the layers in it start from, its groups' worked out first (each once). As
 * world_transform_indexed goes down the groups. */
static const LayerTransforms::Place &place_kept(LayerTransforms &kept, const LayerIndex &index, bool setup_frame,
                                                const Layer &layer)
{
  auto &places = kept.places[setup_frame ? 1 : 0];
  if (const auto it = places.find(layer.id); it != places.end()) {
    return it->second;
  }
  LayerTransforms::Place place;
  const Layer *above = index.parent(layer.id);
  const LayerTransforms::Place *up = above ? &place_kept(kept, index, setup_frame, *above) : &place;
  Transform2D transform = up->world * layer.local_transform();
  if (const Layer *by = whole_binder(up->armature, up->binder, layer)) {
    transform = whole_bone_moved(*up->armature, up->armature_world, setup_frame, *by, transform);
  }
  const bool bones = layer.is_bone_layer();
  LayerTransforms::Place own;
  own.binder = binder_below(up->armature, up->binder, layer);
  own.armature = bones ? &layer : up->armature;
  own.armature_world = bones ? transform : up->armature_world;
  own.world = transform;
  return places.emplace(layer.id, own).first->second;
}

/* world_transform_in by the index: down the layer's own groups, as found from it upward. */
static bool world_transform_indexed(const LayerIndex &index, bool setup_frame, uint64_t id, Transform2D *r_transform,
                                    const Transform2D *own_local = nullptr)
{
  std::vector<const Layer *> chain;
  for (const Layer *l = index.find(id); l; l = index.parent(l->id)) {
    chain.push_back(l);
  }
  if (chain.empty()) {
    return false;
  }
  Transform2D parent, armature_world;
  const Layer *armature = nullptr, *binder = nullptr;
  for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
    const Layer &layer = **it;
    Transform2D transform = parent * (own_local && layer.id == id ? *own_local : layer.local_transform());
    if (const Layer *by = whole_binder(armature, binder, layer)) {
      transform = whole_bone_moved(*armature, armature_world, setup_frame, *by, transform);
    }
    if (layer.id == id) {
      *r_transform = transform;
      return true;
    }
    const bool bones = layer.is_bone_layer();
    binder = binder_below(armature, binder, layer);
    if (bones) {
      armature = &layer;
      armature_world = transform;
    }
    parent = transform;
  }
  return false;
}

/* The layer's groups and itself, the top first (empty when there's no such layer). */
static std::vector<const Layer *> layer_chain(const Document &doc, uint64_t id)
{
  std::vector<const Layer *> chain;
  for (const Layer *layer = layer_find(doc, id); layer;
       layer = layer_parent(const_cast<Document &>(doc), layer->id))
  {
    chain.push_back(layer);
  }
  std::reverse(chain.begin(), chain.end());
  return chain;
}

/* The end of `chain`'s transform in chain[from]'s space (`from` -1: the document's), as world_transform_indexed works
 * it out: the bone binding below as it would be from the top (which bone layer is the armature, whether a group above
 * already binds), with the armature's transform, where it is above chain[from], as the way from it down to there. */
static Transform2D chain_transform_below(const std::vector<const Layer *> &chain, int from, bool setup_frame)
{
  const Layer *armature = nullptr, *binder = nullptr;
  /* From below the armature down to chain[from]; no group between binds while a layer below still can. */
  Transform2D since_armature;
  for (int k = 0; k <= from; k++) {
    const Layer &layer = *chain[size_t(k)];
    since_armature = since_armature * layer.local_transform();
    const bool bones = layer.is_bone_layer();
    binder = binder_below(armature, binder, layer);
    if (bones) {
      armature = &layer;
      since_armature = Transform2D();
    }
  }
  Transform2D parent, armature_world = since_armature.inverted();
  for (size_t k = size_t(from + 1); k < chain.size(); k++) {
    const Layer &layer = *chain[k];
    Transform2D transform = parent * layer.local_transform();
    if (const Layer *by = whole_binder(armature, binder, layer)) {
      transform = whole_bone_moved(*armature, armature_world, setup_frame, *by, transform);
    }
    const bool bones = layer.is_bone_layer();
    binder = binder_below(armature, binder, layer);
    if (bones) {
      armature = &layer;
      armature_world = transform;
    }
    parent = transform;
  }
  return parent;
}

static Transform2D relative_transform(const Document &doc, uint64_t from, uint64_t to, bool from_setup, bool to_setup)
{
  const std::vector<const Layer *> a = layer_chain(doc, from), b = layer_chain(doc, to);
  int shared = -1;
  while (size_t(shared + 1) < a.size() && size_t(shared + 1) < b.size() && a[size_t(shared + 1)] == b[size_t(shared + 1)])
  {
    shared++;
  }
  return chain_transform_below(a, shared, from_setup).inverted() * chain_transform_below(b, shared, to_setup);
}

Transform2D layer_relative_transform(const Document &doc, uint64_t from, uint64_t to)
{
  return relative_transform(doc, from, to, doc.frame_current == 0, doc.frame_current == 0);
}

Transform2D layer_setup_relative_transform(const Document &doc, uint64_t from, uint64_t to)
{
  return relative_transform(doc, from, to, true, true);
}

Transform2D layer_relative_to_setup(const Document &doc, uint64_t from, uint64_t to)
{
  return relative_transform(doc, from, to, true, doc.frame_current == 0);
}

Transform2D layer_setup_world_transform(const Document &doc, uint64_t id)
{
  Transform2D transform;
  if (const LayerIndex *index = index_for(doc)) {
    world_transform_indexed(*index, true, id, &transform);
    return transform;
  }
  world_transform_in(doc.layers, Transform2D(), nullptr, Transform2D(), true, id, &transform);
  return transform;
}

Transform2D layer_first_world_transform(const Document &doc, uint64_t id)
{
  /* A channel's key on frame 0, or without keys its value before any edit not yet recorded as one. */
  const auto first = [](const auto &channel, const auto &value) {
    return channel.animated() ? channel.evaluate(0) : channel.has_last ? channel.last : value;
  };
  Transform2D parent, armature_world;
  const Layer *armature = nullptr, *binder = nullptr;
  for (const Layer *layer : layer_chain(doc, id)) {
    Transform2D transform =
        parent * layer_local_transform(first(layer->position_keys, layer->position), first(layer->rotation_keys, layer->rotation),
                                       first(layer->shear_keys, layer->shear), first(layer->scale_keys, layer->scale));
    if (const Layer *by = whole_binder(armature, binder, *layer)) {
      transform = whole_bone_moved(*armature, armature_world, true, *by, transform);
    }
    binder = binder_below(armature, binder, *layer);
    if (layer->is_bone_layer()) {
      armature = layer;
      armature_world = transform;
    }
    parent = transform;
  }
  return parent;
}

Transform2D layer_world_transform_with(const Document &doc, uint64_t id, const Transform2D &local, bool setup_frame)
{
  Transform2D transform;
  if (const LayerIndex *index = index_for(doc)) {
    world_transform_indexed(*index, setup_frame, id, &transform, &local);
    return transform;
  }
  world_transform_in(doc.layers, Transform2D(), nullptr, Transform2D(), setup_frame, id, &transform, nullptr, &local);
  return transform;
}

Transform2D layer_world_transform(const Document &doc, uint64_t id)
{
  if (doc.rests(id)) {
    return layer_world_transform(*doc.rest_from, id);
  }
  if (doc.placed_from && layer_find(*doc.placed_from, id)) {
    return layer_world_transform(*doc.placed_from, id);
  }
  Transform2D transform;
  if (const LayerIndex *index = index_for(doc)) {
    if (t_layer_transforms && t_layer_transforms->doc == &doc) {
      const Layer *layer = index->find(id);
      return layer ? place_kept(*t_layer_transforms, *index, doc.frame_current == 0, *layer).world : transform;
    }
    world_transform_indexed(*index, doc.frame_current == 0, id, &transform);
    return transform;
  }
  world_transform_in(doc.layers, Transform2D(), nullptr, Transform2D(), doc.frame_current == 0, id, &transform);
  return transform;
}

const VectorDrawing &layer_drawing(const Document &doc, const Layer &layer)
{
  /* A reference's drawing is built from its original's as the document is evaluated (see
   * anim/reference.hh); until it first is, it shows the original's. */
  if (layer.is_reference() && !layer.reference.built) {
    if (const Layer *source = layer_find(doc, layer.reference_source)) {
      return source->drawing;
    }
  }
  return layer.drawing;
}

static void flatten(const std::vector<Layer> &list, std::vector<const Layer *> &r_flat)
{
  for (const Layer &layer : list) {
    r_flat.push_back(&layer);
    flatten(layer.children, r_flat);
  }
}

std::vector<const Layer *> document_layers_flat(const Document &doc)
{
  std::vector<const Layer *> flat;
  flatten(doc.layers, flat);
  return flat;
}

std::map<uint64_t, bool> document_folds(const Document &doc)
{
  std::map<uint64_t, bool> open;
  for (const Layer *layer : document_layers_flat(doc)) {
    if (layer->is_group()) {
      open[layer->id] = layer->expanded;
    }
  }
  return open;
}

void document_folds_set(Document &doc, const std::map<uint64_t, bool> &open)
{
  const auto set = [&](auto &&self, std::vector<Layer> &layers) -> void {
    for (Layer &layer : layers) {
      if (const auto it = open.find(layer.id); it != open.end()) {
        layer.expanded = it->second;
      }
      self(self, layer.children);
    }
  };
  set(set, doc.layers);
}

std::string document_layer_unique_name(const Document &doc, const std::string &base)
{
  const std::vector<const Layer *> flat = document_layers_flat(doc);
  const auto taken = [&](const std::string &name) {
    return std::any_of(flat.begin(), flat.end(), [&](const Layer *l) { return l->name == name; });
  };
  for (int i = 1;; i++) {
    const std::string name = base + " " + std::to_string(i);
    if (!taken(name)) {
      return name;
    }
  }
}

const Layer *layer_clip_base(const Document &doc, const Layer &layer)
{
  int index = 0;
  const std::vector<Layer> *container = layer_container(const_cast<Document &>(doc), layer.id, &index);
  if (!container) {
    return nullptr;
  }
  for (size_t i = size_t(index) + 1; i < container->size(); i++) {
    if (!(*container)[i].clip_to_below) {
      return &(*container)[i];
    }
  }
  return nullptr;
}

/* A line placed Inside over its shape's own fill, as plain stamps (no scattering, brush layers or blend): within the
 * fill, so it covers nothing the fill doesn't. */
bool shape_line_covered(const Shape &s)
{
  const BrushSettings &b = s.style.brush;
  return s.has_fill && s.has_outline && s.line_align == LineAlign::Inside && !brush_scatters(b) && b.dual.tip.empty() &&
         b.blend == int(BrushBlend::Normal);
}

/* Whether a vector layer's shapes cover only fully or not at all. `fills_only`: its lines left out; `strokes_only`: its
 * fills. */
static bool drawing_draws_hard(const VectorDrawing &d, bool stamp_alpha, bool fills_only, bool strokes_only = false)
{
  const bool points_solid =
      std::all_of(d.points.begin(), d.points.end(), [](const MeshPoint &p) { return p.opacity >= 1.0f; });
  for (const Shape &s : d.shapes) {
    if (s.hidden || !s.shown) {
      continue;
    }
    if (!strokes_only && s.has_fill && s.style.fill.a < 1.0f) {
      return false;
    }
    if (fills_only || !s.has_outline || !(s.style.line_width > 0.0f)) {
      continue;
    }
    const bool solid = brush_draws_solid(s.style.brush) && s.style.line.a >= 1.0f && points_solid;
    if (!(shape_line_covered(s) && !stamp_alpha && !strokes_only) && !solid) {
      return false;
    }
  }
  return true;
}

static bool draws_hard(const Layer &l, int depth, bool own_masks, bool stamp_alpha, const MaskStep *area)
{
  if (depth > 64 || l.opacity != 1.0f || l.blend_mode != 0 || l.is_reference() || l.clip_to_below ||
      (!own_masks &&
       std::any_of(l.masks.begin(), l.masks.end(), [](const LayerMask &m) { return m.enabled || m.render; })))
  {
    return false;
  }
  if (l.is_group()) {
    return std::all_of(l.children.begin(), l.children.end(),
                       [&](const Layer &c) { return draws_hard(c, depth + 1, false, stamp_alpha, area); });
  }
  return l.type == LayerType::Vector && !l.is_gradient() &&
         drawing_draws_hard(l.drawing, stamp_alpha, area && area->fills_only, area && area->strokes_only);
}

bool layer_draws_hard(const Layer &layer, bool own_masks, bool stamp_alpha, const MaskStep *area)
{
  return draws_hard(layer, 0, own_masks, stamp_alpha, area);
}

/* Whether a Clip to Below's base shows only fully or not at all, as the stencil draws it (draw_clip_base): its own
 * Shape Masks and its groups' count there, its Alpha Masks don't. What doesn't show is nothing either way. */
static bool clip_base_hard(const Document &doc, const Layer &l, bool fills_only, bool stamp_alpha, int depth)
{
  if (l.opacity <= 0.0f || (!l.shown() && !l.shown_in_render())) {
    return true;
  }
  if (depth > 64 || l.opacity != 1.0f || l.blend_mode != 0 ||
      std::any_of(l.masks.begin(), l.masks.end(),
                  [](const LayerMask &m) { return m.kind == MaskKind::Alpha && (m.enabled || m.render) && !m.steps.empty(); }))
  {
    return false;
  }
  if (depth > 0 && l.clip_to_below && l.clip_show) {
    const Layer *base = layer_clip_base(doc, l);
    if (base && !clip_base_hard(doc, *base, l.clip_exclude_strokes, stamp_alpha, depth + 1)) {
      return false;
    }
  }
  if (l.is_group()) {
    return std::all_of(l.children.begin(), l.children.end(), [&](const Layer &c) {
      return clip_base_hard(doc, c, fills_only, stamp_alpha, depth + 1);
    });
  }
  return l.has_shapes() && !l.is_gradient() && drawing_draws_hard(layer_drawing(doc, l), stamp_alpha, fills_only);
}

bool layer_clip_soft(const Document &doc, const Layer &layer, bool stamp_alpha)
{
  if (!layer.clip_to_below || !layer.clip_show) {
    return false;
  }
  const Layer *base = layer_clip_base(doc, layer);
  return base && !clip_base_hard(doc, *base, layer.clip_exclude_strokes, stamp_alpha, 0);
}

bool layer_clip_card(const Document &doc, const Layer &layer, MaskKind kind, LayerMask *r_card)
{
  const Layer *base = layer.clip_to_below ? layer_clip_base(doc, layer) : nullptr;
  if (!base) {
    return false;
  }
  LayerMask clip;
  clip.kind = kind;
  clip.clip = true;
  clip.enabled = clip.render = layer.clip_show;
  MaskStep step;
  step.layers = {base->id};
  step.clip = true;
  step.fills_only = layer.clip_exclude_strokes;
  if (kind == MaskKind::Alpha) {
    /* Nothing but what the base shows. */
    clip.start_shown = false;
    step.mode = MaskMode::Add;
  }
  else {
    /* Everything, less what's outside the base. */
    clip.start_shown = true;
    step.mode = MaskMode::Subtract;
    step.invert = true;
  }
  clip.steps.push_back(step);
  *r_card = std::move(clip);
  return true;
}

std::map<uint64_t, uint64_t> layer_clip_bases(const Document &doc)
{
  std::map<uint64_t, uint64_t> bases;
  for (const Layer *l : document_layers_flat(doc)) {
    if (l->clip_to_below) {
      const Layer *base = layer_clip_base(doc, *l);
      bases[l->id] = base ? base->id : 0;
    }
  }
  return bases;
}

ClipState layers_clip_state(const Document &doc, const std::vector<const Layer *> &layers)
{
  ClipState state;
  state.on = true;
  for (const Layer *l : layers) {
    if (l->clip_to_below || layer_clip_base(doc, *l)) {
      state.can = true;
      state.on &= l->clip_to_below;
    }
  }
  state.on &= state.can;
  return state;
}

ClipTaken clip_taken_from(const Document &doc, const std::vector<uint64_t> &ids)
{
  ClipTaken clip;
  clip.on = std::all_of(ids.begin(), ids.end(), [&](uint64_t id) {
    const Layer *l = layer_find(doc, id);
    return l && l->clip_to_below && layer_clip_base(doc, *l);
  });
  if (const Layer *active = layer_find(doc, doc.active_layer)) {
    clip.fills_only = active->clip_exclude_strokes;
    clip.show = active->clip_show;
  }
  return clip;
}

void clip_give(Document &doc, uint64_t group, const std::vector<uint64_t> &ids, const ClipTaken &clip)
{
  Layer &to = *layer_find(doc, group);
  to.clip_to_below = clip.on;
  if (clip.on) {
    to.clip_exclude_strokes = clip.fills_only;
    to.clip_show = clip.show;
    for (const uint64_t id : ids) {
      layer_find(doc, id)->clip_to_below = false;
    }
  }
}

void layers_clip_join(Document &doc, const std::vector<uint64_t> &ids, const std::map<uint64_t, uint64_t> &before)
{
  for (const uint64_t id : ids) {
    int index = 0;
    std::vector<Layer> *container = layer_container(doc, id, &index);
    if (!container || index == 0) {
      continue;
    }
    Layer &layer = (*container)[size_t(index)];
    const Layer &above = (*container)[size_t(index - 1)];
    const auto was = before.find(above.id);
    if (!layer.clip_to_below && above.clip_to_below && !(was != before.end() && was->second == id) &&
        layer_clip_base(doc, layer))
    {
      layer.clip_to_below = true;
    }
  }
}

int layer_clips_release(Document &doc, uint64_t base)
{
  int count = 0;
  int index = 0;
  std::vector<Layer> *container = layer_container(doc, base, &index);
  if (!container || (*container)[size_t(index)].clip_to_below) {
    return 0;
  }
  for (int i = index - 1; i >= 0 && (*container)[size_t(i)].clip_to_below; i--) {
    (*container)[size_t(i)].clip_to_below = false;
    count++;
  }
  return count;
}

/* Whether `a` has a Boolean modifier (its eye open) taking in shapes of `b`. */
static bool merges(const Layer &a, uint64_t b)
{
  for (const Modifier &m : a.modifiers) {
    if (m.type == ModifierType::Boolean && m.show &&
        std::any_of(m.merge_targets.begin(), m.merge_targets.end(), [&](const MergeTarget &t) { return t.layer == b; }))
    {
      return true;
    }
  }
  return false;
}

static thread_local std::vector<uint64_t> g_masks_shown_within;

/* Whether `id`'s layer is hidden: its own eye or a group's above it off, or switched out by a switch above it. (In a masking
 * group being drawn, up to that group: MasksShownWithin.) */
static bool mask_layer_hidden(const Document &doc, uint64_t id)
{
  Document &d = const_cast<Document &>(doc);
  const std::vector<uint64_t> &within = g_masks_shown_within;
  for (const Layer *l = layer_find(d, id); l && std::find(within.begin(), within.end(), l->id) == within.end();
       l = layer_parent(d, l->id))
  {
    if (!l->visible || l->switched_out) {
      return true;
    }
  }
  return false;
}

MasksShownWithin::MasksShownWithin(const Document &doc, uint64_t id)
{
  /* (A group in a hidden one that is being drawn, masking in there, leaves that one as it is: what else is in it shows.) */
  if (mask_layer_hidden(doc, id)) {
    g_masks_shown_within.push_back(id);
    added_ = true;
  }
}

MasksShownWithin::~MasksShownWithin()
{
  if (added_) {
    g_masks_shown_within.pop_back();
  }
}

const std::vector<uint64_t> &masks_shown_within()
{
  return g_masks_shown_within;
}

static void mask_leaves(const Layer &layer, std::vector<const Layer *> &r_leaves)
{
  if (!layer.is_group()) {
    r_leaves.push_back(&layer);
    return;
  }
  for (const Layer &child : layer.children) {
    mask_leaves(child, r_leaves);
  }
}

/* Whether `group`, or a group inside it with a layer shown in it, is see-through (`hidden`: the layers that aren't). */
static bool group_faded(const Layer &group, const std::vector<uint64_t> &hidden)
{
  std::vector<const Layer *> leaves;
  mask_leaves(group, leaves);
  if (std::all_of(leaves.begin(), leaves.end(),
                  [&](const Layer *l) { return std::find(hidden.begin(), hidden.end(), l->id) != hidden.end(); }))
  {
    return false;
  }
  return group.opacity < 1.0f || std::any_of(group.children.begin(), group.children.end(),
                                             [&](const Layer &l) { return l.is_group() && group_faded(l, hidden); });
}

/* Whether `group`, or a layer in it, is kept inside others by masks of its own (one in it by a Clip to Below too): its layers
 * named by themselves would mask with all of them. */
static bool group_kept_inside(const Layer &group)
{
  return std::any_of(group.masks.begin(), group.masks.end(), [](const LayerMask &m) { return m.enabled || m.render; }) ||
         std::any_of(group.children.begin(), group.children.end(),
                     [](const Layer &l) { return l.clip_to_below || group_kept_inside(l); });
}

/* Masks While Hidden off on an area naming a group: each layer inside it counts by its own eye (and its groups' in
 * between), so a group with some of them hidden gives way to the ones shown; with none shown it is nothing, as a
 * hidden layer is. Done before the card is flattened, so a group of + this group and - another stays a group.
 * An Alpha Mask's see-through group stays whole, the hidden layers left out of its picture (MaskStep::left_out): the ones
 * shown would mask at full strength without it; so does one with layers kept inside others. Whether anything changed. */
static bool mask_group_children_shown(const Document &doc, MaskStep &s, MaskKind kind)
{
  if (s.hidden_masks || s.layers.empty()) {
    return false;
  }
  Document &d = const_cast<Document &>(doc);
  std::vector<uint64_t> out;
  bool changed = false;
  for (size_t i = 0; i < s.layers.size(); i++) {
    const Layer *group = layer_find(d, s.layers[i]);
    if (!group || !group->is_group() || mask_layer_hidden(doc, group->id)) {
      out.push_back(s.layers[i]);
      continue;
    }
    std::vector<const Layer *> leaves;
    mask_leaves(*group, leaves);
    std::vector<uint64_t> shown, hidden;
    for (const Layer *leaf : leaves) {
      (mask_layer_hidden(doc, leaf->id) ? hidden : shown).push_back(leaf->id);
    }
    if (shown.size() == leaves.size()) {
      out.push_back(s.layers[i]);
      continue;
    }
    if (kind == MaskKind::Alpha && (group_faded(*group, hidden) || group_kept_inside(*group))) {
      out.push_back(s.layers[i]);
      s.left_out.insert(s.left_out.end(), hidden.begin(), hidden.end());
      changed = true;
      continue;
    }
    /* The layers shown stand for the group where one shape of them is the same: a Union, a lone group, a group cut
     * from the first layer in a Difference, or one layer left. The first of a Difference, or one of an Intersection,
     * with several left would mean another shape: kept whole there (only Python makes such an area). */
    const bool first_of_difference = s.combine == MaskCombine::Difference && i == 0;
    const bool same = s.combine == MaskCombine::Union || s.layers.size() == 1 ||
                      (s.combine == MaskCombine::Difference && i > 0) || shown.size() <= 1;
    if (!same) {
      out.push_back(s.layers[i]);
      continue;
    }
    if (shown.empty() && (first_of_difference || s.combine == MaskCombine::Intersection)) {
      s.layers.clear();
      return true;
    }
    out.insert(out.end(), shown.begin(), shown.end());
    changed = true;
  }
  if (changed) {
    s.layers = std::move(out);
  }
  return changed;
}

/* Whether an area adds what is inside layers (a group: what its own areas add). */
static bool mask_step_adds(const MaskStep &s)
{
  return !s.muted && !s.whole && s.mode == MaskMode::Add && !s.invert && (s.group ? !s.children.empty() : !s.layers.empty());
}

bool mask_card_can_follow(const LayerMask &card)
{
  /* Everything, or all but a layer, is on no layer in particular. */
  const auto open = [](auto &&self, const MaskStep &s) -> bool {
    return !s.muted && ((s.mode == MaskMode::Add && (s.whole || s.invert)) ||
                        std::any_of(s.children.begin(), s.children.end(), [&](const MaskStep &c) { return self(self, c); }));
  };
  return !card.start_shown && !card.clip && std::any_of(card.steps.begin(), card.steps.end(), mask_step_adds) &&
         std::none_of(card.steps.begin(), card.steps.end(), [&](const MaskStep &s) { return open(open, s); });
}

bool mask_card_is_clip(const LayerMask &card)
{
  return card.follow_order && !card.start_shown && (card.steps.empty() || mask_card_can_follow(card));
}

const LayerMask *layer_follow_card(const Layer &layer, bool render)
{
  for (const LayerMask &card : layer.masks) {
    if (card.follow_order && (render ? card.render : card.enabled) && mask_card_can_follow(card)) {
      return &card;
    }
  }
  return nullptr;
}

std::vector<uint64_t> mask_follow_drawings(const Document &doc, const Layer &layer, const LayerMask &card)
{
  std::vector<uint64_t> ids;
  /* (A group's own layers, one moved into it after it was clipped to it, are part of what is laid: laid on one of them, it
   * would be drawn inside itself without end.) */
  const auto part_of_it = [&](const Layer &l) {
    for (const Layer *p = &l; p; p = layer_parent(const_cast<Document &>(doc), p->id)) {
      if (p->id == layer.id) {
        return true;
      }
    }
    return false;
  };
  const auto add = [&](auto &&self, const MaskStep &s) -> void {
    if (!mask_step_adds(s)) {
      return;
    }
    for (const MaskStep &child : s.children) {
      self(self, child);
    }
    for (size_t i = 0; i < s.layers.size(); i++) {
      const Layer *source = layer_find(doc, s.layers[i]);
      /* (A Difference is on its first layer; the rest only cut it.) */
      if (!source || part_of_it(*source) || (i > 0 && s.combine == MaskCombine::Difference)) {
        continue;
      }
      std::vector<const Layer *> leaves;
      const auto open = [&](auto &&into, const Layer &l) -> void {
        if (l.id == layer.id) {
          return;
        }
        if (!l.is_group()) {
          leaves.push_back(&l);
        }
        for (const Layer &child : l.children) {
          into(into, child);
        }
      };
      open(open, *source);
      for (const Layer *leaf : leaves) {
        if (std::find(ids.begin(), ids.end(), leaf->id) == ids.end() && (s.hidden_masks || !mask_layer_hidden(doc, leaf->id)) &&
            /* (A switch's drawings it doesn't show aren't in its picture.) */
            !(card.kind == MaskKind::Alpha && leaf->switched_out && leaf->edit_out))
        {
          ids.push_back(leaf->id);
        }
      }
    }
  };
  for (const MaskStep &s : card.steps) {
    add(add, s);
  }
  return ids;
}

static thread_local std::vector<MaskPiece> g_mask_pieces;

MaskPiecesScope::MaskPiecesScope(const std::vector<MaskPiece> &pieces, bool alone)
{
  if (pieces.empty() && (!alone || g_mask_pieces.empty())) {
    return;
  }
  changed_ = true;
  was_ = g_mask_pieces;
  if (alone) {
    g_mask_pieces.clear();
  }
  for (const MaskPiece &p : pieces) {
    std::erase_if(g_mask_pieces, [&](const MaskPiece &q) { return q.layer == p.layer; });
    g_mask_pieces.push_back(p);
  }
}

MaskPiecesScope::~MaskPiecesScope()
{
  if (changed_) {
    g_mask_pieces = std::move(was_);
  }
}

const MaskPiece *mask_piece_now(uint64_t layer)
{
  for (const MaskPiece &p : g_mask_pieces) {
    if (p.layer == layer) {
      return &p;
    }
  }
  return nullptr;
}

/* A follow card for one piece: the areas it adds are only the piece's layers; what the card takes away or keeps to stays. */
static void mask_card_to_piece(const Document &doc, LayerMask &card, const MaskPiece &piece)
{
  const auto within = [&](uint64_t id) {
    std::vector<uint64_t> in;
    for (const uint64_t onto : piece.onto) {
      for (const Layer *l = layer_find(doc, onto); l; l = layer_parent(const_cast<Document &>(doc), l->id)) {
        if (l->id == id) {
          in.push_back(onto);
          break;
        }
      }
    }
    return in;
  };
  const auto cut = [&](auto &&self, MaskStep &s) -> void {
    if (!mask_step_adds(s)) {
      return;
    }
    if (s.group) {
      for (MaskStep &child : s.children) {
        self(self, child);
      }
      if (std::none_of(s.children.begin(), s.children.end(), [](const MaskStep &c) { return mask_step_adds(c); })) {
        s.children.clear();
      }
      return;
    }
    std::vector<uint64_t> layers;
    if (s.combine == MaskCombine::Intersection) {
      const bool on = std::any_of(s.layers.begin(), s.layers.end(), [&](uint64_t id) { return !within(id).empty(); });
      layers = on ? s.layers : layers;
    }
    else if (s.combine == MaskCombine::Difference) {
      const std::vector<uint64_t> in = within(s.layers.front());
      if (!in.empty()) {
        layers = s.layers;
        /* (One drawing stands for the group it is in; several are left as the group.) */
        layers.front() = in.size() == 1 ? in.front() : layers.front();
      }
    }
    else {
      for (const uint64_t id : s.layers) {
        for (const uint64_t onto : within(id)) {
          if (std::find(layers.begin(), layers.end(), onto) == layers.end()) {
            layers.push_back(onto);
          }
        }
      }
    }
    s.layers = std::move(layers);
  };
  for (MaskStep &s : card.steps) {
    cut(cut, s);
  }
  /* The lines end where the whole mask does (line_cutter, which goes by the card as it is); a piece's is sliced from
   * the next one's. */
  card.end_lines = false;
}

bool layer_takes_shape_masks(const Layer &layer)
{
  return layer.type != LayerType::Raster && layer.type != LayerType::Media;
}

bool layer_masks_with_shape(const Layer &layer)
{
  return layer.type != LayerType::Raster && layer.type != LayerType::Media;
}

size_t layer_masks_place(const std::vector<LayerMask> &masks, MaskKind kind)
{
  if (kind == MaskKind::Alpha) {
    return masks.size();
  }
  size_t at = 0;
  for (size_t i = 0; i < masks.size(); i++) {
    if (masks[i].kind == MaskKind::Shape) {
      at = i + 1;
    }
  }
  return at;
}

const Layer *mask_layers_shapeless(const Document &doc, const std::vector<uint64_t> &ids)
{
  for (const uint64_t id : ids) {
    const Layer *l = layer_find(doc, id);
    if (l && !layer_masks_with_shape(*l)) {
      return l;
    }
  }
  return nullptr;
}

bool layer_mask_fits(const Document &doc, const Layer &layer, const LayerMask &card)
{
  if (card.kind != MaskKind::Shape) {
    return true;
  }
  if (!layer_takes_shape_masks(layer)) {
    return false;
  }
  const auto fits = [&](auto &&self, const MaskStep &s) -> bool {
    if (mask_layers_shapeless(doc, s.layers)) {
      return false;
    }
    return std::all_of(s.children.begin(), s.children.end(), [&](const MaskStep &c) { return self(self, c); });
  };
  return std::all_of(card.steps.begin(), card.steps.end(), [&](const MaskStep &s) { return fits(fits, s); });
}

bool layer_masks_need_picture(const Layer &layer)
{
  const auto under = [](auto &&self, const MaskStep &s) -> bool {
    return (s.fills_only && s.under && !s.muted && !s.layers.empty()) ||
           std::any_of(s.children.begin(), s.children.end(), [&](const MaskStep &c) { return self(self, c); });
  };
  return std::any_of(layer.masks.begin(), layer.masks.end(), [&](const LayerMask &m) {
    if (!(m.enabled || m.render)) {
      return false;
    }
    return m.kind == MaskKind::Alpha ? !m.steps.empty()
                                     : std::any_of(m.steps.begin(), m.steps.end(),
                                                   [&](const MaskStep &s) { return under(under, s); });
  });
}

std::vector<uint64_t> layer_under_lines(const Document &doc, const Layer &layer, bool render)
{
  std::vector<uint64_t> ids;
  if (!layer_masks_need_picture(layer)) {
    return ids;
  }
  const auto add = [&](auto &&self, const MaskStep &s) -> void {
    if (s.fills_only && s.under) {
      for (const uint64_t id : s.layers) {
        if (id != layer.id && layer_find(doc, id) && std::find(ids.begin(), ids.end(), id) == ids.end()) {
          ids.push_back(id);
        }
      }
    }
    for (const MaskStep &c : s.children) {
      self(self, c);
    }
  };
  /* As they apply: muted areas and those of hidden layers out. */
  for (const LayerMask &m : layer_mask_cards(doc, layer)) {
    if (m.kind == MaskKind::Shape && !m.clip && (render ? m.render : m.enabled)) {
      for (const MaskStep &s : m.steps) {
        add(add, s);
      }
    }
  }
  return ids;
}

void layer_masks_order(std::vector<LayerMask> &masks)
{
  std::stable_partition(masks.begin(), masks.end(), [](const LayerMask &m) { return m.kind == MaskKind::Shape; });
}

/* A group's Grow worked into its layers, as growing what they make would: Add (or Subtract of the outside, Intersect)
 * grows a layer's shape, Subtract (or Add of the outside) shrinks it. Exact for layers added together (growing a
 * union grows each) and close where they cut each other. */
static void mask_group_grow_into_children(MaskStep &group)
{
  if (!group.group || group.grow == 0.0f) {
    return;
  }
  for (MaskStep &child : group.children) {
    const bool grows = (child.mode == MaskMode::Add) != child.invert;
    child.grow = std::clamp(child.grow + (grows ? group.grow : -group.grow), -64.0f, 64.0f);
  }
  group.grow = 0.0f;
}

/* A card's steps as they apply: muted ones and hidden layers out, groups flattened where they can be. */
static std::vector<LayerMask> mask_cards_shown(const Document &doc, const Layer &layer, MaskKind kind)
{
  std::vector<LayerMask> cards;
  cards.reserve(layer.masks.size());
  bool pruned = false;
  /* Two layers merged into one outline don't mask each other (a Join Lines pair, say): the outline
   * holds both, so it would cut the whole of either away. Nor does a hidden layer whose step has Masks While Hidden
   * off. */
  const auto prune = [&](MaskStep &s) {
    const size_t before = s.layers.size();
    const auto hidden = [&](uint64_t id) { return !s.hidden_masks && mask_layer_hidden(doc, id); };
    /* A hidden layer's shape is then nothing: a Difference whose first layer it is has nothing to cut from, and
     * an Intersection with it has nothing in common, so the area is nothing (not the rest of its layers). */
    if (!s.layers.empty() && ((s.combine == MaskCombine::Difference && hidden(s.layers.front())) ||
                              (s.combine == MaskCombine::Intersection && std::any_of(s.layers.begin(), s.layers.end(), hidden))))
    {
      s.layers.clear();
    }
    std::erase_if(s.layers, [&](uint64_t id) {
      const Layer *other = layer_find(doc, id);
      return other && (merges(*other, layer.id) || merges(layer, id) || hidden(id));
    });
    pruned |= s.layers.size() != before;
  };
  const MaskPiece *piece = mask_piece_now(layer.id);
  /* (The card that is followed in the viewport and in renders can be another: `follows` is either's.) */
  const LayerMask *follows[2] = {piece ? layer_follow_card(layer, false) : nullptr,
                                 piece ? layer_follow_card(layer, true) : nullptr};
  for (const LayerMask &card : layer.masks) {
    if (card.kind != kind) {
      /* Kept in its place, showing everything, so the cards keep layer.masks' places. */
      LayerMask neutral;
      neutral.kind = card.kind;
      neutral.enabled = card.enabled;
      neutral.render = card.render;
      cards.push_back(std::move(neutral));
      continue;
    }
    LayerMask shown = card;
    if (&card == follows[0] || &card == follows[1]) {
      mask_card_to_piece(doc, shown, *piece);
      pruned = true;
    }
    for (MaskStep &step : shown.steps) {
      mask_group_grow_into_children(step);
      /* An area or group with its eye shut masks nothing: one in the stack left naming nothing (so the rows after it
       * keep their places), one in a group taken out of it, each child keeping its place (MaskStep::order, which
       * mask_card_flatten keeps). */
      if (step.muted) {
        step.layers.clear();
        step.children.clear();
        step.whole = step.group = false;
        pruned = true;
        continue;
      }
      for (size_t k = 0; k < step.children.size(); k++) {
        step.children[k].order = int(k + 1);
      }
      pruned |= std::erase_if(step.children, [](const MaskStep &c) { return c.muted; }) > 0;
      pruned |= mask_group_children_shown(doc, step, kind);
      for (MaskStep &child : step.children) {
        pruned |= mask_group_children_shown(doc, child, kind);
        /* (Before they are made one area: a Keep Only left out then took the whole group with it.) */
        prune(child);
      }
      std::erase_if(step.children, mask_step_empty);
      if (!step.group) {
        /* (Before the card is made flat, which goes by what masks: a Hide All left with nothing to show hides all.) */
        prune(step);
      }
    }
    cards.push_back(mask_card_flatten(shown));
  }
  /* Steps left naming nothing go; a card left with no steps stays, masking nothing as an empty one does, so
   * the cards keep the places layer.masks gives them (the summary's lines and View go by them). */
  for (LayerMask &card : cards) {
    for (MaskStep &step : card.steps) {
      prune(step);
      for (MaskStep &child : step.children) {
        prune(child);
      }
      std::erase_if(step.children, mask_step_empty);
    }
    if (pruned) {
      std::erase_if(card.steps, mask_step_empty);
    }
  }
  return cards;
}

std::vector<LayerMask> layer_alpha_cards(const Document &doc, const Layer &layer, bool render)
{
  std::vector<LayerMask> all = mask_cards_shown(doc, layer, MaskKind::Alpha), cards;
  const auto shut = [&](auto &&self, const MaskStep &s) -> bool {
    if (s.muted || (s.group && std::all_of(s.children.begin(), s.children.end(),
                                           [&](const MaskStep &c) { return self(self, c); })))
    {
      return true;
    }
    return !s.group && !s.whole &&
           std::none_of(s.layers.begin(), s.layers.end(), [&](uint64_t id) { return layer_find(doc, id) != nullptr; });
  };
  for (size_t i = 0; i < all.size(); i++) {
    LayerMask &m = all[i];
    if (m.kind != MaskKind::Alpha || !(render ? m.render : m.enabled)) {
      continue;
    }
    /* One with every area's eye shut, or none, or its layers all deleted, masks nothing: from Hide All it hid the whole
     * layer. (Left with no area as what it masks by is hidden, it does hide it; and a clip with no layers left is laid nowhere.) */
    const std::vector<MaskStep> &steps = layer.masks[i].steps;
    if (std::all_of(steps.begin(), steps.end(), [&](const MaskStep &s) { return shut(shut, s); })) {
      continue;
    }
    cards.push_back(std::move(m));
  }
  return cards;
}

std::vector<LayerMask> layer_mask_cards_both(const Document &doc, const Layer &layer)
{
  std::vector<LayerMask> cards = layer_mask_cards(doc, layer);
  const std::vector<LayerMask> alpha = mask_cards_shown(doc, layer, MaskKind::Alpha);
  for (size_t i = 0; i < alpha.size() && i < cards.size(); i++) {
    if (alpha[i].kind == MaskKind::Alpha) {
      cards[i] = alpha[i];
    }
  }
  return cards;
}

std::vector<LayerMask> layer_mask_cards(const Document &doc, const Layer &layer)
{
  std::vector<LayerMask> cards = mask_cards_shown(doc, layer, MaskKind::Shape);
  if (LayerMask clip; layer_clip_card(doc, layer, MaskKind::Shape, &clip)) {
    cards.push_back(std::move(clip));
  }
  return cards;
}

void document_set_active_shape(Document &doc, const Layer &layer, int point, ShapeEdge edge)
{
  const VectorDrawing &drawing = layer.drawing;
  for (int s = int(drawing.shapes.size()) - 1; s >= 0; s--) {
    const Shape &shape = drawing.shapes[size_t(s)];
    for (const ShapeEdge &e : shape.edges) {
      bool hit = false;
      if (edge.curve >= 0) {
        hit = e == edge;
      }
      else if (e.curve < int(drawing.curves.size())) {
        int a, b;
        curve_segment_points(drawing.curves[size_t(e.curve)], e.segment, &a, &b);
        hit = a == point || b == point;
      }
      if (hit) {
        doc.active_shape_layer = layer.id;
        doc.active_shape = shape.id;
        return;
      }
    }
  }
}

bool &new_layers_key_whole_drawing()
{
  static bool on = true;
  return on;
}

Layer &document_add_layer(Document &doc, LayerType type, const std::string &name)
{
  Layer layer;
  layer.id = doc.next_layer_id++;
  layer.type = type;
  if (type == LayerType::Vector) {
    layer.key_whole_drawing = new_layers_key_whole_drawing();
  }
  layer.edit_descendants = type != LayerType::Bone;
  layer.name = name.empty() ? document_layer_unique_name(doc, type == LayerType::Bone     ? "Bones"
                                                              : type == LayerType::Group  ? "Group"
                                                              : type == LayerType::Switch ? "Switch"
                                                                                          : "Layer")
                            : name;

  /* Above the active layer, in the same group, so a new layer lands where the user is working. */
  int index = 0;
  std::vector<Layer> *container = doc.active_layer ? layer_container(doc, doc.active_layer, &index) : nullptr;
  if (!container) {
    container = &doc.layers;
    index = 0;
  }
  /* A frame-by-frame group holds only its own kind (layer.new_fbf_vector puts one in): above it. */
  else if (const Layer *parent = layer_parent(doc, doc.active_layer); parent && parent->frame_by_frame) {
    container = layer_container(doc, parent->id, &index);
  }
  container->insert(container->begin() + index, std::move(layer));
  Layer &added = (*container)[index];
  doc.active_layer = added.id;
  /* Among clipped layers it is clipped too: an empty base would hide those above it. */
  if (index > 0 && (*container)[size_t(index - 1)].clip_to_below) {
    layers_clip_join(doc, {added.id}, {});
  }
  return added;
}

static void assign_new_ids(Document &doc, Layer &layer, std::map<uint64_t, uint64_t> &remap)
{
  const uint64_t new_id = doc.next_layer_id++;
  remap[layer.id] = new_id;
  layer.id = new_id;
  for (Layer &child : layer.children) {
    assign_new_ids(doc, child, remap);
  }
}

/* The step's layers and its group's: a global area they change is its own from then on. */
template<typename F> static void mask_step_map_layers(MaskStep &step, const F &change)
{
  const auto walk = [&](auto &&self, MaskStep &s, bool &changed) -> void {
    for (uint64_t &id : s.layers) {
      const uint64_t was = id;
      change(id);
      changed = changed || id != was;
    }
    for (MaskStep &child : s.children) {
      self(self, child, changed);
    }
  };
  bool changed = false;
  walk(walk, step, changed);
  if (changed) {
    step.global = 0;
  }
}

void layer_links_map(Layer &layer, const std::function<uint64_t(uint64_t)> &map)
{
  const auto link = [&](uint64_t &id) {
    if (id != 0) {
      id = map(id);
    }
  };
  link(layer.reference_source);
  for (LayerMask &m : layer.masks) {
    for (MaskStep &s : m.steps) {
      mask_step_map_layers(s, link);
    }
  }
  /* Draw Order holds a layer's id, minus it for Behind. */
  const auto order = [&](float &o) {
    if (o != 0.0f) {
      const uint64_t id = map(uint64_t(std::fabs(o)));
      o = o < 0.0f ? -float(id) : float(id);
    }
  };
  order(layer.draw_order);
  for (auto &k : layer.draw_order_keys.keys) {
    order(k.value);
    order(k.rest);
  }
  for (auto &[action, keys] : layer.draw_order_keys.actions.writable()) {
    for (auto &k : keys) {
      order(k.value);
    }
  }
  for (Bone &b : layer.bones) {
    link(b.shape_layer);
    link(b.swap_layer);
    link(b.outer_layer);
    for (BoneConstraint &c : b.constraints) {
      link(c.shape_layer);
      link(c.fit_layer);
      link(c.follow_layer);
    }
  }
  for (Modifier &mod : layer.modifiers) {
    link(mod.deform_layer);
    for (MergeTarget &t : mod.merge_targets) {
      link(t.layer);
    }
  }
}

static void remap_references(Layer &layer, const std::map<uint64_t, uint64_t> &remap)
{
  /* Links inside a copied group (references, masks, Draw Order, bone shapes, constraints' and modifiers'
   * layers) point at the copies of what they name when that was copied too, so a duplicated rig stays
   * self-contained; and a switch's keys its copied children. */
  layer_links_map(layer, [&](uint64_t id) {
    const auto it = remap.find(id);
    return it != remap.end() ? it->second : id;
  });
  switch_remap(layer, remap);
  for (Layer &child : layer.children) {
    remap_references(child, remap);
  }
}

Layer layer_copy_with_new_ids(Document &doc, const Layer &layer, std::map<uint64_t, uint64_t> *r_remap)
{
  Layer copy = layer;
  std::map<uint64_t, uint64_t> remap;
  assign_new_ids(doc, copy, remap);
  remap_references(copy, remap);
  switch_links_copied(doc, copy, remap);
  if (r_remap) {
    r_remap->insert(remap.begin(), remap.end());
  }
  return copy;
}

void layer_masks_remap(Layer &layer, const std::map<uint64_t, uint64_t> &remap)
{
  for (LayerMask &m : layer.masks) {
    for (MaskStep &s : m.steps) {
      mask_step_map_layers(s, [&](uint64_t &id) {
        if (auto it = remap.find(id); it != remap.end()) {
          id = it->second;
        }
      });
    }
  }
}

/* The ids a reference tree took for its sources' layers. */
static void reference_ids(const Layer &source, const Layer &ref, std::map<uint64_t, uint64_t> &r_map)
{
  r_map[source.id] = ref.id;
  for (size_t i = 0; i < source.children.size() && i < ref.children.size(); i++) {
    reference_ids(source.children[i], ref.children[i], r_map);
  }
}

static void remap_masks_tree(Layer &layer, const std::map<uint64_t, uint64_t> &remap)
{
  layer_masks_remap(layer, remap);
  for (Layer &child : layer.children) {
    remap_masks_tree(child, remap);
  }
}

static Layer reference_of(Document &doc, const Layer &source);

Layer layer_make_reference(Document &doc, const Layer &source)
{
  Layer ref = reference_of(doc, source);
  /* Masks inside a referenced group name the copies, so the copy masks itself as the original does. */
  std::map<uint64_t, uint64_t> remap;
  reference_ids(source, ref, remap);
  remap_masks_tree(ref, remap);
  return ref;
}

static Layer reference_of(Document &doc, const Layer &source)
{
  Layer ref;
  ref.id = doc.next_layer_id++;
  ref.name = source.name;
  ref.type = source.type;
  /* A reference of a reference follows the original: references never chain. */
  ref.reference_source = source.is_reference() ? source.reference_source : source.id;
  ref.position = source.position;
  ref.rotation = source.rotation;
  ref.scale = source.scale;
  ref.opacity = source.opacity;
  ref.blend_mode = source.blend_mode;
  ref.masks = source.masks;
  ref.clip_to_below = source.clip_to_below;
  ref.clip_exclude_strokes = source.clip_exclude_strokes;
  ref.clip_show = source.clip_show;
  ref.patch_shape = source.patch_shape;
  for (const Layer &child : source.children) {
    ref.children.push_back(reference_of(doc, child));
    /* What is hidden in the group is in its copy too. */
    ref.children.back().visible = child.visible;
    ref.children.back().visible_keys = child.visible_keys;
  }
  return ref;
}

static void unlink_references_to(Document &doc, std::vector<Layer> &list, const Layer &removed)
{
  for (Layer &layer : list) {
    if (layer.reference_source == removed.id) {
      /* It keeps what it showed, as an ordinary layer. */
      layer.reference_source = 0;
      layer.reference = ReferenceSettings();
    }
    unlink_references_to(doc, layer.children, removed);
  }
}

/* What `removed` and everything inside it are: their ids. */
static void removed_ids(const Layer &removed, std::vector<uint64_t> &r_ids)
{
  r_ids.push_back(removed.id);
  for (const Layer &child : removed.children) {
    removed_ids(child, r_ids);
  }
}

/* References outside `gone` to a layer in it, broken as Break Reference breaks them while their originals are still
 * there: each keeps what it showed, its original's modifiers and its own offsets' keys included. */
static void break_references_to(Document &doc, const std::vector<uint64_t> &gone)
{
  const auto going = [&](uint64_t id) { return std::find(gone.begin(), gone.end(), id) != gone.end(); };
  std::vector<uint64_t> ids;
  for (const Layer *layer : document_layers_flat(doc)) {
    if (!going(layer->id) && layer->is_reference() && going(layer->reference_source)) {
      ids.push_back(layer->id);
    }
  }
  references_break(doc, ids, gone);
}

static void unlink_references_tree(Document &doc, const Layer &removed)
{
  unlink_references_to(doc, doc.layers, removed);
  for (const Layer &child : removed.children) {
    unlink_references_tree(doc, child);
  }
}

bool document_remove_layer(Document &doc, uint64_t id)
{
  int index = 0;
  std::vector<Layer> *container = layer_container(doc, id, &index);
  if (!container) {
    return false;
  }
  /* A linked switches' lead inside it hands the group's keys on first. */
  switch_links_before_remove(doc, id);
  container = layer_container(doc, id, &index);
  /* References to it keep showing what they showed, as ordinary layers (as Break Reference leaves them). */
  std::vector<uint64_t> gone;
  removed_ids((*container)[index], gone);
  break_references_to(doc, gone);
  container = layer_container(doc, id, &index);
  const Layer removed = (*container)[index];
  Layer *parent = layer_parent(doc, id);
  const uint64_t parent_id = parent ? parent->id : 0;
  container->erase(container->begin() + index);
  /* A patch goes with either of its layers, and its shape with it. */
  std::vector<uint64_t> shapes;
  std::erase_if(doc.joint_patches, [&](const JointPatch &p) {
    const bool went = std::any_of(gone.begin(), gone.end(), [&](uint64_t g) { return g == p.a || g == p.b; });
    if (went) {
      shapes.push_back(p.shape);
    }
    return went;
  });
  /* References to the removed layers keep showing what they showed, as ordinary layers. */
  unlink_references_tree(doc, removed);

  /* The layer below becomes active, else the one above, else the parent group. */
  if (doc.active_layer == id || !layer_find(doc, doc.active_layer)) {
    if (!container->empty()) {
      doc.active_layer = (*container)[std::min<size_t>(size_t(index), container->size() - 1)].id;
    }
    else {
      doc.active_layer = parent_id;
    }
  }
  for (const uint64_t shape : shapes) {
    document_remove_patch_shape(doc, shape);
  }
  return true;
}

void document_remove_patch_shape(Document &doc, uint64_t id)
{
  const Layer *shape = id != 0 ? layer_find(std::as_const(doc), id) : nullptr;
  if (shape && shape->patch_shape &&
      std::none_of(doc.joint_patches.begin(), doc.joint_patches.end(), [&](const JointPatch &p) { return p.shape == id; }))
  {
    const uint64_t active = doc.active_layer;
    /* Its live copies go too, but for one that is a patch's own by now. */
    std::vector<uint64_t> copies;
    for (const Layer *l : document_layers_flat(std::as_const(doc))) {
      if (l->reference_source == id && std::none_of(doc.joint_patches.begin(), doc.joint_patches.end(),
                                                    [&](const JointPatch &p) { return p.shape == l->id; }))
      {
        copies.push_back(l->id);
      }
    }
    for (const uint64_t copy : copies) {
      document_remove_layer(doc, copy);
    }
    document_remove_layer(doc, id);
    if (layer_find(std::as_const(doc), active)) {
      doc.active_layer = active;
    }
  }
}

bool document_move_layer(Document &doc, uint64_t id, int direction)
{
  int index = 0;
  std::vector<Layer> *container = layer_container(doc, id, &index);
  const int target = index + direction;
  if (!container || target < 0 || target >= int(container->size())) {
    return false;
  }
  std::swap((*container)[index], (*container)[target]);
  return true;
}

static bool is_inside(const Layer &layer, uint64_t id)
{
  for (const Layer &child : layer.children) {
    if (child.id == id || is_inside(child, id)) {
      return true;
    }
  }
  return false;
}

/* A layer moved to another bone layer: what it was bound to there (Parent Bone, its points' weights, down through groups
 * to the bone layers inside, which bind to their own) is the bone of the same name here, or nothing. Ids are a bone
 * layer's own: kept, they'd be read as whichever bone here has that number. */
static void bones_rebind(Layer &l, const std::map<uint64_t, uint64_t> &to)
{
  const auto mapped = [&](uint64_t bone) {
    const auto it = to.find(bone);
    return it != to.end() ? it->second : uint64_t(0);
  };
  if (l.parent_bone) {
    l.parent_bone = mapped(l.parent_bone);
  }
  if (l.parent_bone_chain_end) {
    l.parent_bone_chain_end = mapped(l.parent_bone_chain_end);
  }
  const auto rebound = [&](std::vector<BoneWeight> &weights) {
    std::erase_if(weights, [&](BoneWeight &w) {
      w.bone = mapped(w.bone);
      return w.bone == 0;
    });
  };
  const auto rebound_all = [&](VectorDrawing &drawing) {
    for (MeshPoint &p : drawing.points) {
      rebound(p.weights);
    }
  };
  rebound_all(l.drawing);
  frame_drawings_each(l, rebound_all);
  /* A reference's own weights, with Match Original off. */
  for (auto &[point, weights] : l.reference.weights) {
    rebound(weights);
  }
  if (!l.is_bone_layer()) {
    for (Layer &child : l.children) {
      bones_rebind(child, to);
    }
  }
}

void layer_bones_rebind(Layer &layer, const std::map<uint64_t, uint64_t> &bones)
{
  bones_rebind(layer, bones);
}

void group_bones_change(Document &doc, uint64_t id, bool to_bone)
{
  Layer &group = *layer_find(doc, id);
  const Layer *around = layer_armature(doc, id);
  std::map<uint64_t, uint64_t> to;
  if (!to_bone && around) {
    for (const Bone &b : group.bones) {
      if (const Bone *same = bone_find_by_name(*around, b.name)) {
        to[b.id] = same->id;
      }
    }
  }
  for (Layer &child : group.children) {
    bones_rebind(child, to);
  }
  group.type = to_bone ? LayerType::Bone : LayerType::Group;
}

/* Taken out of `rig` to no bone group: what its layers are bound to is kept, for when they go back. */
static void bones_leave(Layer &l, uint64_t rig)
{
  if (l.parent_bone != 0 || layer_weighted(l) || !l.reference.weights.empty()) {
    l.bones_left = rig;
  }
  if (!l.is_bone_layer()) {
    for (Layer &child : l.children) {
      bones_leave(child, rig);
    }
  }
}

/* Put into `rig` from outside any: bound again to its bones it was bound to before it was taken out, or, from another
 * bone group, to those of the same names. */
static void bones_return(const Document &doc, Layer &l, const Layer &rig)
{
  std::map<uint64_t, uint64_t> to;
  const bool back = l.bones_left == rig.id;
  if (back) {
    /* Only bones deleted meanwhile are let go of. */
    const auto gone = [&](uint64_t bone) { return bone != 0 && !bone_find(rig, bone); };
    const auto let_go = [&](VectorDrawing &drawing) {
      for (MeshPoint &p : drawing.points) {
        if (std::erase_if(p.weights, [&](const BoneWeight &w) { return gone(w.bone); }) > 0 && p.weights.empty()) {
          p.weights.push_back({0, 0.0f});
        }
      }
    };
    let_go(l.drawing);
    frame_drawings_each(l, let_go);
    for (auto &[point, weights] : l.reference.weights) {
      std::erase_if(weights, [&](const BoneWeight &w) { return gone(w.bone); });
    }
    l.parent_bone = gone(l.parent_bone) ? 0 : l.parent_bone;
    l.parent_bone_chain_end = gone(l.parent_bone_chain_end) ? 0 : l.parent_bone_chain_end;
  }
  else if (const Layer *was = l.bones_left != 0 ? layer_find(doc, l.bones_left) : nullptr) {
    for (const Bone &b : was->bones) {
      const Bone *same = bone_find_by_name(rig, b.name);
      to[b.id] = same ? same->id : 0;
    }
  }
  if (!back) {
    std::vector<Layer> children;
    children.swap(l.children);
    bones_rebind(l, to);
    children.swap(l.children);
  }
  l.bones_left = 0;
  if (!l.is_bone_layer()) {
    for (Layer &child : l.children) {
      bones_return(doc, child, rig);
    }
  }
}

bool document_reparent_layer(Document &doc, uint64_t id, uint64_t new_parent, int index)
{
  if (id == new_parent) {
    return false;
  }
  int old_index = 0;
  std::vector<Layer> *old_container = layer_container(doc, id, &old_index);
  if (!old_container) {
    return false;
  }
  if (new_parent) {
    const Layer *target = layer_find(doc, new_parent);
    if (!target || !target->is_group() || is_inside((*old_container)[old_index], new_parent)) {
      return false;
    }
  }
  switch_links_before_move(doc, id, new_parent);
  const Layer *was_in = layer_armature(doc, id);
  const Layer *goes_in = nullptr;
  if (new_parent) {
    const Layer *target = layer_find(doc, new_parent);
    goes_in = target->is_bone_layer() ? target : layer_armature(doc, new_parent);
  }
  std::map<uint64_t, uint64_t> rebound;
  const bool rebind = was_in != goes_in;
  if (rebind && was_in) {
    for (const Bone &b : was_in->bones) {
      const Bone *same = goes_in ? bone_find_by_name(*goes_in, b.name) : nullptr;
      rebound[b.id] = same ? same->id : 0;
    }
  }
  /* By id: taking the layer out shifts the ones after it. */
  const uint64_t left = was_in ? was_in->id : 0, rig = goes_in ? goes_in->id : 0;
  Layer moving = std::move((*old_container)[old_index]);
  old_container->erase(old_container->begin() + old_index);
  if (rebind && rig == 0) {
    bones_leave(moving, left);
  }
  else if (rebind && left == 0) {
    bones_return(doc, moving, *layer_find(doc, rig));
  }
  else if (rebind) {
    bones_rebind(moving, rebound);
  }
  std::vector<Layer> &destination = new_parent ? layer_find(doc, new_parent)->children : doc.layers;
  index = std::clamp(index, 0, int(destination.size()));
  destination.insert(destination.begin() + index, std::move(moving));
  if (new_parent) {
    switch_child_added(*layer_find(doc, new_parent), id);
  }
  return true;
}

void layer_break_reference(Document &doc, uint64_t id)
{
  Layer *layer = layer_find(doc, id);
  if (!layer || !layer->is_reference()) {
    return;
  }
  layer->reference_source = 0;
  layer->reference = ReferenceSettings();
}

}  // namespace oanim
