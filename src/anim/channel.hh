#pragma once

/* Animated channels: keys at whole frames, each with an
 * interpolation mode for the stretch arriving at it from the key before (how the motion gets to
 * this pose), plus a per-key hold and interval (animating on 2s or 3s) for after it.
 *
 * A channel sits beside the plain value it animates (a layer's position, a point's
 * position). The plain value always holds the value at the frame last evaluated, so drawing
 * and editing code never looks at keys; see anim/animation.hh for how edits become keys. */

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "anim/timing_curve.hh"
#include "core/math.hh"

namespace oanim {

/* The interpolation modes, Back easing (a small overshoot) among them. */
enum class Interp : uint8_t {
  Linear,
  Smooth,
  EaseInOut,
  EaseIn,
  EaseOut,
  Step,
  /* An ease shaped by two handles (Key::bezier), as a CSS cubic-bezier: the same curve fits a stretch of any length,
   * so one shape can be given to many keys. Position keys go along the path Smooth makes, at this timing. */
  Bezier,
  Back,
  Bounce,
  Elastic,
  Noisy,
  Cycle,
  /* Holds a pose from an action; until actions arrive (milestone 4) it holds like Step. */
  Pose,
  /* Timed by its own curve (Key::timing: the Path Timing graph's, made by the speed brushes, dots slid and timing
   * shapes), the value going along the same way (a position along its path) as far as the curve says each frame,
   * arriving on the key's frame. */
  Custom,
};
inline constexpr int INTERP_COUNT = 14;

const char *interp_identifier(Interp interp);
const char *interp_name(Interp interp);
bool interp_from_identifier(const std::string &identifier, Interp *r_interp);

/* How strongly Ease In, Ease Out and Ease In/Out slow down: Robert Penner's easing families, from
 * the gentlest (Sine) to the strongest (Expo). */
enum class Ease : uint8_t { Sine, Quad, Cubic, Quart, Quint, Expo, Circ };
inline constexpr int EASE_COUNT = 7;

/* Bezier's handles: {x1, y1, x2, y2}, the handle leaving the key before and the one arriving at this key, in time (x,
 * 0..1 across the stretch) and progress (y, 0 at the key before and 1 at this key; past either end overshoots). */
using BezierHandles = std::array<float, 4>;
inline constexpr BezierHandles BEZIER_DEFAULT = {0.42f, 0.0f, 0.58f, 1.0f};
/* The presets: Even (steady), In (slows into this key), Out (starts slowly), In-Out. */
inline constexpr BezierHandles BEZIER_EVEN = {1.0f / 3.0f, 1.0f / 3.0f, 2.0f / 3.0f, 2.0f / 3.0f};
inline constexpr BezierHandles BEZIER_IN = {0.0f, 0.0f, 0.58f, 1.0f};
inline constexpr BezierHandles BEZIER_OUT = {0.42f, 0.0f, 1.0f, 1.0f};
/* Progress at `t` (0..1) along the ease the handles make. */
float bezier_ease(const BezierHandles &handles, float t);
/* Handles in range: times 0..1, progress -2..3. */
BezierHandles bezier_clamped(const BezierHandles &handles);

/* Keyframe types, two of them: a Key, or a Breakdown, an in-between pose that works as any key (its stretches
 * timed on their own, by their own interpolation), only drawn apart: in the timeline a small blue circle. */
enum class KeyType : uint8_t { Key, Breakdown };

/* "KEYFRAME", "BREAKDOWN" (the identifiers scripts use). */
const char *key_type_identifier(KeyType type);
const char *key_type_name(KeyType type);
bool key_type_from_identifier(const std::string &identifier, KeyType *r_type);

const char *ease_identifier(Ease ease);
const char *ease_name(Ease ease);
bool ease_from_identifier(const std::string &identifier, Ease *r_ease);

/* A position key's path handles (the Motion Path tool's): Auto until one is dragged, then Aligned (the two in a line,
 * as a smooth point's) or Broken (Alt: each its own way). */
enum class PathHandles : uint8_t { Auto, Aligned, Broken };

/* A control point's handles (Key::path_control_handles), as a vector point's: worked out smooth from the points either
 * side until one is moved (`set`), then kept where they are put. Aligned (as smooth ones come), moving one turns the
 * other to stay in line; Alt moves one alone and breaks the line. Stored as the control point is, relative to the
 * stretch's keys (x along the line from the key before to this one, y across it, in its length), so they turn and
 * grow with the keys. */
struct PathControlHandles {
  float2 in{}, out{};
  bool set = false;
  bool aligned = true;
  bool operator==(const PathControlHandles &) const = default;
};

template<typename T> struct Key {
  int frame = 0;
  T value{};
  Interp interp = Interp::Smooth;
  /* Never a Breakdown on frame 0, the setup. */
  KeyType type = KeyType::Key;
  /* Frames the value waits at this key before moving on. */
  int hold = 0;
  /* 1 animates on 1s; 2 or 3 steps the motion every 2 or 3 frames. */
  int interval = 1;
  /* Ease In, Ease Out, Ease In/Out: how strongly. */
  Ease ease = Ease::Quad;
  /* Back: how far it overshoots. */
  float overshoot = 1.70158f;
  /* Elastic: how far the first swing goes past (1: as far as the move) and how long each wobble
   * is, as a share of the move. */
  float elastic_amplitude = 1.0f;
  float elastic_period = 0.3f;
  /* Noisy: jitter size (in the channel's units) and how many wiggles per frame. */
  float noise_amplitude = 0.1f;
  float noise_frequency = 0.5f;
  /* Cycle: after this key, play again from `cycle_back` frames earlier (0: the first key), or
   * from frame `cycle_frame` when `cycle_absolute`. */
  int cycle_back = 0;
  bool cycle_absolute = false;
  int cycle_frame = 0;
  /* Bezier: its two handles. */
  BezierHandles bezier = BEZIER_DEFAULT;
  /* The key's colour tag (0 = none). */
  int color = 0;
  /* Position keys only (Channel<float2>): how the path leaves this key toward the next (path_out) and arrives from
   * the one before (path_in), as offsets from its value, as a Bezier's handles. Unused while Auto, when the path runs
   * as it always has (key_path_handles works out what they would be). */
  PathHandles path_handles = PathHandles::Auto;
  T path_in{}, path_out{};
  /* Position keys only: Use Handles of the stretch arriving at this key (from the key before). Off, the handles at
   * both its ends count as having no length, so the path runs straight from the key before into this one (the handles
   * above kept, for when it is turned on again); a key can so have a handle going in and none going out. Control
   * points turn it on. New keys on a channel a motion path traces (Channel::traced) start off; keys from before it,
   * and every other channel's, are on, running as they always have. (Before format 17 it was the key's, both ways:
   * on opening, a stretch is on where both its keys were.) */
  bool use_handles = true;
  /* Custom: how far along the stretch arriving at this key is through its time (from the key before, after its hold):
   * a curve of as few points as hold each frame where its timing put it (anim/timing_curve.hh). Empty: evenly. */
  TimingCurve timing;
  /* Position keys only: the control points of the stretch arriving at this key (the Motion Path tool's Alt click),
   * in order along it. They shape its path only (no frame, no timing: its dots go the same share of the way each
   * frame as without them). Each is where it is, in the keys' own space: a key moved leaves them where they are, the
   * curve's shape changing toward them. (Before format 6 they were kept relative to the keys either side.) */
  std::vector<T> path_controls;
  /* Their handles, one for each (any missing: not set yet). */
  std::vector<PathControlHandles> path_control_handles;
  /* A bone's position On Path (Channel::on_path): what the actions added here when it was put on the path, for the
   * frames past its first and last keys, where they move it again. */
  T path_offset{};
  /* Frame 0's key only: it holds a pose the animation starts from, `value`, apart from the setup at rest, `rest`. Not
   * posed, its value is the setup. In an action not being edited (Channel::actions) `rest` is out of date: the setup is
   * shared, and is filled in when the action is opened or played. */
  bool posed = false;
  T rest{};
  /* Picked in the timeline. Not saved. */
  bool selected = false;
  bool operator==(const Key &) const = default;
};

/* A std::map that holds nothing until something goes in, and that its copies share until one of them changes. A rig has a
 * channel for each point and handle, hundreds of thousands: nearly all have no action keys, and those that do are copied
 * whole with every drawing worked out for a frame, every document kept for an undo step, and only read there.
 *
 * An iterator or reference into a map is good until the map is copied, as well as until it is changed. */
template<typename K, typename V> class LazyMap {
 public:
  using Map = std::map<K, V>;
  using iterator = typename Map::iterator;
  using const_iterator = typename Map::const_iterator;
  using value_type = typename Map::value_type;

  LazyMap() = default;
  LazyMap(const LazyMap &other) : held_(other.empty() ? nullptr : other.held_) { hold(); }
  LazyMap(LazyMap &&other) noexcept : held_(std::exchange(other.held_, nullptr)) {}
  LazyMap &operator=(const LazyMap &other)
  {
    if (held_ != other.held_) {
      LazyMap copy(other);
      std::swap(held_, copy.held_);
    }
    return *this;
  }
  LazyMap &operator=(LazyMap &&other) noexcept
  {
    if (this != &other) {
      let_go();
      held_ = std::exchange(other.held_, nullptr);
    }
    return *this;
  }
  ~LazyMap() { let_go(); }

  bool empty() const { return !held_ || held_->map.empty(); }
  size_t size() const { return held_ ? held_->map.size() : 0; }
  size_t count(const K &key) const { return held_ ? held_->map.count(key) : 0; }
  bool contains(const K &key) const { return held_ && held_->map.count(key) > 0; }
  void clear() { let_go(); }
  /* Whether the two read the very same map (tests). */
  bool shares_with(const LazyMap &other) const { return held_ && held_ == other.held_; }

  /* What is found and looped over is only read, never making the map its own, so any number of threads may at once, through
   * a `const_cast` document too. To change values in place: writable(), or []. */
  const_iterator begin() const { return read().cbegin(); }
  const_iterator end() const { return read().cend(); }
  const_iterator find(const K &key) const { return read().find(key); }
  /* The map its own, to change: for (auto &[name, keys] : actions.writable()). */
  Map &writable() { return held_ ? own() : none(); }

  V &operator[](const K &key) { return own()[key]; }
  const V &at(const K &key) const { return read().at(key); }
  template<typename... A> std::pair<iterator, bool> emplace(A &&...args) { return own().emplace(std::forward<A>(args)...); }
  template<typename... A> std::pair<iterator, bool> try_emplace(const K &key, A &&...args)
  {
    return own().try_emplace(key, std::forward<A>(args)...);
  }
  std::pair<iterator, bool> insert(const value_type &v) { return own().insert(v); }
  size_t erase(const K &key) { return contains(key) ? own().erase(key) : 0; }
  iterator erase(const_iterator it)
  {
    if (!shared()) {
      return held_->map.erase(it);
    }
    /* (Found before the map was copied: it is the shared one's.) */
    const K key = it->first;
    Map &map = own();
    return map.erase(map.find(key));
  }

  bool operator==(const LazyMap &other) const
  {
    return held_ == other.held_ || (empty() ? other.empty() : (!other.empty() && held_->map == other.held_->map));
  }

 private:
  struct Held {
    std::atomic<int> users{1};
    Map map;
  };
  static Map &none()
  {
    static Map empty_map;
    return empty_map;
  }
  const Map &read() const { return held_ ? held_->map : none(); }
  bool shared() const { return held_ && held_->users.load(std::memory_order_acquire) > 1; }
  void hold()
  {
    if (held_) {
      held_->users.fetch_add(1, std::memory_order_relaxed);
    }
  }
  void let_go()
  {
    if (Held *held = std::exchange(held_, nullptr); held && held->users.fetch_sub(1, std::memory_order_acq_rel) == 1) {
      delete held;
    }
  }
  Map &own()
  {
    if (!held_) {
      held_ = new Held;
    }
    else if (shared()) {
      Held *mine = new Held;
      mine->map = held_->map;
      let_go();
      held_ = mine;
    }
    return held_->map;
  }
  Held *held_ = nullptr;
};

/* Frame 0 as the animation starts there: the pose keyed on it, where there is one (Key::posed). Frame 0 itself is always
 * the setup at rest. Shown to people as frame 0. */
inline constexpr int FRAME_POSE = -1;
/* No frame: nothing evaluated yet. */
inline constexpr int FRAME_NONE = INT32_MIN;
/* The number a frame is shown by, and is keyed on. */
inline int frame_number(int frame)
{
  return frame == FRAME_POSE ? 0 : frame;
}
/* `frame`, one from before the animation starts being where it starts. */
inline int frame_from_start(int frame)
{
  return frame < 0 ? FRAME_POSE : frame;
}
/* `frame` as the animation plays it: frame 0 with its pose. */
inline int frame_played(int frame)
{
  return frame == 0 ? FRAME_POSE : frame;
}

template<typename T> struct Channel {
  /* Sorted by frame. Empty: not animated, the plain value is all there is. */
  std::vector<Key<T>> keys;
  /* The value as last evaluated or recorded: an edit is a plain value that differs from it. */
  T last{};
  bool has_last = false;
  /* Keys of the timelines not being edited, by action name, actions kept inside each
   * channel. The timeline being edited is always `keys`; while an action is edited the mainline's
   * keys wait here under "". Action keys start after frame 0, which is the shared setup pose. */
  LazyMap<std::string, std::vector<Key<T>>> actions;
  /* Frame 0's key in an action not being edited (by name): its value is the setup's, shared, but its path handles
   * are the action's own (the way its path leaves the setup pose). Only kept when they aren't Auto. */
  LazyMap<std::string, Key<T>> action_setup;
  /* What action bone actions add to the value right now (it is in the plain value too). Edits and saving
   * take it off, so it never becomes part of the data. */
  T from_action_bones{};
  /* While a Replace fix is edited (BoneFixBlend), what takes the main actions' own way between two of its keys out of the
   * value now: in the value and `last` too, but not in the above, so a key put here holds the pose shown. Never saved. */
  T fix_between{};
  /* An action bone action is playing into it now (its bone turned into it, the offset maybe 0 at this turn):
   * its field shows pink. Worked out with `from_action_bones`, never saved. */
  bool action_bone_live = false;
  /* How what action bone actions add changes with the setup (each one's share of the setup, less one, summed): worked
   * out where an edit not yet recorded sits on an unkeyed value, so with Auto Keying off its setup moves by as much more
   * as lands the edit where it was put (the actions blend from the setup). Never saved, never compared. */
  struct ActionSlope {
    float slope = 0.0f;
    bool known = false;
    bool operator==(const ActionSlope &) const { return true; }
  } action_slope;
  /* An action bone action or fix plays into it now, moving it or holding it where its keys are (an action keys every
   * bone, most held still): with Auto Keying off an edit to it lands only by the slope above. `at_rest`, a bone's size
   * only: what they add to it at its setup's, as they do once it is keyed. Never saved, never compared. */
  struct ActionPlayed {
    bool on = false;
    T at_rest{};
    bool operator==(const ActionPlayed &) const { return true; }
  } action_played;
  /* Animated, and changed on the frame shown with no key made of it (Auto Keying off): there till another frame is gone
   * to, or it is keyed (animation_evaluate_kept). Never saved, never compared. */
  struct UnkeyedEdit {
    bool on = false;
    bool operator==(const UnkeyedEdit &) const { return true; }
  } unkeyed_edit;
  /* A bone's position On Path (the Motion Path tool's: edited on its path while actions move it): from its first key
   * to its last on the mainline its keys hold where it is, the path as seen, and what the actions would add is left
   * out there, so its handles, control points and brushes shape the path itself. Before its first key and after its
   * last, the actions move it again from its key less what they added there (Key::path_offset). */
  bool on_path = false;
  /* Turned off On Path (Follow Action): an edit to the path leaves it so, its keys what is added to the actions. */
  bool follow_action = false;
  /* Key Whole Drawing: it was there when its keys were last made to agree with the rest's; one of that time's frames it
   * misses now had its key deleted (a channel new since, like an eraser's cut end, says nothing). Not saved. */
  bool synced = false;
  /* Auto-keying leaves it alone until it is animated (keyed by hand first): a layer's visibility,
   * so hiding a layer while working doesn't key it. */
  bool keyed_by_hand = false;
  /* A yes/no property (visibility): its keys only hold (Constant interpolation). */
  bool constant = false;
  /* Read on a key's own frame only, nothing (T{}) elsewhere: a setting each stretch keeps on its own first key, which
   * the frames after its key never take on (keying a whole bone there keys none). */
  bool on_key_only = false;
  /* Pinned to the timeline: listed under Pinned whatever is selected, even with no keys left
   * (its key button's right-click menu in Properties). */
  bool pinned = false;
  /* A place a motion path traces (a layer's or a bone's position, a point's): its new keys are corners (Key::use_handles
   * off). Set where the channel is declared, never saved. */
  bool traced = false;

  /* A traced place (see `traced`). */
  static Channel traced_place()
  {
    Channel c;
    c.traced = true;
    return c;
  }
  /* A setting rather than a pose (visibility, simulation settings): keyed by hand. */
  static Channel by_hand()
  {
    Channel c;
    c.keyed_by_hand = true;
    return c;
  }

  bool animated() const { return !keys.empty(); }
  /* Whether it has a pose on frame 0 apart from its setup (Key::posed). */
  bool posed() const { return !keys.empty() && keys.front().frame == 0 && keys.front().posed; }
  /* Frame 0 is its setup at rest, FRAME_POSE frame 0 as the animation starts there. */
  T evaluate(int frame) const;
  /* On FRAME_POSE: frame 0's key where it holds a pose. */
  Key<T> *key_at(int frame);
  const Key<T> *key_at(int frame) const;
  /* Sets the value at `frame`, adding a key there if needed. A new key gets the new-key settings
   * (new_key_settings()): the settings of the key before it with Copy Previous Key, else the
   * defaults. On frame 0 it is the setup that is set (the pose there kept), on FRAME_POSE the pose. */
  Key<T> &set_key(int frame, const T &value);
  /* On FRAME_POSE: takes the pose off frame 0, its key back to the setup. */
  bool remove_key(int frame);
  bool operator==(const Channel &) const = default;
};

extern template struct Channel<float>;
extern template struct Channel<float2>;

/* Key `i`'s path handles as they shape its two stretches: its own once dragged, else the Auto ones (on a Smooth
 * stretch the slope Smooth gives it, on any other pointing a third of the way to the key at the other end, so the
 * stretch stays straight). Zero where there is no stretch. */
void key_path_handles(const std::vector<Key<float2>> &keys, size_t i, float2 &r_in, float2 &r_out);
/* The same as though every key had Use Handles on (corners' kept handles, or their Auto ones): what a Smooth stretch's
 * timing is measured along, so a corner changes where it goes and not when. */
void key_path_handles_ticked(const std::vector<Key<float2>> &keys, size_t i, float2 &r_in, float2 &r_out);
/* Whether the stretch from `a` to `b` is shaped by handles of their own: its Use Handles on and either end's handles
 * dragged or set by type (not Auto). */
inline bool stretch_handles_own(const Key<float2> &a, const Key<float2> &b)
{
  return b.use_handles && (a.path_handles != PathHandles::Auto || b.path_handles != PathHandles::Auto);
}
/* Use Handles of the stretch arriving at key `i` turned on or off. On: its start key (with `start`) and its own (with
 * `end`), where they never had handles of their own, get them smooth through the key (along the line from the key
 * before to the key after, else toward the one there is), Aligned; the other end keeps Auto's; one turned off before
 * gets back the ones it had. Off: straight, the handles kept; never off on a stretch with control points. False
 * changing nothing (or for the first key, which no stretch arrives at). */
bool key_use_handles_set(std::vector<Key<float2>> &keys, size_t i, bool on, bool start = true, bool end = true);
/* Sets one of key `i`'s handles (`out`, else in) to `handle`: an Auto key takes its Auto handles first; Aligned turns
 * the other one to stay in line, keeping its length; `broken` breaks them for good. */
void key_path_handle_set(std::vector<Key<float2>> &keys, size_t i, bool out, float2 handle, bool broken);
/* Whether a stretch arriving at a key with `interp` runs along a curve through the keys (Smooth, Bezier, Custom, a
 * Cycle's lead-in) rather than straight, while its handles are Auto. */
bool interp_path_smooth(Interp interp);
/* Gives key `i` its Auto handles as its own (Broken), so its path stays as it is whatever the stretches either side
 * become. */
void key_path_handles_freeze(std::vector<Key<float2>> &keys, size_t i);
/* A channel's first and last keys' frames, taken before keys are deleted, for keys_ends_release. */
struct KeyEnds {
  int first = 0, last = 0;
  bool any = false;
};
template<typename T> KeyEnds key_ends(const Channel<T> &ch)
{
  return ch.keys.empty() ? KeyEnds{} : KeyEnds{ch.keys.front().frame, ch.keys.back().frame, true};
}
/* After keys of a position channel are deleted (`was`: its ends before): a key left at an end it wasn't at has nothing
 * that side for its path handle to shape, but a handle kept there would bend the stretch the next key there makes. It
 * goes back in line with the key's other one, as an Auto key's would be (the side still shaping keeps its shape); a key
 * newly first loses the control points of the stretch it no longer has. One key left holds no path: its handles go
 * back to Auto and On Path's leftovers go (Channel::on_path, Key::path_offset). Only position keys have path handles. */
void keys_ends_release(Channel<float2> &ch, const KeyEnds &was);
template<typename T> void keys_ends_release(Channel<T> & /*ch*/, const KeyEnds & /*was*/) {}

/* Makes the stretch arriving at key `i` Custom with `speeds` (one a frame, any scale), kept as the fewest curve points
 * that time each frame as they do (timing_from_speeds). */
template<typename T> void key_speeds_set(std::vector<Key<T>> &keys, size_t i, const std::vector<float> &speeds);
/* Makes it Custom with the timing `curve`, as it is. */
template<typename T> void key_timing_set(std::vector<Key<T>> &keys, size_t i, TimingCurve curve);
/* On Path (Channel::on_path): whether `frame` is from its first key to its last, where its keys hold where it is and
 * actions add nothing. */
/* On Path, with keys enough to hold a path (two or more): with fewer it is keyed as any channel is, onto the actions, as it is
 * while an action is edited: its keys are that one's then. */
bool channel_on_path(const Channel<float2> &ch);
/* The frame Cycle key `k` of `ch` starts over from. */
template<typename T> int cycle_start(const Channel<T> &ch, const Key<T> &k)
{
  return k.cycle_absolute ? k.cycle_frame : k.cycle_back > 0 ? k.frame - k.cycle_back : ch.keys.front().frame;
}
/* Where keys are played over: a Cycle key's frame and the one it starts over from, `last` where no key comes after it in
 * its channel. */
struct PlayedOver {
  int start = 0, end = 0;
  bool last = false;
  bool operator==(const PlayedOver &) const = default;
};
/* Whether its last key plays its keys over from then on (a Cycle with something before it to play). */
bool channel_loops_on(const Channel<float2> &ch);
bool channel_on_path_at(const Channel<float2> &ch, int frame);
/* What the actions added on `frame` as its keys have it (Key::path_offset): between two keys, as far from each as the
 * frame is; past the ends, the end's. */
float2 channel_path_offset_at(const Channel<float2> &ch, int frame);
/* Every key of `keys` given the value `want` has on its frame, and each stretch between (but Step and Pose) the
 * handles and Custom timing that run it through `want` on each of its frames, with control points of its own where one
 * Bezier can't (`controls` off: as near as one can): a path traced frame by frame (where actions moved a bone) made
 * keys of, looking as it did. The control points it had go, and (but with `controls` off) Step, a hold and an interval
 * where it moves on the frames they hold: its timing then has them. `want` holds every frame from the first key to the
 * last. */
void keys_fit_path(std::vector<Key<float2>> &keys, const std::map<int, float2> &want, bool controls = true);
/* Where the stretch arriving at key `i` is `u` (0-1) of the way along its path by length, as Custom goes along it (in
 * the keys' own space); past either end (an overshoot), on along the end's direction. */
float2 stretch_path_point(const std::vector<Key<float2>> &keys, size_t i, float u);
/* And back: how far along it (by length, as stretch_path_point measures) the place nearest `v` is; past either end
 * (an overshoot), under 0 or over 1, on along the end's direction. Where the path passes there more than once, the
 * place nearest to `about` of the way along. */
float stretch_path_progress(const std::vector<Key<float2>> &keys, size_t i, float2 v, float about);
/* Convert to Control Point: key `i` (one either side) taken out, a control point of the stretch joining its neighbours
 * where it was, so the path keeps its shape: the control points either side and the key, with the handles the path ran
 * along there, are that stretch's, and the keys either side keep their handles. Its timing is the caller's. False with
 * no key either side. */
bool key_curve_join(std::vector<Key<float2>> &keys, size_t i);
/* Convert to Key: control point `j` of the stretch arriving at key `i` made a key on `frame` (strictly between the
 * stretch's keys) where the control point is, the curve cut there so both stretches keep its shape (the new key's
 * handles the control point's, Broken where they weren't in line). The new key's index, or 0 changing nothing. Its
 * timing is the caller's. */
size_t key_control_to_key(std::vector<Key<float2>> &keys, size_t i, size_t j, int frame);

/* A position key's shape on its path taken through `f` (an affine map of the keys' space, changing a float2 in place)
 * as its value is: its control points where they are, its path handles and their handles as offsets (the map's turn
 * and scale alone). For a change of what the keys are measured from (a setup moved, a rest applied), so the path
 * keeps its shape. */
template<typename F> void key_path_shape_map(Key<float2> &k, F &&f)
{
  float2 zero{0.0f, 0.0f};
  f(zero);
  const auto offset = [&](float2 &o) {
    if (o.x != 0.0f || o.y != 0.0f) {
      f(o);
      o = o - zero;
    }
  };
  offset(k.path_in);
  offset(k.path_out);
  for (float2 &c : k.path_controls) {
    f(c);
  }
  for (PathControlHandles &h : k.path_control_handles) {
    offset(h.in);
    offset(h.out);
  }
}

/* A control point of the stretch from `a` to `b` as stored (Key::path_controls) as a value, and back: stored where it
 * is, so these are the same (a file before format 6 kept them relative to the keys; see oanim_file.cc). */
float2 path_control_value(float2 a, float2 b, float2 stored);
float2 path_control_stored(float2 a, float2 b, float2 value);
/* A control point's handle (an offset from it) stored the same way, and back. */
float2 path_control_offset_value(float2 a, float2 b, float2 stored);
float2 path_control_offset_stored(float2 a, float2 b, float2 offset);
/* Control point `j`'s handles as stored (not set when it has none yet). */
PathControlHandles path_control_handles_of(const Key<float2> &key, size_t j);
/* Key `i` just put between two: the control points of the stretch it splits go to the side of it they are on along
 * the path, each staying where it is: the side by the piece the key is on (between which two of the stretch's points,
 * from 0), or with -1 the nearest one, which where the path passes over itself can be another. */
void key_controls_split(std::vector<Key<float2>> &keys, size_t i, int piece = -1);
/* Before key `i` is taken out: the control points either side of it go to the stretch that joins its neighbours, each
 * staying where it is. */
void key_controls_join(std::vector<Key<float2>> &keys, size_t i);
/* The stretch arriving at key `i` as points with the handles the path runs along (offsets from them), in the keys' own
 * space: its two keys (along their path handles, each a share of its piece) and its control points between (their own
 * handles once set, else smooth through the points either side). */
struct StretchPoints {
  std::vector<float2> p, in, out;
};
StretchPoints stretch_points(const std::vector<Key<float2>> &keys, size_t i);
/* The points a piece of the line a stretch with control points plays along. */
inline constexpr int CONTROL_LINE_PIECES = 24;
/* The path of the stretch arriving at key `i` through its control points, as a line of points (`per` a piece), in the
 * keys' own space. */
std::vector<float2> stretch_control_line(const std::vector<Key<float2>> &keys, size_t i,
                                         int per = CONTROL_LINE_PIECES);
/* Key `i`, just put on the path of the stretch that ran through `old` (stretch_points of it before, its ends now keys
 * i - 1 and i + 1): the curve split at `at` (de Casteljau on the piece it is on), so both stretches keep its shape. The
 * keys either side get handles that run as theirs did, the new key the split's, and the control points their sides
 * with their handles set as they ran; one the key sits on becomes the key. False, changing nothing, with no such place. */
struct CurvePlace {
  size_t piece = 0;
  float t = 0.0f;
};
bool key_curve_split(std::vector<Key<float2>> &keys, size_t i, const StretchPoints &old, CurvePlace at);
/* The place `u` of the way along the curve through `s` by length (0 to 1), as a stretch playing along it measures it. */
CurvePlace curve_place_along(const StretchPoints &s, float u);
/* How far along its path by length a Smooth stretch arriving at keys[i] has gone on `frame` (0 to 1): along the
 * Bezier its key handles make, by that curve's own timing. A stretch with control points goes as far along them. */
float stretch_smooth_progress(const std::vector<Key<float2>> &keys, size_t i, int frame);
/* How many it has measured, the others found as measured before (tests). */
int64_t stretch_smooth_measured();
/* A control point put on the path of the stretch arriving at key `i` where it is at `v`: the curve split there, so its
 * shape (and every dot on it) stays; the keys' handles and the other control points' are set as they ran. Its index in
 * `path_controls` in `r_index`. False, changing nothing, where `v` isn't on the curve (past a key, in an overshoot). */
bool key_control_split(std::vector<Key<float2>> &keys, size_t i, float2 v, size_t *r_index);
/* Key `i`, just put where a dot of the stretch that ran through `old` went past its end (`past_end`) or back before its
 * start: the stretch into it is the old curve (its end a control point) and on straight to the key, the one out of it
 * straight back (or the other way round before the start), so both keep the way the dots went. */
bool key_overshoot_split(std::vector<Key<float2>> &keys, size_t i, const StretchPoints &old, bool past_end);
/* The length of the path of the stretch arriving at key `i` as the stretch measures it to go along it (through its
 * control points, else along its Bezier): what one unit of progress is, in the keys' own space. */
float stretch_path_length(const std::vector<Key<float2>> &keys, size_t i);

/* "AUTO", "ALIGNED", "BROKEN". */
const char *path_handles_identifier(PathHandles mode);
bool path_handles_from_identifier(const std::string &identifier, PathHandles *r_mode);

/* Grows each time a key is added, changed or removed (set_key, remove_key), anywhere: for what is kept until
 * keys change. */
uint64_t channel_keys_generation();
/* For keys changed in place without set_key or remove_key (an action's put-away keys). */
void channel_keys_changed();
/* While one is alive (on this thread), keys set on scratch channels (a copy sampled and dropped) don't count. */
struct ChannelKeysQuiet {
  ChannelKeysQuiet();
  ~ChannelKeysQuiet();
  ChannelKeysQuiet(const ChannelKeysQuiet &) = delete;
  ChannelKeysQuiet &operator=(const ChannelKeysQuiet &) = delete;
};

/* While one lives, evaluate() on this thread gives a Cycle key's own value on the key's frame, where the loop's first pose
 * shows: what a key made there from it holds, for the stretch that arrives at it. */
struct CycleKeysOwnValues {
  CycleKeysOwnValues();
  ~CycleKeysOwnValues();
  CycleKeysOwnValues(const CycleKeysOwnValues &) = delete;
  CycleKeysOwnValues &operator=(const CycleKeysOwnValues &) = delete;

