/* Copy and paste layers (Ctrl C and Ctrl V over the Layers editor), between files too: the copied
 * layers travel as a small document's JSON on the system clipboard, so they paste into another
 * file, or another Open Animate. Shapes copied over the viewport travel the same way, as their layers
 * holding only those shapes, so pasted over the Layers editor they make a new layer. */

#include <optional>
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>

#include <nlohmann/json.hpp>

#include "anim/animation.hh"
#include "anim/deform.hh"
#include "anim/draw_order.hh"
#include "anim/drivers.hh"
#include "core/log.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "data/material.hh"
#include "io/oanim_file.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "wm/context.hh"

namespace oanim {

using json = nlohmann::ordered_json;

/* Mask steps set aside by name are found by card * MAX_STEPS + step. */
static constexpr size_t MAX_STEPS = 1000;

/* What marks clipboard text as copied layers. */
static const char *CLIPBOARD_KEY = "open_animate_layers";

/* The last copy, for when there's no system clipboard (background runs). */
static std::string &layer_clipboard_fallback()
{
  static std::string text;
  return text;
}

static void clipboard_set(const std::string &text)
{
  layer_clipboard_fallback() = text;
  if (SDL_WasInit(SDL_INIT_VIDEO)) {
    SDL_SetClipboardText(text.c_str());
  }
}

static std::string clipboard_get()
{
  if (SDL_WasInit(SDL_INIT_VIDEO) && SDL_HasClipboardText()) {
    char *text = SDL_GetClipboardText();
    std::string s = text ? text : "";
    SDL_free(text);
    if (s.find(CLIPBOARD_KEY) != std::string::npos || s.find(POSE_CLIPBOARD_KEY) != std::string::npos ||
        s.find("open_animate_bones") != std::string::npos) {
      return s;
    }
  }
  return layer_clipboard_fallback();
}

std::string clipboard_text()
{
  return clipboard_get();
}

void clipboard_text_set(const std::string &text)
{
  clipboard_set(text);
}

static void tree_walk(Layer &l, const std::function<void(Layer &)> &fn)
{
  fn(l);
  for (Layer &child : l.children) {
    tree_walk(child, fn);
  }
}

/* The active layer and the picked ones, top first, leaving out any inside a picked group (they
 * go with it). */
static std::vector<uint64_t> picked_layers(const Document &doc)
{
  std::vector<uint64_t> picked;
  for (const Layer *l : document_layers_flat(doc)) {
    if (l->id != doc.active_layer && !l->selected) {
      continue;
    }
    bool inside = false;
    for (const uint64_t p : picked) {
      inside |= p != l->id && layer_inside(doc, l->id, p);
    }
    if (!inside) {
      picked.push_back(l->id);
    }
  }
  return picked;
}

/* The copied layers for the clipboard: {"open_animate_layers": 1, "document": the layers as a
 * document of their own, "wrapped": per top layer, whether it sits in a copy of its bone layer (its
 * bones, so weights and Parent Bone can find theirs by name when pasted), "external": the names of
 * layers outside the copy that masks and Draw Order name}. `pieces` (optional): each layer holds only
 * this, by its id, and nothing inside it. */
static json layers_copy_json(Document &doc, const std::vector<uint64_t> &ids,
                             const std::map<uint64_t, VectorDrawing> *pieces = nullptr)
{
  Document mini;
  mini.next_layer_id = doc.next_layer_id;
  std::set<uint64_t> inside;
  std::vector<RasterTilePtr> raster;
  for (const uint64_t id : ids) {
    tree_walk(*layer_find(doc, id), [&](Layer &l) {
      inside.insert(l.id);
      for (const auto &[key, tile] : l.raster.tiles) {
        raster.push_back(tile);
      }
    });
  }
  /* Raster tiles go as their serials: kept so they paste into another file too. */
  raster_tiles_hold(std::move(raster));
  json wrapped = json::array(), external = json::object();
  std::set<uint64_t> materials;
  for (const uint64_t id : ids) {
    Layer copy = *layer_find(doc, id);
    if (pieces) {
      copy.children.clear();
      copy.drawing = pieces->at(id);
      copy.reference_source = 0;
      copy.reference = {};
    }
    tree_walk(copy, [&](Layer &l) {
      /* A reference whose original stays behind pastes as what it shows. */
      if (l.is_reference() && !inside.count(l.reference_source)) {
        l.drawing = layer_drawing(doc, l);
        l.reference_source = 0;
        l.reference = {};
      }
      l.selected = false;
      const auto note = [&](uint64_t other) {
        if (other && !inside.count(other)) {
          if (const Layer *o = layer_find(doc, other)) {
            external[std::to_string(other)] = o->name;
          }
        }
      };
      for (const LayerMask &m : l.masks) {
        for (const uint64_t other : mask_card_layers(m)) {
          note(other);
        }
      }
      note(uint64_t(std::fabs(l.draw_order)));
      for (const auto &k : l.draw_order_keys.keys) {
        note(uint64_t(std::fabs(k.value)));
      }
      /* Bone shapes, constraints' and modifiers' layers too, to find by name. */
      layer_links_map(l, [&](uint64_t other) {
        note(other);
        return other;
      });
      for (const Shape &s : l.drawing.shapes) {
        if (s.material) {
          materials.insert(s.material);
        }
      }
      for (const TextRun &run : l.text.runs) {
        if (run.material) {
          materials.insert(run.material);
        }
      }
    });
    const Layer *armature = layer_armature(doc, id);
    wrapped.push_back(armature != nullptr);
    if (armature) {
      Layer holder = *armature;
      holder.id = mini.next_layer_id++;
      holder.children.clear();
      holder.children.push_back(std::move(copy));
      mini.layers.push_back(std::move(holder));
    }
    else {
      mini.layers.push_back(std::move(copy));
    }
  }
  for (const Material &m : doc.materials) {
    if (materials.count(m.id)) {
      mini.materials.push_back(m);
      mini.next_material_id = std::max(mini.next_material_id, m.id + 1);
    }
  }
  /* Collections travel by name (few and small: all of them). */
  mini.collections = doc.collections;
  mini.next_collection_id = doc.next_collection_id;
  /* Drivers wholly inside the copy come along. */
  for (const Driver &d : doc.drivers) {
    bool all = inside.count(d.target.layer) != 0;
    for (const DriverVar &v : d.vars) {
      all &= inside.count(v.source.layer) != 0;
    }
    if (all) {
      mini.drivers.push_back(d);
    }
  }
  /* The one active when copied is active when pasted. */
  mini.active_layer = std::count(ids.begin(), ids.end(), doc.active_layer) ? doc.active_layer : ids.front();
  json root;
  root[CLIPBOARD_KEY] = 1;
  root["wrapped"] = wrapped;
  root["external"] = external;
  root["document"] = json::parse(oanim_document_to_json(mini));
  return root;
}

/* The small document in clipboard text already parsed. False when there is none to read. */
static bool clipboard_document(const json &root, Document &mini)
{
  if (root.is_discarded() || !root.is_object() || !root.contains(CLIPBOARD_KEY) || !root.contains("document")) {
    return false;
  }
  std::string error;
  if (!oanim_document_from_json(root["document"].dump(), mini, &error)) {
    report(ReportType::Error, "Paste: " + error);
    return false;
  }
  return true;
}

/* Materials: one with the same name and look is reused, otherwise it is added. */
static std::map<uint64_t, uint64_t> clipboard_materials(Document &doc, const Document &mini)
{
  std::map<uint64_t, uint64_t> material_map;
  for (const Material &m : mini.materials) {
    const auto same = std::find_if(doc.materials.begin(), doc.materials.end(),
                                   [&](const Material &o) { return o.name == m.name && o.style == m.style; });
    material_map[m.id] = same != doc.materials.end()
                             ? same->id
                             : material_add(doc, material_unique_name(doc, m.name), m.style).id;
  }
  return material_map;
}

/* Pastes clipboard text above the active layer, in its group. Returns the pasted top layers' ids
 * (empty: nothing to paste), the one that was active when copied first. */
static std::vector<uint64_t> layers_paste_text(Document &doc, const std::string &text, bool *r_refused = nullptr)
{
  const json root = json::parse(text, nullptr, false);
  Document mini;
  if (!clipboard_document(root, mini)) {
    return {};
  }
  std::map<uint64_t, std::string> external;
  if (const auto it = root.find("external"); it != root.end() && it->is_object()) {
    for (const auto &[key, name] : it->items()) {
      if (name.is_string()) {
        external[std::stoull(key)] = name.get<std::string>();
      }
    }
  }
  const json wrapped = root.value("wrapped", json::array());

  /* Where they go: above the active layer, in its group; at the top with none. */
  std::vector<Layer> *container = &doc.layers;
  int index = 0;
  uint64_t container_owner = 0;
  if (doc.active_layer) {
    if (std::vector<Layer> *c = layer_container(doc, doc.active_layer, &index)) {
      container = c;
      const Layer *parent = layer_parent(doc, doc.active_layer);
      container_owner = parent ? parent->id : 0;
    }
  }
  /* The bone layer they land in, whose bones take the copied bones' places by name. */
  const Layer *armature = nullptr;
  if (container_owner) {
    const Layer *owner = layer_find(doc, container_owner);
    armature = owner->is_bone_layer() ? owner : layer_armature(doc, container_owner);
  }
  std::map<std::string, uint64_t> dest_bones;
  if (armature) {
    for (const Bone &b : armature->bones) {
      dest_bones[b.name] = b.id;
    }
  }

  const std::map<uint64_t, uint64_t> material_map = clipboard_materials(doc, mini);
  /* Collections: the one of the same name, made if this document has none. */
  std::map<uint64_t, uint64_t> collection_map;
  for (const Collection &c : mini.collections) {
    if (const Collection *here = collection_ensure(doc, c.name)) {
      collection_map[c.id] = here->id;
    }
  }
  const auto collections_mapped = [&](std::vector<uint64_t> &ids) {
    std::vector<uint64_t> mapped;
    for (const uint64_t id : ids) {
      if (const auto it = collection_map.find(id); it != collection_map.end()) {
        mapped.push_back(it->second);
      }
    }
    ids = std::move(mapped);
  };

  /* Taken out of their holders, with their bones, materials and collections made this document's. */
  std::vector<Layer> items;
  for (size_t i = 0; i < mini.layers.size(); i++) {
    Layer &top = mini.layers[i];
    const bool held = i < wrapped.size() && wrapped[i].is_boolean() && wrapped[i].get<bool>() &&
                      top.is_bone_layer() && top.children.size() == 1;
    Layer item = held ? top.children.front() : top;
    std::map<uint64_t, uint64_t> bone_map;
    if (held) {
      for (const Bone &b : top.bones) {
        const auto it = dest_bones.find(b.name);
        bone_map[b.id] = it != dest_bones.end() ? it->second : 0;
      }
    }
    /* Layers moved by the outer bones: down to any bone layer inside the copy. */
    const auto rebind = [&](auto &&self, Layer &l) -> void {
      if (l.parent_bone) {
        const auto it = bone_map.find(l.parent_bone);
        l.parent_bone = it != bone_map.end() ? it->second : 0;
      }
      if (l.parent_bone_chain_end) {
        const auto it = bone_map.find(l.parent_bone_chain_end);
        l.parent_bone_chain_end = it != bone_map.end() ? it->second : 0;
      }
      for (MeshPoint &p : l.drawing.points) {
        std::vector<BoneWeight> kept;
        for (BoneWeight w : p.weights) {
          if (const auto it = bone_map.find(w.bone); it != bone_map.end() && it->second) {
            w.bone = it->second;
            kept.push_back(w);
          }
        }
        p.weights = std::move(kept);
      }
      /* Nothing left for its Armature modifier to do. */
      if (dest_bones.empty() && l.parent_bone == 0 && !layer_weighted(l)) {
        std::erase_if(l.modifiers, [](const Modifier &m) { return m.type == ModifierType::Armature; });
        l.armature_removed = false;
      }
      l.bones_left = 0;
      if (!l.is_bone_layer()) {
        for (Layer &child : l.children) {
          self(self, child);
        }
      }
    };
    rebind(rebind, item);
    tree_walk(item, [&](Layer &l) {
      for (Shape &s : l.drawing.shapes) {
        if (s.material) {
          const auto it = material_map.find(s.material);
          s.material = it != material_map.end() ? it->second : 0;
        }
      }
      for (TextRun &run : l.text.runs) {
        if (run.material) {
          const auto it = material_map.find(run.material);
          run.material = it != material_map.end() ? it->second : 0;
        }
      }
      collections_mapped(l.collections);
      for (Bone &b : l.bones) {
        collections_mapped(b.collections);
      }
      std::vector<BoneCollection> panel;
      const uint64_t active = l.active_collection;
      l.active_collection = 0;
      for (BoneCollection c : l.bone_collections) {
        if (const auto it = collection_map.find(c.id); it != collection_map.end()) {
          if (c.id == active) {
            l.active_collection = it->second;
          }
          c.id = it->second;
          panel.push_back(c);
        }
      }
      l.bone_collections = std::move(panel);
    });
    items.push_back(std::move(item));
  }

  /* Masks and Draw Order naming layers left behind: set aside by name, before the ids change. */
  std::set<uint64_t> copied;
  for (Layer &item : items) {
    tree_walk(item, [&](Layer &l) { copied.insert(l.id); });
  }
  struct Outside {
    std::map<size_t, std::vector<std::string>> rows;
    /* Rows left naming nothing by it: they go unless a layer of that name is found. Only they: an empty mask or
     * group (Add Mask's, a group with nothing in it yet) is pasted as it was. */
    std::set<size_t> emptied;
    std::string order;
    /* Draw Order keys' layers, by their frames. */
    std::map<int, std::string> order_keys;
  };
  std::map<uint64_t, Outside> outside;
  for (Layer &item : items) {
    tree_walk(item, [&](Layer &l) {
      for (size_t r = 0; r < l.masks.size() * MAX_STEPS; r++) {
        if (r % MAX_STEPS >= l.masks[r / MAX_STEPS].steps.size()) {
          continue;
        }
        std::vector<uint64_t> &ids = l.masks[r / MAX_STEPS].steps[r % MAX_STEPS].layers;
        const bool named = !ids.empty();
        for (auto it = ids.begin(); it != ids.end();) {
          if (copied.count(*it)) {
            ++it;
            continue;
          }
          if (const auto e = external.find(*it); e != external.end()) {
            outside[l.id].rows[r].push_back(e->second);
          }
          it = ids.erase(it);
        }
        if (named && ids.empty()) {
          outside[l.id].emptied.insert(r);
        }
      }
      const uint64_t order = uint64_t(std::fabs(l.draw_order));
      if (order && !copied.count(order)) {
        const auto e = external.find(order);
        outside[l.id].order = e != external.end() ? (l.draw_order < 0.0f ? "-" : "+") + e->second : "";
        l.draw_order = 0.0f;
      }
      for (auto &k : l.draw_order_keys.keys) {
        if (k.value != 0.0f && !copied.count(uint64_t(std::fabs(k.value)))) {
          if (const auto e = external.find(uint64_t(std::fabs(k.value))); e != external.end()) {
            outside[l.id].order_keys[k.frame] = (k.value < 0.0f ? "-" : "+") + e->second;
          }
          k.value = 0.0f;
        }
      }
    });
  }

  /* The other links naming layers left behind (bone shapes, constraints' and modifiers' layers): set aside by
   * name as well, each held meanwhile as a tag no layer has (they'd name some other layer of this document). */
  std::vector<std::string> left_behind;
  constexpr uint64_t TAG = uint64_t(1) << 62;
  for (Layer &item : items) {
    tree_walk(item, [&](Layer &l) {
      layer_links_map(l, [&](uint64_t other) -> uint64_t {
        if (copied.count(other)) {
          return other;
        }
        const auto e = external.find(other);
        left_behind.push_back(e != external.end() ? e->second : std::string());
        return TAG + left_behind.size() - 1;
      });
    });
  }

  std::vector<uint64_t> pasted;
  std::map<uint64_t, uint64_t> remap;
  std::set<std::string> taken;
  for (const Layer *l : document_layers_flat(doc)) {
    taken.insert(l->name);
  }
  /* Copied together, under a group held only meanwhile: one map of old ids to new covers every link once,
   * across items too (a second pass could take a new id for an old one of the other file). */
  Layer bundle;
  bundle.type = LayerType::Group;
  bundle.children = std::move(items);
  Layer copies = layer_copy_with_new_ids(doc, bundle, &remap);
  /* As Move to Group refuses: a bone layer pasted inside one with an action of the same name (or around one) would mix
   * their keys. */
  for (const Layer &copy : copies.children) {
    if (!action_names_clear_for_move(doc, copy, container_owner)) {
      if (r_refused) {
        *r_refused = true;
      }
      return {};
    }
  }
  for (Layer &copy : copies.children) {
    tree_walk(copy, [&](Layer &l) {
      if (taken.count(l.name)) {
        l.name = document_layer_unique_name(doc, l.name);
      }
      taken.insert(l.name);
    });
    pasted.push_back(copy.id);
    container->insert(container->begin() + index++, std::move(copy));
  }

  /* Links naming layers left behind: by name, where this document has them. */
  const auto by_name = [&](const std::string &name) -> uint64_t {
    for (const Layer *l : document_layers_flat(doc)) {
      if (l->name == name && !std::count(pasted.begin(), pasted.end(), l->id)) {
        return l->id;
      }
    }
    return 0;
  };
  for (const uint64_t id : pasted) {
    tree_walk(*layer_find(doc, id), [&](Layer &l) {
      layer_links_map(l, [&](uint64_t other) -> uint64_t {
        if (other < TAG || other - TAG >= left_behind.size()) {
          return other;
        }
        const std::string &name = left_behind[size_t(other - TAG)];
        return name.empty() ? 0 : by_name(name);
      });
    });
  }
  for (const auto &[old_id, set_aside] : outside) {
    Layer *l = layer_find(doc, remap[old_id]);
    if (!l) {
      continue;
    }
    for (const auto &[row, names] : set_aside.rows) {
      for (const std::string &name : names) {
        if (const uint64_t found = by_name(name);
            found && row / MAX_STEPS < l->masks.size() && row % MAX_STEPS < l->masks[row / MAX_STEPS].steps.size())
        {
          l->masks[row / MAX_STEPS].steps[row % MAX_STEPS].layers.push_back(found);
        }
      }
    }
    if (!set_aside.order.empty()) {
      if (const uint64_t found = by_name(set_aside.order.substr(1))) {
        l->draw_order = set_aside.order[0] == '-' ? -float(found) : float(found);
      }
    }
    for (auto &k : l->draw_order_keys.keys) {
      if (const auto named = set_aside.order_keys.find(k.frame); named != set_aside.order_keys.end()) {
        if (const uint64_t found = by_name(named->second.substr(1))) {
          k.value = named->second[0] == '-' ? -float(found) : float(found);
        }
      }
    }
    for (size_t c = l->masks.size(); c-- > 0;) {
      std::vector<MaskStep> &steps = l->masks[c].steps;
      const size_t had = steps.size();
      for (size_t s = steps.size(); s-- > 0;) {
        if (set_aside.emptied.count(c * MAX_STEPS + s) && mask_step_empty(steps[s])) {
          steps.erase(steps.begin() + std::ptrdiff_t(s));
        }
      }
      if (had > 0 && steps.empty()) {
        l->masks.erase(l->masks.begin() + std::ptrdiff_t(c));
      }
    }
  }
  if (const auto it = remap.find(mini.active_layer); it != remap.end()) {
    std::stable_partition(pasted.begin(), pasted.end(), [&](uint64_t id) { return id == it->second; });
  }
  /* Drivers that came along drive the copies. */
  for (Driver d : mini.drivers) {
    const auto map = [&](DriverRef &ref) {
      const auto it = remap.find(ref.layer);
      ref.layer = it != remap.end() ? it->second : 0;
      ref.bone = ref.item = 0;
      return ref.layer != 0;
    };
    bool ok = map(d.target);
    for (DriverVar &v : d.vars) {
      ok &= map(v.source);
    }
    if (ok) {
      doc.drivers.push_back(std::move(d));
    }
  }
  return pasted;
}

template<typename F> static void drawing_channels(VectorDrawing &drawing, F &&f)
{
  for (MeshPoint &p : drawing.points) {
    f(p.pos_keys);
    f(p.radius_keys);
  }
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      f(cp.curvature_keys);
      f(cp.handle_in_keys);
      f(cp.handle_out_keys);
    }
  }
  for (Shape &shape : drawing.shapes) {
    f(shape.smoothing_keys);
  }
}

