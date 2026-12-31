#include "anim/frame_convert.hh"

#include <algorithm>
#include <climits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "anim/animation.hh"
#include "anim/draw_order.hh"
#include "anim/frame_by_frame.hh"
#include "anim/switch.hh"
#include "core/log.hh"
#include "data/document.hh"
#include "data/layer.hh"

namespace oanim {

/* What says whether and where in the stack a layer is seen: the switch's rather than its layers'. */
static void place_move(Layer &to, Layer &from)
{
  const Layer plain;
  const auto take = [&](auto field) {
    to.*field = from.*field;
    from.*field = plain.*field;
  };
  take(&Layer::visible);
  take(&Layer::visible_value);
  take(&Layer::visible_keys);
  take(&Layer::render_visible);
  take(&Layer::locked);
  take(&Layer::selectable);
  take(&Layer::draw_order);
  take(&Layer::draw_order_keys);
  take(&Layer::clip_to_below);
  take(&Layer::clip_exclude_strokes);
  take(&Layer::clip_show);
  take(&Layer::collections);
  take(&Layer::expanded);
  take(&Layer::selected);
}

void frames_forget(Layer &layer)
{
  const Layer plain;
  layer.frame_by_frame = false;
  layer.frame_drawings.clear();
  layer.frame_next_id = plain.frame_next_id;
  layer.frame_step = plain.frame_step;
  layer.frame_value = 0.0f;
  layer.frame_keys = plain.frame_keys;
  layer.frame_loaded = 0;
  layer.frame_group = nullptr;
  layer.frame_action = 0.0f;
  layer.frame_action_set = false;
}

/* `layer` as a plain one holding the artwork of its drawing `id`. */
static void plain_with(Layer &layer, int id)
{
  if (layer.is_raster()) {
    const RasterImage *picture = frame_picture(layer, id);
    RasterImage image = picture ? *picture : layer.raster;
    if (!picture) {
      image.tiles.clear();
    }
    layer.raster = std::move(image);
  }
  else if (!layer.is_group()) {
    const VectorDrawing *artwork = frame_artwork(layer, id);
    VectorDrawing drawing = artwork ? *artwork : VectorDrawing();
    layer.drawing = std::move(drawing);
  }
  frames_forget(layer);
  layer_touch(layer);
  for (Layer &child : layer.children) {
    plain_with(child, id);
  }
}

/* A reference of `layer`, or of one in it, from outside it: it would be left with nothing to show. "" when there is none. */
static std::string reference_refuses(const Document &doc, const Layer &layer)
{
  std::set<uint64_t> inside;
  const auto add = [&](auto &&self, const Layer &l) -> void {
    inside.insert(l.id);
    for (const Layer &child : l.children) {
      self(self, child);
    }
  };
  add(add, layer);
  for (const Layer *l : document_layers_flat(doc)) {
    if (l->is_reference() && inside.count(l->reference_source) && !inside.count(l->id)) {
      return l->name + " is a reference of " + layer_find(doc, l->reference_source)->name +
             ", which wouldn't show the same: break or delete it first";
    }
  }
  return "";
}

/* What says whether and where in the stack a layer is seen: the switch's to be driven, the rest its layers'. */
static bool place_path(const std::string &path)
{
  return path == "visible" || path == "draw_order";
}

/* Whether `layer` shows whatever the frame: its eye and its groups' on, never keyed, no switch's drawing. */
static bool always_shown(Document &doc, const Layer &layer)
{
  for (const Layer *l = &layer; l; l = layer_parent(doc, l->id)) {
    const Layer *up = layer_parent(doc, l->id);
    if (!l->visible || l->visible_keys.animated() || !l->visible_keys.actions.empty() || (up && up->is_switch())) {
      return false;
    }
  }
  return true;
}

/* Layer `id`, made a switch, in others' Shape Masks: with Masks While Hidden on, every drawing of it would mask at once. It goes
 * off where all the area names shows anyway, which is then the same; where something there masks hidden, it is said. */
static void masks_follow_switch(Document &doc, uint64_t id)
{
  const std::string name = layer_find(doc, id)->name;
  std::vector<std::string> left;
  const auto shown = [&](uint64_t named) {
    const Layer *top = layer_find(doc, named);
    const auto inside = [&](auto &&self, const Layer &l) -> bool {
      return std::all_of(l.children.begin(), l.children.end(), [&](const Layer &child) {
        return child.visible && !child.visible_keys.animated() && child.visible_keys.actions.empty() && !l.is_switch() &&
               (child.id == id || self(self, child));
      });
    };
    return !top || (always_shown(doc, *top) && (named == id || inside(inside, *top)));
  };
  const auto steps = [&](auto &&self, const Layer &masked, std::vector<MaskStep> &list) -> void {
    for (MaskStep &s : list) {
      self(self, masked, s.children);
      /* (Named itself, or in a group that is.) */
      if (!s.hidden_masks || std::none_of(s.layers.begin(), s.layers.end(), [&](uint64_t named) {
            return named == id || (layer_find(doc, named) && layer_inside(doc, id, named));
          }))
      {
        continue;
      }
      if (std::all_of(s.layers.begin(), s.layers.end(), shown)) {
        s.hidden_masks = false;
      }
      else if (left.empty() || left.back() != masked.name) {
        left.push_back(masked.name);
      }
    }
  };
  const auto each = [&](auto &&self, std::vector<Layer> &layers) -> void {
    for (Layer &l : layers) {
      for (LayerMask &card : l.masks) {
        if (card.kind == MaskKind::Shape) {
          steps(steps, l, card.steps);
        }
      }
      self(self, l.children);
    }
  };
  each(each, doc.layers);
  if (!left.empty()) {
    std::string names;
    for (const std::string &n : left) {
      names += (names.empty() ? "" : ", ") + n;
    }
    report(ReportType::Warning, "All of " + name + "'s drawings mask " + names +
                                    " at once now: their masks work while hidden (the eye on the mask's row)");
  }
}

std::string frames_to_switch(Document &doc, uint64_t id)
{
  Layer *found = layer_find(doc, id);
  if (!found || !layer_is_frames(*found)) {
    return "Needs a Frame by Frame layer";
  }
  if (frames_owner(doc, id) != found) {
    return found->name + " is timed by its group: convert the group";
  }
  if (const std::string why = reference_refuses(doc, *found); !why.empty()) {
    return why;
  }
  Layer from = *found;
  Layer sw;
  sw.id = from.id;
  sw.name = from.name;
  sw.type = LayerType::Switch;
  place_move(sw, from);
  std::map<int, uint64_t> made;
  /* Each drawing's layer is driven as the one it came from was (its copies' drivers come with new ids). */
  std::vector<Driver> drivers;
  for (const Driver &d : doc.drivers) {
    if (d.target.layer != id && std::none_of(from.children.begin(), from.children.end(),
                                             [&](const Layer &l) { return l.id == d.target.layer; }))
    {
      drivers.push_back(d);
    }
    else if (d.target.layer == id && place_path(d.target.path)) {
      drivers.push_back(d);
    }
  }
  const auto drivers_copy = [&](const std::map<uint64_t, uint64_t> &ids) {
    const auto renamed = [&](uint64_t &layer) {
      if (const auto it = ids.find(layer); it != ids.end()) {
        layer = it->second;
      }
    };
    for (Driver d : doc.drivers) {
      if (!ids.count(d.target.layer) || (d.target.layer == id && place_path(d.target.path))) {
        continue;
      }
      renamed(d.target.layer);
      for (DriverVar &v : d.vars) {
        renamed(v.source.layer);
      }
      drivers.push_back(std::move(d));
    }
  };
  for (const int drawing : frame_drawings_in_order(from)) {
    Layer one = from;
    plain_with(one, drawing);
    std::map<uint64_t, uint64_t> ids;
    one = layer_copy_with_new_ids(doc, one, &ids);
    drivers_copy(ids);
    one.name = frame_drawing_name(from, drawing);
    made[drawing] = one.id;
    sw.children.push_back(std::move(one));
  }
  const auto child = [&](float value) {
    const auto it = made.find(int(value + 0.5f));
    return it != made.end() ? float(it->second) : 0.0f;
  };
  sw.switch_keys.keys = from.frame_keys.keys;
  sw.switch_keys.actions = from.frame_keys.actions;
  for (Key<float> &k : sw.switch_keys.keys) {
    k.value = child(k.value);
    k.rest = child(k.rest);
  }
  for (auto &[name, keys] : sw.switch_keys.actions.writable()) {
    for (Key<float> &k : keys) {
      k.value = child(k.value);
    }
  }
  sw.switch_value = child(from.frame_value);
  layer_touch(sw);
  doc.drivers = std::move(drivers);
  *layer_find(doc, id) = std::move(sw);
  /* A group's layer picked with it is gone: each drawing has a copy of its own. */
  if (!layer_find(doc, doc.active_layer)) {
    doc.active_layer = id;
  }
  masks_follow_switch(doc, id);
  animation_evaluate(doc, doc.frame_current);
  return "";
}

/* `layer` with all that may differ between a switch's layers taken out: what is left has to be alike. */
static Layer alike(Layer layer)
{
  const Layer plain;
  layer.id = 0;
  layer.name.clear();
  place_move(*std::make_unique<Layer>(), layer);
  layer.drawing = VectorDrawing();
  layer.raster = RasterImage();
  layer.frame_by_frame = false;
  layer.frame_drawings.clear();
  layer.frame_next_id = plain.frame_next_id;
  layer.frame_loaded = 0;
  layer.frame_value = 0.0f;
  layer.frame_keys = plain.frame_keys;
  layer.key_whole_drawing = plain.key_whole_drawing;
  layer.key_whole_settled = false;
  layer.key_whole_frames.clear();
  layer.key_whole_action.clear();
  layer.switch_aliases.clear();
  layer.link_name_seen.clear();
  layer.switched_out = layer.edit_out = false;
  for (Layer &child : layer.children) {
    child = alike(std::move(child));
  }
  return layer;
}

static bool holds(const Layer &layer)
{
  return !layer.is_reference() && !layer.is_gradient() && (layer.type == LayerType::Vector || layer.is_raster());
}

template<typename T> static bool keyed(const Channel<T> &ch)
{
  return ch.animated() || !ch.actions.empty();
}

/* The switch's own `what` put on `to`, where only one of them has any. False where both do. */
static bool settings_join(Layer &to, const Layer &sw, std::string &r_both)
{
  const Layer plain;
  const auto join = [&](const char *name, auto has, auto take) {
    if (!has(sw)) {
      return true;
    }
    if (has(to)) {
      r_both = name;
      return false;
    }
    take();
    return true;
  };
  return join("a move, turn or size",
              [&](const Layer &l) {
                return !(l.position == plain.position) || l.rotation != 0.0f || !(l.scale == plain.scale) || !(l.shear == plain.shear) ||
                       keyed(l.position_keys) || keyed(l.rotation_keys) || keyed(l.scale_keys) || keyed(l.shear_keys);
              },
              [&] {
                to.position = sw.position;
                to.rotation = sw.rotation;
                to.scale = sw.scale;
                to.shear = sw.shear;
                to.position_keys = sw.position_keys;
                to.rotation_keys = sw.rotation_keys;
                to.scale_keys = sw.scale_keys;
                to.shear_keys = sw.shear_keys;
              }) &&
         join("an opacity or blend mode",
              [&](const Layer &l) { return l.opacity != 1.0f || l.blend_mode != 0 || keyed(l.opacity_keys); },
              [&] {
                to.opacity = sw.opacity;
                to.opacity_keys = sw.opacity_keys;
                to.blend_mode = sw.blend_mode;
              }) &&
         join("masks", [](const Layer &l) { return !l.masks.empty(); }, [&] { to.masks = sw.masks; }) &&
         join("a Parent Bone or modifiers",
              [](const Layer &l) { return l.parent_bone != 0 || !l.modifiers.empty(); },
              [&] {
                to.parent_bone = sw.parent_bone;
                to.parent_bone_points = sw.parent_bone_points;
                to.parent_bone_chain_end = sw.parent_bone_chain_end;
                to.parent_bone_head = sw.parent_bone_head;
                to.parent_bone_tail = sw.parent_bone_tail;
                to.parent_bone_attach = sw.parent_bone_attach;
                to.parent_bone_turn = sw.parent_bone_turn;
                to.modifiers = sw.modifiers;
              });
}

/* Other layers' links to a switch's layers, which are Frame by Frame drawings now (`gone`: each one's id, and what has its place):
 * masks, Draw Order, bones' shapes and modifiers. Masks the drawings not shown took part in are said. */
static void links_follow_frames(Document &doc, uint64_t id, const std::map<uint64_t, uint64_t> &gone, size_t drawings)
{
  std::set<uint64_t> shared_inside;
  std::vector<std::string> changed;
  const auto steps = [&](auto &&self, std::vector<MaskStep> &list, const auto &f) -> void {
    for (MaskStep &s : list) {
      f(s);
      self(self, s.children, f);
    }
  };
  const auto masks = [&](Layer &l, const auto &f) {
    for (LayerMask &card : l.masks) {
      steps(steps, card.steps, f);
    }
  };
  /* Those in it name each other's as the first drawing's already; an area they share with others is no longer one. */
  const auto inside = [&](auto &&self, Layer &l) -> void {
    masks(l, [&](const MaskStep &s) { shared_inside.insert(s.global); });
    for (Layer &child : l.children) {
      self(self, child);
    }
  };
  inside(inside, *layer_find(doc, id));
  const auto each = [&](auto &&self, std::vector<Layer> &layers) -> void {
    for (Layer &l : layers) {
      if (l.id == id) {
        continue;
      }
      std::vector<uint64_t> shared;
      bool less = false;
      masks(l, [&](const MaskStep &s) {
        shared.push_back(s.global);
        /* The same as before only where the one shown masked alone, whichever it is: every drawing's named. */
        std::map<uint64_t, size_t> named;
        for (const uint64_t layer : s.layers) {
          const auto it = gone.find(layer);
          if (layer == id || it != gone.end()) {
            named[it != gone.end() ? it->second : id] += layer == id ? drawings : 1;
          }
        }
        less = less || (drawings > 1 && std::any_of(named.begin(), named.end(), [&](const auto &n) {
                 return s.hidden_masks || n.second < drawings;
               }));
      });
      bool touched = false;
      layer_links_map(l, [&](uint64_t was) {
        const auto it = gone.find(was);
        touched = touched || it != gone.end();
        return it != gone.end() ? it->second : was;
      });
      size_t n = 0;
      masks(l, [&](MaskStep &s) {
        std::set<uint64_t> seen;
        std::erase_if(s.layers, [&](uint64_t layer) { return !seen.insert(layer).second; });
        s.global = shared_inside.count(shared[n]) ? s.global : shared[n];
        n++;
      });
      if (touched) {
        layer_touch(l);
      }
      if (less) {
        changed.push_back(l.name);
      }
      self(self, l.children);
    }
  };
  each(each, doc.layers);
  if (!changed.empty()) {
    std::string names;
    for (const std::string &n : changed) {
      names += (names.empty() ? "" : ", ") + n;
    }
    report(ReportType::Warning, "Only the drawing " + layer_find(doc, id)->name + " shows masks " + names + " now");
  }
}

std::string switch_to_frames(Document &doc, uint64_t id, int *r_keyed)
{
  *r_keyed = 0;
  const Layer *found = layer_find(doc, id);
  if (!found || !found->is_switch()) {
    return "Needs a switch";
  }
  const Layer &sw = *found;
  if (sw.children.empty()) {
    return sw.name + " has no layers to be its drawings";
  }
  if (const std::string why = reference_refuses(doc, sw); !why.empty()) {
    return why;
  }
  if (switch_link_of(doc, sw)) {
    return sw.name + " is linked with other switches: unlink it first";
  }
  /* An ordinary action's keys come along; one that follows a bone picks by its turn, which holds can't follow. */
  for (const auto &[name, keys] : sw.switch_keys.actions) {
    for (const Layer *p = keys.empty() ? nullptr : layer_parent(doc, id); p; p = layer_parent(doc, p->id)) {
      if (std::find(p->actions.begin(), p->actions.end(), name) != p->actions.end() &&
          action_frame_by(*p, name) != ActionFrameBy::Own)
      {
        return "A bone picks what " + sw.name + " shows, which Frame by Frame drawings can't follow";
      }
    }
  }
  const Layer *parent = layer_parent(doc, id);
  if (parent && parent->frame_by_frame) {
    return "A Frame by Frame Group holds only Frame by Frame layers";
  }
  /* Each layer with its own artwork at rest, its links inside itself named as the first's. */
  std::vector<Layer> made;
  const bool groups = sw.children.front().type == LayerType::Group;
  for (const Layer &child : sw.children) {
    Layer one = child;
    const bool fits = groups ? one.type == LayerType::Group && !one.children.empty() &&
                                   std::all_of(one.children.begin(), one.children.end(), [](const Layer &l) { return holds(l); })
                             : holds(one);
    if (!fits || one.frame_by_frame ||
        (groups && std::any_of(one.children.begin(), one.children.end(), [](const Layer &l) { return l.frame_by_frame; })))
    {
      return child.name + " isn't a " + (groups ? "group of plain vector and raster layers" : "plain vector or raster layer");
    }
    const auto refused = [&](const Layer &l) { return layer_to_frames_refuses(doc, l); };
    if (const std::string why = groups ? "" : refused(one); !why.empty()) {
      return why;
    }
    for (const Layer &l : one.children) {
      if (const std::string why = refused(l); !why.empty()) {
        return why;
      }
    }
    if (!made.empty()) {
      const Layer &first = made.front();
      if (first.children.size() != one.children.size()) {
        return child.name + " and " + sw.children.front().name + " hold different numbers of layers";
      }
      std::map<uint64_t, uint64_t> same = {{one.id, first.id}};
      for (size_t i = 0; i < one.children.size(); i++) {
        same[one.children[i].id] = first.children[i].id;
      }
      const auto map = [&](uint64_t was) {
        const auto it = same.find(was);
        return it != same.end() ? it->second : was;
      };
      layer_links_map(one, map);
      for (Layer &l : one.children) {
        layer_links_map(l, map);
      }
    }
    if (groups) {
      for (Layer &l : one.children) {
        *r_keyed += layer_to_frames(doc, l);
      }
    }
    else {
      *r_keyed += layer_to_frames(doc, one);
    }
    made.push_back(std::move(one));
  }
  const Layer like = alike(made.front());
  for (size_t i = 1; i < made.size(); i++) {
    if (!(alike(made[i]) == like)) {
      return sw.children[i].name + " and " + sw.children.front().name +
             " have different settings (a transform, masks, modifiers): make them alike first";
    }
  }
  Layer to = made.front();
  std::string both;
  if (!settings_join(to, sw, both)) {
    return sw.name + " and its layers both have " + both + ": clear one first";
  }
  Layer place = sw;
  place_move(to, place);
  to.id = sw.id;
  to.name = sw.name;
  to.frame_by_frame = true;
  to.switch_aliases.clear();
  /* What each layer of the switch, and each in one, is from now on. */
  std::map<uint64_t, uint64_t> gone;
  for (const Layer &child : sw.children) {
    gone[child.id] = id;
    for (size_t i = 0; i < child.children.size(); i++) {
      gone[child.children[i].id] = to.children[i].id;
    }
  }
  const size_t count = sw.children.size();
  std::map<uint64_t, int> drawings;
  const auto empty = [](Layer &l) {
    l.frame_drawings.clear();
    l.frame_keys = Layer().frame_keys;
    l.frame_value = 0.0f;
    l.frame_loaded = 0;
    l.drawing = VectorDrawing();
    l.raster.tiles.clear();
  };
  std::vector<Layer> kept = std::move(to.children);
  empty(to);
  for (Layer &l : kept) {
    empty(l);
  }
  int next = 1;
  for (size_t i = 0; i < made.size(); i++) {
    FrameDrawing drawing;
    if (!groups) {
      drawing = made[i].frame_drawings.front();
    }
    drawing.id = next++;
    drawing.name = sw.children[i].name;
    for (size_t c = 0; c < kept.size(); c++) {
      FrameDrawing own = made[i].children[c].frame_drawings.front();
      own.id = drawing.id;
      kept[c].frame_drawings.push_back(std::move(own));
    }
    drawings[sw.children[i].id] = drawing.id;
    to.frame_drawings.push_back(std::move(drawing));
  }
  to.frame_next_id = next;
  to.children = std::move(kept);
  const float fallback = switch_default(sw);
  const auto drawing_of = [&](float value) {
    const float named = value < -0.5f ? fallback : value;
    const Layer *shown = switch_child(sw, named);
    if (!shown && named > 0.5f) {
      /* One deleted shows the switch's default. */
      shown = switch_child(sw, fallback);
    }
    const auto it = shown ? drawings.find(shown->id) : drawings.end();
    return it != drawings.end() ? float(it->second) : 0.0f;
  };
  const auto keys_of = [&](const std::vector<Key<float>> &keys) {
    std::vector<Key<float>> mapped = keys;
    for (Key<float> &k : mapped) {
      k.value = drawing_of(k.value);
      k.rest = drawing_of(k.rest);
      k.interp = Interp::Step;
    }
    return mapped;
  };
  to.frame_keys.keys = keys_of(sw.switch_keys.keys);
  for (const auto &[name, keys] : sw.switch_keys.actions) {
    to.frame_keys.actions[name] = keys_of(keys);
  }
  to.frame_value = drawing_of(sw.switch_value);
  /* Those named by their number go by it again. */
  for (size_t i = 0; i < to.frame_drawings.size(); i++) {
    std::string name;
    std::swap(name, to.frame_drawings[i].name);
    if (frame_drawing_name(to, to.frame_drawings[i].id) != name) {
      to.frame_drawings[i].name = std::move(name);
    }
  }
  layer_touch(to);
  *layer_find(doc, id) = std::move(to);
  Layer &now = *layer_find(doc, id);
  frames_group_link(now);
  links_follow_frames(doc, id, gone, count);
  /* What was picked inside the switch is gone. */
  if (doc.active_layer != id && !layer_find(doc, doc.active_layer)) {
    doc.active_layer = id;
  }
  animation_evaluate(doc, doc.frame_current);
  return "";
}

}  // namespace oanim
