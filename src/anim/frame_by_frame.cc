#include "anim/frame_by_frame.hh"

#include <algorithm>
#include <memory>
#include <set>

#include "anim/animation.hh"
#include "anim/edit_pose.hh"
#include "core/log.hh"
#include "core/profile.hh"
#include "data/document.hh"
#include "data/layer.hh"

namespace oanim {

/* --- Finding ------------------------------------------------------------------------------------ */

bool layer_is_frames(const Layer &layer)
{
  return layer.frame_by_frame;
}

/* Holds artwork of its own, not a group. */
static bool holds_artwork(const Layer &layer)
{
  return layer.frame_by_frame && !layer.is_group();
}

const Layer *frames_owner(const Document &doc, uint64_t id)
{
  const Layer *layer = layer_find(doc, id);
  if (!layer || !layer->frame_by_frame) {
    return nullptr;
  }
  const Layer *parent = layer->is_group() ? nullptr : layer_parent(doc, id);
  return parent && parent->frame_by_frame ? parent : layer;
}

Layer *frames_owner(Document &doc, uint64_t id)
{
  const Layer *owner = frames_owner(static_cast<const Document &>(doc), id);
  return owner ? layer_find(doc, owner->id) : nullptr;
}

FrameDrawing *frame_drawing_find(Layer &layer, int id)
{
  for (FrameDrawing &d : layer.frame_drawings) {
    if (d.id == id) {
      return &d;
    }
  }
  return nullptr;
}

const FrameDrawing *frame_drawing_find(const Layer &layer, int id)
{
  return frame_drawing_find(const_cast<Layer &>(layer), id);
}

static int as_id(float value)
{
  return value > 0.5f ? int(std::lround(value)) : 0;
}

int frame_drawing_at(const Layer &owner, int frame)
{
  return as_id(owner.frame_keys.animated() ? owner.frame_keys.evaluate(std::max(frame, 0)) : owner.frame_value);
}

int frame_drawing_now(const Layer &owner)
{
  return as_id(owner.frame_action_set ? owner.frame_action : owner.frame_value);
}

/* The frame `layer` shows: while an action is open those outside its bone layer hold frame 0 (evaluate_layers). */
static int frame_shown(const Document &doc, const Layer &layer)
{
  return layer_keys_editable(doc, layer.id) ? std::max(doc.frame_current, 0) : 0;
}

/* Whether `owner`'s channel holds the keys of the action being edited, its main timeline put away. */
static bool in_open_action(const Document &doc, const Layer &owner)
{
  return !doc.action.empty() && layer_keys_editable(doc, owner.id);
}

/* The frame an edit of the timing at `frame` is for: in an open action the first it plays, frame 0 being every timeline's. */
static int edited_frame(const Document &doc, const Layer &owner, int frame)
{
  return std::clamp(frame, in_open_action(doc, owner) ? 1 : 0, KEY_FRAME_LAST);
}

/* The drawing the timing shows on the frame shown, after it was changed. */
static void value_from_keys(const Document &doc, Layer &owner, float unkeyed)
{
  Channel<float> &ch = owner.frame_keys;
  owner.frame_value = ch.animated() ? ch.evaluate(frame_shown(doc, owner)) : unkeyed;
  ch.last = owner.frame_value;
  ch.has_last = true;
}

/* The timeline's own keys, also while an action is open (the channel holds the action's then). */
static const std::vector<Key<float>> &timeline_keys_of(const Channel<float> &ch)
{
  const auto it = ch.actions.find("");
  return it != ch.actions.end() ? it->second : ch.keys;
}
static const std::vector<Key<float>> &timeline_keys(const Layer &owner)
{
  return timeline_keys_of(owner.frame_keys);
}

std::vector<int> frame_drawings_in_order(const Layer &owner)
{
  std::vector<int> order;
  std::set<int> seen;
  const auto add = [&](int id) {
    if (id != 0 && seen.insert(id).second) {
      order.push_back(id);
    }
  };
  const std::vector<Key<float>> &keys = timeline_keys(owner);
  if (keys.empty()) {
    add(as_id(owner.frame_value));
  }
  for (const Key<float> &k : keys) {
    add(as_id(k.value));
  }
  for (const FrameDrawing &d : owner.frame_drawings) {
    add(d.id);
  }
  std::erase_if(order, [&](int id) { return !frame_drawing_find(owner, id); });
  return order;
}

std::map<int, std::string> frame_drawing_names(const Layer &owner)
{
  std::map<int, std::string> names;
  int number = 0;
  for (const int id : frame_drawings_in_order(owner)) {
    const FrameDrawing *d = frame_drawing_find(owner, id);
    if (d) {
      number++;
      names[id] = d->name.empty() ? "Drawing " + std::to_string(number) : d->name;
    }
  }
  return names;
}

std::string frame_drawing_name(const Layer &owner, int id)
{
  const std::map<int, std::string> names = frame_drawing_names(owner);
  const auto it = names.find(id);
  return it != names.end() ? it->second : std::string("None");
}

/* --- Blocks ------------------------------------------------------------------------------------- */

static std::vector<FrameBlock> blocks_of(const std::vector<Key<float>> &keys, float unkeyed)
{
  std::vector<FrameBlock> blocks;
  if (keys.empty()) {
    if (as_id(unkeyed) != 0) {
      blocks.push_back({0, INT_MAX, as_id(unkeyed)});
    }
    return blocks;
  }
  for (size_t i = 0; i < keys.size(); i++) {
    if (as_id(keys[i].value) != 0) {
      blocks.push_back({keys[i].frame, i + 1 < keys.size() ? keys[i + 1].frame : INT_MAX, as_id(keys[i].value)});
    }
  }
  return blocks;
}

std::vector<FrameBlock> frame_blocks(const Layer &owner)
{
  return blocks_of(owner.frame_keys.keys, owner.frame_value);
}

static int block_index(const std::vector<FrameBlock> &blocks, int frame)
{
  frame = std::max(frame, 0);
  for (size_t i = 0; i < blocks.size(); i++) {
    if (blocks[i].start <= frame && frame < blocks[i].end) {
      return int(i);
    }
  }
  return -1;
}

const FrameBlock *frame_block_at(const std::vector<FrameBlock> &blocks, int frame)
{
  const int i = block_index(blocks, frame);
  return i >= 0 ? &blocks[size_t(i)] : nullptr;
}

int frame_drawing_uses(const Layer &owner, int id)
{
  const std::vector<FrameBlock> blocks = frame_blocks(owner);
  return int(std::count_if(blocks.begin(), blocks.end(), [&](const FrameBlock &b) { return b.drawing == id; }));
}

void frame_blocks_set(Document &doc, Layer &owner, std::vector<FrameBlock> blocks)
{
  std::erase_if(blocks, [](const FrameBlock &b) { return b.end <= b.start || b.drawing == 0; });
  std::sort(blocks.begin(), blocks.end(), [](const FrameBlock &a, const FrameBlock &b) { return a.start < b.start; });
  Channel<float> &ch = owner.frame_keys;
  const std::vector<Key<float>> before = ch.keys;
  /* Frame 0 belongs to every timeline: an action's own drawings start from frame 1, and it says what it shows with keys
   * even where that is one drawing, or none, on every frame (no keys: it shows the main timeline's). */
  const bool action = in_open_action(doc, owner);
  const int rest = action ? as_id(ch.animated() ? ch.evaluate(0) : owner.frame_value) : 0;
  if (action) {
    if (!blocks.empty() && blocks.front().start == 0 && blocks.front().drawing != rest) {
      blocks.front().start = 1;
      std::erase_if(blocks, [](const FrameBlock &b) { return b.end <= b.start; });
    }
    if (rest != 0 && (blocks.empty() || blocks.front().start != 0)) {
      blocks.insert(blocks.begin(), {0, 1, rest});
    }
  }
  ch.keys.clear();
  const float first = !blocks.empty() && blocks.front().start == 0 ? float(blocks.front().drawing) : 0.0f;
  /* The one drawing on every frame needs no key. */
  const bool steady = blocks.empty() || (blocks.size() == 1 && blocks[0].start == 0 && blocks[0].end == INT_MAX);
  if (!steady || action) {
    const auto put = [&](int frame, int drawing) {
      const auto had = std::find_if(before.begin(), before.end(), [&](const Key<float> &k) { return k.frame == frame; });
      Key<float> key;
      if (had != before.end()) {
        key = *had;
      }
      key.frame = frame;
      key.value = float(drawing);
      key.interp = Interp::Step;
      ch.keys.push_back(std::move(key));
    };
    if (blocks.empty() || blocks.front().start != 0) {
      put(0, 0);
    }
    for (size_t i = 0; i < blocks.size(); i++) {
      put(blocks[i].start, blocks[i].drawing);
      if (blocks[i].end != INT_MAX && (i + 1 == blocks.size() || blocks[i + 1].start > blocks[i].end)) {
        put(blocks[i].end, 0);
      }
    }
    if (steady && action) {
      put(1, blocks.empty() ? 0 : blocks.front().drawing);
    }
  }
  value_from_keys(doc, owner, first);
  frame_drawings_show(doc);
}

/* The first frame of a block that is played: frame 0 is the setup. */
static int played_start(const FrameBlock &b)
{
  return std::max(b.start, 1);
}

std::string frame_shown_text(const Layer &owner, int frame)
{
  const std::vector<FrameBlock> blocks = frame_blocks(owner);
  const FrameBlock *b = frame_block_at(blocks, frame);
  if (!b) {
    return "";
  }
  const int first = played_start(*b), uses = frame_drawing_uses(owner, b->drawing);
  std::string text = frame_drawing_name(owner, b->drawing);
  text += b->end == INT_MAX     ? (b->start == 0 && blocks.size() == 1 ? ", on every frame" : ", from frame " + std::to_string(first) + " on") :
          b->end - first <= 1 ? ", frame " + std::to_string(first) :
                                ", frames " + std::to_string(first) + " to " + std::to_string(b->end - 1);
  return text + (uses > 1 ? ", shown " + std::to_string(uses) + " times" : "");
}

bool frame_blocks_hold(std::vector<FrameBlock> &blocks, int frame, int length, bool push)
{
  const int i = block_index(blocks, frame);
  if (i < 0 || length < 1) {
    return false;
  }
  FrameBlock &b = blocks[size_t(i)];
  const int was = b.end, end = played_start(b) + length;
  if (end == was) {
    return false;
  }
  b.end = end;
  for (size_t j = size_t(i) + 1; j < blocks.size(); j++) {
    if (push) {
      blocks[j].start += end - was;
      blocks[j].end += blocks[j].end == INT_MAX ? 0 : end - was;
    }
    else if (blocks[j].start == was || blocks[j].start < end) {
      blocks[j].start = blocks[j].start == was ? end : std::max(blocks[j].start, end);
    }
  }
  return true;
}

bool frame_hold_set(Document &doc, Layer &owner, int frame, int length, bool push)
{
  std::vector<FrameBlock> blocks = frame_blocks(owner);
  if (!frame_blocks_hold(blocks, edited_frame(doc, owner, frame), length, push)) {
    return false;
  }
  frame_blocks_set(doc, owner, std::move(blocks));
  return true;
}

bool frame_step_set(Document &doc, Layer &owner, int step, int first, int last)
{
  std::vector<FrameBlock> blocks = frame_blocks(owner);
  bool any = false;
  int moved = 0;
  for (FrameBlock &b : blocks) {
    const bool picked = b.start <= last && b.end > first;
    b.start += b.start == 0 ? 0 : moved;
    if (b.end == INT_MAX) {
      continue;
    }
    b.end += moved;
    if (picked) {
      const int end = played_start(b) + std::max(step, 1);
      any = any || end != b.end;
      moved += end - b.end;
      b.end = end;
    }
  }
  if (any) {
    frame_blocks_set(doc, owner, std::move(blocks));
  }
  return any;
}

/* The start of the first block after `frame`, INT_MAX with none. */
static int next_start(const std::vector<FrameBlock> &blocks, int frame)
{
  for (const FrameBlock &b : blocks) {
    if (b.start > frame) {
      return b.start;
    }
  }
  return INT_MAX;
}

bool frame_drawing_place(Document &doc, Layer &owner, int frame, int id)
{
  if (!frame_drawing_find(owner, id)) {
    return false;
  }
  frame = edited_frame(doc, owner, frame);
  std::vector<FrameBlock> blocks = frame_blocks(owner);
  if (const int i = block_index(blocks, frame); i >= 0) {
    if (blocks[size_t(i)].drawing == id) {
      return false;
    }
    blocks[size_t(i)].drawing = id;
  }
  else {
    blocks.push_back({frame, next_start(blocks, frame), id});
  }
  frame_blocks_set(doc, owner, std::move(blocks));
  return true;
}

/* --- The drawing shown --------------------------------------------------------------------------- */

/* Keeps what `layer` shows in its list. */
static void store(Layer &layer)
{
  if (!holds_artwork(layer) || layer.frame_loaded == 0) {
    return;
  }
  FrameDrawing *d = frame_drawing_find(layer, layer.frame_loaded);
  if (!d) {
    FrameDrawing made;
    made.id = layer.frame_loaded;
    layer.frame_drawings.push_back(std::move(made));
    d = &layer.frame_drawings.back();
  }
  if (layer.is_raster()) {
    if (layer.raster.tiles.empty()) {
      d->raster = nullptr;
    }
    else if (!d->raster || !(*d->raster == layer.raster)) {
      d->raster = std::make_shared<const RasterImage>(layer.raster);
    }
    return;
  }
  if (layer.drawing.points.empty() && layer.drawing.curves.empty()) {
    d->vector = nullptr;
  }
  else if (!d->vector || !(*d->vector == layer.drawing)) {
    d->vector = std::make_shared<const VectorDrawing>(layer.drawing);
  }
}

static void load(Layer &layer, int id)
{
  if (layer.frame_loaded == id) {
    return;
  }
  store(layer);
  const FrameDrawing *d = id != 0 ? frame_drawing_find(layer, id) : nullptr;
  if (layer.is_raster()) {
    RasterImage image;
    if (d && d->raster) {
      image = *d->raster;
    }
    else {
      image.pixel_size = layer.raster.pixel_size;
    }
    image.show_tiles = layer.raster.show_tiles;
    layer.raster = std::move(image);
  }
  else {
    layer.drawing = d && d->vector ? *d->vector : VectorDrawing();
  }
  layer.frame_loaded = id;
  layer_touch(layer);
}

template<typename F> static void each_layer(std::vector<Layer> &layers, F &&f)
{
  for (Layer &layer : layers) {
    f(layer);
    each_layer(layer.children, f);
  }
}

/* Each frame-by-frame layer or group with a timing of its own, and the layers it times. */
template<typename F> static void each_owner(std::vector<Layer> &layers, F &&f)
{
  for (Layer &layer : layers) {
    if (!layer.frame_by_frame) {
      each_owner(layer.children, f);
      continue;
    }
    std::vector<Layer *> held;
    if (layer.is_group()) {
      for (Layer &child : layer.children) {
        /* (One just put in follows it once it is mended.) */
        if (holds_artwork(child) && child.frame_group) {
          held.push_back(&child);
        }
      }
    }
    else {
      held.push_back(&layer);
    }
    f(layer, held);
  }
}

void frame_drawings_show(Document &doc)
{
  if (doc.frames_held) {
    return;
  }
  each_owner(doc.layers, [&](Layer &owner, const std::vector<Layer *> &held) {
    const int id = frame_drawing_now(owner);
    const int shown = frame_drawing_find(owner, id) ? id : 0;
    for (Layer *layer : held) {
      /* What was drawn where nothing is shown waits to be made a drawing (frame_drawings_adopt). */
      load(*layer, shown);
    }
  });
}

void frame_drawings_store(Document &doc)
{
  each_layer(doc.layers, [](Layer &layer) { store(layer); });
}

bool frames_empty_here(const Document &doc)
{
  if (frame_number(doc.frame_current) == 0) {
    return false;
  }
  const Layer *active = layer_find(doc, doc.active_layer);
  const Layer *owner = active && holds_artwork(*active) ? frames_owner(doc, active->id) : nullptr;
  return owner && !frame_drawing_find(*owner, frame_drawing_now(*owner));
}

bool frames_pose_hold(Layer &layer)
{
  const FrameDrawing *d = holds_artwork(layer) && layer.frame_loaded != 0 ? frame_drawing_find(layer, layer.frame_loaded) : nullptr;
  if (!d || !d->vector) {
    return false;
  }
  const VectorDrawing &was = *d->vector;
  VectorDrawing &now = layer.drawing;
  if (was.points.size() != now.points.size() || was.curves.size() != now.curves.size()) {
    return false;
  }
  for (size_t i = 0; i < was.points.size(); i++) {
    if (was.points[i].id != now.points[i].id) {
      return false;
    }
  }
  for (size_t c = 0; c < was.curves.size(); c++) {
    if (was.curves[c].points.size() != now.curves[c].points.size()) {
      return false;
    }
  }
  bool any = false;
  const auto back = [&](auto &value, const auto &rest) {
    if (!(value == rest)) {
      value = rest;
      any = true;
    }
  };
  for (size_t i = 0; i < was.points.size(); i++) {
    back(now.points[i].pos, was.points[i].pos);
    back(now.points[i].transform, was.points[i].transform);
    back(now.points[i].radius, was.points[i].radius);
  }
  for (size_t c = 0; c < was.curves.size(); c++) {
    for (size_t i = 0; i < was.curves[c].points.size(); i++) {
      const CurvePoint &p = was.curves[c].points[i];
      CurvePoint &q = now.curves[c].points[i];
      back(q.curvature, p.curvature);
      if (p.handles_set && q.handles_set) {
        back(q.handle_in, p.handle_in);
        back(q.handle_out, p.handle_out);
        back(q.change_in, p.change_in);
        back(q.change_out, p.change_out);
      }
    }
  }
  return any;
}

void frame_drawings_clear_action(std::vector<Layer> &layers)
{
  each_layer(layers, [](Layer &layer) {
    layer.frame_action = 0.0f;
    layer.frame_action_set = false;
  });
}

int frame_drawing_add(Layer &owner, const std::string &name)
{
  FrameDrawing d;
  for (const FrameDrawing &have : owner.frame_drawings) {
    owner.frame_next_id = std::max(owner.frame_next_id, have.id + 1);
  }
  d.id = owner.frame_next_id++;
  d.name = name;
  owner.frame_drawings.push_back(std::move(d));
  return owner.frame_drawings.back().id;
}

void frame_drawings_adopt(Document &doc, int frame)
{
  if (doc.frames_held) {
    return;
  }
  each_owner(doc.layers, [&](Layer &owner, const std::vector<Layer *> &held) {
    const bool drawn = std::any_of(held.begin(), held.end(), [](const Layer *l) {
      return l->frame_loaded == 0 && (l->is_raster() ? !l->raster.tiles.empty() : !l->drawing.points.empty());
    });
    if (!drawn) {
      return;
    }
    if (frame_number(frame) != 0 && !layer_keys_editable(doc, owner.id)) {
      /* Outside the open action it holds frame 0, where it shows nothing: there is no frame to put it on. */
      for (Layer *layer : held) {
        if (layer->frame_loaded == 0) {
          layer->drawing = VectorDrawing();
          layer->raster.tiles.clear();
          layer_touch(*layer);
        }
      }
      action_outside_report(doc, owner.name, 1);
      return;
    }
    const int id = frame_drawing_add(owner);
    for (Layer *layer : held) {
      if (layer->frame_loaded == 0) {
        layer->frame_loaded = id;
        store(*layer);
      }
    }
    const int at = std::max(frame, 0);
    const int now = doc.frame_current;
    doc.frame_current = frame;
    if (at == 0 && in_open_action(doc, owner)) {
      /* Frame 0 belongs to every timeline: it is what they all rest on. */
      if (owner.frame_keys.animated()) {
        owner.frame_keys.set_key(0, float(id)).interp = Interp::Step;
      }
      value_from_keys(doc, owner, float(id));
      frame_drawings_show(doc);
    }
    else {
      std::vector<FrameBlock> blocks = frame_blocks(owner);
      blocks.push_back({at, next_start(blocks, at), id});
      frame_blocks_set(doc, owner, std::move(blocks));
    }
    doc.frame_current = now;
    if (now == frame && frame_number(now) != 0) {
      document_edit_mode_set(doc, EditMode::EditFrameZero);
    }
  });
}

/* --- New, Duplicate, Delete ---------------------------------------------------------------------- */

/* The layers `owner` times (itself when it isn't a group). */
static std::vector<Layer *> held_by(Layer &owner)
{
  std::vector<Layer *> held;
  if (!owner.is_group()) {
    held.push_back(&owner);
  }
  for (Layer &child : owner.children) {
    if (holds_artwork(child)) {
      held.push_back(&child);
    }
  }
  return held;
}

int frame_drawing_new(Document &doc, Layer &owner, FrameNew kind, int frame, int step, bool here, int *r_id)
{
  frame = edited_frame(doc, owner, frame);
  step = std::clamp(step, 1, FRAME_STEP_MOST);
  std::vector<FrameBlock> blocks = frame_blocks(owner);
  const int i = block_index(blocks, frame);
  int at = frame, from = 0;
  FrameBlock made;
  if (i < 0) {
    made = {frame, next_start(blocks, frame), 0};
  }
  else {
    FrameBlock &b = blocks[size_t(i)];
    from = b.drawing;
    /* On frame 0 or 1 of a drawing from frame 0: at its start, as frame 0 isn't played. */
    if (frame > played_start(b)) {
      made = {frame, b.end, 0};
      b.end = frame;
    }
    else if (here) {
      return -1;
    }
    else {
      const int hold = kind != FrameNew::Blank && b.end != INT_MAX ? b.end - played_start(b) : step;
      at = played_start(b) + hold;
      if (b.end > at) {
        made = {at, b.end, 0};
        b.end = at;
      }
      else {
        at = b.end;
        const int next = next_start(blocks, b.start);
        const int room = next == INT_MAX ? hold : next - at;
        const int push = std::max(hold - room, 0);
        for (size_t j = size_t(i) + 1; j < blocks.size(); j++) {
          blocks[j].start += push;
          blocks[j].end += blocks[j].end == INT_MAX ? 0 : push;
        }
        made = {at, at + hold, 0};
      }
    }
  }
  const std::vector<Layer *> held = held_by(owner);
  for (Layer *layer : held) {
    store(*layer);
  }
  const int id = frame_drawing_add(owner);
  made.drawing = id;
  if (kind == FrameNew::Duplicate && from != 0) {
    for (Layer *layer : held) {
      const FrameDrawing *source = frame_drawing_find(*layer, from);
      if (!source) {
        continue;
      }
      FrameDrawing copy = *source;
      copy.id = id;
      copy.name.clear();
      copy.mark = FrameMark::None;
      if (FrameDrawing *have = frame_drawing_find(*layer, id)) {
        *have = std::move(copy);
      }
      else {
        layer->frame_drawings.push_back(std::move(copy));
      }
    }
  }
  blocks.push_back(made);
  frame_blocks_set(doc, owner, std::move(blocks));
  if (r_id) {
    *r_id = id;
  }
  return at;
}

int frame_drawing_copy(Layer &owner, int id)
{
  if (!frame_drawing_find(owner, id)) {
    return 0;
  }
  const int copy = frame_drawing_add(owner, "");
  for (Layer *layer : held_by(owner)) {
    store(*layer);
    const FrameDrawing *from = frame_drawing_find(*layer, id);
    FrameDrawing made = from ? *from : FrameDrawing();
    made.id = copy;
    made.name.clear();
    made.mark = FrameMark::None;
    if (FrameDrawing *there = frame_drawing_find(*layer, copy)) {
      *there = std::move(made);
    }
    else {
      layer->frame_drawings.push_back(std::move(made));
    }
  }
  return copy;
}

bool frame_drawing_delete(Document &doc, Layer &owner, int id)
{
  if (!frame_drawing_find(owner, id)) {
    return false;
  }
  const bool action = in_open_action(doc, owner);
  std::vector<FrameBlock> blocks = frame_blocks(owner);
  const auto gone = [&](Layer &layer) {
    std::erase_if(layer.frame_drawings, [&](const FrameDrawing &d) { return d.id == id; });
    if (holds_artwork(layer) && layer.frame_loaded == id) {
      layer.frame_loaded = 0;
      layer.drawing = VectorDrawing();
      layer.raster.tiles.clear();
      layer_touch(layer);
    }
  };
  for (Layer *layer : held_by(owner)) {
    gone(*layer);
  }
  gone(owner);
  /* The other timelines' keys that show it show nothing. */
  for (auto &[name, keys] : owner.frame_keys.actions.writable()) {
    for (Key<float> &k : keys) {
      k.value = as_id(k.value) == id ? 0.0f : k.value;
    }
  }
  if (action) {
    /* (Its keys stay where they are: an action without any of its own gets none by this.) */
    frame_keys_mend(owner);
    value_from_keys(doc, owner, as_id(owner.frame_value) == id ? 0.0f : owner.frame_value);
    frame_drawings_show(doc);
    return true;
  }
  std::erase_if(blocks, [&](const FrameBlock &b) { return b.drawing == id; });
  frame_blocks_set(doc, owner, std::move(blocks));
  return true;
}

void frame_drawings_each_shown(Layer &layer, const std::function<void()> &change)
{
  if (!holds_artwork(layer)) {
    change();
    return;
  }
  if (layer.frame_loaded != 0) {
    change();
  }
  for (FrameDrawing &d : layer.frame_drawings) {
    if (!d.vector || d.id == layer.frame_loaded) {
      continue;
    }
    VectorDrawing now = *d.vector;
    std::swap(layer.drawing, now);
    change();
    std::swap(layer.drawing, now);
    if (!(now == *d.vector)) {
      d.vector = std::make_shared<const VectorDrawing>(std::move(now));
    }
  }
}

void frame_drawings_each(Layer &layer, const std::function<void(VectorDrawing &)> &change)
{
  for (FrameDrawing &d : layer.frame_drawings) {
    if (d.vector && d.id != layer.frame_loaded) {
      VectorDrawing now = *d.vector;
      change(now);
      if (!(now == *d.vector)) {
        d.vector = std::make_shared<const VectorDrawing>(std::move(now));
      }
    }
  }
}

void frame_pictures_each(Layer &layer, const std::function<void(RasterImage &)> &change)
{
  for (FrameDrawing &d : layer.frame_drawings) {
    if (d.raster && d.id != layer.frame_loaded) {
      RasterImage now = *d.raster;
      change(now);
      d.raster = std::make_shared<const RasterImage>(std::move(now));
    }
  }
}

void frame_drawings_change(Layer &layer, const std::function<void(int, VectorDrawing &)> &change)
{
  store(layer);
  for (FrameDrawing &d : layer.frame_drawings) {
    if (!d.vector) {
      continue;
    }
    VectorDrawing now = *d.vector;
    change(d.id, now);
    if (now == *d.vector) {
      continue;
    }
    d.vector = std::make_shared<const VectorDrawing>(std::move(now));
    if (d.id == layer.frame_loaded) {
      layer.drawing = *d.vector;
    }
  }
  layer_touch(layer);
}

const VectorDrawing *frame_artwork(const Layer &layer, int id)
{
  if (id != 0 && layer.frame_loaded == id) {
    return &layer.drawing;
  }
  const FrameDrawing *d = frame_drawing_find(layer, id);
  return d ? d->vector.get() : nullptr;
}

const RasterImage *frame_picture(const Layer &layer, int id)
{
  if (id != 0 && layer.frame_loaded == id) {
    return &layer.raster;
  }
  const FrameDrawing *d = frame_drawing_find(layer, id);
  return d ? d->raster.get() : nullptr;
}

/* --- To frame by frame, in and out of groups ------------------------------------------------------ */

std::string layer_to_frames_refuses(const Document &doc, const Layer &layer)
{
  if (layer.frame_by_frame) {
    return layer.name + " is frame by frame already";
  }
  if (layer.is_reference() || layer.is_gradient() || !(layer.type == LayerType::Vector || layer.is_raster())) {
    return "Only a vector or raster layer can be made frame by frame";
  }
  for (const Layer *other : document_layers_flat(doc)) {
    for (const Modifier &m : other->modifiers) {
      if (m.deform_layer == layer.id) {
        return layer.name + " is the shape " + other->name + "'s " + deform_type_name(m.type) +
               " bends by: frame by frame drawings can't drive a deform";
      }
    }
  }
  return "";
}

int layer_to_frames(Document &doc, Layer &layer)
{
  int keyed = 0;
  const auto drop = [&](auto &ch, auto &value) {
    keyed += ch.animated() || !ch.actions.empty() ? 1 : 0;
    if (ch.animated()) {
      value = ch.evaluate(0);
    }
    else {
      value -= ch.from_action_bones;
    }
    const bool traced = ch.traced, by_hand = ch.keyed_by_hand;
    ch = {};
    ch.traced = traced;
    ch.keyed_by_hand = by_hand;
  };
  for (MeshPoint &p : layer.drawing.points) {
    const float2 rest = point_setup_pos(p);
    drop(p.pos_keys, p.transform);
    drop(p.radius_keys, p.radius);
    p.pos = p.setup_pos = rest;
    p.transform = {};
  }
  for (Curve &curve : layer.drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      const float2 in = handle_setup(cp, true), out = handle_setup(cp, false);
      drop(cp.curvature_keys, cp.curvature);
      drop(cp.handle_in_keys, cp.change_in);
      drop(cp.handle_out_keys, cp.change_out);
      cp.handle_in = cp.setup_in = in;
      cp.handle_out = cp.setup_out = out;
      cp.change_in = cp.change_out = {};
    }
  }
  for (Shape &shape : layer.drawing.shapes) {
    drop(shape.smoothing_keys, shape.smoothing);
    shape_each_color(shape, [&](ColorKeys &keys, Color &color, bool /*fill*/) {
      for (size_t i = 0; i < COLOR_PARTS && keys.made(); i++) {
        drop(keys[i], color_part(color, i));
      }
      color = keys.made() ? color_in_range(color) : color;
      keys.clear();
    });
  }
  layer.frame_by_frame = true;
  layer.key_whole_drawing = false;
  const int id = frame_drawing_add(layer);
  layer.frame_loaded = id;
  store(layer);
  frame_blocks_set(doc, layer, {{0, INT_MAX, id}});
  layer_touch(layer);
  return keyed;
}