/* Leaves in `drawing` only what drawing_duplicate_selected just copied, nothing selected. */
static void only_the_copy(VectorDrawing &drawing)
{
  std::vector<bool> others(drawing.points.size());
  for (size_t i = 0; i < drawing.points.size(); i++) {
    others[i] = !drawing.points[i].selected;
  }
  drawing_remove_points(drawing, others);
  for (MeshPoint &p : drawing.points) {
    p.selected = false;
  }
}

/* Copies what Shift D would of each drawing being edited, as its layer holding only that, and beside each how it
 * shows now (on this frame, bones and deforms included: "points" [x, y, radius], "curves" [in x, in y, out x, out y,
 * curvature] per curve point, in its layer's space) and where that layer is ("world"), for a paste without keys.
 * Its keys are kept with the mainline's out, whichever timeline is being edited. Returns how many shapes. */
/* `r_points`: how many points went, for a report that names points where no shape went (points copied on their own). */
static int shapes_copy(Context &C, int *r_points = nullptr)
{
  Document &doc = *C.document;
  std::map<uint64_t, VectorDrawing> pieces;
  std::vector<uint64_t> ids;
  json shown = json::array();
  int shapes = 0, points_copied = 0;
  for (Layer *layer : editable_layers(C)) {
    if (layer->type != LayerType::Vector) {
      continue;
    }
    VectorDrawing piece = layer_drawing(doc, *layer);
    VectorDrawing flat = piece;
    const std::vector<Transform2D> skins = layer_point_skins(doc, *layer);
    for (size_t i = 0; i < flat.points.size() && i < skins.size(); i++) {
      flat.points[i].pos = skins[i].apply(flat.points[i].pos);
    }
    for (Curve &curve : flat.curves) {
      for (CurvePoint &cp : curve.points) {
        if (size_t(cp.point) < skins.size()) {
          cp.handle_in = skins[size_t(cp.point)].apply_vector(cp.handle_in);
          cp.handle_out = skins[size_t(cp.point)].apply_vector(cp.handle_out);
        }
      }
    }
    if (!drawing_duplicate_selected(piece)) {
      continue;
    }
    drawing_duplicate_selected(flat);
    only_the_copy(piece);
    only_the_copy(flat);
    const bool in_action = !doc.action.empty() &&
                           (layer->id == doc.action_layer || layer_inside(doc, layer->id, doc.action_layer));
    if (in_action) {
      drawing_timeline_swap(piece, doc.action, "");
    }
    json points = json::array(), curves = json::array();
    for (const MeshPoint &p : flat.points) {
      points.push_back({p.pos.x, p.pos.y, p.radius});
    }
    for (const Curve &curve : flat.curves) {
      json row = json::array();
      for (const CurvePoint &cp : curve.points) {
        row.push_back({cp.handle_in.x, cp.handle_in.y, cp.handle_out.x, cp.handle_out.y, cp.curvature});
      }
      curves.push_back(std::move(row));
    }
    const Transform2D world = layer_world_transform(doc, layer->id);
    shown.push_back({{"world", {world.a, world.b, world.c, world.d, world.tx, world.ty}},
                     {"points", std::move(points)},
                     {"curves", std::move(curves)}});
    shapes += int(piece.shapes.size());
    points_copied += int(piece.points.size());
    ids.push_back(layer->id);
    pieces[layer->id] = std::move(piece);
  }
  if (ids.empty()) {
    return 0;
  }
  json root = layers_copy_json(doc, ids, &pieces);
  root["shapes"] = std::move(shown);
  clipboard_set(root.dump());
  if (r_points) {
    *r_points = shapes == 0 ? points_copied : 0;
  }
  return std::max(shapes, 1);
}