 private:
  bool was_;
};

/* A key's interpolation and its settings: everything but its frame, value, colour and selection. */
struct KeySettings {
  Interp interp = Interp::Smooth;
  KeyType type = KeyType::Key;
  Ease ease = Ease::Quad;
  int hold = 0;
  int interval = 1;
  float overshoot = 1.70158f;
  float elastic_amplitude = 1.0f;
  float elastic_period = 0.3f;
  float noise_amplitude = 0.1f;
  float noise_frequency = 0.5f;
  int cycle_back = 0;
  bool cycle_absolute = false;
  int cycle_frame = 0;
  BezierHandles bezier = BEZIER_DEFAULT;

  bool operator==(const KeySettings &) const = default;
};

/* Keys from files before format 4, whose curves were for the stretch after each key: moved onto the
 * key after, as they are now for the stretch arriving at a key, so the motion stays the same. */
template<typename T> void keys_curves_to_arriving(std::vector<Key<T>> &keys);

template<typename T> KeySettings key_settings(const Key<T> &k)
{
  KeySettings s;
  s.interp = k.interp;
  s.type = k.type;
  s.ease = k.ease;
  s.hold = k.hold;
  s.interval = k.interval;
  s.overshoot = k.overshoot;
  s.elastic_amplitude = k.elastic_amplitude;
  s.elastic_period = k.elastic_period;
  s.noise_amplitude = k.noise_amplitude;
  s.noise_frequency = k.noise_frequency;
  s.cycle_back = k.cycle_back;
  s.cycle_absolute = k.cycle_absolute;
  s.cycle_frame = k.cycle_frame;
  s.bezier = k.bezier;
  return s;
}

template<typename T> void key_settings_apply(Key<T> &k, const KeySettings &s)
{
  k.interp = s.interp;
  k.type = k.frame == 0 ? KeyType::Key : s.type;
  k.ease = s.ease;
  k.hold = s.hold;
  k.interval = s.interval;
  k.overshoot = s.overshoot;
  k.elastic_amplitude = s.elastic_amplitude;
  k.elastic_period = s.elastic_period;
  k.noise_amplitude = s.noise_amplitude;
  k.noise_frequency = s.noise_frequency;
  k.cycle_back = s.cycle_back;
  k.cycle_absolute = s.cycle_absolute;
  k.cycle_frame = s.cycle_frame;
  k.bezier = bezier_clamped(s.bezier);
}

/* The setup put on frame 0 of keys played or opened as an action's: a plain key, whatever is set for new ones (a Hold, an
 * interval or a Cycle meant for the next keys made would play there). A key there already keeps its own settings. */
template<typename T> Key<T> &channel_setup_key(Channel<T> &ch, const T &setup)
{
  const bool had = ch.key_at(0) != nullptr;
  Key<T> &key = ch.set_key(0, setup);
  if (!had) {
    key_settings_apply(key, KeySettings());
    if (ch.constant) {
      key.interp = Interp::Step;
    }
  }
  return key;
}

/* Why a Cycle isn't among the modes for new keys: a key added between others would start the loop on its own frame. */
inline constexpr const char *NO_NEW_CYCLES = "A Cycle is only for a key made already, the last of its channel: select it first";
/* What new keys get (the timeline's Interpolation menu with no keys selected sets it; never Cycle). With
 * `copy_previous`, a new key copies the key before it instead, when there is one. Saved with the
 * preferences. */
struct NewKeySettings {
  KeySettings settings;
  bool copy_previous = false;
  bool operator==(const NewKeySettings &) const = default;
};
NewKeySettings &new_key_settings();
/* While one lives (and `on`), new keys take no Hold, interval or Cycle from what is set for them, nor the key before's
 * settings: for an edit that makes keys to keep a motion as it was, which any of those would change. */
struct NewKeysPlain {
  explicit NewKeysPlain(bool on);
  ~NewKeysPlain();
  NewKeysPlain(const NewKeysPlain &) = delete;
  NewKeysPlain &operator=(const NewKeysPlain &) = delete;