/* How `mine`'s drawings go with `theirs`: the same blocks, and one drawing for one all through. The frames where they
 * don't, in `r_frames`. */
static bool timings_match(const std::vector<FrameBlock> &mine, const std::vector<FrameBlock> &theirs, std::map<int, int> &r_map,
                          std::set<int> &r_frames)
{
  std::map<int, int> back;
  for (const auto &[from, to] : r_map) {
    back[to] = from;
  }
  for (const FrameBlock &b : mine) {
    const auto same = std::find_if(theirs.begin(), theirs.end(),
                                   [&](const FrameBlock &t) { return t.start == b.start && t.end == b.end; });
    if (same == theirs.end()) {
      r_frames.insert(b.start);
      continue;
    }
    const auto [to, added] = r_map.try_emplace(b.drawing, same->drawing);
    const auto [from, new_back] = back.try_emplace(same->drawing, b.drawing);
    if (to->second != same->drawing || from->second != b.drawing) {
      r_frames.insert(b.start);
    }
  }
  for (const FrameBlock &t : theirs) {
    if (std::none_of(mine.begin(), mine.end(), [&](const FrameBlock &b) { return b.start == t.start && b.end == t.end; })) {
      r_frames.insert(t.start);
    }
  }
  return r_frames.empty();
}

