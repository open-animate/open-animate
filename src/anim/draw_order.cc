#include "anim/draw_order.hh"

#include <algorithm>
#include <cmath>

#include "data/document.hh"

namespace oanim {

DrawOrderRule draw_order_rule(float value)
{
  DrawOrderRule rule;
  const long long id = std::llround(value);
  if (id > 0) {
    rule = {DrawOrderMode::Front, uint64_t(id)};
  }
  else if (id < 0) {
    rule = {DrawOrderMode::Behind, uint64_t(-id)};
  }
  return rule;
}

float draw_order_value(const DrawOrderRule &rule)
{
  if (rule.mode == DrawOrderMode::Normal || rule.target == 0) {
    return 0.0f;
  }
  return rule.mode == DrawOrderMode::Front ? float(rule.target) : -float(rule.target);
}

const char *draw_order_mode_identifier(DrawOrderMode mode)
{
  return mode == DrawOrderMode::Front ? "FRONT" : mode == DrawOrderMode::Behind ? "BEHIND" : "NORMAL";
}

bool draw_order_mode_from_identifier(const std::string &identifier, DrawOrderMode *r_mode)
{
  for (const DrawOrderMode m : {DrawOrderMode::Normal, DrawOrderMode::Front, DrawOrderMode::Behind}) {
    if (identifier == draw_order_mode_identifier(m)) {
      *r_mode = m;
      return true;
    }
  }
  return false;
}

/* Drawn as one image: a group faded below full opacity. */
static bool isolated(const Document &doc, const Layer &layer)
{
  /* Faded, with a blend mode, or with masks that take its picture (Alpha Masks, Line: Under, a clip to something soft): the group is drawn as
   * one image, its layers put together inside it first. */
  return layer.is_group() && (layer.opacity < 1.0f || layer.blend_mode != 0 || layer_masks_need_picture(layer) ||
                                layer_clip_soft(doc, layer, true));
}

bool draw_order_any_rule(const std::vector<Layer> &layers)
{
  for (const Layer &l : layers) {
    if (std::llround(l.draw_order) != 0 || draw_order_any_rule(l.children)) {
      return true;
    }
  }
  return false;
}

namespace {

struct Entry {
  DrawStep step;
  /* The ids from the scope down to the layer; for a faded group, every layer inside it too (a rule
   * naming one of them goes by the group). */
  std::vector<uint64_t> chain;
  /* How many of them lead down to the layer. */
  size_t down = 0;
  /* A piece lies on the step before it, a piece on a piece one deeper (0: no piece). */
  int depth = 0;
};

struct Owner {
  uint64_t id = 0;
  DrawOrderRule rule;
  int depth = 0;
  int order = 0;
};

bool chain_has(const Entry &e, uint64_t id)
{
  return std::find(e.chain.begin(), e.chain.end(), id) != e.chain.end();
}

/* Whether an entry is layer `id` or something in it (not a faded group with it inside). */
bool entry_of(const Entry &e, uint64_t id)
{
  const auto end = e.chain.begin() + std::ptrdiff_t(e.down);
  return std::find(e.chain.begin(), end, id) != end;
}

void add_inside(const Layer &layer, std::vector<uint64_t> &r_ids)
{
  for (const Layer &child : layer.children) {
    r_ids.push_back(child.id);
    add_inside(child, r_ids);
  }
}

bool holds(const Layer &layer, uint64_t id)
{
  for (const Layer &child : layer.children) {
    if (child.id == id || holds(child, id)) {
      return true;
    }
  }
  return false;
}

/* The first rule inside a faded group that names a layer outside it: it moves the whole group. */
bool rule_leaving(const Layer &group, const Layer &layer, DrawOrderRule *r_rule)
{
  for (const Layer &child : layer.children) {
    const DrawOrderRule rule = draw_order_rule(child.draw_order);
    if (rule.mode != DrawOrderMode::Normal && rule.target != group.id && !holds(group, rule.target)) {
      *r_rule = rule;
      return true;
    }
    if (rule_leaving(group, child, r_rule)) {
      return true;
    }
  }
  return false;
}

struct Flatten {
  const Document &doc;
  const LayerShown &shown;
  std::vector<Entry> entries;
  std::vector<Owner> owners;
  std::vector<uint64_t> chain;
  std::vector<const Layer *> masked;
  int counter = 0;

  void run(const std::vector<Layer> &list)
  {
    /* Bottom first, as drawn. */
    for (int i = int(list.size()) - 1; i >= 0; i--) {
      run(list[size_t(i)]);
    }
  }