 private:
  bool on_;
  NewKeySettings was_;
};
/* While one lives (and `on`: an action is open), a new key on frame 0 is a plain one, whatever is set for new keys: frame 0
 * is the setup there, not kept with the action's keys, so a Hold or a Cycle on it would play only until it is left. (A pose
 * keyed on frame 0 is kept with them, and takes what is set.) */
struct SetupKeysPlain {
  explicit SetupKeysPlain(bool on);
  ~SetupKeysPlain();
  SetupKeysPlain(const SetupKeysPlain &) = delete;
  SetupKeysPlain &operator=(const SetupKeysPlain &) = delete;

 private:
  bool was_;
};
/* Whether new keys on traced places are corners (Key::use_handles off): on, as the app has it. Tests of path handles
 * written before corners turn it off, so their keys start with Use Handles on as keys did then. Not saved. */
bool &new_keys_corners();

/* Stepped Preview: every channel plays as Step (holding each key), for blocking, without changing
 * any key. Not saved. */
bool stepped_preview();
void stepped_preview_set(bool on);

/* The shape of a mode on its own, 0..1 progress for t in 0..1, as the menus and the settings graph
 * draw it (Smooth as between two flat keys; Noisy without its jitter). */
float interp_curve(const KeySettings &s, float t);
/* Bezier handles that draw `s`'s curve, or as near as two handles get (least squares): exact for Linear, Smooth and
 * Bezier, close for the Ease modes and Back. False for modes two handles can't shape (Step, Bounce, Elastic, Noisy,
 * Cycle, Pose, Custom). */
bool interp_bezier_fit(const KeySettings &s, BezierHandles &r_handles);

}  // namespace oanim