/* Every timeline of `owner` as blocks: the main one under "", and each action that keys it. Frame 0 is the same in all. */
static std::map<std::string, std::vector<FrameBlock>> timelines_of(const Document &doc, const Layer &owner)
{
  const Channel<float> &ch = owner.frame_keys;
  const bool open = in_open_action(doc, owner);
  const float rest = ch.animated() ? ch.evaluate(0) : owner.frame_value;
  std::map<std::string, std::vector<FrameBlock>> timelines;
  const auto add = [&](const std::string &name, std::vector<Key<float>> keys) {
    if (!keys.empty() && keys.front().frame > 0) {
      Key<float> at_rest;
      at_rest.value = rest;
      keys.insert(keys.begin(), at_rest);
    }
    timelines[name] = blocks_of(keys, rest);
  };
  add("", {});
  for (const auto &[name, keys] : ch.actions) {
    if (!keys.empty()) {
      add(name, keys);
    }
  }
  if (!open || !ch.keys.empty()) {
    add(open ? doc.action : std::string(), ch.keys);
  }
  return timelines;
}

/* Whether `mine` and `theirs` show the same drawings by turns in every timeline `mine` keys: which goes with which, and
 * where they don't, the timeline and its frames. */
static bool timelines_match(const std::map<std::string, std::vector<FrameBlock>> &mine,
                            const std::map<std::string, std::vector<FrameBlock>> &theirs, std::map<int, int> &r_map,
                            std::string &r_timeline, std::set<int> &r_frames)
{
  for (const auto &[name, blocks] : mine) {
    const auto it = theirs.find(name);
    if (!timings_match(blocks, it != theirs.end() ? it->second : theirs.at(""), r_map, r_frames)) {
      r_timeline = name;
      return false;
    }
  }
  return true;
}