int shapes_copy_to_clipboard(Context &C)
{
  return shapes_copy(C);
}

/* `piece` with no keys, as it showed when copied: that pose is its setup. */
static void piece_as_shown(VectorDrawing &piece, const json &shown)
{
  drawing_channels(piece, [](auto &ch) { ch = {}; });
  const json &points = shown["points"];
  for (size_t i = 0; i < piece.points.size() && i < points.size(); i++) {
    MeshPoint &p = piece.points[i];
    p.pos = p.setup_pos = {points[i][0].get<float>(), points[i][1].get<float>()};
    p.transform = {};
    p.radius = points[i][2].get<float>();
  }
  const json &curves = shown["curves"];
  for (size_t c = 0; c < piece.curves.size() && c < curves.size(); c++) {
    for (size_t k = 0; k < piece.curves[c].points.size() && k < curves[c].size(); k++) {
      CurvePoint &cp = piece.curves[c].points[k];
      const json &row = curves[c][k];
      cp.handle_in = cp.setup_in = {row[0].get<float>(), row[1].get<float>()};
      cp.handle_out = cp.setup_out = {row[2].get<float>(), row[3].get<float>()};
      cp.change_in = cp.change_out = {};
      cp.curvature = row[4].get<float>();
    }
  }
}

/* `piece` carried by `to`, keys and all: a key holds a change from setup, so it takes the turn and scale only. A
 * handle's key is a turn and a length. */