  void run(const Layer &l)
  {
    if (!shown(l) || l.opacity <= 0.0f) {
      return;
    }
    const bool has_masks = !l.masks.empty() || l.clip_to_below;
    if (has_masks) {
      masked.push_back(&l);
    }
    chain.push_back(l.id);
    DrawOrderRule rule = draw_order_rule(l.draw_order);
    if (rule.mode == DrawOrderMode::Normal && isolated(doc, l)) {
      rule_leaving(l, l, &rule);
    }
    if (rule.mode != DrawOrderMode::Normal) {
      owners.push_back({l.id, rule, int(chain.size()), counter});
    }
    counter++;
    if (l.is_group() && !isolated(doc, l)) {
      run(l.children);
    }
    else {
      Entry e;
      e.step.layer = &l;
      e.step.masked = masked;
      e.chain = chain;
      e.down = chain.size();
      if (isolated(doc, l)) {
        add_inside(l, e.chain);
      }
      entries.push_back(std::move(e));
    }
    chain.pop_back();
    if (has_masks) {
      masked.pop_back();
    }
  }

  /* The rules found put to work. */
  void order();
};

void Flatten::order()
{
  std::vector<Entry> &list = entries;
  /* Outer rules first, so a group moves whole and a rule inside it then moves its own part; ties
   * in the Layers editor's order, bottom first. */
  std::stable_sort(owners.begin(), owners.end(), [](const Owner &a, const Owner &b) {
    return a.depth != b.depth ? a.depth < b.depth : a.order < b.order;
  });
  for (const Owner &o : owners) {
    bool moving = false, related = false, found = false;
    for (const Entry &e : list) {
      const bool mine = chain_has(e, o.id);
      moving |= mine;
      related |= mine && chain_has(e, o.rule.target);
      found |= !mine && chain_has(e, o.rule.target);
    }
    if (!moving || !found || related) {
      /* Nothing of it drawn, its target isn't drawn here, or one holds the other: as it is. */
      continue;
    }
    std::vector<Entry> block, rest;
    for (Entry &e : list) {
      (chain_has(e, o.id) ? block : rest).push_back(std::move(e));
    }
    int first = -1, last = -1;
    for (int i = 0; i < int(rest.size()); i++) {
      if (chain_has(rest[size_t(i)], o.rule.target)) {
        first = first < 0 ? i : first;
        last = i;
      }
    }
    const int at = o.rule.mode == DrawOrderMode::Front ? last + 1 : first;
    rest.insert(rest.begin() + at, std::make_move_iterator(block.begin()), std::make_move_iterator(block.end()));
    list = std::move(rest);
  }
}

const Layer *parent_of(const Document &doc, const Layer &layer)
{
  return layer_parent(const_cast<Document &>(doc), layer.id);
}

/* A layer whose mask follows Draw Order. */
struct Follower {
  const Layer *layer = nullptr;
  /* The drawings it is drawn on. */
  std::vector<uint64_t> onto;
  bool done = false;
};

/* The layers drawn in pieces, in the order their pieces are laid: each once those it lies on and those holding it are,
 * the lower first, so the upper one covers it where both lie on a layer. */
std::vector<Follower> followers_of(const Document &doc, bool render)
{
  std::vector<Follower> all;
  const auto find = [&](auto &&self, const std::vector<Layer> &list) -> void {
    for (int i = int(list.size()) - 1; i >= 0; i--) {
      const Layer &l = list[size_t(i)];
      if (const LayerMask *card = layer_follow_card(l, render)) {
        all.push_back({&l, mask_follow_drawings(doc, l, *card)});
      }
      self(self, l.children);
    }
  };
  find(find, doc.layers);
  if (all.size() < 2) {
    return all;
  }
  /* Whether `f` lies on a drawing of `other`. */
  const auto lies_on = [&](const Follower &f, const Follower &other) {
    return std::any_of(f.onto.begin(), f.onto.end(), [&](uint64_t id) { return layer_inside(doc, id, other.layer->id); });
  };
  /* On a pattern that lies only where this one does itself (both clipped to a dress, and in its group), it would be laid
   * twice, once on the dress and once on that pattern over it. */
  std::vector<std::vector<uint64_t>> onto(all.size());
  for (size_t i = 0; i < all.size(); i++) {
    onto[i] = all[i].onto;
    for (size_t k = 0; k < all.size(); k++) {
      const Follower &other = all[k];
      const bool within = k != i && std::all_of(other.onto.begin(), other.onto.end(), [&](uint64_t id) {
        return layer_inside(doc, id, all[i].layer->id) ||
               std::find(all[i].onto.begin(), all[i].onto.end(), id) != all[i].onto.end();
      });
      if (within) {
        std::erase_if(onto[i], [&](uint64_t id) { return layer_inside(doc, id, other.layer->id); });
      }
    }
  }
  for (size_t i = 0; i < all.size(); i++) {
    all[i].onto = std::move(onto[i]);
  }
  std::vector<Follower> sorted;
  while (sorted.size() < all.size()) {
    const auto waits = [&](const Follower &f) {
      return std::any_of(all.begin(), all.end(), [&](const Follower &other) {
        return !other.done && other.layer != f.layer &&
               (lies_on(f, other) || layer_inside(doc, f.layer->id, other.layer->id));
      });
    };
    auto next = std::find_if(all.begin(), all.end(), [&](const Follower &f) { return !f.done && !waits(f); });
    if (next == all.end()) {
      /* Each lies on the next, all round: the lowest is let go of those still to come. */
      next = std::find_if(all.begin(), all.end(), [](const Follower &f) { return !f.done; });
      std::erase_if(next->onto, [&](uint64_t id) {
        return std::any_of(all.begin(), all.end(), [&](const Follower &other) {
          return !other.done && other.layer != next->layer && layer_inside(doc, id, other.layer->id);
        });
      });
    }
    next->done = true;
    sorted.push_back(*next);
  }
  return sorted;
}

/* `f` taken out of its own place in `list` and laid piece by piece, straight after each drawing it lies on. One of them
 * drawn elsewhere (in a faded group, resolved by itself) gets its piece there. */
void lay_pieces(const Document &doc, const LayerShown &shown, const Follower &f, std::vector<Entry> &list)
{
  const Layer &layer = *f.layer;
  const auto shows = [&](const Layer &l) {
    for (const Layer *p = &l; p; p = parent_of(doc, *p)) {
      if (!shown(*p) || p->opacity <= 0.0f) {
        return false;
      }
    }
    return true;
  };
  if (std::none_of(list.begin(), list.end(), [&](const Entry &e) { return entry_of(e, layer.id); }) && !shows(layer)) {
    return;
  }
  std::vector<uint64_t> rest;
  for (const uint64_t id : f.onto) {
    const Layer *onto = layer_find(doc, id);
    if (onto && !shows(*onto) && std::none_of(list.begin(), list.end(), [&](const Entry &e) { return e.step.layer == onto; })) {
      rest.push_back(id);
    }
  }
  /* What is on layers that aren't drawn (left out by Local View, not rendered, hidden but masking still) stays where the
   * layer is. */
  if (rest.empty()) {
    std::erase_if(list, [&](const Entry &e) { return entry_of(e, layer.id); });
  }
  for (Entry &e : list) {
    if (entry_of(e, layer.id)) {
      e.step.pieces.push_back({layer.id, rest, true});
    }
  }
  /* The layer (a group: all it draws) with the masks of the groups holding it. */
  Flatten own{doc, shown};
  std::vector<const Layer *> above;
  for (const Layer *p = parent_of(doc, layer); p; p = parent_of(doc, *p)) {
    above.insert(above.begin(), p);
  }
  for (const Layer *p : above) {
    own.chain.push_back(p->id);
    if (!p->masks.empty() || p->clip_to_below) {
      own.masked.push_back(p);
    }
  }
  own.run(layer);
  own.order();
  std::vector<Entry> out;
  out.reserve(list.size() + own.entries.size() * f.onto.size());
  /* Pieces waiting for those already on the same drawing to go by: this one lies over them. */
  std::vector<std::pair<int, std::vector<Entry>>> waiting;
  const auto lay = [&](int depth) {
    while (!waiting.empty() && depth <= waiting.back().first) {
      std::vector<Entry> &laid = waiting.back().second;
      out.insert(out.end(), std::make_move_iterator(laid.begin()), std::make_move_iterator(laid.end()));
      waiting.pop_back();
    }
  };
  for (Entry &e : list) {
    lay(e.depth);
    const Layer &onto = *e.step.layer;
    if (std::find(f.onto.begin(), f.onto.end(), onto.id) != f.onto.end()) {
      std::vector<Entry> laid = own.entries;
      float opacity = 1.0f;
      for (const Layer *p : above) {
        opacity *= layer_inside(doc, onto.id, p->id) ? 1.0f : p->opacity;
      }
      for (Entry &piece : laid) {
        std::vector<const Layer *> masked = e.step.masked;
        for (const Layer *m : piece.step.masked) {
          /* (A group holding both cuts the drawing already, or the image it is in.) */
          if (std::find(masked.begin(), masked.end(), m) == masked.end() && !layer_inside(doc, onto.id, m->id)) {
            masked.push_back(m);
          }
        }
        piece.step.masked = std::move(masked);
        piece.step.pieces = e.step.pieces;
        piece.step.pieces.push_back({layer.id, {onto.id}, false});
        piece.step.opacity = opacity;
        piece.depth = e.depth + 1;
      }
      waiting.emplace_back(e.depth, std::move(laid));
    }
    out.push_back(std::move(e));
  }
  lay(0);
  list = std::move(out);
}

}  // namespace

uint64_t draw_step_id(const DrawStep &step)
{
  uint64_t id = step.layer->id;
  for (const MaskPiece &p : step.pieces) {
    id = (id ^ (p.layer << 1 | uint64_t(p.rest))) * 0x9e3779b97f4a7c15ull;
    for (const uint64_t onto : p.onto) {
      id = (id ^ (id >> 29) ^ onto) * 0xbf58476d1ce4e5b9ull;
    }
  }
  return id;
}

std::vector<DrawStep> draw_order_steps(const Document &doc, const std::vector<Layer> &scope, const LayerShown &shown,
                                       DrawPieces pieces)
{
  Flatten f{doc, shown};
  f.run(scope);
  f.order();
  std::vector<Entry> &list = f.entries;
  if (pieces != DrawPieces::None) {
    for (const Follower &follower : followers_of(doc, pieces == DrawPieces::Render)) {
      lay_pieces(doc, shown, follower, list);
    }
  }
  std::vector<DrawStep> steps;
  steps.reserve(list.size());
  for (Entry &e : list) {
    steps.push_back(std::move(e.step));
  }
  return steps;
}

static void expand(const Document &doc, const std::vector<Layer> &scope, const LayerShown &shown, DrawPieces pieces,
                   const DrawStep *outer, std::vector<DrawStep> &r_out)
{
  for (DrawStep &s : draw_order_steps(doc, scope, shown, pieces)) {
    if (outer) {
      s.masked.insert(s.masked.begin(), outer->masked.begin(), outer->masked.end());
      s.pieces.insert(s.pieces.begin(), outer->pieces.begin(), outer->pieces.end());
    }
    if (isolated(doc, *s.layer)) {
      expand(doc, s.layer->children, shown, pieces, &s, r_out);
    }
    else {
      r_out.push_back(std::move(s));
    }
  }
}

std::vector<DrawStep> draw_order_drawings(const Document &doc, const LayerShown &shown)
{
  std::vector<DrawStep> out;
  expand(doc, doc.layers, shown, DrawPieces::Viewport, nullptr, out);
  return out;
}

std::vector<const Layer *> draw_order_layers(const Document &doc, const LayerShown &shown)
{
  std::vector<DrawStep> steps;
  expand(doc, doc.layers, shown, DrawPieces::None, nullptr, steps);
  std::vector<const Layer *> out;
  out.reserve(steps.size());
  for (const DrawStep &s : steps) {
    out.push_back(s.layer);
  }
  return out;
}

std::string draw_order_label(const Document &doc, float value)
{
  const DrawOrderRule rule = draw_order_rule(value);
  if (rule.mode == DrawOrderMode::Normal) {
    return "Normal";
  }
  const Layer *target = layer_find(doc, rule.target);
  const std::string name = target ? target->name : "a deleted layer";
  return std::string(rule.mode == DrawOrderMode::Front ? "In Front Of " : "Behind ") + name +
         (target ? "" : " (missing)");
}

void layer_draw_order_set(Document &doc, Layer &layer, const DrawOrderRule &rule)
{
  const float value = draw_order_value(rule);
  Channel<float> &ch = layer.draw_order_keys;
  const int frame = doc.frame_current;
  if (frame != 0 && !ch.animated()) {
    /* The setup keeps what it had (Normal, or its setting at rest), without the order an action bone gives it here. */
    ch.set_key(0, (ch.has_last ? ch.last : layer.draw_order) - ch.from_action_bones);
  }
  if (frame != 0 || ch.animated()) {
    ch.set_key(frame, value);
  }
  layer.draw_order = value;
  ch.from_action_bones = 0.0f;
  ch.last = value;
  ch.has_last = true;
}

bool layer_inside(const Document &doc, uint64_t layer, uint64_t ancestor)
{
  for (const Layer *l = layer_find(doc, layer); l; l = layer_parent(const_cast<Document &>(doc), l->id)) {
    if (l->id == ancestor) {
      return true;
    }
  }
  return false;
}

uint64_t draw_order_pick_target(const Document &doc, uint64_t hit, const std::vector<uint64_t> &moving)
{
  uint64_t picked = hit;
  for (const Layer *p = layer_parent(const_cast<Document &>(doc), hit); p; p = layer_parent(const_cast<Document &>(doc), p->id)) {
    if (std::any_of(moving.begin(), moving.end(), [&](uint64_t id) { return layer_inside(doc, id, p->id); })) {
      break;
    }
    picked = p->id;
  }
  return picked;
}

const Layer *draw_order_faded_group(const Document &doc, uint64_t layer)
{
  const Layer *outer = nullptr;
  const Layer *l = layer_find(doc, layer);
  for (l = l ? layer_parent(const_cast<Document &>(doc), l->id) : nullptr; l;
       l = layer_parent(const_cast<Document &>(doc), l->id))
  {
    if (isolated(doc, *l)) {
      outer = l;
    }
  }
  return outer;
}

}  // namespace oanim