static std::string frames_said(const std::set<int> &frames)
{
  std::string text;
  size_t n = 0;
  for (const int f : frames) {
    if (n == 4 && frames.size() > 5) {
      text += " and more";
      break;
    }
    text += (n == 0 ? "" : n + 1 == frames.size() ? " and " : ", ") + std::to_string(f);
    n++;
  }
  return (frames.size() == 1 ? "frame " : "frames ") + text;
}

std::string frames_group_refuses(const Document &doc, const Layer &group, const Layer &layer)
{
  if (!group.frame_by_frame || !group.is_group()) {
    return "";
  }
  if (!holds_artwork(layer)) {
    return "A Frame by Frame Group holds only Frame by Frame layers" +
           std::string(layer_to_frames_refuses(doc, layer).empty() ? ": Convert to Frame by Frame first" : "");
  }
  /* (Its own timing, or the group's it is still in.) */
  const Layer *owner = layer.frame_group ? layer_find(doc, layer.frame_group->group) : &layer;
  if (!owner || !owner->frame_by_frame) {
    owner = &layer;
  }
  if (owner->id == group.id || group.frame_drawings.empty() || owner->frame_drawings.size() <= 1) {
    return "";
  }
  std::map<int, int> map;
  std::set<int> frames;
  std::string timeline;
  if (timelines_match(timelines_of(doc, *owner), timelines_of(doc, group), map, timeline, frames)) {
    return "";
  }
  return layer.name + "'s timing" + (timeline.empty() ? "" : " in " + timeline) + " differs from " + group.name + "'s at " +
         frames_said(frames);
}