void piece_transform(VectorDrawing &piece, const Transform2D &to)
{
  const float scale = std::sqrt(std::fabs(to.a * to.d - to.b * to.c));
  const auto keys_along = [&](Channel<float2> &ch) {
    const auto each = [&](std::vector<Key<float2>> &keys) {
      for (Key<float2> &k : keys) {
        k.value = to.apply_vector(k.value);
      }
    };
    each(ch.keys);
    for (auto &[name, keys] : ch.actions) {
      each(keys);
    }
  };
  const auto keys_scaled = [&](Channel<float2> &ch) {
    const auto each = [&](std::vector<Key<float2>> &keys) {
      for (Key<float2> &k : keys) {
        k.value.y *= scale;
      }
    };
    each(ch.keys);
    for (auto &[name, keys] : ch.actions) {
      each(keys);
    }
  };
  for (MeshPoint &p : piece.points) {
    p.pos = to.apply(p.pos);
    p.setup_pos = to.apply(p.setup_pos);
    p.transform = to.apply_vector(p.transform);
    keys_along(p.pos_keys);
  }
  for (Curve &curve : piece.curves) {
    for (CurvePoint &cp : curve.points) {
      cp.handle_in = to.apply_vector(cp.handle_in);
      cp.handle_out = to.apply_vector(cp.handle_out);
      cp.setup_in = to.apply_vector(cp.setup_in);
      cp.setup_out = to.apply_vector(cp.setup_out);
      cp.change_in.y *= scale;
      cp.change_out.y *= scale;
      keys_scaled(cp.handle_in_keys);
      keys_scaled(cp.handle_out_keys);
    }
  }
}

