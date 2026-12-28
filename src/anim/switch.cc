#include "anim/switch.hh"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include <set>

#include "anim/animation.hh"
#include "anim/draw_order.hh"
#include "anim/reference.hh"
#include "core/id_text.hh"
#include "data/document.hh"

namespace oanim {

/* Values are layer ids, small whole numbers that floats hold exactly (as Draw Order's). */
static uint64_t value_id(float value)
{
  return value > 0.5f ? uint64_t(std::llround(value)) : 0;
}

static bool is_rig(float value)
{
  return value < -0.5f;
}

const Layer *switch_child(const Layer &sw, float value)
{
  const uint64_t id = value_id(value);
  if (!id) {
    return nullptr;
  }
  for (const Layer &child : sw.children) {
    if (child.id == id) {
      return &child;
    }
  }
  /* A reference of a switch keeps its original's keys, naming the original's children: its own are references of
   * them (it showed none). */
  for (const Layer &child : sw.children) {
    if (sw.is_reference() && child.reference_source == id) {
      return &child;
    }
  }
  /* One grouped or wrapped since, inside the switch: what holds it now. */
  const auto holds = [&](auto &&self, const Layer &l) -> bool {
    return std::any_of(l.children.begin(), l.children.end(), [&](const Layer &inner) {
      return inner.id == id || (sw.is_reference() && inner.reference_source == id) || self(self, inner);
    });
  };
  for (const Layer &child : sw.children) {
    if (holds(holds, child)) {
      return &child;
    }
  }
  return nullptr;
}

float switch_default(const Layer &sw)
{
  const Channel<float> &ch = sw.switch_keys;
  if (ch.animated()) {
    return ch.evaluate(0);
  }
  /* Not animated: the plain value is the data, unless an edit not yet recorded changed it. */
  return ch.has_last ? ch.last : sw.switch_value;
}

std::string switch_value_label(const Layer &sw, float value)
{
  if (is_rig(value)) {
    return "Rig";
  }
  const uint64_t id = value_id(value);
  if (!id) {
    return "None";
  }
  if (const Layer *child = switch_child(sw, value)) {
    return child->name;
  }
  return std::to_string(id) + " (missing)";
}

bool switch_value_from_name(const Layer &sw, const std::string &name, float *r_value)
{
  if (name.empty() || name == "NONE") {
    *r_value = 0.0f;
    return true;
  }
  if (name == "RIG") {
    *r_value = SWITCH_RIG;
    return true;
  }
  for (const Layer &child : sw.children) {
    if (child.name == name) {
      *r_value = float(child.id);
      return true;
    }
  }
  return false;
}

bool switch_value_from_text(const Layer &sw, const std::string &text, float *r_value)
{
  const std::optional<uint64_t> only = id_from_text(text);
  if (!only && switch_value_from_name(sw, text, r_value)) {
    return true;
  }
  for (const Layer &child : sw.children) {
    if (only ? child.id == *only : std::to_string(child.id) == text) {
      *r_value = float(child.id);
      return true;
    }
  }
  return false;
}

std::string switch_child_text(const Layer &sw, uint64_t child)
{
  const auto it = std::find_if(sw.children.begin(), sw.children.end(), [&](const Layer &l) { return l.id == child; });
  float value = 0.0f;
  return it != sw.children.end() && switch_value_from_text(sw, it->name, &value) && value == float(child) ?
             it->name :
             id_text(child);
}

/* The hand key holding at `frame` (after frame 0, or its pose on it), unless it is a Rig key; false when there is none. */
static bool hand_value(const Layer &sw, int frame, float *r_value)
{
  if (frame == 0) {
    /* At rest: the default. */
    return false;
  }
  frame = frame_number(frame);
  const Key<float> *held = nullptr;
  for (const Key<float> &k : sw.switch_keys.keys) {
    if (k.frame > frame) {
      break;
    }
    if (k.frame > 0 || k.posed) {
      held = &k;
    }
  }
  if (!held || is_rig(held->value)) {
    return false;
  }
  *r_value = held->value;
  return true;
}

/* --- Switches linked by name ---------------------------------------------------------------------- */

SwitchLink *switch_link_of(Document &doc, const Layer &sw)
{
  if (!sw.switch_link) {
    return nullptr;
  }
  for (SwitchLink &l : doc.switch_links) {
    if (l.id == sw.switch_link) {
      return &l;
    }
  }
  return nullptr;
}

const SwitchLink *switch_link_of(const Document &doc, const Layer &sw)
{
  return switch_link_of(const_cast<Document &>(doc), sw);
}

std::vector<Layer *> switch_link_members(Document &doc, uint64_t link)
{
  std::vector<Layer *> members;
  const auto walk = [&](auto &&self, std::vector<Layer> &layers) -> void {
    for (Layer &l : layers) {
      if (l.is_switch() && l.switch_link == link) {
        members.push_back(&l);
      }
      self(self, l.children);
    }
  };
  if (link) {
    walk(walk, doc.layers);
  }
  return members;
}

static bool answers(const Layer &child, const std::string &name)
{
  if (child.name == name) {
    return true;
  }
  return std::find(child.switch_aliases.begin(), child.switch_aliases.end(), name) != child.switch_aliases.end();
}

/* The first child of `sw` answering to `name`: by its name first, then its aliases. */
static const Layer *child_answering(const Layer &sw, const std::string &name)
{
  if (name.empty()) {
    return nullptr;
  }
  for (const Layer &c : sw.children) {
    if (c.name == name) {
      return &c;
    }
  }
  for (const Layer &c : sw.children) {
    if (answers(c, name)) {
      return &c;
    }
  }
  return nullptr;
}

static std::string entry_name(const SwitchLink &link, float value)
{
  const uint64_t id = value_id(value);
  for (const SwitchLinkName &n : link.names) {
    if (n.id == id) {
      return n.name;
    }
  }
  return "";
}

static uint64_t entry_for(SwitchLink &link, const std::string &name)
{
  for (const SwitchLinkName &n : link.names) {
    if (n.name == name) {
      return n.id;
    }
  }
  link.names.push_back({link.next_name++, name});
  return link.names.back().id;
}

/* A child id of `member` (None, Rig as they are) as the group's entry for its name. */
static float to_entry(SwitchLink &link, const Layer &member, float value)
{
  if (is_rig(value) || !value_id(value)) {
    return value;
  }
  const Layer *child = switch_child(member, value);
  return child ? float(entry_for(link, child->name)) : 0.0f;
}

/* What `member` shows for entry `entry` keyed by `lead` at `frame`: its child answering to it; else the
 * last one before it that it has (the latest key at or before `frame`, then the default); else its
 * own (Layer::switch_own), else its first. `r_missing`: the name it lacks, or "". `action`: the keys of the lead's
 * timeline it is keyed in, where that isn't the open one. */
static const Layer *linked_child(const SwitchLink &link, const Layer &member, const Layer &lead, float entry, int frame,
                                 std::string *r_missing, const std::vector<Key<float>> *action = nullptr)
{
  r_missing->clear();
  if (!value_id(entry)) {
    return nullptr;
  }
  const std::string name = entry_name(link, entry);
  if (const Layer *child = child_answering(member, name)) {
    return child;
  }
  *r_missing = name;
  const std::vector<Key<float>> &keys = action ? *action : lead.switch_keys.keys;
  for (auto it = keys.rbegin(); it != keys.rend(); ++it) {
    if (it->frame > frame) {
      continue;
    }
    if (const Layer *child = child_answering(member, entry_name(link, it->value))) {
      return child;
    }
  }
  if (const Layer *child = child_answering(member, entry_name(link, switch_default(lead)))) {
    return child;
  }
  if (const Layer *child = switch_child(member, float(member.switch_own))) {
    return child;
  }
  return member.children.empty() ? nullptr : &member.children.front();
}

static Layer *lead_of(Document &doc, const Layer &sw, SwitchLink **r_link = nullptr)
{
  SwitchLink *link = switch_link_of(doc, sw);
  Layer *lead = link ? layer_find(doc, link->lead) : nullptr;
  if (r_link) {
    *r_link = lead ? link : nullptr;
  }
  return lead && lead->is_switch() ? lead : nullptr;
}

std::string switch_key_label(const Document &doc, const Layer &sw, float value)
{
  SwitchLink *link = nullptr;
  if (!lead_of(const_cast<Document &>(doc), sw, &link)) {
    return switch_value_label(sw, value);
  }
  if (is_rig(value)) {
    return "Rig";
  }
  if (!value_id(value)) {
    return "None";
  }
  const std::string name = entry_name(*link, value);
  return name.empty() ? "(unknown)" : name;
}

bool switch_key_missing(const Document &doc, const Layer &sw, float value)
{
  SwitchLink *link = nullptr;
  if (!lead_of(const_cast<Document &>(doc), sw, &link)) {
    return value_id(value) && !switch_child(sw, value);
  }
  return value_id(value) && !child_answering(sw, entry_name(*link, value));
}

std::string switch_key_held(const Document &doc, const Layer &sw, float value, int frame)
{
  SwitchLink *link = nullptr;
  const Layer *lead = lead_of(const_cast<Document &>(doc), sw, &link);
  if (!lead) {
    return "";
  }
  std::string missing;
  const Layer *child = linked_child(*link, sw, *lead, value, frame, &missing);
  return missing.empty() || !child ? "" : child->name;
}

uint64_t switch_default_child(const Document &doc, const Layer &sw)
{
  SwitchLink *link = nullptr;
  const Layer *lead = lead_of(const_cast<Document &>(doc), sw, &link);
  if (!lead) {
    const Layer *child = switch_child(sw, switch_default(sw));
    return child ? child->id : 0;
  }
  std::string missing;
  const Layer *child = linked_child(*link, sw, *lead, switch_default(*lead), 0, &missing);
  return child ? child->id : 0;
}

uint64_t switch_child_at(const Document &doc, const Layer &sw, int frame)
{
  SwitchLink *link = nullptr;
  const Layer *lead = lead_of(const_cast<Document &>(doc), sw, &link);
  const Layer &keyed = lead ? *lead : sw;
  float value = 0.0f;
  if (!hand_value(keyed, frame, &value)) {
    value = switch_default(keyed);
  }
  if (!lead) {
    const Layer *child = switch_child(sw, value);
    return child ? child->id : 0;
  }
  std::string missing;
  const Layer *child = linked_child(*link, sw, *lead, value, frame, &missing);
  return child ? child->id : 0;
}

/* Every value a switch's channel holds, `f` given each to change. */
template<typename F> static void channel_values(Layer &sw, F &&f)
{
  f(sw.switch_value);
  f(sw.switch_keys.last);
  for (Key<float> &k : sw.switch_keys.keys) {
    f(k.value);
  }
  for (auto &[name, keys] : sw.switch_keys.actions.writable()) {
    for (Key<float> &k : keys) {
      f(k.value);
    }
  }
}

/* Its timeline's keys left out (the lead holds the group's); its actions' keys stay. */
static int drop_mainline(Layer &sw)
{
  const int n = int(sw.switch_keys.keys.size());
  sw.switch_keys.keys.clear();
  return n;
}

/* Joins `sw` to `link`: its values become entries. Its own timeline's keys go to the lead when the lead
 * has none (`r_dropped`: how many went instead). `own_kept`: its own child is the one it had when last linked. */
static void link_join(Document &doc, SwitchLink &link, Layer &sw, int *r_dropped, bool own_kept = false)
{
  Layer *lead = layer_find(doc, link.lead);
  if (!own_kept || !switch_child(sw, float(sw.switch_own))) {
    /* (On frame 0, wherever the playhead is.) */
    const float setup = switch_default(sw);
    sw.switch_own = is_rig(setup) ? 0 : value_id(setup);
  }
  const float floor = float(sw.switch_own);
  channel_values(sw, [&](float &v) { v = to_entry(link, sw, v); });
  sw.switch_link = link.id;
  sw.switch_link_off = false;
  if (lead && lead != &sw) {
    if (!lead->switch_keys.animated() && sw.switch_keys.animated()) {
      lead->switch_keys.keys = sw.switch_keys.keys;
      lead->switch_value = sw.switch_value;
      lead->switch_keys.last = sw.switch_keys.last;
      lead->switch_keys.has_last = true;
      sw.switch_keys.keys.clear();
    }
    else if (r_dropped) {
      *r_dropped += drop_mainline(sw);
    }
    /* Not the lead: its plain value is its own setup child, the floor when no name matches. */
    sw.switch_value = floor;
    sw.switch_keys.last = floor;
  }
}

/* Where `lead`, in the group now, goes on showing what it did at a key because it lacks the drawing another of `members`, about to
 * join, shows there, or shows a group put round the drawing the others show: that drawing's name is what is keyed. The lead shows
 * what it did, and the other (a view with a mouth the lead's lacks) keeps its own; not where a third, which has a drawing of that
 * name, shows another. */
static void link_names_gather(SwitchLink &link, Layer &lead, const std::vector<Layer *> &members)
{
  const auto shown = [](const Layer &m, const std::vector<Key<float>> &keys, int frame) -> const Layer * {
    float value = m.switch_value;
    for (const Key<float> &k : keys) {
      value = k.frame <= frame ? k.value : value;
    }
    return is_rig(value) ? nullptr : switch_child(m, value);
  };
  /* The name for `frame`: `theirs` gives a member's keys in the timeline (null: it has none there). `held`: not one the lead
   * lacks, but one that this drawing of the lead's answers to as well. */
  const auto name_of = [&](int frame, bool keyed, bool changing, const Layer *held, const auto &theirs) -> const Layer * {
    for (const Layer *m : members) {
      const std::vector<Key<float>> *keys = m != &lead ? theirs(*m) : nullptr;
      if (!keys || (keyed ? std::none_of(keys->begin(), keys->end(), [&](const Key<float> &k) { return k.frame == frame; }) :
                            !keys->empty()))
      {
        continue;
      }
      const Layer *child = shown(*m, *keys, frame);
      if (changing && child == shown(*m, *keys, frame - 1)) {
        continue;
      }
      if (child && child_answering(lead, child->name) == held && std::all_of(members.begin(), members.end(), [&](const Layer *other) {
            const std::vector<Key<float>> *own = other != &lead ? theirs(*other) : nullptr;
            const Layer *same = own ? child_answering(*other, child->name) : nullptr;
            return !same || shown(*other, *own, frame) == same;
          }))
      {
        return child;
      }
    }
    return nullptr;
  };
  /* (One that changes there first: another may go on showing its own for want of that very drawing.) */
  const auto name_at = [&](int frame, bool keyed, const Layer *held, const auto &theirs) {
    const Layer *child = keyed ? name_of(frame, keyed, true, held, theirs) : nullptr;
    return child ? child : name_of(frame, keyed, false, held, theirs);
  };
  /* The lead's drawing has a name of its own that no other has, being a group put round the one they have (which it answers
   * to): keyed by that, the others would lose it. */
  const auto name_shared = [&](int frame, bool keyed, float value, const auto &theirs) -> const Layer * {
    const std::string name = entry_name(link, value);
    const Layer *held = child_answering(lead, name);
    if (!held || held->switch_aliases.empty() || std::any_of(members.begin(), members.end(), [&](const Layer *m) {
          return m != &lead && child_answering(*m, name);
        }))
    {
      return nullptr;
    }
    return name_at(frame, keyed, held, theirs);
  };
  const float first = lead.switch_own ? to_entry(link, lead, float(lead.switch_own)) : 0.0f;
  const auto gather = [&](std::vector<Key<float>> &keys, const auto &theirs) {
    float before = first;
    for (Key<float> &k : keys) {
      const float was = k.value;
      const Layer *child = was == before ? name_at(k.frame, true, nullptr, theirs) : nullptr;
      if (child || (child = name_shared(k.frame, true, was, theirs))) {
        k.value = float(entry_for(link, child->name));
      }
      before = was;
    }
  };
  const auto mainline = [](const Layer &m) { return &m.switch_keys.keys; };
  gather(lead.switch_keys.keys, mainline);
  /* (With no keys, what each shows on every frame.) */
  if (!lead.switch_keys.animated()) {
    const Layer *child = lead.switch_value == first ? name_at(0, false, nullptr, mainline) : nullptr;
    if (child || (child = name_shared(0, false, lead.switch_value, mainline))) {
      lead.switch_value = float(entry_for(link, child->name));
      lead.switch_keys.last = lead.switch_value;
    }
  }
  std::vector<std::string> actions;
  for (const auto &[name, keys] : lead.switch_keys.actions) {
    actions.push_back(name);
  }
  for (const std::string &name : actions) {
    gather(lead.switch_keys.actions.writable()[name], [&](const Layer &m) -> const std::vector<Key<float>> * {
      const auto it = m.switch_keys.actions.find(name);
      return it != m.switch_keys.actions.end() ? &it->second : nullptr;
    });
  }
}

/* While switches of one group stand in and out of the bone layer whose action is open, those inside have the action's keys
 * in their channels and those outside the main timeline's: what is handed from one to another is, for as long as this is there,
 * handed with all of them in the main timeline. */
class OnMainTimeline {
 public:
  OnMainTimeline(Document &doc, const std::vector<Layer *> &members) : doc_(doc)
  {
    if (doc.action.empty()) {
      return;
    }
    for (Layer *m : members) {
      if (layer_inside(doc, m->id, doc.action_layer)) {
        inside_.push_back(m->id);
      }
    }
    if (inside_.size() == members.size()) {
      inside_.clear();
    }
    for (const uint64_t id : inside_) {
      Layer &sw = *layer_find(doc, id);
      channel_timeline_swap(sw.switch_keys, sw.switch_value, doc.action, "");
      /* (Not the action's pick on the frame shown: with no keys here, what was recorded is its drawing on every frame.) */
      sw.switch_keys.last = sw.switch_value;
      sw.switch_keys.has_last = true;
    }
  }
  ~OnMainTimeline()
  {
    for (const uint64_t id : inside_) {
      Layer *sw = layer_find(doc_, id);
      if (!sw) {
        continue;
      }
      channel_timeline_swap(sw->switch_keys, sw->switch_value, "", doc_.action);
      const SwitchLink *link = switch_link_of(doc_, *sw);
      if (link && link->lead != sw->id) {
        /* (Its plain value is put to its own drawing as the links are gone through next.) */
        continue;
      }
      if (sw->switch_keys.animated()) {
        sw->switch_value = sw->switch_keys.evaluate(doc_.frame_current);
      }
      sw->switch_keys.last = sw->switch_value;
      sw->switch_keys.has_last = true;
    }
  }
  OnMainTimeline(const OnMainTimeline &) = delete;
  OnMainTimeline &operator=(const OnMainTimeline &) = delete;