std::map<int, FrameShown> frame_drawings_part(Document &doc, Layer &layer,
                                              const std::function<std::vector<float>(int, const FrameShown &)> &at,
                                              const std::function<int(const std::string &)> &last, int *r_added)
{
  Layer *group = layer.frame_group ? layer_find(doc, layer.frame_group->group) : nullptr;
  Layer &owner = group && group->frame_by_frame ? *group : layer;
  const std::vector<Layer *> held = held_by(owner);
  for (Layer *l : held) {
    store(*l);
  }
  std::map<int, FrameShown> shown;
  /* The drawings made of each, the first keeping its id, by what they get. */
  std::map<int, std::vector<std::pair<std::vector<float>, int>>> made;
  int added = 0;
  const auto drawing_on = [&](int id, const FrameShown &on) {
    const std::vector<float> gets = at(id, on);
    std::vector<std::pair<std::vector<float>, int>> &parts = made[id];
    for (const auto &[has, part] : parts) {
      if (has == gets) {
        return part;
      }
    }
    int part = id;
    if (!parts.empty()) {
      part = frame_drawing_copy(owner, id);
      added++;
    }
    parts.push_back({gets, part});
    shown[part] = on;
    return part;
  };
  const std::string open = in_open_action(doc, owner) ? doc.action : std::string();
  const int now = frame_drawing_now(owner);
  /* (The main timeline first: its drawings stay the ones they were.) */
  for (const auto &[name, blocks] : timelines_of(doc, owner)) {
    std::vector<std::pair<int, int>> starts;
    for (const FrameBlock &b : blocks) {
      if (!frame_drawing_find(owner, b.drawing)) {
        continue;
      }
      int on = b.drawing;
      for (int f = b.start; f == b.start || (f < b.end && f <= last(name)); f++) {
        if (const int part = drawing_on(b.drawing, {name, f}); part != on) {
          starts.push_back({f, part});
          on = part;
        }
      }
    }
    if (starts.empty()) {
      continue;
    }
    std::vector<Key<float>> &keys = name == open ? owner.frame_keys.keys : owner.frame_keys.actions[name];
    const auto put = [&](int frame, int id) {
      auto it = std::find_if(keys.begin(), keys.end(), [&](const Key<float> &k) { return k.frame >= frame; });
      if (it == keys.end() || it->frame != frame) {
        Key<float> key;
        key.frame = frame;
        key.interp = Interp::Step;
        it = keys.insert(it, key);
      }
      it->value = float(id);
    };
    if (keys.empty()) {
      /* The one drawing on every frame had no key. */
      put(0, blocks.front().drawing);
    }
    for (const auto &[frame, id] : starts) {
      put(frame, id);
    }
  }
  if (r_added) {
    *r_added = added;
  }
  if (added == 0) {
    return shown;
  }
  value_from_keys(doc, owner, owner.frame_value);
  const int id = owner.frame_action_set ? now : frame_drawing_now(owner);
  for (Layer *l : held) {
    load(*l, frame_drawing_find(owner, id) ? id : 0);
  }
  frames_group_link(owner);
  return shown;
}