/* `piece` added to `drawing` on top, selected (its shapes named as they were, numbered only where `drawing` has the name
 * already; its points in the point groups `drawing` has of the same name). */
static void piece_append(VectorDrawing &drawing, const VectorDrawing &piece)
{
  const size_t first_point = drawing.points.size(), first_shape = drawing.shapes.size();
  /* New to this drawing: what its own drawing last keyed it with says nothing here (kept, each of this drawing's keyed
   * frames it misses read as a key deleted, and went from every channel). */
  VectorDrawing fresh = piece;
  drawing_channels(fresh, [](auto &ch) { ch.synced = false; });
  /* New ids, a sub shape going under the copy of its parent (drawing_shapes_copied): kept, not made again, or the
   * parents would name ids no shape has. */
  drawing_append_selected(drawing, fresh);
  for (size_t k = first_shape; k < drawing.shapes.size(); k++) {
    const std::string &name = piece.shapes[k - first_shape].name;
    std::string free_name = name;
    for (int n = 2; std::any_of(drawing.shapes.begin(), drawing.shapes.begin() + long(k),
                                [&](const Shape &s) { return s.name == free_name; });
         n++)
    {
      free_name = name + " " + std::to_string(n);
    }
    drawing.shapes[k].name = free_name;
  }
  drawing_ensure_ids(drawing);
  for (const PointGroup &group : piece.groups) {
    const auto own = std::find_if(drawing.groups.begin(), drawing.groups.end(),
                                  [&](const PointGroup &g) { return g.name == group.name; });
    if (own == drawing.groups.end()) {
      continue;
    }
    for (size_t k = 0; k < piece.points.size(); k++) {
      if (const auto it = group.weights.find(piece.points[k].id); it != group.weights.end()) {
        own->weights[drawing.points[first_point + k].id] = it->second;
      }
    }
  }
}

/* Keys of actions none of `owners` has dropped from `piece` (their names put in `r_skipped`); with `to_action`, the action
 * being edited swapped in. */
