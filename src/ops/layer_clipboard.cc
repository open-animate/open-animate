/* Copy and paste layers (Ctrl C and Ctrl V over the Layers editor), between files too: the copied
 * layers travel as a small document's JSON on the system clipboard, so they paste into another
 * file, or another Open Animate. Shapes copied over the viewport travel the same way, as their layers
 * holding only those shapes, so pasted over the Layers editor they make a new layer. */

#include <optional>
#include <SDL3/SDL.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <functional>
#include <map>
#include <set>

#include <nlohmann/json.hpp>

#include "anim/animation.hh"
#include "anim/bone_curve.hh"
#include "anim/joint_patch.hh"
#include "anim/reference.hh"
#include "anim/frame_by_frame.hh"
#include "anim/frame_convert.hh"
#include "anim/deform.hh"
#include "anim/draw_order.hh"
#include "anim/drivers.hh"
#include "anim/switch.hh"
#include "core/log.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "data/material.hh"
#include "data/media_layer.hh"
#include "io/oanim_file.hh"
#include "anim/edit_frame_zero.hh"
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
 * layers outside the copy that masks and Draw Order name, "switch_links": what its switches linked by name were linked
 * with}. `doc` is a copy of the document: they are let go of in it. `pieces` (optional): each layer holds only
 * this, by its id, and nothing inside it. */