/* `group`'s timing as its layers keep it. */
static FrameTiming timing_of(const Layer &group)
{
  FrameTiming timing;
  timing.group = group.id;
  timing.keys = group.frame_keys;
  /* (What a frame shows isn't the timing.) */
  timing.keys.last = 0.0f;
  timing.keys.has_last = false;
  timing.value = group.frame_keys.animated() ? 0.0f : group.frame_value;
  timing.drawings = group.frame_drawings;
  timing.next_id = group.frame_next_id;
  timing.step = group.frame_step;
  return timing;
}

static void follow(Layer &layer, const Layer &group)
{
  FrameTiming timing = timing_of(group);
  if (!layer.frame_group || !(*layer.frame_group == timing)) {
    layer.frame_group = std::make_shared<const FrameTiming>(std::move(timing));
  }
}

void frames_groups_link(Document &doc)
{
  each_layer(doc.layers, [](Layer &layer) { frames_group_link(layer); });
}

void frames_group_link(Layer &group)
{
  if (!group.frame_by_frame || !group.is_group()) {
    return;
  }
  for (Layer &child : group.children) {
    if (holds_artwork(child)) {
      follow(child, group);
    }
  }
}

/* Out of its group: the timing it followed is its own. */
static void timing_taken(Layer &layer)
{
  const std::shared_ptr<const FrameTiming> was = std::move(layer.frame_group);
  layer.frame_group = nullptr;
  if (!was) {
    return;
  }
  std::vector<FrameDrawing> drawings;
  for (const FrameDrawing &d : was->drawings) {
    const FrameDrawing *own = frame_drawing_find(layer, d.id);
    FrameDrawing kept = own ? *own : FrameDrawing();
    kept.id = d.id;
    kept.name = d.name;
    kept.mark = d.mark;
    drawings.push_back(std::move(kept));
  }
  layer.frame_drawings = std::move(drawings);
  layer.frame_next_id = was->next_id;
  layer.frame_step = was->step;
  layer.frame_keys = was->keys;
  layer.frame_value = was->value;
}