 private:
  Document &doc_;
  std::vector<uint64_t> inside_;
};

uint64_t switch_link_create(Document &doc, const std::vector<Layer *> &members, Layer *keep_from, int *r_dropped)
{
  if (members.size() < 2) {
    return 0;
  }
  const OnMainTimeline main(doc, members);
  SwitchLink link;
  link.id = doc.next_switch_link++;
  Layer *lead = keep_from ? keep_from : members.front();
  for (Layer *m : members) {
    if (!keep_from && m->switch_keys.animated()) {
      lead = m;
      break;
    }
  }
  link.lead = lead->id;
  /* (A live copy showing its original's picks: those are its own from now on.) */
  for (Layer *m : members) {
    reference_switch_take_picks(doc, *m);
  }
  doc.switch_links.push_back(link);
  SwitchLink &placed = doc.switch_links.back();
  int dropped = 0;
  link_join(doc, placed, *lead, nullptr);
  if (!keep_from) {
    link_names_gather(placed, *lead, members);
  }
  for (Layer *m : members) {
    if (m != lead) {
      link_join(doc, placed, *m, &dropped);
    }
  }
  if (r_dropped) {
    *r_dropped = dropped;
  }
  return placed.id;
}

/* `lead`'s keys go to `to`, the group's next lead: its open timeline's, and those of every other `to` has none of its own
 * in (its own win there). */
static void link_lead_give(SwitchLink &link, const Layer &lead, Layer &to)
{
  to.switch_keys.keys = lead.switch_keys.keys;
  for (const auto &[name, keys] : lead.switch_keys.actions) {
    if (const auto it = to.switch_keys.actions.find(name); it == to.switch_keys.actions.end() || it->second.empty()) {
      to.switch_keys.actions[name] = keys;
    }
  }
  to.switch_value = lead.switch_value;
  to.switch_keys.last = lead.switch_value;
  link.lead = to.id;
}

/* How many of `lead`'s actions play for a layer: `inside` says whether it is in the bone layer an action belongs to. */
static int link_actions_playing(Document &doc, const Layer &lead, const std::function<bool(uint64_t)> &inside)
{
  int playing = 0;
  for (const auto &[name, keys] : lead.switch_keys.actions) {
    for (const Layer *p = keys.empty() ? nullptr : layer_parent(doc, lead.id); p; p = layer_parent(doc, p->id)) {
      if (std::find(p->actions.begin(), p->actions.end(), name) != p->actions.end()) {
        playing += inside(p->id) ? 1 : 0;
        break;
      }
    }
  }
  return playing;
}

/* The one to hold the group's keys once `lead` goes: the first of those that stay for which the most of its actions play. */
static Layer *link_next_lead(Document &doc, const SwitchLink &link, const Layer &lead, const std::function<bool(const Layer &)> &stays)
{
  Layer *next = nullptr;
  int most = -1;
  for (Layer *m : switch_link_members(doc, link.id)) {
    if (m == &lead || !stays(*m)) {
      continue;
    }
    const int playing = link_actions_playing(doc, lead, [&](uint64_t rig) { return layer_inside(doc, m->id, rig); });
    if (playing > most) {
      most = playing;
      next = m;
    }
  }
  return next;
}

void switch_links_before_move(Document &doc, uint64_t layer, uint64_t new_parent)
{
  for (SwitchLink &link : doc.switch_links) {
    Layer *lead = layer_find(doc, link.lead);
    if (!lead || !layer_inside(doc, lead->id, layer)) {
      continue;
    }
    const auto playing_after = [&](const Layer &m) {
      return link_actions_playing(doc, *lead, [&](uint64_t rig) {
        return !layer_inside(doc, m.id, layer) ? layer_inside(doc, m.id, rig)
                                               : layer_inside(doc, rig, layer) || (new_parent && layer_inside(doc, new_parent, rig));
      });
    };
    /* Moved out of the rig whose action it has keys in, it would take them where the action doesn't play. */
    Layer *next = nullptr;
    int most = playing_after(*lead);
    for (Layer *m : switch_link_members(doc, link.id)) {
      if (m != lead && playing_after(*m) > most) {
        most = playing_after(*m);
        next = m;
      }
    }
    if (next) {
      const OnMainTimeline main(doc, switch_link_members(doc, link.id));
      link_lead_give(link, *lead, *next);
      lead->switch_keys.keys.clear();
      lead->switch_keys.actions.writable().clear();
      lead->switch_value = float(lead->switch_own);
      lead->switch_keys.last = lead->switch_value;
    }
  }
}

/* What linked `sw` shows, as keys of its own and a value naming its own children: at each of the group's keys, holds included, and
 * in the timelines not open too, where it has none of its own. */
static void own_picks(const Document &doc, const SwitchLink &link, const Layer &sw, const Layer &lead, Channel<float> *r_keys,
                      float *r_value)
{
  const auto as_shown = [&](const std::vector<Key<float>> &keys) {
    std::vector<Key<float>> own;
    for (const Key<float> &k : keys) {
      Key<float> mine = k;
      if (!is_rig(k.value) && value_id(k.value)) {
        std::string missing;
        const Layer *child = linked_child(link, sw, lead, k.value, k.frame, &missing, &keys);
        mine.value = child ? float(child->id) : 0.0f;
      }
      own.push_back(mine);
    }
    return own;
  };
  Channel<float> own = sw.switch_keys;
  own.keys = as_shown(lead.switch_keys.keys);
  for (auto &[name, keys] : own.actions.writable()) {
    keys = as_shown(keys);
  }
  if (&lead != &sw) {
    for (const auto &[name, keys] : lead.switch_keys.actions) {
      if (const auto it = own.actions.find(name); it == own.actions.end() || it->second.empty()) {
        own.actions[name] = as_shown(keys);
      }
    }
  }
  std::string missing;
  const Layer *def = linked_child(link, sw, lead, switch_default(lead), 0, &missing);
  *r_value = own.animated() ? own.evaluate(doc.frame_current) : def ? float(def->id) : 0.0f;
  own.last = *r_value;
  own.has_last = true;
  *r_keys = std::move(own);
}

bool switch_own_picks(const Document &doc, const Layer &sw, Channel<float> *r_keys, float *r_value)
{
  SwitchLink *link = nullptr;
  const Layer *lead = lead_of(const_cast<Document &>(doc), sw, &link);
  if (lead) {
    own_picks(doc, *link, sw, *lead, r_keys, r_value);
  }
  return lead != nullptr;
}

/* `sw` on its own again, showing what it showed: its keys the group's, as its own children. */
static void link_leave(Document &doc, SwitchLink &link, Layer &sw, bool by_hand)
{
  Layer *lead = layer_find(doc, link.lead);
  if (!lead) {
    sw.switch_link = 0;
    return;
  }
  const OnMainTimeline main(doc, switch_link_members(doc, link.id));
  Channel<float> keys;
  float value = 0.0f;
  own_picks(doc, link, sw, *lead, &keys, &value);
  if (lead == &sw) {
    /* The keys go to another member first. */
    if (Layer *next = link_next_lead(doc, link, sw, [](const Layer &) { return true; })) {
      link_lead_give(link, sw, *next);
    }
  }
  sw.switch_keys = std::move(keys);
  sw.switch_value = value;
  sw.switch_link = 0;
  sw.switch_own = 0;
  sw.switch_link_off = by_hand;
}

bool switch_unlink(Document &doc, Layer &sw)
{
  SwitchLink *link = switch_link_of(doc, sw);
  if (!link) {
    return false;
  }
  const uint64_t id = link->id;
  link_leave(doc, *link, sw, true);
  std::vector<Layer *> rest = switch_link_members(doc, id);
  if (rest.size() < 2) {
    for (Layer *m : rest) {
      link_leave(doc, *switch_link_of(doc, *m), *m, false);
    }
    std::erase_if(doc.switch_links, [&](const SwitchLink &l) { return l.id == id; });
  }
  switches_resolve(doc, doc.frame_current);
  return true;
}

std::map<uint64_t, SwitchLinkWas> switches_leave_links(Document &doc, const std::set<uint64_t> &layers)
{
  std::map<uint64_t, SwitchLinkWas> was;
  for (SwitchLink &link : doc.switch_links) {
    const std::vector<Layer *> members = switch_link_members(doc, link.id);
    SwitchLinkWas group;
    group.link = link.id;
    group.lead = link.lead;
    for (const Layer *m : members) {
      group.members[m->id] = m->name;
    }
    for (const SwitchLinkName &n : link.names) {
      group.names[n.id] = n.name;
    }
    for (Layer *m : members) {
      if (layers.count(m->id)) {
        const uint64_t own = m->switch_own;
        link_leave(doc, link, *m, false);
        /* (For where it is linked again: switch_link_rejoin.) */
        m->switch_own = own;
        was[m->id] = group;
      }
    }
  }
  return was;
}

/* Whether `sw` has picks in an action of a bone layer the group's lead isn't in: a character's, copied without the switch it is
 * linked with outside it. Linked, they would neither show there nor could be changed (the group's keys are the lead's). */
static bool picks_out_of_reach(Document &doc, const SwitchLink &link, const Layer &sw)
{
  const Layer *lead = layer_find(doc, link.lead);
  for (const Layer *p = lead ? layer_parent(doc, sw.id) : nullptr; p; p = layer_parent(doc, p->id)) {
    if (!layer_inside(doc, lead->id, p->id) && std::any_of(p->actions.begin(), p->actions.end(), [&](const std::string &name) {
          const auto own = sw.switch_keys.actions.find(name);
          return own != sw.switch_keys.actions.end() && !own->second.empty();
        }))
    {
      return true;
    }
  }
  return false;
}

bool switch_link_rejoin(Document &doc, Layer &sw, const SwitchLinkWas &was)
{
  for (SwitchLink &link : doc.switch_links) {
    if (link.id != was.link) {
      continue;
    }
    /* (Another file can have a group of that number too.) */
    if (std::any_of(link.names.begin(), link.names.end(), [&](const SwitchLinkName &n) {
          const auto it = was.names.find(n.id);
          return it != was.names.end() && it->second != n.name;
        }))
    {
      return false;
    }
    const std::vector<Layer *> members = switch_link_members(doc, link.id);
    if (std::none_of(members.begin(), members.end(), [&](const Layer *m) {
          const auto it = was.members.find(m->id);
          return m != &sw && it != was.members.end() && it->second == m->name;
        }))
    {
      return false;
    }
    if (picks_out_of_reach(doc, link, sw)) {
      return false;
    }
    int dropped = 0;
    link_join(doc, link, sw, &dropped, true);
    /* The group's own keys in the timelines not open are its lead's: a copy of them would stay as they are now. */
    if (const Layer *lead = layer_find(doc, link.lead)) {
      for (const auto &[name, keys] : lead->switch_keys.actions) {
        /* (By what it shows: where it lacks a name, its copy says its own drawing.) */
        const auto shows_the_same = [&](const Key<float> &own, const Key<float> &k) {
          std::string missing;
          const bool held = !is_rig(k.value) && value_id(k.value);
          return own.frame == k.frame &&
                 (own.value == k.value ||
                  (held && linked_child(link, sw, *lead, k.value, k.frame, &missing, &keys) ==
                               child_answering(sw, entry_name(link, own.value))));
        };
        if (const auto it = sw.switch_keys.actions.find(name);
            it != sw.switch_keys.actions.end() &&
            std::equal(it->second.begin(), it->second.end(), keys.begin(), keys.end(), shows_the_same))
        {
          sw.switch_keys.actions.erase(name);
        }
      }
    }
    return true;
  }
  return false;
}

void switch_links_before_remove(Document &doc, uint64_t layer)
{
  const Layer *removed = layer_find(doc, layer);
  if (!removed || doc.switch_links.empty()) {
    return;
  }
  for (SwitchLink &link : doc.switch_links) {
    Layer *lead = layer_find(doc, link.lead);
    if (!lead || !layer_inside(doc, lead->id, layer)) {
      continue;
    }
    /* A lead going: another member takes the group's keys. */
    const OnMainTimeline main(doc, switch_link_members(doc, link.id));
    if (Layer *next = link_next_lead(doc, link, *lead, [&](const Layer &m) { return !layer_inside(doc, m.id, layer); })) {
      link_lead_give(link, *lead, *next);
    }
  }
}

std::vector<std::string> switch_link_lacks(const Document &doc, const Layer &sw)
{
  std::vector<std::string> lacks;
  SwitchLink *link = nullptr;
  const Layer *lead = lead_of(const_cast<Document &>(doc), sw, &link);
  if (!lead) {
    return lacks;
  }
  const auto check = [&](float v) {
    const std::string name = value_id(v) ? entry_name(*link, v) : "";
    if (!name.empty() && !child_answering(sw, name) && std::find(lacks.begin(), lacks.end(), name) == lacks.end()) {
      lacks.push_back(name);
    }
  };
  check(switch_default(*lead));
  for (const Key<float> &k : lead->switch_keys.keys) {
    check(k.value);
  }
  return lacks;
}

std::string switch_name_stem(const std::string &name)
{
  /* "Happy.001", "Happy copy", "Happy_copy 2", "happy.png": the same name to a person. */
  std::string s = name;
  for (char &c : s) {
    c = char(std::tolower(static_cast<unsigned char>(c)));
  }
  const auto strip = [&](const std::string &end) {
    if (s.size() > end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0) {
      s.erase(s.size() - end.size());
      return true;
    }
    return false;
  };
  for (bool again = true; again;) {
    again = false;
    while (!s.empty() && (std::isdigit(static_cast<unsigned char>(s.back())) || s.back() == ' ')) {
      const size_t before = s.size();
      while (!s.empty() && std::isdigit(static_cast<unsigned char>(s.back()))) {
        s.pop_back();
      }
      if (!s.empty() && (s.back() == '.' || s.back() == ' ' || s.back() == '_')) {
        s.pop_back();
      }
      again = again || s.size() != before;
      if (s.size() == before) {
        break;
      }
    }
    again = strip(" copy") || strip("_copy") || strip(".png") || strip(".svg") || again;
  }
  return s;
}

static bool g_rename_here = false;

void switch_rename_here_next()
{
  g_rename_here = true;
}

/* The place of `sw` inside `child` (names down from it, "Face/Mouth"), for linking same-named switches. */
static std::string place_inside(const Document &doc, const Layer &child, const Layer &sw)
{
  std::string place;
  for (const Layer *l = &sw; l && l->id != child.id; l = layer_parent(const_cast<Document &>(doc), l->id)) {
    place = place.empty() ? l->name : l->name + "/" + place;
  }
  return place;
}

void switch_link_named(const Layer &sw, std::set<uint64_t> &r_ids)
{
  for (const Layer &child : sw.children) {
    r_ids.insert(child.id);
    const auto walk = [&](auto &&self, const Layer &l) -> void {
      for (const Layer &inner : l.children) {
        if (answers(child, inner.name)) {
          r_ids.insert(inner.id);
        }
        self(self, inner);
      }
    };
    walk(walk, child);
  }
}

void switches_held_find(Document &doc)
{
  /* A key showing a drawing grouped or wrapped since, inside the switch, shows what holds it now. It goes on naming the drawing
   * (ungrouped, it shows that again) till that is deleted or moved out: then it names what held it. */
  const auto walk = [&](auto &&self, std::vector<Layer> &layers) -> void {
    for (Layer &sw : layers) {
      self(self, sw.children);
      if (!sw.is_switch()) {
        continue;
      }
      std::set<uint64_t> named;
      switch_ids(sw, named);
      std::map<uint64_t, uint64_t> held, gone;
      for (const uint64_t id : named) {
        if (const Layer *child = switch_child(sw, float(id))) {
          if (child->id != id && !(sw.is_reference() && child->reference_source == id)) {
            held[id] = child->id;
          }
        }
        else if (const auto it = sw.switch_held.by.find(id); it != sw.switch_held.by.end() && switch_child(sw, float(it->second))) {
          gone[id] = it->second;
        }
      }
      if (!gone.empty()) {
        switch_remap(sw, gone);
      }
      sw.switch_held.by = std::move(held);
    }
  };
  walk(walk, doc.layers);
}

std::vector<std::string> switch_links_update(Document &doc)
{
  std::vector<std::string> said;
  /* Members whose group is gone (pasted from another file): on their own, at their first child. */
  std::vector<Layer *> switches;
  const auto gather = [&](auto &&self, std::vector<Layer> &layers) -> void {
    for (Layer &l : layers) {
      if (l.is_switch()) {
        switches.push_back(&l);
      }
      self(self, l.children);
    }
  };
  gather(gather, doc.layers);
  for (Layer *sw : switches) {
    if (sw->switch_link && !switch_link_of(doc, *sw)) {
      sw->switch_link = 0;
      sw->switch_keys.keys.clear();
      sw->switch_keys.actions.clear();
      const Layer *own = switch_child(*sw, float(sw->switch_own));
      sw->switch_value = own ? float(own->id) : sw->children.empty() ? 0.0f : float(sw->children.front().id);
      sw->switch_own = 0;
      sw->switch_keys.last = sw->switch_value;
    }
  }
  switches_held_find(doc);
  /* Same-named switches at the same place inside a switch's children. */
  for (Layer *outer : switches) {
    if (!outer->link_same_named || outer->children.size() < 2) {
      continue;
    }
    std::map<std::string, std::vector<Layer *>> by_place;
    for (Layer &child : outer->children) {
      std::set<std::string> seen;
      const auto walk = [&](auto &&self, Layer &l) -> void {
        for (Layer &inner : l.children) {
          /* (A reference with no picks of its own shows its original's: it has nothing to link.) */
          if (inner.is_switch() && !(inner.is_reference() && !inner.switch_keys.animated() && !inner.switch_value)) {
            const std::string place = place_inside(doc, child, inner);
            if (seen.insert(place).second) {
              by_place[place].push_back(&inner);
            }
          }
          self(self, inner);
        }
      };
      walk(walk, child);
    }
    for (auto &[place, found] : by_place) {
      std::vector<Layer *> members;
      for (Layer *m : found) {
        if (!m->switch_link_off) {
          members.push_back(m);
        }
      }
      if (members.size() < 2) {
        continue;
      }
      uint64_t group = 0;
      for (Layer *m : members) {
        if (m->switch_link) {
          group = m->switch_link;
          break;
        }
      }
      int dropped = 0;
      int joined = 0;
      if (!group) {
        group = switch_link_create(doc, members, nullptr, &dropped);
        joined = int(members.size());
      }
      else {
        SwitchLink *link = nullptr;
        for (SwitchLink &l : doc.switch_links) {
          link = l.id == group ? &l : link;
        }
        for (Layer *m : members) {
          if (!m->switch_link && link) {
            link_join(doc, *link, *m, &dropped);
            joined++;
          }
        }
      }
      if (joined > 0) {
        std::string text = "Linked by name: " + place + " in " + std::to_string(joined) + " views of \"" + outer->name +
                           "\": picking a drawing in one picks the same-named drawing in all";
        if (dropped > 0) {
          text += " (" + std::to_string(dropped) + (dropped == 1 ? " key" : " keys") + " of the others went: the lead's are kept)";
        }
        said.push_back(text);
      }
    }
  }
  /* Groups: a lead that is still a member, keys only on the lead, at least two members. */
  for (size_t i = 0; i < doc.switch_links.size();) {
    SwitchLink &link = doc.switch_links[i];
    std::vector<Layer *> members = switch_link_members(doc, link.id);
    if (members.size() < 2) {
      const uint64_t id = link.id;
      for (Layer *m : members) {
        link_leave(doc, link, *m, false);
      }
      std::erase_if(doc.switch_links, [&](const SwitchLink &l) { return l.id == id; });
      continue;
    }
    if (std::find_if(members.begin(), members.end(), [&](const Layer *m) { return m->id == link.lead; }) == members.end()) {
      link.lead = members.front()->id;
    }
    for (Layer *m : members) {
      /* (An action's own, while it is open, begin with the member's own child: not left at what the action shows.) */
      if (m->id != link.lead && (doc.action.empty() || !layer_inside(doc, m->id, doc.action_layer))) {
        drop_mainline(*m);
      }
    }
    i++;
  }
  /* Renames: a drawing renamed in a linked switch is renamed in its partners, and the group's name with it
   * (unless renamed here only). */
  for (Layer *sw : switches) {
    SwitchLink *link = switch_link_of(doc, *sw);
    for (Layer &child : sw->children) {
      if (child.link_name_seen.empty() || !link) {
        child.link_name_seen = child.name;
        continue;
      }
      if (child.link_name_seen == child.name) {
        continue;
      }
      const std::string was = child.link_name_seen, now = child.name;
      child.link_name_seen = now;
      if (g_rename_here) {
        continue;
      }
      for (SwitchLinkName &n : link->names) {
        if (n.name == was) {
          n.name = now;
        }
      }
      int partners = 0;
      for (Layer *m : switch_link_members(doc, link->id)) {
        for (Layer &c : m->children) {
          if (m != sw && c.name == was) {
            c.name = now;
            c.link_name_seen = now;
            partners++;
          }
        }
      }
      if (partners > 0) {
        said.push_back("Renamed \"" + was + "\" to \"" + now + "\" in " + std::to_string(partners) +
                       (partners == 1 ? " linked switch" : " linked switches") + " too");
      }
    }
  }
  g_rename_here = false;
  return said;
}

static uint64_t g_preview_switch = 0, g_preview_child = 0;
static bool g_preview = false;

void switch_preview_set(uint64_t sw, uint64_t child)
{
  g_preview = true;
  g_preview_switch = sw;
  g_preview_child = child;
}

void switch_preview_clear()
{
  g_preview = false;
}

bool switch_preview_active(uint64_t *r_sw, uint64_t *r_child)
{
  if (r_sw) {
    *r_sw = g_preview_switch;
  }
  if (r_child) {
    *r_child = g_preview_child;
  }
  return g_preview;
}

int switch_keys_showing(const Document &doc, const Layer &sw, uint64_t child)
{
  SwitchLink *link = nullptr;
  if (const Layer *lead = lead_of(const_cast<Document &>(doc), sw, &link)) {
    /* Linked: the group's keys naming it (the lead's), and its own actions'. */
    const Layer *c = switch_child(sw, float(child));
    if (!c) {
      return 0;
    }
    int count = 0;
    const auto names = [&](float v) { return value_id(v) && answers(*c, entry_name(*link, v)); };
    for (const Key<float> &k : lead->switch_keys.keys) {
      count += names(k.value) ? 1 : 0;
    }
    for (const auto &[name, keys] : sw.switch_keys.actions) {
      for (const Key<float> &k : keys) {
        count += names(k.value) ? 1 : 0;
      }
    }
    return count;
  }
  int count = 0;
  const auto shows = [&](float v) { return value_id(v) == child; };
  for (const Key<float> &k : sw.switch_keys.keys) {
    count += shows(k.value) ? 1 : 0;
  }
  for (const auto &[name, keys] : sw.switch_keys.actions) {
    for (const Key<float> &k : keys) {
      count += shows(k.value) ? 1 : 0;
    }
  }
  if (!sw.switch_keys.animated() && shows(sw.switch_value)) {
    count++;
  }
  return count;
}

/* The switch a reference with no picks of its own shows the picks of (made with none, it showed no child), null for any other. */
static const Layer *picks_shown_of(Document &doc, const Layer &layer)
{
  const Layer *original = !lead_of(doc, layer) && layer.is_reference() && !layer.switch_keys.animated() &&
                                  !switch_child(layer, layer.switch_value) ?
                              layer_find(doc, layer.reference_source) :
                              nullptr;
  return original && original->is_switch() ? original : nullptr;
}

/* The original of a reference with picks of its own, among them the original's in an action that plays there and not where the
 * reference is (in a copied bone layer, which has no actions of its own): what that action picks there is its pick too. */
static const Layer *action_picks_of(Document &doc, const Layer &layer)
{
  if (!layer.is_reference() || layer.switch_link || layer.switch_keys.actions.empty()) {
    return nullptr;
  }
  const Layer *original = layer_find(doc, layer.reference_source);
  if (!original || !original->is_switch() || original->switch_link || !original->switch_rig_set) {
    return nullptr;
  }
  const std::vector<Layer *> owners = action_owners(doc, layer.id);
  const bool elsewhere = std::any_of(layer.switch_keys.actions.begin(), layer.switch_keys.actions.end(), [&](const auto &a) {
    return !a.first.empty() && std::none_of(owners.begin(), owners.end(), [&](const Layer *owner) {
      return std::find(owner->actions.begin(), owner->actions.end(), a.first) != owner->actions.end();
    });
  });
  return elsewhere ? original : nullptr;
}

/* The child a switch shows at `frame` (null for none), in the timeline open. `r_missing`: the name a linked one lacks. */
static const Layer *child_shown(Document &doc, const Layer &layer, int frame, std::string *r_missing)
{
  /* Linked by name: the group's keys are the lead's, and hold entries. */
  SwitchLink *link = nullptr;
  const Layer *lead = layer.switch_link ? lead_of(doc, layer, &link) : nullptr;
  const Layer *original = picks_shown_of(doc, layer);
  if (original && lead_of(doc, *original)) {
    /* Its original's keys name the group's drawings, not its own: what the original shows is what they mean. */
    const Layer *theirs = child_shown(doc, *original, frame, r_missing);
    const Layer *shown = theirs ? switch_child(layer, float(theirs->id)) : nullptr;
    if (theirs && !shown && frame != 0) {
      /* (Deleted from the copy: the default, as below.) */
      std::string missing;
      theirs = child_shown(doc, *original, 0, &missing);
      shown = theirs ? switch_child(layer, float(theirs->id)) : nullptr;
    }
    return shown;
  }
  const Layer &keyed = lead ? *lead : original ? *original : layer;
  float value;
  const Channel<float> &keys = keyed.switch_keys;
  if (frame != 0 && keys.animated() && !is_rig(keyed.switch_value) &&
      std::fabs(keyed.switch_value - keys.evaluate(frame)) > 0.5f)
  {
    /* A pick not keyed (Auto Keying off): shown, as a hand key would be, until the frame changes. */
    value = keyed.switch_value;
  }
  else if (!hand_value(keyed, frame, &value)) {
    const bool own_rig = layer.switch_rig_set && !is_rig(layer.switch_rig);
    /* (An action bone's action picks for the lead, or for the original, where it has their keys: the reference's own has none.) */
    const Layer *by = &keyed != &layer ? &keyed : own_rig ? nullptr : action_picks_of(doc, layer);
    const bool by_rig = by && by->switch_rig_set && !is_rig(by->switch_rig);
    value = own_rig ? layer.switch_rig : by_rig ? by->switch_rig : switch_default(keyed);
  }
  if (lead) {
    /* A name it lacks: the last one it had. (Held at its setup, outside the action open: none it had on later frames.) */
    const bool held = !doc.action.empty() && !layer_inside(doc, lead->id, doc.action_layer);
    return linked_child(*link, layer, *lead, value, held ? 0 : frame, r_missing);
  }
  /* A child that is gone shows the default, and the default gone shows none. */
  const Layer *shown = switch_child(layer, value);
  return !shown && value_id(value) ? switch_child(layer, switch_default(keyed)) : shown;
}

/* `out`: switched out as renders show it; `edit_out`: as the viewport does, where the child holding
 * the layer being edited (`editing`: it and the layers holding it) shows in place of the pick. */
static void resolve(Document &doc, std::vector<Layer> &layers, int frame, bool out, bool edit_out,
                    const std::set<uint64_t> &editing);

static void resolve_layer(Document &doc, Layer &layer, int frame, bool out, bool edit_out,
                          const std::set<uint64_t> &editing)
{
  if (layer.switched_out != out || layer.edit_out != edit_out) {
    /* Shown or hidden now, with the switch's drawing it is in: views draw it anew. */
    layer_touch(layer);
  }
  layer.switched_out = out;
  layer.edit_out = edit_out;
  if (!layer.is_switch()) {
    resolve(doc, layer.children, frame, out, edit_out, editing);
    return;
  }
  layer.switch_missing.clear();
  const Layer *shown = child_shown(doc, layer, frame, &layer.switch_missing);
  layer.switch_shown = shown ? shown->id : 0;
  uint64_t edit_shown = layer.switch_shown;
  for (const Layer &child : layer.children) {
    if (editing.count(child.id)) {
      edit_shown = child.id;
    }
  }
  if (g_preview && g_preview_switch == layer.id) {
    edit_shown = g_preview_child;
  }
  for (Layer &child : layer.children) {
    const bool child_out = out || child.id != layer.switch_shown, child_edit_out = edit_out || child.id != edit_shown;
    if (child.switched_out != child_out || child.edit_out != child_edit_out) {
      /* Shown or hidden now: views draw it anew. */
      layer_touch(layer);
    }
    /* (A switch itself, perhaps: its own pick, of its own drawings.) */
    resolve_layer(doc, child, frame, child_out, child_edit_out, editing);
  }
}

static void resolve(Document &doc, std::vector<Layer> &layers, int frame, bool out, bool edit_out,
                    const std::set<uint64_t> &editing)
{
  for (Layer &layer : layers) {
    resolve_layer(doc, layer, frame, out, edit_out, editing);
  }
}

void switches_resolve(Document &doc, int frame)
{
  /* The layer that became active, and on which frame: a hidden child it is in shows for editing only on
   * that frame. Once the frame changes (scrubbing, playing) the switches show their picks again, though it
   * stays active. */
  HiddenChildEdited &edited = doc.child_edited;
  if (doc.active_layer != edited.layer) {
    edited = {doc.active_layer, frame, true};
  }
  else if (frame != edited.frame) {
    edited.on = false;
  }
  std::set<uint64_t> editing;
  for (const Layer *l = edited.on ? layer_find(doc, doc.active_layer) : nullptr; l; l = layer_parent(doc, l->id)) {
    editing.insert(l->id);
  }
  resolve(doc, doc.layers, frame, false, false, editing);
}

static void set_raw(Document &doc, Layer &sw, float value);

/* A pick in an open action is the whole group's: what a member had keyed there before it was linked, which would go on playing
 * in its place, goes. */
static void action_picks_group(Document &doc, const SwitchLink &link)
{
  if (doc.action.empty()) {
    return;
  }
  for (Layer *m : switch_link_members(doc, link.id)) {
    if (m->id != link.lead && layer_inside(doc, m->id, doc.action_layer) && drop_mainline(*m)) {
      m->switch_value = m->switch_keys.last = float(m->switch_own);
    }
  }
}

void switch_set(Document &doc, Layer &sw, float value)
{
  SwitchLink *link = nullptr;
  if (sw.is_reference()) {
    /* A live copy showing its original's picks: the others stay as they show, and are its own. */
    reference_switch_take_picks(doc, sw);
  }
  if (Layer *lead = lead_of(doc, sw, &link)) {
    /* Linked: the group's keys, by name. */
    action_picks_group(doc, *link);
    set_raw(doc, *lead, to_entry(*link, sw, value));
    return;
  }
  set_raw(doc, sw, value);
}

static void set_raw(Document &doc, Layer &sw, float value)
{
  Channel<float> &ch = sw.switch_keys;
  const int frame = doc.frame_current;
  if (frame != 0 && !doc.auto_key) {
    /* Auto Keying off: shown, not keyed, as any property edited then. Keyed, it shows until the frame
     * changes (I keys it); not keyed yet, it is the switch's value everywhere. */
    sw.switch_value = value;
    if (!ch.animated()) {
      ch.last = value;
      ch.has_last = true;
    }
    switches_resolve(doc, frame);
    return;
  }
  if (frame != 0 && !ch.animated()) {
    /* The default stays what it was, in an action too (frame 0 is the shared setup: leaving, the action keeps only its
     * keys after it, and the setup is what frame 0 shows). */
    ch.set_key(0, switch_default(sw)).interp = Interp::Step;
  }
  if (frame != 0 || ch.animated()) {
    /* Auto-Freeze Keys: the poses either side keep the child they showed. */
    auto_freeze_hold(doc, sw, ch, frame);
    ch.set_key(frame, value).interp = Interp::Step;
  }
  if (frame == 0 || !ch.animated()) {
    sw.switch_value = value;
  }
  else {
    sw.switch_value = ch.evaluate(frame);
  }
  ch.last = sw.switch_value;
  ch.has_last = true;
  switches_resolve(doc, frame);
}

static void set_hold_raw(Document &doc, Layer &sw, float value);

void switch_set_hold(Document &doc, Layer &sw, float value)
{
  SwitchLink *link = nullptr;
  if (sw.is_reference()) {
    reference_switch_take_picks(doc, sw);
  }
  if (Layer *lead = lead_of(doc, sw, &link)) {
    action_picks_group(doc, *link);
    set_hold_raw(doc, *lead, to_entry(*link, sw, value));
    return;
  }
  set_hold_raw(doc, sw, value);
}

static void set_hold_raw(Document &doc, Layer &sw, float value)
{
  Channel<float> &ch = sw.switch_keys;
  const Key<float> *start = nullptr;
  for (const Key<float> &k : ch.keys) {
    if (k.frame > doc.frame_current) {
      break;
    }
    start = &k;
  }
  if (!start || (start->frame == 0 && doc.action.empty())) {
    /* The hold from frame 0: the default. */
    const int now = doc.frame_current;
    doc.frame_current = 0;
    set_raw(doc, sw, value);
    doc.frame_current = now;
    sw.switch_value = ch.animated() ? ch.evaluate(now) : value;
    ch.last = sw.switch_value;
    switches_resolve(doc, now);
    return;
  }
  ch.set_key(start->frame, value).interp = Interp::Step;
  sw.switch_value = ch.evaluate(doc.frame_current);
  ch.last = sw.switch_value;
  ch.has_last = true;
  switches_resolve(doc, doc.frame_current);
}

static int replace_raw(Document &doc, Layer &sw, float from, float to);

int switch_replace_keys(Document &doc, Layer &sw, float from, float to, bool from_entry_given)
{
  SwitchLink *link = nullptr;
  if (Layer *lead = lead_of(doc, sw, &link)) {
    /* Linked: `from` a child (its name), or an entry of the group's names, `to` a child. */
    const float from_entry = from_entry_given ? from : to_entry(*link, sw, from);
    const float to_entry_value = to_entry(*link, sw, to);
    int count = replace_raw(doc, *lead, from_entry, to_entry_value);
    for (Layer *m : switch_link_members(doc, link->id)) {
      if (m != lead) {
        for (auto &[name, keys] : m->switch_keys.actions.writable()) {
          for (Key<float> &k : keys) {
            if (std::fabs(k.value - from_entry) < 0.5f) {
              k.value = to_entry_value;
              count++;
            }
          }
        }
      }
    }
    return count;
  }
  return replace_raw(doc, sw, from, to);
}

static int replace_raw(Document &doc, Layer &sw, float from, float to)
{
  /* (A key naming a drawing grouped since shows the group.) */
  const auto same = [&](float v) {
    const Layer *shown = sw.switch_link ? nullptr : switch_child(sw, v);
    return std::fabs(v - from) < 0.5f || (shown && float(shown->id) == from);
  };
  int count = 0;
  const auto replace = [&](std::vector<Key<float>> &keys) {
    for (Key<float> &k : keys) {
      const bool at_rest = k.posed && same(k.rest);
      if (at_rest) {
        k.rest = to;
      }
      if (same(k.value)) {
        k.value = to;
        count++;
      }
      else if (at_rest) {
        count++;
      }
    }
  };
  Channel<float> &ch = sw.switch_keys;
  replace(ch.keys);
  for (auto &[name, keys] : ch.actions.writable()) {
    replace(keys);
  }
  if (!ch.animated() && same(sw.switch_value)) {
    sw.switch_value = to;
    count++;
  }
  sw.switch_value = ch.animated() ? ch.evaluate(doc.frame_current) : sw.switch_value;
  ch.last = sw.switch_value;
  ch.has_last = true;
  switches_resolve(doc, doc.frame_current);
  return count;
}

SwitchSource switch_source(const Document &doc, const Layer &sw, int frame)
{
  float value;
  Document &d = const_cast<Document &>(doc);
  const Layer *lead = lead_of(d, sw);
  if (const Layer *original = picks_shown_of(d, sw)) {
    return switch_source(doc, *original, frame);
  }
  if (hand_value(lead ? *lead : sw, frame, &value)) {
    return SwitchSource::Hand;
  }
  const Layer *by = sw.switch_rig_set && !is_rig(sw.switch_rig) ? &sw : action_picks_of(d, sw);
  return by && by->switch_rig_set && !is_rig(by->switch_rig) ? SwitchSource::Rig : SwitchSource::Default;
}

bool switch_keyed_by_actions(const Layer &sw)
{
  for (const auto &[name, keys] : sw.switch_keys.actions) {
    if (!name.empty() && !keys.empty()) {
      return true;
    }
  }
  return false;
}

Layer *switch_of(Document &doc, uint64_t layer)
{
  for (Layer *l = layer_find(doc, layer); l; l = layer_parent(doc, l->id)) {
    if (l->is_switch()) {
      return l;
    }
  }
  return nullptr;
}

const Layer *switch_child_holding(const Document &doc, const Layer &sw, uint64_t layer)
{
  for (const Layer *l = layer_find(doc, layer); l; l = layer_parent(const_cast<Document &>(doc), l->id)) {
    for (const Layer &child : sw.children) {
      if (child.id == l->id) {
        return &child;
      }
    }
  }
  return nullptr;
}

void switch_child_added(Layer &sw, uint64_t child)
{
  if (!sw.is_switch() || sw.children.size() != 1 || sw.switch_keys.animated() || value_id(sw.switch_value)) {
    return;
  }
  sw.switch_value = float(child);
  sw.switch_keys.last = sw.switch_value;
  sw.switch_keys.has_last = true;
}

void switch_ids(const Layer &layer, std::set<uint64_t> &r_ids)
{
  if (!layer.is_switch() || layer.switch_link) {
    return;
  }
  const auto add = [&](float value) {
    if (const uint64_t id = value_id(value)) {
      r_ids.insert(id);
    }
  };
  add(layer.switch_value);
  add(layer.switch_keys.last);
  for (const Key<float> &k : layer.switch_keys.keys) {
    add(k.value);
  }
  for (const auto &[name, keys] : layer.switch_keys.actions) {
    for (const Key<float> &k : keys) {
      add(k.value);
    }
  }
}

void switch_remap(Layer &layer, const std::map<uint64_t, uint64_t> &remap)
{
  if (!layer.is_switch()) {
    return;
  }
  if (layer.switch_link) {
    /* Linked: its values are the group's names, not layers; only its own setup child is one. */
    if (const auto it = remap.find(layer.switch_own); layer.switch_own && it != remap.end()) {
      if (layer.switch_value == float(layer.switch_own)) {
        layer.switch_value = layer.switch_keys.last = float(it->second);
      }
      layer.switch_own = it->second;
    }
    layer.switch_shown = 0;
    return;
  }
  if (const auto it = remap.find(layer.switch_own); layer.switch_own && it != remap.end()) {
    layer.switch_own = it->second;
  }
  const auto map = [&](float &value) {
    if (is_rig(value) || !value_id(value)) {
      /* None and Rig name no drawing. */
      return;
    }
    if (const auto it = remap.find(value_id(value)); it != remap.end()) {
      value = float(it->second);
    }
  };
  map(layer.switch_value);
  map(layer.switch_keys.last);
  for (Key<float> &k : layer.switch_keys.keys) {
    map(k.value);
    map(k.rest);
  }
  for (auto &[name, keys] : layer.switch_keys.actions.writable()) {
    for (Key<float> &k : keys) {
      map(k.value);
    }
  }
  layer.switch_shown = 0;
}

bool switch_ungrouped(Document &doc, Layer &sw, uint64_t group, uint64_t child)
{
  const SwitchLink *link = switch_link_of(doc, sw);
  std::set<uint64_t> named;
  switch_ids(sw, named);
  bool any = link ? sw.switch_own == group : named.count(group) > 0;
  switch_remap(sw, {{group, child}});
  if (!link) {
    return any;
  }
  /* Linked: the names it answered to that no drawing in the switch does without it. */
  const Layer *was = switch_child(sw, float(group));
  std::vector<std::string> names{was->name};
  names.insert(names.end(), was->switch_aliases.begin(), was->switch_aliases.end());
  Layer *to = layer_find(doc, child);
  for (const std::string &name : names) {
    if (std::any_of(sw.children.begin(), sw.children.end(),
                    [&](const Layer &other) { return other.id != group && answers(other, name); }))
    {
      continue;
    }
    if (std::any_of(link->names.begin(), link->names.end(), [&](const SwitchLinkName &n) { return n.name == name; })) {
      to->switch_aliases.push_back(name);
      any = any || switch_keys_showing(doc, sw, group) > 0;
    }
  }
  return any;
}

/* The linked switches of `link` in `layer`. */
static void linked_in(Layer &layer, uint64_t link, std::vector<Layer *> &r_members)
{
  if (layer.is_switch() && layer.switch_link == link) {
    r_members.push_back(&layer);
  }
  for (Layer &child : layer.children) {
    linked_in(child, link, r_members);
  }
}

/* Whether switch `id` in `root` has picks in an action of a bone layer it is in there. */
static bool picks_in_actions_within(const Layer &root, uint64_t id)
{
  std::set<std::string> actions;
  const auto look = [&](auto &&self, const Layer &layer) -> bool {
    if (layer.id == id) {
      return std::any_of(layer.switch_keys.actions.begin(), layer.switch_keys.actions.end(),
                         [&](const auto &own) { return !own.second.empty() && actions.count(own.first); });
    }
    std::vector<std::string> added;
    for (const std::string &name : layer.actions) {
      if (actions.insert(name).second) {
        added.push_back(name);
      }
    }
    if (std::any_of(layer.children.begin(), layer.children.end(), [&](const Layer &child) { return self(self, child); })) {
      return true;
    }
    for (const std::string &name : added) {
      actions.erase(name);
    }
    return false;
  };
  return look(look, root);
}

void switch_links_copied(Document &doc, Layer &copy, const std::map<uint64_t, uint64_t> &remap)
{
  /* (A copy's name of its own isn't a drawing renamed in every linked switch.) */
  const auto unseen = [](auto &&self, Layer &l) -> void {
    l.link_name_seen.clear();
    for (Layer &child : l.children) {
      self(self, child);
    }
  };
  unseen(unseen, copy);
  std::vector<SwitchLink> groups;
  for (const SwitchLink &link : doc.switch_links) {
    const size_t members = switch_link_members(doc, link.id).size();
    /* (Several layers copied together are under a group with no id, held only meanwhile: each by itself.) */
    std::vector<Layer *> roots;
    const auto held = remap.find(0);
    if (held == remap.end() || held->second != copy.id) {
      roots.push_back(&copy);
    }
    else {
      for (Layer &child : copy.children) {
        roots.push_back(&child);
      }
    }
    for (Layer *root : roots) {
      std::vector<Layer *> copied;
      linked_in(*root, link.id, copied);
      if (copied.empty()) {
        continue;
      }
      const auto lead = remap.find(link.lead);
      /* (With the lead's picks in the actions of a character copied without the rest of the group: a copy is no lead of theirs, and
       * they would be gone. What was copied goes by itself.) */
      const Layer *leads = lead != remap.end() ? layer_find(doc, link.lead) : nullptr;
      const bool picks = leads && copied.size() < members && picks_in_actions_within(*root, lead->second);
      if (picks && copied.size() == 1) {
        Layer &alone = *copied.front();
        Channel<float> keys;
        float value = 0.0f;
        own_picks(doc, link, alone, *leads, &keys, &value);
        alone.switch_keys = std::move(keys);
        alone.switch_value = value;
        alone.switch_link = alone.switch_own = 0;
        continue;
      }
      if (copied.size() > 1 && (copied.size() == members || picks) && lead != remap.end()) {
        /* The whole group in one layer copied (a character, its views' mouths): a group of its own, picked apart from it. */
        SwitchLink own = link;
        own.id = doc.next_switch_link++;
        own.lead = lead->second;
        for (Layer *m : copied) {
          m->switch_link = own.id;
          if (const Layer *was = m->id == own.lead ? layer_find(doc, link.lead) : nullptr) {
            m->switch_value = was->switch_value;
            m->switch_keys.last = was->switch_keys.last;
          }
        }
        groups.push_back(std::move(own));
        continue;
      }
      /* Else a member as the others are: the group's keys stay the one's they are. */
      for (Layer *m : copied) {
        if (lead != remap.end() && m->id == lead->second) {
          m->switch_value = m->switch_keys.last = float(m->switch_own);
          m->switch_keys.keys.clear();
          m->switch_keys.actions.clear();
          m->switch_keys.has_last = true;
        }
      }
    }
  }
  doc.switch_links.insert(doc.switch_links.end(), groups.begin(), groups.end());
}

LayerType switch_add_kind(const Document &doc, const Layer &sw)
{
  /* The kinds an empty one can be made of, counted; a tie goes to the shown one's kind. */
  const LayerType kinds[] = {LayerType::Vector, LayerType::Raster, LayerType::Group};
  int counts[3] = {0, 0, 0};
  for (const Layer &c : sw.children) {
    for (int i = 0; i < 3; i++) {
      counts[i] += c.type == kinds[i] ? 1 : 0;
    }
  }
  const Layer *shown = layer_find(doc, sw.switch_shown);
  int best = 0;
  for (int i = 1; i < 3; i++) {
    const bool shown_kind = shown && shown->type == kinds[i];
    if (counts[i] > counts[best] || (counts[i] == counts[best] && counts[i] > 0 && shown_kind)) {
      best = i;
    }
  }
  return kinds[best];
}

}  // namespace oanim