static void piece_actions_fit(VectorDrawing &piece, const std::set<std::string> &actions, const std::string &to_action,
                              std::set<std::string> &r_skipped)
{
  drawing_channels(piece, [&](auto &ch) {
    std::vector<std::string> gone;
    for (const auto &[name, keys] : ch.actions) {
      if (!name.empty() && !actions.count(name)) {
        gone.push_back(name);
      }
    }
    for (const std::string &name : gone) {
      ch.actions.erase(name);
      r_skipped.insert(name);
    }
  });
  if (!to_action.empty()) {
    drawing_timeline_swap(piece, "", to_action);
  }
}

/* The action lines layer `id` has (what its keys can go on), and the action being edited when it is in it. */
static std::set<std::string> layer_action_lines(Document &doc, uint64_t id, std::string *r_editing)
{
  std::set<std::string> actions;
  for (const Layer *owner : action_owners(doc, id)) {
    actions.insert(owner->actions.begin(), owner->actions.end());
    if (!doc.action.empty() && owner->id == doc.action_layer && r_editing) {
      *r_editing = doc.action;
    }
  }
  return actions;
}

static std::string skipped_keys_text(const std::set<std::string> &skipped)
{
  if (skipped.empty()) {
    return "";
  }
  std::string text = ". Left out the keys of ";
  for (const std::string &name : skipped) {
    text += (name == *skipped.begin() ? "" : ", ") + name;
  }
  return text + ": this layer isn't in those actions";
}

/* P > a layer: what Separate would move (the runs of selected points and the shapes they cover) goes into drawing
 * `target`, on top and selected, from every other drawing being edited, as Grease Pencil's Move to Layer. They keep
 * their look (carried from their layer's place to the target's), their keys (those of actions the target has no part in
 * dropped) and their weights while the target follows the same bone layer; under other bones they're weighed as new
 * points. The target becomes the active layer. */
static OpStatus move_to_layer(Context &C)
{
  Document &doc = *C.document;
  Layer *target = layer_by_name_or_id(doc, op_arg(C, "target"));
  if (!target || target->type != LayerType::Vector || target->is_reference() || target->is_gradient()) {
    report(ReportType::Warning, target && target->is_reference()
                                    ? "A copy (reference layer) can't get new shapes: pick a drawing layer to move into"
                                : target && target->is_gradient()
                                    ? "A gradient's points are its stops: pick a drawing layer to move into"
                                    : "Pick a drawing layer to move the selection into");
    return OpStatus::Cancelled;
  }
  /* What goes, worked out before anything changes. */
  std::vector<std::pair<uint64_t, VectorDrawing>> pieces;
  for (Layer *layer : editable_layers(C)) {
    /* A gradient's stops stay with it (taken, they'd be put back: a copy). */
    if (layer->type != LayerType::Vector || layer->is_reference() || layer->is_gradient() || layer->id == target->id) {
      continue;
    }
    VectorDrawing piece = layer->drawing;
    if (drawing_duplicate_selected(piece)) {
      only_the_copy(piece);
      pieces.emplace_back(layer->id, std::move(piece));
    }
  }
  if (pieces.empty()) {
    report(ReportType::Warning, "Select points in another drawing to "
                                "move into " + target->name);
    return OpStatus::Cancelled;
  }
  animation_record(doc);
  std::string target_action;
  const std::set<std::string> target_actions = layer_action_lines(doc, target->id, &target_action);
  const Layer *target_bones = layer_armature(doc, target->id);
  const Transform2D here = layer_world_transform(doc, target->id).inverted();
  VectorDrawing &drawing = target->drawing;
  const size_t had_points = drawing.points.size();
  std::set<std::string> skipped;
  int shapes = 0;
  /* The one bone moving a drawing as a whole (Parent Bone, a group's above it first), else 0. */
  const auto whole_bone = [&](const Layer &l) -> uint64_t {
    if (const Layer *group = layer_binding_group(doc, l.id); group && group->id != l.id) {
      return group->parent_bone;
    }
    return l.parent_bone && !(l.is_reference() && l.reference.match_original) ? l.parent_bone : 0;
  };
  for (auto &[id, piece] : pieces) {
    Layer *source = layer_find(doc, id);
    /* The source loses it, as with Separate. */
    drawing_remove_separated(source->drawing);
    for (MeshPoint &p : source->drawing.points) {
      p.selected = false;
    }
    layer_touch(*source);
    std::string source_action;
    layer_action_lines(doc, id, &source_action);
    if (!source_action.empty()) {
      drawing_timeline_swap(piece, source_action, "");
    }
    piece_actions_fit(piece, target_actions, target_action, skipped);
    /* Under other bones its weights mean nothing: weighed as new points are. */
    if (layer_armature(doc, id) != target_bones) {
      for (MeshPoint &p : piece.points) {
        p.weights.clear();
      }
    }
    else if (!source->armature_modifier() && !layer_binding_group(doc, id)) {
      /* No bones moved it there (its weights only kept): none do here. */
      for (MeshPoint &p : piece.points) {
        p.weights = {{0, 0.0f}};
      }
    }
    else if (const uint64_t bone = whole_bone(*source); bone && !whole_bone(*target)) {
      /* Moved by one bone there (Parent Bone, its own or a group's), not by its weights: here all of it is on that
       * bone, so it moves as it did. */
      for (MeshPoint &p : piece.points) {
        p.weights = {BoneWeight{bone, 1.0f}};
      }
    }
    piece_transform(piece, here * layer_world_transform(doc, id));
    piece_append(drawing, piece);
    shapes += int(piece.shapes.size());
  }
  for (size_t i = 0; i < drawing.points.size(); i++) {
    drawing.points[i].selected = i >= had_points;
  }
  layer_touch(*target);
  doc.active_layer = target->id;
  target->selected = false;
  animation_evaluate(doc, doc.frame_current);
  const size_t moved_points = drawing.points.size() - had_points;
  const std::string what = shapes > 0 ? std::to_string(shapes) + (shapes == 1 ? " shape" : " shapes")
                                      : std::to_string(moved_points) + (moved_points == 1 ? " point" : " points");
  report(ReportType::Info, "Moved " + what + " into " + target->name + skipped_keys_text(skipped));
  if (C.wm) {
    std::vector<uint64_t> &recent = C.wm->move_to_layer_recent;
    std::erase(recent, target->id);
    recent.insert(recent.begin(), target->id);
    recent.resize(std::min<size_t>(recent.size(), 8));
  }
  return OpStatus::Finished;
}