void frame_timing_own(const Document &doc, Layer &layer)
{
  store(layer);
  timing_taken(layer);
  /* (The timing kept doesn't say what the frame shown has: without it, it would show no drawing until the frame changes.) */
  value_from_keys(doc, layer, layer.frame_value);
}

/* A copy of `group`, or of a layer of it put back: it follows that timing already, by the same ids. */
static bool follows_already(const Layer &layer, const Layer &group)
{
  if (!layer.frame_group) {
    return false;
  }
  const FrameTiming &was = *layer.frame_group;
  return was.drawings.size() == group.frame_drawings.size() &&
         std::equal(was.drawings.begin(), was.drawings.end(), group.frame_drawings.begin(),
                    [](const FrameDrawing &a, const FrameDrawing &b) { return a.id == b.id; }) &&
         blocks_of(timeline_keys_of(was.keys), was.value) == blocks_of(timeline_keys(group), group.frame_value);
}

/* New in `group`: its own timing gives way to the group's. */
static void joins(const Document &doc, Layer &layer, Layer &group)
{
  if (group.frame_drawings.empty()) {
    /* An empty group takes the timing of the first layer put in it. */
    for (const FrameDrawing &d : layer.frame_drawings) {
      FrameDrawing named;
      named.id = d.id;
      named.name = d.name;
      named.mark = d.mark;
      group.frame_drawings.push_back(std::move(named));
    }
    group.frame_next_id = layer.frame_next_id;
    group.frame_step = layer.frame_step;
    group.frame_keys = layer.frame_keys;
    group.frame_value = layer.frame_value;
  }
  else {
    std::vector<FrameDrawing> drawings;
    int loaded = 0;
    if (layer.frame_drawings.size() <= 1) {
      for (const FrameDrawing &g : group.frame_drawings) {
        FrameDrawing copy = layer.frame_drawings.empty() ? FrameDrawing() : layer.frame_drawings.front();
        copy.id = g.id;
        copy.name.clear();
        copy.mark = FrameMark::None;
        drawings.push_back(std::move(copy));
      }
      loaded = layer.frame_loaded != 0 ? group.frame_drawings.front().id : 0;
    }
    else {
      std::map<int, int> map;
      std::set<int> frames;
      std::string timeline;
      timelines_match(timelines_of(doc, layer), timelines_of(doc, group), map, timeline, frames);
      for (const FrameDrawing &d : layer.frame_drawings) {
        const auto to = map.find(d.id);
        FrameDrawing copy = d;
        /* One never shown comes along as a spare of the group's. */
        copy.id = to != map.end() ? to->second : frame_drawing_add(group, d.name);
        copy.name.clear();
        copy.mark = FrameMark::None;
        loaded = d.id == layer.frame_loaded ? copy.id : loaded;
        drawings.push_back(std::move(copy));
      }
    }
    layer.frame_drawings = std::move(drawings);
    layer.frame_loaded = loaded;
    if (loaded == 0) {
      layer.drawing = VectorDrawing();
      layer.raster.tiles.clear();
    }
  }
  layer.frame_keys = Layer().frame_keys;
  layer.frame_value = 0.0f;
  layer_touch(layer);
}