static json layers_copy_json(Document &doc, const std::vector<uint64_t> &ids,
                             const std::map<uint64_t, VectorDrawing> *pieces = nullptr)
{
  Document mini;
  mini.next_layer_id = doc.next_layer_id;
  mini.fps = doc.fps;
  std::set<uint64_t> inside;
  std::vector<RasterTilePtr> raster;
  for (const uint64_t id : ids) {
    tree_walk(*layer_find(doc, id), [&](Layer &l) {
      inside.insert(l.id);
      for (const auto &[key, tile] : l.raster.tiles) {
        raster.push_back(tile);
      }
      for (const FrameDrawing &d : l.frame_drawings) {
        for (const auto &[key, tile] : d.raster ? d.raster->tiles : std::map<int64_t, RasterTilePtr>()) {
          raster.push_back(tile);
        }
      }
    });
  }
  /* Raster tiles go as their serials: kept so they paste into another file too. */
  raster_tiles_hold(std::move(raster));
  /* Switches linked by name go with the picks they show, and what they were linked with (`doc` is a copy). */
  json links = json::object();
  if (!pieces) {
    /* (All of a group in one of the layers, a character with its views' mouths: they go linked as they are.) */
    std::set<uint64_t> leaving = inside;
    for (const SwitchLink &link : doc.switch_links) {
      const std::vector<Layer *> members = switch_link_members(doc, link.id);
      if (members.size() > 1 && std::any_of(ids.begin(), ids.end(), [&](uint64_t root) {
            return std::all_of(members.begin(), members.end(), [&](const Layer *m) { return layer_inside(doc, m->id, root); });
          }))
      {
        mini.switch_links.push_back(link);
        for (const Layer *m : members) {
          leaving.erase(m->id);
        }
      }
    }
    for (const auto &[id, was] : switches_leave_links(doc, leaving)) {
      json members = json::object();
      for (const auto &[member, name] : was.members) {
        members[std::to_string(member)] = name;
      }
      json names = json::object();
      for (const auto &[number, name] : was.names) {
        names[std::to_string(number)] = name;
      }
      links[std::to_string(id)] = {{"link", was.link}, {"members", members}, {"names", names}, {"lead", was.lead}};
    }
  }
  /* A reference whose original stays behind pastes as what it shows: broken where it is, as Break Reference does. */
  if (!pieces) {
    std::vector<uint64_t> left;
    for (const Layer *l : document_layers_flat(doc)) {
      if (l->is_reference() && inside.count(l->id) && !inside.count(l->reference_source)) {
        left.push_back(l->id);
      }
    }
    if (!left.empty()) {
      references_break(doc, left);
      /* (Which may have given a Joint Patch a shape of its own.) */
      mini.next_layer_id = doc.next_layer_id;
      animation_strip_action_bones(doc);
      /* (What no bones moved goes as that, as it is once broken in the document: pasted, it would be weighed as new.) */
      document_weight_new_points(doc);
    }
  }
  json wrapped = json::array(), external = json::object();
  std::set<uint64_t> materials;
  for (const uint64_t id : ids) {
    Layer copy = *layer_find(doc, id);
    if (pieces) {
      copy.children.clear();
      copy.drawing = pieces->at(id);
      /* (A Frame by Frame layer's drawings and timing stay: only what was picked goes.) */
      frames_forget(copy);
      copy.reference_source = 0;
      copy.reference = {};
    }
    tree_walk(copy, [&](Layer &l) {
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
      const auto materials_of = [&](const VectorDrawing &drawing) {
        for (const Shape &s : drawing.shapes) {
          if (s.material) {
            materials.insert(s.material);
          }
        }
      };
      materials_of(l.drawing);
      for (const FrameDrawing &d : l.frame_drawings) {
        if (d.vector && d.id != l.frame_loaded) {
          materials_of(*d.vector);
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
  /* So do Joint Patches. */
  for (const JointPatch &p : doc.joint_patches) {
    if (inside.count(p.a) && inside.count(p.b)) {
      mini.joint_patches.push_back(p);
    }
  }
  /* The one active when copied is active when pasted. */
  mini.active_layer = std::count(ids.begin(), ids.end(), doc.active_layer) ? doc.active_layer : ids.front();
  json root;
  root[CLIPBOARD_KEY] = 1;
  root["wrapped"] = wrapped;
  root["external"] = external;
  if (!links.empty()) {
    root["switch_links"] = links;
  }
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
  if (!oanim_document_from_json(root["document"].dump(-1, ' ', false, json::error_handler_t::replace), mini, &error)) {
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
  /* Image sequences keep the image they start on: where they start is kept in seconds of the copied project's rate. */
  media_fps_changed(mini, std::exchange(mini.fps, doc.fps));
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

  /* As Move to Group refuses: a bone layer pasted inside one with an action of the same name (or around one) would mix
   * their keys. Before anything of the paste is in the document. */
  for (size_t i = 0; i < mini.layers.size(); i++) {
    const Layer &top = mini.layers[i];
    const bool held = i < wrapped.size() && wrapped[i].is_boolean() && wrapped[i].get<bool>() && top.is_bone_layer() &&
                      top.children.size() == 1;
    Layer moved = held ? top.children.front() : top;
    moved.id = 0;
    if (!action_names_clear_for_move(doc, moved, container_owner)) {
      if (r_refused) {
        *r_refused = true;
      }
      return {};
    }
  }

  /* A global masking area is this project's one of its number and name (as this one has it, once all is in place); any
   * other, of a project that numbered its own the same, gets a number of its own. */
  std::vector<MaskStep> areas_here;
  {
    const std::vector<MaskAreaName> here = mask_areas(doc);
    uint64_t next = 1;
    for (const MaskAreaName &a : here) {
      next = std::max(next, a.id + 1);
    }
    std::map<uint64_t, uint64_t> numbers;
    for (const MaskAreaName &a : mask_areas(mini)) {
      const auto same = std::find_if(here.begin(), here.end(), [&](const MaskAreaName &h) { return h.id == a.id; });
      const bool joins = same != here.end() && same->name == a.name;
      if (joins) {
        areas_here.push_back(*mask_area_find(doc, a.id));
      }
      numbers[a.id] = joins ? a.id : next++;
    }
    for (const Layer *found : document_layers_flat(mini)) {
      for (LayerMask &card : layer_find(mini, found->id)->masks) {
        for (MaskStep &s : card.steps) {
          s.global = s.global ? numbers[s.global] : 0;
        }
      }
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
      const auto rebound = [&](VectorDrawing &drawing) {
        for (MeshPoint &p : drawing.points) {
          std::vector<BoneWeight> kept;
          for (BoneWeight w : p.weights) {
            if (const auto it = bone_map.find(w.bone); it != bone_map.end() && it->second) {
              w.bone = it->second;
              kept.push_back(w);
            }
          }
          p.weights = std::move(kept);
        }
      };
      rebound(l.drawing);
      frame_drawings_each(l, rebound);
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
      const auto materials = [&](VectorDrawing &drawing) {
        for (Shape &s : drawing.shapes) {
          if (s.material) {
            const auto it = material_map.find(s.material);
            s.material = it != material_map.end() ? it->second : 0;
          }
        }
      };
      materials(l.drawing);
      frame_drawings_each(l, materials);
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
    /* Draw Order keys' layers, by their frames, and those in actions. */
    /* By frame. What frame 0's key names at rest is the layer's own (`order`). */
    std::map<int, std::string> order_keys;
    std::map<std::string, std::map<int, std::string>> order_actions;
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
      const auto set_aside = [&](std::vector<Key<float>> &keys, const auto &names) {
        const auto one = [&](float &value, int frame) {
          if (value != 0.0f && !copied.count(uint64_t(std::fabs(value)))) {
            if (const auto e = external.find(uint64_t(std::fabs(value))); e != external.end()) {
              names()[frame] = (value < 0.0f ? "-" : "+") + e->second;
            }
            value = 0.0f;
          }
        };
        for (Key<float> &k : keys) {
          one(k.value, k.frame);
        }
      };
      set_aside(l.draw_order_keys.keys, [&]() -> auto & { return outside[l.id].order_keys; });
      for (auto &[action, keys] : l.draw_order_keys.actions.writable()) {
        /* (Not left to the tags below: a key's number is a float, which would hold them all alike.) */
        set_aside(keys, [&]() -> auto & { return outside[l.id].order_actions[action]; });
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

  /* Switches' keys naming a child that is gone go on naming none: a number no layer has, or will have, in place of one
   * that could be another layer's here. Held meanwhile as one far past any layer's, which floats still hold exactly. */
  std::map<uint64_t, uint64_t> gone_held, gone_now;
  for (Layer &item : items) {
    std::set<uint64_t> named;
    tree_walk(item, [&](Layer &l) { switch_ids(l, named); });
    for (const uint64_t id : named) {
      if (!copied.count(id) && !gone_held.count(id)) {
        const uint64_t held = uint64_t(gone_held.size() + 1) << 40;
        gone_held[id] = held;
        gone_now[held] = doc.next_layer_id++;
      }
    }
    tree_walk(item, [&](Layer &l) { switch_remap(l, gone_held); });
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
  /* Those linked by name all together have a group of their own here, numbered as this document's go on. */
  std::vector<SwitchLink> groups = std::move(mini.switch_links);
  for (SwitchLink &group : groups) {
    const uint64_t was = group.id;
    group.id = doc.next_switch_link++;
    tree_walk(bundle, [&](Layer &l) {
      if (l.is_switch() && l.switch_link == was) {
        l.switch_link = group.id;
      }
    });
  }
  Layer copies = layer_copy_with_new_ids(doc, bundle, &remap);
  tree_walk(copies, [&](Layer &l) { switch_remap(l, gone_now); });
  /* What switches among them were linked by name with, by their new ids. */
  std::map<uint64_t, SwitchLinkWas> links;
  if (const auto it = root.find("switch_links"); it != root.end() && it->is_object()) {
    for (const auto &[key, was] : it->items()) {
      const auto now = remap.find(std::strtoull(key.c_str(), nullptr, 10));
      if (now == remap.end() || !was.is_object() || !was.contains("link") || !was["link"].is_number_unsigned() ||
          !was.contains("members") || !was["members"].is_object())
      {
        continue;
      }
      SwitchLinkWas &link = links[now->second];
      link.link = was["link"].get<uint64_t>();
      const auto by_id = [](const json &from, std::map<uint64_t, std::string> &r_names) {
        for (const auto &[number, name] : from.items()) {
          if (name.is_string()) {
            r_names[std::strtoull(number.c_str(), nullptr, 10)] = name.get<std::string>();
          }
        }
      };
      by_id(was["members"], link.members);
      by_id(was.value("names", json::object()), link.names);
      if (const auto lead = was.find("lead"); lead != was.end() && lead->is_number_unsigned()) {
        link.lead = lead->get<uint64_t>();
      }
    }
  }
  for (Layer &copy : copies.children) {
    /* These keep their names, and their drawings theirs: it is by them that they are linked. (One pasted by itself is
     * told from the one it is a copy of.) */
    std::set<uint64_t> linked;
    tree_walk(copy, [&](Layer &l) {
      if (links.count(l.id) || (l.is_switch() && l.switch_link)) {
        if (l.id != copy.id) {
          linked.insert(l.id);
        }
        switch_link_named(l, linked);
      }
    });
    tree_walk(copy, [&](Layer &l) {
      if (taken.count(l.name) && !linked.count(l.id)) {
        l.name = document_layer_unique_name(doc, l.name);
      }
      taken.insert(l.name);
    });
    pasted.push_back(copy.id);
    container->insert(container->begin() + index++, std::move(copy));
  }
  /* Those linked with each other where they come from, with none of their group here: linked with each other again. */
  std::map<uint64_t, std::vector<Layer *>> alone;
  for (const auto &[id, was] : links) {
    Layer *sw = layer_find(doc, id);
    if (sw && !switch_link_rejoin(doc, *sw, was)) {
      alone[was.link].push_back(sw);
    }
  }
  for (auto &[link, members] : alone) {
    /* The one that held their keys first, to hold them again: old picks of another's own in an action rest, as they did. */
    std::stable_partition(members.begin(), members.end(), [&](const Layer *m) {
      const auto lead = remap.find(links[m->id].lead);
      return lead != remap.end() && lead->second == m->id;
    });
    switch_link_create(doc, members, nullptr, nullptr);
  }
  for (SwitchLink &group : groups) {
    const auto lead = remap.find(group.lead);
    group.lead = lead != remap.end() ? lead->second : 0;
    doc.switch_links.push_back(std::move(group));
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
    const auto order_found = [&](std::vector<Key<float>> &keys, const std::map<int, std::string> &names) {
      const auto one = [&](float &value, int frame) {
        if (const auto named = names.find(frame); named != names.end()) {
          if (const uint64_t found = by_name(named->second.substr(1))) {
            value = named->second[0] == '-' ? -float(found) : float(found);
          }
        }
      };
      for (Key<float> &k : keys) {
        one(k.value, k.frame);
      }
    };
    order_found(l->draw_order_keys.keys, set_aside.order_keys);
    for (const auto &[action, names] : set_aside.order_actions) {
      order_found(l->draw_order_keys.actions[action], names);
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
  for (const MaskStep &area : areas_here) {
    mask_area_sync(doc, area);
  }
  /* Joint Patches that came along join the copies. */
  std::map<uint64_t, uint64_t> patched;
  for (JointPatch patch : mini.joint_patches) {
    const auto a = remap.find(patch.a), b = remap.find(patch.b);
    if (a != remap.end() && b != remap.end()) {
      const uint64_t was = patch.id;
      patch.id = doc.next_joint_patch++;
      patch.a = a->second;
      patch.b = b->second;
      /* (One left behind: its id is none of this document's.) */
      const auto shape = remap.find(patch.shape);
      patch.shape = shape != remap.end() ? shape->second : 0;
      doc.joint_patches.push_back(patch);
      patched[was] = patch.id;
    }
  }
  for (const auto &[was, now] : remap) {
    if (Layer *l = layer_find(doc, now)) {
      joint_settings_renumber(*l, patched);
    }
  }
  /* Drivers that came along drive the copies. */
  for (Driver d : mini.drivers) {
    const auto map = [&](DriverRef &ref) {
      const auto it = remap.find(ref.layer);
      ref.layer = it != remap.end() ? it->second : 0;
      ref.bone = ref.item = ref.part = 0;
      return ref.layer != 0;
    };
    bool ok = map(d.target);
    joint_path_renumber(d.target.path, patched);
    for (DriverVar &v : d.vars) {
      ok &= map(v.source);
      joint_path_renumber(v.source.path, patched);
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
    shape_each_color(shape, [&](ColorKeys &keys, Color & /*color*/, bool /*fill*/) {
      std::for_each(keys.begin(), keys.end(), f);
    });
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
/* The one bone moving a drawing as a whole (Parent Bone, a group's above it first), else 0. */
static uint64_t whole_bone(const Document &doc, const Layer &l)
{
  if (const Layer *group = layer_binding_group(doc, l.id); group && group->id != l.id) {
    return group->parent_bone;
  }
  return l.parent_bone && !(l.is_reference() && l.reference.match_original) ? l.parent_bone : 0;
}

/* Whether what `t` moves is squashed flat by it: it can't be undone. */
static bool flat(const Transform2D &t)
{
  return std::fabs(t.a * t.d - t.b * t.c) < 1e-9f;
}

/* How the one bone a drawing hangs from moves what is in it (`piece`, in its space), where that isn't in the drawing's place in
 * the scene (layer_world_transform). None for one its points' weights or a bone's curve bend, or that is squashed flat. */
static std::optional<Transform2D> moved_whole_by(const Document &doc, const Layer &layer, const VectorDrawing &piece)
{
  const Layer &by_bone = layer_bone_binder(doc, layer);
  if (piece.points.empty() || by_bone.parent_bone == 0 || layer_bends_along_curve(doc, by_bone)) {
    return std::nullopt;
  }
  Layer holds = layer;
  holds.drawing = piece;
  const Transform2D by = layer_point_skins_bones_some(doc, holds, {0}).front();
  return flat(by) ? std::nullopt : std::optional<Transform2D>(by);
}

/* Artwork can't go into or out of a layer squashed flat as it shows (a card seen edge-on): it would all end in one line. */
static bool flat_refused(const Document &doc, const Layer &layer)
{
  const Transform2D world = layer_world_transform(doc, layer.id);
  /* (Set against its longer side: a small layer isn't a flat one.) */
  const float size = world.a * world.a + world.b * world.b + world.c * world.c + world.d * world.d;
  if (std::fabs(world.a * world.d - world.b * world.c) > 1e-6f * size) {
    return false;
  }
  report_banner(ReportType::Warning, layer.name + " is squashed flat on this frame: go to one where it shows its face, or to frame 0");
  return true;
}

/* `r_points`: how many points went, for a report that names points where no shape went (points copied on their own). */
static int shapes_copy(Context &C, int *r_points = nullptr)
{
  Document &doc = *C.document;
  std::map<uint64_t, VectorDrawing> pieces;
  std::vector<uint64_t> ids;
  json shown = json::array();
  int shapes = 0, points_copied = 0;
  /* Copied without what action bones add on this frame, which isn't theirs. */
  std::optional<Document> stripped;
  if (doc.action_bones_applied) {
    stripped.emplace(doc);
    animation_strip_action_bones(*stripped);
  }
  Document &plain = stripped ? *stripped : doc;
  for (Layer *layer : editable_layers(C)) {
    if (layer->type != LayerType::Vector) {
      continue;
    }
    VectorDrawing piece = layer_drawing(plain, *layer_find(plain, layer->id));
    if (!drawing_duplicate_selected(piece)) {
      continue;
    }
    only_the_copy(piece);
    VectorDrawing flat = drawing_drawn(doc, *layer);
    drawing_duplicate_selected(flat);
    only_the_copy(flat);
    for (Curve &curve : flat.curves) {
      if (!curve.closed) {
        /* (Past a line's open end there is nothing to fit.) */
        curve.points.front().wire_fit_in = curve.points.back().wire_fit_out = {};
      }
      for (CurvePoint &cp : curve.points) {
        cp.handle_in = cp.handle_in + cp.wire_fit_in;
        cp.handle_out = cp.handle_out + cp.wire_fit_out;
      }
    }
    /* Whether nothing moved its points from where they are stored. */
    bool as_stored = true;
    for (size_t i = 0; i < piece.points.size() && i < flat.points.size(); i++) {
      as_stored = as_stored && distance(piece.points[i].pos, flat.points[i].pos) < 1e-5f;
    }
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
    const Transform2D world = layer_world_transform(doc, layer->id), rest = layer_setup_world_transform(doc, layer->id);
    /* How its bones move it, for a paste with keys into a drawing they move another way (move_to_layer's `rests`). */
    const Layer *armature = layer_armature(doc, layer->id);
    const Bone *by = armature ? bone_find(*armature, whole_bone(doc, *layer)) : nullptr;
    const std::optional<Transform2D> whole = moved_whole_by(doc, *layer, piece);
    shown.push_back({{"world", {world.a, world.b, world.c, world.d, world.tx, world.ty}},
                     {"rest_world", {rest.a, rest.b, rest.c, rest.d, rest.tx, rest.ty}},
                     {"armature", armature ? armature->name : std::string()},
                     {"moved_whole", layer_moved_whole(doc, *layer)},
                     {"as_stored", as_stored},
                     {"whole_bone", by ? by->name : std::string()},
                     {"points", std::move(points)},
                     {"curves", std::move(curves)}});
    if (layer_is_deformed(doc, *layer)) {
      /* How it is stored there on this frame: bent the same where it is pasted, it is stored so again. */
      VectorDrawing stored = layer_drawing(doc, *layer);
      drawing_duplicate_selected(stored);
      only_the_copy(stored);
      json places = json::array(), handles = json::array();
      for (const MeshPoint &p : stored.points) {
        places.push_back({p.pos.x, p.pos.y});
      }
      for (size_t c = 0; c < stored.curves.size(); c++) {
        json row = json::array();
        for (size_t k = 0; k < stored.curves[c].points.size(); k++) {
          const CurvePoint &cp = stored.curves[c].points[k], &fit = flat.curves[c].points[k];
          row.push_back({cp.handle_in.x, cp.handle_in.y, cp.handle_out.x, cp.handle_out.y, fit.wire_fit_in.x, fit.wire_fit_in.y,
                         fit.wire_fit_out.x, fit.wire_fit_out.y});
        }
        handles.push_back(std::move(row));
      }
      shown.back()["stored_points"] = std::move(places);
      shown.back()["stored_curves"] = std::move(handles);
    }
    if (whole) {
      shown.back()["whole"] = {whole->a, whole->b, whole->c, whole->d, whole->tx, whole->ty};
    }
    shapes += int(piece.shapes.size());
    points_copied += int(piece.points.size());
    ids.push_back(layer->id);
    pieces[layer->id] = std::move(piece);
  }
  if (ids.empty()) {
    return 0;
  }
  json root = layers_copy_json(plain, ids, &pieces);
  root["shapes"] = std::move(shown);
  clipboard_set(root.dump(-1, ' ', false, json::error_handler_t::replace));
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

/* `piece`, as piece_as_shown has it, stored as it was where it was copied, with what fitted its lines to their bend there; as
 * it is where the clipboard doesn't say. */
static VectorDrawing piece_as_stored(const VectorDrawing &piece, const json &shown)
{
  VectorDrawing stored = piece;
  const json points = shown.value("stored_points", json::array()), curves = shown.value("stored_curves", json::array());
  for (size_t i = 0; i < stored.points.size() && i < points.size(); i++) {
    stored.points[i].pos = {points[i][0].get<float>(), points[i][1].get<float>()};
  }
  for (size_t c = 0; c < stored.curves.size() && c < curves.size(); c++) {
    for (size_t k = 0; k < stored.curves[c].points.size() && k < curves[c].size(); k++) {
      const json &row = curves[c][k];
      CurvePoint &cp = stored.curves[c].points[k];
      cp.handle_in = {row[0].get<float>(), row[1].get<float>()};
      cp.handle_out = {row[2].get<float>(), row[3].get<float>()};
      cp.wire_fit_in = {row[4].get<float>(), row[5].get<float>()};
      cp.wire_fit_out = {row[6].get<float>(), row[7].get<float>()};
    }
  }
  return stored;
}

/* `piece` carried by `to`, keys and all: a key holds a change from setup, so it takes the turn and scale only. A
 * handle's key is a turn and a length from its setup: turned over with a mirror, and where `to` stretches one way more than
 * the other worked out from the handle each key shows. */
void piece_transform(VectorDrawing &piece, const Transform2D &to)
{
  const float area = to.a * to.d - to.b * to.c;
  const float scale = std::sqrt(std::fabs(area)), way = area < 0.0f ? -1.0f : 1.0f;
  const bool even = std::fabs(to.a - way * to.d) + std::fabs(to.b + way * to.c) < 1e-5f * scale;
  const auto each_key = [](Channel<float2> &ch, const auto &f) {
    for (Key<float2> &k : ch.keys) {
      f(k);
    }
    for (auto &[name, keys] : ch.actions.writable()) {
      for (Key<float2> &k : keys) {
        f(k);
      }
    }
    if (!ch.action_setup.empty()) {
      for (auto &[name, k] : ch.action_setup.writable()) {
        f(k);
      }
    }
  };
  const auto along = [&](Key<float2> &k) {
    for (float2 *v : {&k.value, &k.rest, &k.path_in, &k.path_out, &k.path_offset}) {
      *v = to.apply_vector(*v);
    }
    for (float2 &v : k.path_controls) {
      v = to.apply_vector(v);
    }
    for (PathControlHandles &h : k.path_control_handles) {
      h.in = to.apply_vector(h.in);
      h.out = to.apply_vector(h.out);
    }
  };
  /* (Smoothing is a length in the drawing's space, as the points are.) */
  for (Shape &shape : piece.shapes) {
    const auto carried = [&](float value) { return std::min(value * scale, SHAPE_SMOOTHING_MAX); };
    shape.smoothing = carried(shape.smoothing);
    Channel<float> &ch = shape.smoothing_keys;
    for (Key<float> &k : ch.keys) {
      k.value = carried(k.value);
      k.rest = carried(k.rest);
    }
    for (auto &[name, keys] : ch.actions.writable()) {
      for (Key<float> &k : keys) {
        k.value = carried(k.value);
        k.rest = carried(k.rest);
      }
    }
  }
  for (MeshPoint &p : piece.points) {
    p.pos = to.apply(p.pos);
    p.setup_pos = to.apply(p.setup_pos);
    p.transform = to.apply_vector(p.transform);
    each_key(p.pos_keys, along);
  }
  for (Curve &curve : piece.curves) {
    for (CurvePoint &cp : curve.points) {
      for (const bool in : {true, false}) {
        float2 &setup = in ? cp.setup_in : cp.setup_out, &handle = in ? cp.handle_in : cp.handle_out;
        const float2 was = setup;
        handle = to.apply_vector(handle);
        setup = to.apply_vector(setup);
        const auto carried = [&](float2 &change) {
          if (even && length(was) > 1e-9f) {
            change = {change.x * way, change.y * scale};
          }
          else if (!(change == float2())) {
            change = handle_change(setup, to.apply_vector(handle_from_change(was, change, in)), change.x * way, in);
          }
        };
        carried(in ? cp.change_in : cp.change_out);
        each_key(in ? cp.handle_in_keys : cp.handle_out_keys, [&](Key<float2> &k) {
          carried(k.value);
          carried(k.rest);
        });
      }
    }
  }
}

/* What was done to the lines of pieces put into a layer of another Scale, for the status bar. */
struct LinesCarried {
  float by = 1.0f;
  std::set<std::string> materials;
};

/* A piece's lines as wide as they showed, in a layer whose place is `to` from its own: each line's width and what else of its
 * brush is a length of its own go by how much bigger or smaller the drawing is there. A material's width is every line's
 * that has it, so it stays. */
static void piece_lines_carry(const Document &doc, VectorDrawing &piece, const Transform2D &to, LinesCarried &r_said)
{
  const float by = std::sqrt(std::fabs(to.a * to.d - to.b * to.c));
  if (!(by > 1e-6f) || !std::isfinite(by) || std::fabs(by - 1.0f) < 1e-4f) {
    return;
  }
  for (Shape &shape : piece.shapes) {
    if (const Material *m = shape.material ? material_find(doc, shape.material) : nullptr) {
      if (shape.has_outline) {
        r_said.materials.insert(m->name);
      }
      continue;
    }
    /* (Its Outline off too, unsaid: turned on there, it is as wide as it would have been.) */
    style_lengths_scale(shape.style, by);
    r_said.by = shape.has_outline ? by : r_said.by;
  }
}

static std::string lines_carried_text(const LinesCarried &said)
{
  std::string text;
  if (said.by != 1.0f) {
    char number[48];
    std::snprintf(number, sizeof(number), "%.3g", double(said.by));
    text = std::string(". Line widths x") + number + ", so the lines look as they did in this layer's scale";
  }
  if (!said.materials.empty()) {
    text += ". Lines with the material \"" + *said.materials.begin() + "\"" + (said.materials.size() > 1 ? " and others" : "") +
            " keep its width, so they look thicker or thinner here";
  }
  return text;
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

/* `piece` with no keys, as it shows now. */
static void piece_settle(VectorDrawing &piece)
{
  drawing_channels(piece, [](auto &ch) { ch = {}; });
  for (MeshPoint &p : piece.points) {
    p.setup_pos = p.pos;
    p.transform = {};
  }
  for (Curve &curve : piece.curves) {
    for (CurvePoint &cp : curve.points) {
      cp.setup_in = cp.handle_in;
      cp.setup_out = cp.handle_out;
      cp.change_in = cp.change_out = {};
    }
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

/* Whether what was moved in (the points from `first` on and their curves) shows as it did. */
static bool pieces_show_same(const VectorDrawing &was, const VectorDrawing &now, size_t first)
{
  constexpr float SAME = 1e-5f;
  for (size_t i = first; i < was.points.size() && i < now.points.size(); i++) {
    if (distance(was.points[i].pos, now.points[i].pos) > SAME || std::fabs(was.points[i].radius - now.points[i].radius) > SAME)
    {
      return false;
    }
  }
  for (size_t c = 0; c < was.curves.size() && c < now.curves.size(); c++) {
    for (size_t k = 0; k < was.curves[c].points.size() && k < now.curves[c].points.size(); k++) {
      const CurvePoint &a = was.curves[c].points[k], &b = now.curves[c].points[k];
      if (size_t(a.point) >= first && (distance(a.handle_in, b.handle_in) > SAME || distance(a.handle_out, b.handle_out) > SAME ||
                                       std::fabs(a.curvature - b.curvature) > SAME))
      {
        return false;
      }
    }
  }
  return true;
}

/* The channels with keys of the points from `first` on and of their curves. */
static std::vector<std::string> animated_paths(const VectorDrawing &drawing, size_t first)
{
  std::vector<std::string> paths;
  const auto add = [&](const auto &ch, const std::string &path) {
    if (ch.animated()) {
      paths.push_back(path);
    }
  };
  for (size_t i = first; i < drawing.points.size(); i++) {
    const std::string at = "points[" + std::to_string(i) + "].";
    add(drawing.points[i].pos_keys, at + "pos");
    add(drawing.points[i].radius_keys, at + "radius");
  }
  for (size_t c = 0; c < drawing.curves.size(); c++) {
    for (size_t k = 0; k < drawing.curves[c].points.size(); k++) {
      const CurvePoint &cp = drawing.curves[c].points[k];
      if (size_t(cp.point) >= first) {
        const std::string at = "curves[" + std::to_string(c) + "].points[" + std::to_string(k) + "].";
        add(cp.curvature_keys, at + "curvature");
        add(cp.handle_in_keys, at + "handle_in");
        add(cp.handle_out_keys, at + "handle_out");
      }
    }
  }
  return paths;
}

/* The points brought into `target` (from `first` on) stay as they show in `as_shown`, the layer as they came. Recorded first:
 * a drawing keyed whole gives them keys on its own frames too, which bends what is between Smooth ones, and shown only after
 * a frame change that would look like a jump. Where those keys, or how the layer stretches what they hold, would have them
 * somewhere else here, a key of their own on this frame holds them. */
static void came_in_hold(Document &doc, Layer &target, size_t first, const Layer &as_shown)
{
  const auto settle = [&]() {
    animation_record(doc);
    animation_evaluate(doc, doc.frame_current);
  };
  settle();
  if (doc.frame_current > 0 && !pieces_show_same(as_shown.drawing, target.drawing, first)) {
    target = as_shown;
    layer_toggle_keys(target, animated_paths(target.drawing, first), doc.frame_current, 1);
    layer_touch(target);
    animation_evaluate(doc, doc.frame_current);
    settle();
  }
}

/* P > a layer: what Separate would move (the runs of selected points and the shapes they cover) goes into drawing
 * `target`, on top and selected, from every other drawing being edited, as Grease Pencil's Move to Layer. They keep
 * their look (carried from their layer's place to the target's), their keys (those of actions the target has no part in
 * dropped) and their weights while the target follows the same bone layer; under other bones they're weighed as new
 * points. Where the target's own keyed frames would have them somewhere else on this frame, they are keyed on it. The target
 * becomes the active layer. */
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
  if (layer_locked_refused(*target)) {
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
  if (flat_refused(doc, *target) ||
      std::any_of(pieces.begin(), pieces.end(), [&](const auto &piece) { return flat_refused(doc, *layer_find(doc, piece.first)); }))
  {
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
  LinesCarried lines;
  int shapes = 0;
  /* Whether how a piece shows is its own keys' on both sides (not another timeline's, nor what action bones add). */
  bool same_timeline = !doc.action_bones_applied;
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
    same_timeline = same_timeline && source_action == target_action;
    if (!source_action.empty()) {
      drawing_timeline_swap(piece, source_action, "");
    }
    if (target->frame_by_frame) {
      /* Its drawings have no keys. */
      piece_settle(piece);
    }
    else {
      piece_actions_fit(piece, target_actions, target_action, skipped);
    }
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
    else if (const uint64_t bone = whole_bone(doc, *source); bone && !whole_bone(doc, *target)) {
      /* Moved by one bone there (Parent Bone, its own or a group's), not by its weights: here all of it is on that
       * bone, so it moves as it did. */
      for (MeshPoint &p : piece.points) {
        p.weights = {BoneWeight{bone, 1.0f}};
      }
    }
    /* A drawing following a bone as a whole has the bone's move in its place, one bent by its points has it in its points:
     * from one to the other they are carried as the places are with the bones at rest, or the move would be there twice, or
     * not at all. (In Edit Frame 0 both are as they show.) */
    const bool rests = !doc.placed_from && target_bones && layer_armature(doc, id) == target_bones &&
                       layer_moved_whole(doc, *source) != layer_moved_whole(doc, *target);
    const Transform2D to = rests ? place_to_place(layer_setup_world_transform(doc, target->id).inverted(),
                                                  layer_setup_world_transform(doc, id))
                                 : place_to_place(here, layer_world_transform(doc, id));
    piece_transform(piece, to);
    piece_lines_carry(doc, piece, to, lines);
    piece_append(drawing, piece);
    shapes += int(piece.shapes.size());
  }
  for (size_t i = 0; i < drawing.points.size(); i++) {
    drawing.points[i].selected = i >= had_points;
  }
  layer_touch(*target);
  doc.active_layer = target->id;
  target->selected = false;
  /* (The layer, not its drawing alone: it knows which frames it was keyed whole on.) */
  std::optional<Layer> as_moved;
  if (same_timeline) {
    /* As they were carried over, before their keys are read here. */
    as_moved = *target;
  }
  animation_evaluate(doc, doc.frame_current);
  if (!as_moved) {
    as_moved = *target;
  }
  came_in_hold(doc, *target, had_points, *as_moved);
  const size_t moved_points = drawing.points.size() - had_points;
  const std::string what = shapes > 0 ? std::to_string(shapes) + (shapes == 1 ? " shape" : " shapes")
                                      : std::to_string(moved_points) + (moved_points == 1 ? " point" : " points");
  report(ReportType::Info, "Moved " + what + " into " + target->name + skipped_keys_text(skipped) + lines_carried_text(lines));
  if (C.wm) {
    std::vector<uint64_t> &recent = C.wm->move_to_layer_recent;
    std::erase(recent, target->id);
    recent.insert(recent.begin(), target->id);
    recent.resize(std::min<size_t>(recent.size(), 8));
  }
  return OpStatus::Finished;
}

/* Stores the points of `target` from `first` on so that they show, on this frame, where they are stored now, as near as what
 * moves them lets them; returns every point's skin there. */
static std::vector<Transform2D> points_put_where_shown(const Document &doc, Layer &target, size_t first)
{
  VectorDrawing &drawing = target.drawing;
  std::vector<Transform2D> skins = layer_point_skins(doc, target);
  std::vector<float2> want;
  for (size_t i = first; i < drawing.points.size(); i++) {
    want.push_back(drawing.points[i].pos);
  }
  /* (Bent along bones' curves, how a point is moved goes by where it is stored: a few steps, the nearest kept.) */
  std::vector<float2> best = want;
  std::vector<float> off(want.size(), FLT_MAX);
  for (int pass = 0; pass < 12; pass++) {
    bool done = true;
    for (size_t k = 0; k < want.size() && first + k < skins.size(); k++) {
      const Transform2D &skin = skins[first + k];
      if (flat(skin)) {
        /* (No place would show there.) */
        continue;
      }
      float2 &pos = drawing.points[first + k].pos;
      const float now = distance(skin.apply(pos), want[k]);
      if (pass > 0 && now < off[k]) {
        off[k] = now;
        best[k] = pos;
      }
      if (pass == 0) {
        pos = skin.inverted().apply(want[k]);
        done = false;
      }
      else if (now > 1e-6f) {
        pos = pos + skin.inverted().apply_vector(want[k] - skin.apply(pos));
        done = false;
      }
    }
    if (done) {
      break;
    }
    layer_touch(target);
    skins = layer_point_skins(doc, target);
  }
  for (size_t k = 0; k < want.size(); k++) {
    drawing.points[first + k].pos = best[k];
  }
  layer_touch(target);
  return layer_point_skins(doc, target);
}

/* Points just put into `target` (from `first` on) with their keys, as they are to show on this frame: each carried back through
 * the bend of the bones' curve there, its handles and its keys' changes with it. */
static void points_keyed_unbend(const Document &doc, Layer &target, size_t first)
{
  Layer placed = target;
  const std::vector<Transform2D> skins = points_put_where_shown(doc, placed, first);
  VectorDrawing &drawing = target.drawing;
  for (size_t i = first; i < drawing.points.size() && i < skins.size(); i++) {
    if (flat(skins[i])) {
      continue;
    }
    Transform2D back = skins[i].inverted();
    const float2 moved = placed.drawing.points[i].pos - back.apply(drawing.points[i].pos);
    back.tx += moved.x;
    back.ty += moved.y;
    VectorDrawing one;
    one.points = {drawing.points[i]};
    one.curves.resize(1);
    std::vector<CurvePoint *> here;
    for (Curve &curve : drawing.curves) {
      for (CurvePoint &cp : curve.points) {
        if (size_t(cp.point) == i) {
          here.push_back(&cp);
          one.curves[0].points.push_back(cp);
          one.curves[0].points.back().point = 0;
        }
      }
    }
    piece_transform(one, back);
    drawing.points[i] = std::move(one.points[0]);
    for (size_t k = 0; k < here.size(); k++) {
      *here[k] = std::move(one.curves[0].points[k]);
      here[k]->point = int(i);
    }
  }
}

/* Pastes copied shapes into the active drawing, on top, and selects them. `zero`: what it is done in, if it is on. */
static OpStatus shapes_paste(Context &C, const json &root, FrameZeroEdit &zero)
{
  Document &doc = *C.document;
  Layer *target = document_active_layer(doc);
  if (!target || target->type != LayerType::Vector || target->is_reference()) {
    report(ReportType::Warning, target && target->is_reference() ? "A copy (reference layer) can't get new shapes: pick a "
                                                                   "drawing layer to paste into"
                                                                 : "Pick a drawing layer to paste shapes into");
    return OpStatus::Cancelled;
  }
  if (layer_locked_refused(*target)) {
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
  const bool keyframes = op_arg_bool(C, "keyframes") && !target->frame_by_frame;
  const bool keep_place = !op_has_arg(C, "keep_look") || op_arg_bool(C, "keep_look");
  if (keep_place && flat_refused(doc, *target)) {
    return OpStatus::Cancelled;
  }
  op_arg_used(C, "keyframes", keyframes ? "1" : "0");
  op_arg_used(C, "keep_look", keep_place ? "1" : "0");
  animation_record(doc);

  std::map<std::string, uint64_t> dest_bones;
  const Layer *target_bones = layer_armature(doc, target->id);
  if (target_bones) {
    for (const Bone &b : target_bones->bones) {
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
  LinesCarried lines;
  const size_t had_points = target->drawing.points.size();
  int shapes = 0;
  /* What went in without keys, and how it was stored where it was copied. */
  std::vector<ArtworkMade> made;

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
    /* With its keys, between a drawing following a bone as a whole and one bent by its points: as Move to Layer. */
    const auto text = [&](const char *key) {
      const auto it = shown[i].find(key);
      return it != shown[i].end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    const bool same_bones = target_bones && !text("armature").empty() && text("armature") == target_bones->name;
    const auto moved = shown[i].find("moved_whole");
    const auto stored = shown[i].find("as_stored");
    const bool still = stored != shown[i].end() && stored->is_boolean() && stored->get<bool>();
    const bool whole_there = moved != shown[i].end() && moved->is_boolean() && moved->get<bool>();
    const bool rests = keyframes && (whole_there || !still) && same_bones && shown[i].contains("rest_world") && moved != shown[i].end() &&
                       moved->is_boolean() && whole_there != layer_moved_whole(doc, *target);
    /* (In a drawing that hangs from no bone it goes on with the one it hung from: all its weight on that.) */
    const auto one = dest_bones.find(text("whole_bone"));
    const uint64_t all_on = keyframes && same_bones && one != dest_bones.end() && !whole_bone(doc, *target) ? one->second : 0;
    /* With its keys, how it was moved there is known where nothing did, or one bone it hung from. (Bent there, it goes on as it is
     * stored: the same bend, most often.) */
    Transform2D whole;
    const auto by = shown[i].find("whole");
    if (by != shown[i].end() && by->is_array() && by->size() == 6) {
      const json &b = *by;
      whole = {b[0].get<float>(), b[1].get<float>(), b[2].get<float>(), b[3].get<float>(), b[4].get<float>(), b[5].get<float>()};
    }
    const bool known = keyframes && keep_place && !rests && doc.frame_current != 0 && all_on == 0 &&
                       (by != shown[i].end() || still);
    VectorDrawing rested;
    if (!keyframes) {
      rested = piece_as_stored(piece, shown[i]);
    }
    Transform2D lines_to;
    const bool unbend = known && layer_bends_along_curve(doc, layer_bone_binder(doc, *target));
    if (keep_place) {
      const json &w = shown[i][rests ? "rest_world" : "world"];
      Transform2D world;
      world.a = w[0].get<float>();
      world.b = w[1].get<float>();
      world.c = w[2].get<float>();
      world.d = w[3].get<float>();
      world.tx = w[4].get<float>();
      world.ty = w[5].get<float>();
      Transform2D to = place_to_place(rests ? layer_setup_world_transform(doc, target->id).inverted() : here, world);
      /* (Once its materials are this document's, below.) */
      lines_to = to;
      if (known) {
        /* With its keys it is moved by what moves this drawing, not by what moved it there. */
        to = to * whole;
        if (const std::optional<Transform2D> on = unbend ? std::nullopt : moved_whole_by(doc, *target, piece)) {
          to = on->inverted() * to;
        }
      }
      piece_transform(piece, to);
      piece_transform(rested, to);
      for (Curve &curve : rested.curves) {
        for (CurvePoint &cp : curve.points) {
          cp.wire_fit_in = to.apply_vector(cp.wire_fit_in);
          cp.wire_fit_out = to.apply_vector(cp.wire_fit_out);
        }
      }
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
      if (all_on) {
        p.weights = {BoneWeight{all_on, 1.0f}};
      }
    }
    for (Shape &s : piece.shapes) {
      const auto it = material_map.find(s.material);
      s.material = s.material && it != material_map.end() ? it->second : 0;
    }
    piece_lines_carry(doc, piece, lines_to, lines);
    const size_t first = target->drawing.points.size();
    if (!keyframes) {
      made.push_back({first, target->drawing.curves.size(), std::move(rested)});
    }
    piece_append(target->drawing, piece);
    shapes += int(piece.shapes.size());
    if (unbend) {
      points_keyed_unbend(doc, *target, first);
      layer_touch(*target);
    }
  }
  VectorDrawing &drawing = target->drawing;
  if (drawing.points.size() == had_points) {
    report(ReportType::Warning, "Nothing to paste: copy shapes with Ctrl C over the viewport first");
    return OpStatus::Cancelled;
  }
  layer_touch(*target);
  /* (Weights it brings make its bones move it from here on.) */
  document_sync_armature_modifiers(doc);
  /* Off the setup frame, under what moves the layer there: stored so that it shows where it was copied from. */
  if (!keyframes && zero.on()) {
    zero.made_from(target->id, std::move(made));
  }
  else if (keep_place && !keyframes && doc.frame_current != 0 && layer_is_deformed(doc, *target)) {
    artwork_put_where_shown(doc, *target, made);
    for (size_t i = had_points; i < drawing.points.size(); i++) {
      drawing.points[i].setup_pos = drawing.points[i].pos;
    }
    for (Curve &curve : drawing.curves) {
      for (CurvePoint &cp : curve.points) {
        if (size_t(cp.point) >= had_points) {
          cp.setup_in = cp.handle_in;
          cp.setup_out = cp.handle_out;
        }
      }
    }
  }
  else if (keep_place && !keyframes && doc.frame_current != 0) {
    const std::vector<Transform2D> skins = points_put_where_shown(doc, *target, had_points);
    for (size_t i = had_points; i < drawing.points.size(); i++) {
      drawing.points[i].setup_pos = drawing.points[i].pos;
    }
    for (Curve &curve : drawing.curves) {
      for (CurvePoint &cp : curve.points) {
        if (size_t(cp.point) >= had_points && size_t(cp.point) < skins.size()) {
          const Transform2D &skin = skins[size_t(cp.point)];
          if (flat(skin)) {
            continue;
          }
          const Transform2D back = skin.inverted();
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
    came_in_hold(doc, *target, had_points, Layer(*target));
  }
  report(ReportType::Info, "Pasted " + std::to_string(std::max(shapes, 1)) + (shapes == 1 ? " shape" : " shapes") +
                               " into " + target->name + skipped_keys_text(skipped) + lines_carried_text(lines));
  C.undo_name = "Paste Shapes";
  return OpStatus::Finished;
}

void layer_clipboard_operators_register()
{
  {
    OperatorType ot;
    ot.idname = "mesh.move_to_layer";
    ot.name = "Move to Layer";
    ot.description = "Move the selected points and shapes into another drawing, looking as they did (P)";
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
        "Keep where they looked and how wide their lines did when copied; off: same numbers in this layer",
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
        /* In Edit Frame 0 they go in as they look there. With their keys they say themselves where they are on every frame. */
        FrameZeroEdit zero;
        const Layer *target = document_active_layer(*C.document);
        if (!op_arg_bool(C, "keyframes") || (target && target->frame_by_frame)) {
          zero.begin(*C.document);
        }
        const OpStatus status = shapes_paste(C, root, zero);
        if (status != OpStatus::Finished) {
          zero.cancel();
          return status;
        }
        return zero.finish() ? status : OpStatus::Cancelled;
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
      std::vector<uint64_t> ids = picked_layers(doc);
      if (ids.empty()) {
        return OpStatus::Cancelled;
      }
      /* Copied as the file keeps them: on the mainline, the open action's keys away under its name, and without what
       * action bones add on this frame (it would be their setup where they are pasted). */
      Document mainline = doc;
      if (!mainline.action.empty()) {
        document_set_action(mainline, 0, "");
      }
      references_capture(mainline);
      animation_strip_action_bones(mainline);
      /* (Said first: what a live copy copied without its original can't keep is said as it is copied, and stays.) */
      report(ReportType::Info, ids.size() == 1 ? "Copied " + layer_find(doc, ids.front())->name
                                               : "Copied " + std::to_string(ids.size()) + " layers");
      /* A Joint Patch's shape goes with its two layers, each in its place in the stack. */
      if (const std::vector<uint64_t> shapes = joint_shapes_along(doc, ids); !shapes.empty()) {
        const std::set<uint64_t> all = [&] {
          std::set<uint64_t> both(ids.begin(), ids.end());
          both.insert(shapes.begin(), shapes.end());
          return both;
        }();
        ids.clear();
        for (const Layer *l : document_layers_flat(doc)) {
          if (all.contains(l->id)) {
            ids.push_back(l->id);
          }
        }
      }
      clipboard_set(layers_copy_json(mainline, ids).dump(-1, ' ', false, json::error_handler_t::replace));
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
      std::map<uint64_t, uint64_t> clipped = layer_clip_bases(doc);
      raster_tiles_lost_take();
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
      /* A base pasted with what is clipped to it goes on being its base. Put among clipped layers, the lot goes above
       * them: they keep their own base too. */
      int first = 0;
      if (std::vector<Layer> *container = layer_container(doc, pasted.front(), &first)) {
        const auto is_pasted = [&](int i) {
          return std::find(pasted.begin(), pasted.end(), (*container)[size_t(i)].id) != pasted.end();
        };
        while (first > 0 && is_pasted(first - 1)) {
          first--;
        }
        int end = first;
        bool own_base = false;
        for (; end < int(container->size()) && is_pasted(end); end++) {
          const Layer &layer = (*container)[size_t(end)];
          if (end > first && !layer.clip_to_below && (*container)[size_t(end - 1)].clip_to_below) {
            clipped[(*container)[size_t(end - 1)].id] = layer.id;
            own_base = true;
          }
        }
        int run = first;
        while (own_base && run > 0 && (*container)[size_t(run - 1)].clip_to_below) {
          run--;
        }
        std::rotate(container->begin() + run, container->begin() + first, container->begin() + end);
      }
      layers_clip_join(doc, pasted, clipped);
      animation_evaluate(doc, doc.frame_current);
      for (const Layer *l : document_layers_flat(doc)) {
        layer_find(doc, l->id)->selected = false;
      }
      for (const uint64_t id : pasted) {
        layer_find(doc, id)->selected = id != pasted.front();
      }
      doc.active_layer = pasted.front();
      /* The clipboard names painted pictures and packed media, and only the window they were copied in has them. */
      bool media_left = false;
      for (const uint64_t id : pasted) {
        tree_walk(*layer_find(doc, id), [&](Layer &l) {
          for (const MediaClip &c : l.media.clips) {
            media_left |= !c.packed.empty() && media_clip_missing(c);
          }
        });
      }
      if (const bool painted_left = raster_tiles_lost_take() > 0; painted_left || media_left) {
        report_banner(ReportType::Warning,
                      std::string(painted_left && media_left ? "Painted pictures and packed media" :
                                  painted_left               ? "Painted pictures" :
                                                               "Packed media") +
                          " can't be pasted from another window: those layers came without them",
                      "Open that project in this window, copy the layers there, then open this one again and paste",
                      "Pictures left behind");
      }
      C.undo_name = pasted.size() == 1 ? "Paste " + layer_find(doc, pasted.front())->name
                                       : "Paste " + std::to_string(pasted.size()) + " Layers";
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
}

}  // namespace oanim