/* Pastes copied shapes into the active drawing, on top, and selects them. */
static OpStatus shapes_paste(Context &C, const json &root)
{
  Document &doc = *C.document;
  Layer *target = document_active_layer(doc);
  if (!target || target->type != LayerType::Vector || target->is_reference()) {
    report(ReportType::Warning, target && target->is_reference() ? "A copy (reference layer) can't get new shapes: pick a "
                                                                   "drawing layer to paste into"
                                                                 : "Pick a drawing layer to paste shapes into");
    return OpStatus::Cancelled;
  }
  /* A fix being edited on a frame it blends nothing on: its drawings' points stay as they are (as G has it). */
  if (const std::string locked = bone_fix_points_locked(doc);
      !locked.empty() && layer_inside(doc, target->id, doc.action_layer))
  {
    report_banner(ReportType::Warning, locked);
    return OpStatus::Cancelled;
  }
  Document mini;
  if (!clipboard_document(root, mini)) {
    return OpStatus::Cancelled;
  }
  const bool keyframes = op_arg_bool(C, "keyframes");
  const bool keep_place = !op_has_arg(C, "keep_look") || op_arg_bool(C, "keep_look");
  op_arg_used(C, "keyframes", keyframes ? "1" : "0");
  op_arg_used(C, "keep_look", keep_place ? "1" : "0");
  animation_record(doc);

  std::map<std::string, uint64_t> dest_bones;
  if (const Layer *armature = layer_armature(doc, target->id)) {
    for (const Bone &b : armature->bones) {
      dest_bones[b.name] = b.id;
    }
  }
  std::string editing_action;
  const std::set<std::string> dest_actions = layer_action_lines(doc, target->id, &editing_action);
  const std::map<uint64_t, uint64_t> material_map = clipboard_materials(doc, mini);
  const json wrapped = root.value("wrapped", json::array());
  const json &shown = root["shapes"];
  const Transform2D here = layer_world_transform(doc, target->id).inverted();
  std::set<std::string> skipped;
  const size_t had_points = target->drawing.points.size();
  int shapes = 0;

  for (size_t i = 0; i < mini.layers.size() && i < shown.size(); i++) {
    Layer &top = mini.layers[i];
    const bool held = i < wrapped.size() && wrapped[i].is_boolean() && wrapped[i].get<bool>() && top.is_bone_layer() &&
                      top.children.size() == 1;
    VectorDrawing piece = std::move((held ? top.children.front() : top).drawing);
    if (keyframes) {
      /* Keys of actions this layer has no part in have nowhere to go. */
      piece_actions_fit(piece, dest_actions, editing_action, skipped);
    }
    else {
      piece_as_shown(piece, shown[i]);
    }
    if (keep_place) {
      const json &w = shown[i]["world"];
      Transform2D world;
      world.a = w[0].get<float>();
      world.b = w[1].get<float>();
      world.c = w[2].get<float>();
      world.d = w[3].get<float>();
      world.tx = w[4].get<float>();
      world.ty = w[5].get<float>();
      piece_transform(piece, here * world);
    }
    /* Weights find this layer's bones by name, as a pasted layer's do; a point left with none is a new point. */
    std::map<uint64_t, uint64_t> bone_map;
    if (held) {
      for (const Bone &b : top.bones) {
        const auto it = dest_bones.find(b.name);
        bone_map[b.id] = it != dest_bones.end() ? it->second : 0;
      }
    }
    for (MeshPoint &p : piece.points) {
      std::vector<BoneWeight> kept;
      for (BoneWeight w : p.weights) {
        if (const auto it = bone_map.find(w.bone); it != bone_map.end() && it->second) {
          w.bone = it->second;
          kept.push_back(w);
        }
      }
      p.weights = std::move(kept);
    }
    for (Shape &s : piece.shapes) {
      const auto it = material_map.find(s.material);
      s.material = s.material && it != material_map.end() ? it->second : 0;
    }
    piece_append(target->drawing, piece);
    shapes += int(piece.shapes.size());
  }
  VectorDrawing &drawing = target->drawing;
  if (drawing.points.size() == had_points) {
    report(ReportType::Warning, "Nothing to paste: copy shapes with Ctrl C over the viewport first");
    return OpStatus::Cancelled;
  }
  layer_touch(*target);
  /* Off the setup frame, under what moves the layer there: stored so that it shows where it was copied from. */
  if (keep_place && !keyframes && doc.frame_current != 0) {
    const std::vector<Transform2D> skins = layer_point_skins(doc, *target);
    for (size_t i = had_points; i < drawing.points.size() && i < skins.size(); i++) {
      MeshPoint &p = drawing.points[i];
      p.pos = p.setup_pos = skins[i].inverted().apply(p.pos);
    }
    for (Curve &curve : drawing.curves) {
      for (CurvePoint &cp : curve.points) {
        if (size_t(cp.point) >= had_points && size_t(cp.point) < skins.size()) {
          const Transform2D back = skins[size_t(cp.point)].inverted();
          cp.handle_in = cp.setup_in = back.apply_vector(cp.handle_in);
          cp.handle_out = cp.setup_out = back.apply_vector(cp.handle_out);
        }
      }
    }
  }
  for (size_t i = 0; i < drawing.points.size(); i++) {
    drawing.points[i].selected = i >= had_points;
  }
  layer_touch(*target);
  /* Keys brought along say where the points are on this frame, not the frame they were copied on. */
  if (keyframes) {
    animation_evaluate(doc, doc.frame_current);
  }
  report(ReportType::Info, "Pasted " + std::to_string(std::max(shapes, 1)) + (shapes == 1 ? " shape" : " shapes") +
                               " into " + target->name + skipped_keys_text(skipped));
  C.undo_name = "Paste Shapes";
  return OpStatus::Finished;
}