void frames_groups_mend(Document &doc)
{
  if (doc.frames_held) {
    return;
  }
  bool changed = false;
  /* Those out of their group first, wherever they went. */
  const auto out = [&](auto &&self, std::vector<Layer> &layers, const Layer *parent) -> void {
    for (Layer &layer : layers) {
      const bool in = parent && parent->frame_by_frame && parent->is_group();
      if (holds_artwork(layer) && layer.frame_group &&
          !(in && (layer.frame_group->group == parent->id || follows_already(layer, *parent))))
      {
        store(layer);
        timing_taken(layer);
        changed = true;
      }
      self(self, layer.children, &layer);
    }
  };
  out(out, doc.layers, nullptr);
  /* What a group can't hold, above it. */
  std::vector<std::pair<uint64_t, uint64_t>> turned_out;
  each_layer(doc.layers, [&](Layer &group) {
    if (!group.frame_by_frame || !group.is_group()) {
      return;
    }
    for (Layer &child : group.children) {
      if (child.frame_group) {
        continue;
      }
      store(child);
      if (const std::string why = frames_group_refuses(doc, group, child); !why.empty()) {
        turned_out.push_back({child.id, group.id});
        report(ReportType::Warning, why);
        continue;
      }
      joins(doc, child, group);
      follow(child, group);
      changed = true;
    }
    frames_group_link(group);
  });
  for (const auto &[id, group] : turned_out) {
    int index = 0;
    const Layer *parent = layer_parent(doc, group);
    const uint64_t into = parent ? parent->id : 0;
    if (layer_container(doc, group, &index)) {
      document_reparent_layer(doc, id, into, index);
      changed = true;
    }
  }
  each_owner(doc.layers, [&](Layer &owner, const std::vector<Layer *> &) { changed = frame_keys_mend(owner) || changed; });
  if (changed) {
    /* A timing taken along or given shows what it has on this frame. */
    each_owner(doc.layers,
               [&](Layer &owner, const std::vector<Layer *> &) { value_from_keys(doc, owner, owner.frame_value); });
    frame_drawings_show(doc);
  }
}

bool frame_keys_mend(Layer &owner)
{
  bool any = false;
  const auto mend = [&](std::vector<Key<float>> &keys) {
    for (Key<float> &k : keys) {
      if (as_id(k.value) != 0 && !frame_drawing_find(owner, as_id(k.value))) {
        k.value = 0.0f;
        any = true;
      }
      if (k.posed && as_id(k.rest) != 0 && !frame_drawing_find(owner, as_id(k.rest))) {
        k.rest = 0.0f;
        any = true;
      }
    }
  };
  mend(owner.frame_keys.keys);
  for (auto &[name, keys] : owner.frame_keys.actions.writable()) {
    mend(keys);
  }
  return any;
}

}  // namespace oanim