void layer_clipboard_operators_register()
{
  {
    OperatorType ot;
    ot.idname = "mesh.move_to_layer";
    ot.name = "Move to Layer";
    ot.description = "Move the selected points and shapes into another drawing (P)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) {
      if (!C.document) {
        return false;
      }
      for (const Layer *layer : editable_layers(C)) {
        for (const MeshPoint &p : layer->drawing.points) {
          if (p.selected) {
            return true;
          }
        }
      }
      return false;
    };
    ot.exec = move_to_layer;
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "mesh.copy";
    ot.name = "Copy Shapes";
    ot.description = "Copy the selected shapes and line pieces (Ctrl C)";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) {
      if (!C.document) {
        return false;
      }
      const std::vector<Layer *> editing = editable_layers(C);
      return std::any_of(editing.begin(), editing.end(), [](const Layer *l) { return l->type == LayerType::Vector; });
    };
    ot.exec = [](Context &C) {
      int points = 0;
      const int shapes = shapes_copy(C, &points);
      if (shapes == 0) {
        report(ReportType::Warning, "Select points to copy");
        return OpStatus::Cancelled;
      }
      if (points > 0) {
        report(ReportType::Info, "Copied " + std::to_string(points) + (points == 1 ? " point" : " points"));
      }
      else {
        report(ReportType::Info, "Copied " + std::to_string(shapes) + (shapes == 1 ? " shape" : " shapes"));
      }
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "mesh.paste";
    ot.name = "Paste Shapes";
    ot.description = "Paste copied shapes into the active drawing (Ctrl V)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    const auto for_shapes = [](const OpArgs &args) {
      const auto it = args.find("shapes");
      return it != args.end() && it->second == "1";
    };
    OpProperty keep_place = op_bool_property(
        "keep_look", "Keep Look",
        "Keep where they looked when copied; off: same numbers in this layer",
        "1");
    OpProperty keyframes = op_bool_property(
        "keyframes", "Keyframes",
        "Paste their keys too; off, their copied look becomes the setup",
        "0");
    keep_place.visible = for_shapes;
    keyframes.visible = for_shapes;
    ot.props = {std::move(keep_place), std::move(keyframes)};
    ot.exec = [](Context &C) {
      const json root = json::parse(clipboard_get(), nullptr, false);
      if (!root.is_discarded() && root.is_object() && root.contains("shapes")) {
        op_arg_used(C, "shapes", "1");
        return shapes_paste(C, root);
      }
      /* A pose copied off the setup frame with no shapes pastes as one (Paste Pose says why it can't on frame 0). */
      if (!root.is_discarded() && root.is_object() && root.contains(POSE_CLIPBOARD_KEY)) {
        return operator_call(C, "pose.paste");
      }
      return operator_call(C, "layer.paste");
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "layer.copy";
    ot.name = "Copy Layers";
    ot.description = "Copy the active and picked layers (Ctrl C over the Layers editor)";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = [](Context &C) { return C.document && document_active_layer(*C.document); };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const std::vector<uint64_t> ids = picked_layers(doc);
      if (ids.empty()) {
        return OpStatus::Cancelled;
      }
      /* Copied as on the mainline: the open action's keys away under its name, as the file keeps them. */
      std::optional<Document> mainline;
      if (!doc.action.empty()) {
        mainline.emplace(doc);
        document_set_action(*mainline, 0, "");
      }
      clipboard_set(layers_copy_json(mainline ? *mainline : doc, ids).dump());
      report(ReportType::Info, ids.size() == 1 ? "Copied " + layer_find(doc, ids.front())->name
                                               : "Copied " + std::to_string(ids.size()) + " layers");
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "layer.paste";
    ot.name = "Paste Layers";
    ot.description = "Paste copied layers above the active layer (Ctrl V over the Layers editor)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      animation_record(doc);
      /* Pasted on the mainline, where the copies' keys belong (into the open action's bone layer too). */
      bool refused = false;
      const std::map<uint64_t, uint64_t> clipped = layer_clip_bases(doc);
      const std::vector<uint64_t> pasted = on_mainline_while(doc, [&] {
        std::vector<uint64_t> ids = layers_paste_text(doc, clipboard_get(), &refused);
        /* Evaluated before the action is opened again, which records first: a pasted reference's values as the clipboard
         * left them would read as edits of its own and take over what it shows of its original. */
        if (!ids.empty()) {
          animation_evaluate(doc, doc.frame_current);
        }
        return ids;
      });
      if (refused) {
        return OpStatus::Cancelled;
      }
      if (pasted.empty()) {
        report(ReportType::Warning, "Nothing to paste: copy layers with Ctrl C over the Layers editor first");
        return OpStatus::Cancelled;
      }
      /* The copies come from the clipboard's text, which keeps no channel's last value: evaluated here, as a frame
       * change would, their points are where their keys put them on this frame and none counts as new (taking its
       * animated neighbours' motion as a point just drawn does). */
      layers_clip_join(doc, pasted, clipped);
      animation_evaluate(doc, doc.frame_current);
      for (const Layer *l : document_layers_flat(doc)) {
        layer_find(doc, l->id)->selected = false;
      }
      for (const uint64_t id : pasted) {
        layer_find(doc, id)->selected = id != pasted.front();
      }
      doc.active_layer = pasted.front();
      C.undo_name = pasted.size() == 1 ? "Paste " + layer_find(doc, pasted.front())->name
                                       : "Paste " + std::to_string(pasted.size()) + " Layers";
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
}

}  // namespace oanim
