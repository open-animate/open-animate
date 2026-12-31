#include "anim/keep_poses.hh"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <type_traits>
#include <string>

#include "anim/animation.hh"
#include "anim/bone_curve.hh"
#include "anim/controller.hh"
#include "anim/deform.hh"
#include "anim/draw_order.hh"
#include "core/profile.hh"
#include "data/bones.hh"
#include "data/document.hh"

#include <set>

namespace oanim {

/* `f(layer, bone, how its parent rests)` for every bone that shows its own angle whatever its parent's pose, in the
 * bone layers of `layers` and those inside them. */
template<typename F> static void own_angles_each(const Document &doc, const std::vector<uint64_t> &layers, F &&f)
{
  for (const Layer *layer : document_layers_flat(doc)) {
    if (!layer->is_bone_layer() || layer->is_reference() ||
        std::none_of(layer->bones.begin(), layer->bones.end(), angle_from_parent_rest) ||
        std::none_of(layers.begin(), layers.end(),
                     [&](uint64_t id) { return id == layer->id || layer_inside(doc, layer->id, id); }))
    {
      continue;
    }
    const std::vector<BonePose> poses = armature_pose(*layer, false);
    for (const Bone &b : layer->bones) {
      const BonePose *parent = bone_pose_find(poses, b.parent);
      if (!bone_is_controller(b) && angle_from_parent_rest(b) && (parent || b.outer_bone != 0)) {
        f(*layer, b, parent ? parent->setup : b.outer_setup);
      }
    }
  }
}

SetupSnapshot setup_snapshot(const Document &doc, const std::vector<uint64_t> &layers)
{
  SetupSnapshot snap;
  std::vector<uint64_t> taken = layers;
  own_angles_each(doc, layers, [&](const Layer &layer, const Bone &b, const Transform2D &parent) {
    snap.own_angles.push_back({layer.id, b.id, parent});
    if (std::find(taken.begin(), taken.end(), layer.id) == taken.end()) {
      taken.push_back(layer.id);
    }
  });
  /* The bone layers inside them whose bones hang from theirs, which their move takes along. */
  for (size_t i = 0; i < taken.size(); i++) {
    for (const Layer *layer : document_layers_flat(doc)) {
      if (std::any_of(layer->bones.begin(), layer->bones.end(),
                      [&](const Bone &b) { return b.outer_bone != 0 && b.outer_layer == taken[i]; }) &&
          std::find(taken.begin(), taken.end(), layer->id) == taken.end())
      {
        taken.push_back(layer->id);
      }
    }
  }
  for (const uint64_t id : taken) {
    const Layer *layer = layer_find(doc, id);
    if (!layer || layer->is_reference()) {
      continue;
    }
    SetupSnapshot::LayerSetup s;
    s.layer = id;
    for (const MeshPoint &p : layer->drawing.points) {
      s.points[p.id] = p.setup_pos;
    }
    for (const Curve &curve : layer->drawing.curves) {
      std::vector<std::pair<float2, float2>> handles;
      for (const CurvePoint &cp : curve.points) {
        handles.emplace_back(handle_setup(cp, true), handle_setup(cp, false));
      }
      s.handles.push_back(std::move(handles));
    }
    for (const Bone &b : layer->bones) {
      s.bones[b.id] = {b.setup_position, b.setup_angle, b.length};
    }
    snap.layers.push_back(std::move(s));
  }
  return snap;
}

void setup_snapshot_hang(Document &doc, SetupSnapshot &snapshot)
{
  if (snapshot.own_angles.empty()) {
    return;
  }
  std::map<uint64_t, std::map<uint64_t, SetupSnapshot::BoneSetup> *> setups;
  std::vector<uint64_t> layers;
  for (SetupSnapshot::LayerSetup &s : snapshot.layers) {
    setups[s.layer] = &s.bones;
    layers.push_back(s.layer);
  }
  /* (Those hung from a bone in a bone layer around theirs: from where that rests now.) */
  bone_outer_parents_update(doc);
  own_angles_each(doc, layers, [&](const Layer &layer, const Bone &b, const Transform2D &parent) {
    const auto was = std::find_if(snapshot.own_angles.begin(), snapshot.own_angles.end(),
                                  [&](const auto &o) { return o.layer == layer.id && o.bone == b.id; });
    if (was == snapshot.own_angles.end()) {
      return;
    }
    SetupSnapshot::BoneSetup &setup = setups.at(layer.id)->at(b.id);
    const float2 way = was->parent.apply_vector(rotate(float2{1.0f, 0.0f}, setup.angle));
    const float2 local = parent.inverted().apply_vector(way);
    const float hung = std::remainder(std::atan2(local.y, local.x) - setup.angle, 2.0f * PI);
    /* (Past rounding: a parent that only went elsewhere leaves it alone.) */
    setup.hung = std::fabs(hung) > 1e-6f ? hung : 0.0f;
  });
}

BoneCopyShift bone_copy_shift(const Layer &armature, const Bone &bone,
                              const std::map<uint64_t, SetupSnapshot::BoneSetup> &was,
                              const std::map<uint64_t, SetupSnapshot::BoneSetup> *now, int depth)
{
  BoneCopyShift shift;
  if (depth > 8) {
    return shift;
  }
  for (const BoneConstraint &c : bone.constraints) {
    const float w = std::clamp(c.influence, 0.0f, 1.0f);
    const Bone *t = c.enabled && w > 0.0f ? bone_find(armature, c.target) : nullptr;
    const auto it = t && t->id != bone.id ? was.find(t->id) : was.end();
    if (it == was.end()) {
      continue;
    }
    /* Those adding the target's change from its setup (Local Space for both): the old Copy Angle and Copy Position. */
    const bool angle = c.type == BoneConstraintType::CopyRotation;
    if (!bone_constraint_adds_change(c) || (!angle && bone_is_controller(*t))) {
      continue;
    }
    /* (As armature_pose adds them: the target's own value less its setup.) Its own values change by its setup's move
     * less what its own copying took on, which its new setup holds: with its new setup given, nothing to take off. */
    SetupSnapshot::BoneSetup setup{t->setup_position, t->setup_angle, 0.0f};
    if (now) {
      const auto found = now->find(t->id);
      setup = found != now->end() ? found->second : it->second;
    }
    const BoneCopyShift own = now ? BoneCopyShift() : bone_copy_shift(armature, *t, was, nullptr, depth + 1);
    if (angle) {
      const float turned = setup.angle - it->second.angle - it->second.hung - own.angle;
      shift.angle += turned * (c.invert ? -c.factor : c.factor) * w;
    }
    else {
      const float2 d = (setup.position - it->second.position - own.position) * (c.factor * w);
      shift.position += float2{c.use_x ? (c.invert_x ? -d.x : d.x) : 0.0f, c.use_y ? (c.invert_y ? -d.y : d.y) : 0.0f};
    }
  }
  return shift;
}

/* `f(key value)` for every key on another frame than the setup's (and the pose on frame 0), in the mainline and every action
 * but the action bone ones (`action_bone_actions`): an action bone action's keys are added on top of the pose as its
 * bone turns,
 * an offset that stays the same whatever the setup is, so taking the move off them as well would take
 * it off twice where it plays. `keep_action_bones`: the action bone action whose own keys these are taken in too (a
 * action bone's angle in its action, which picks the frame from its turn). */
template<typename T, typename F>
static int each_posed_key(Channel<T> &ch, const std::set<std::string> &action_bone_actions, F &&f,
                          const std::string &keep_action_bones = {})
{
  int n = 0;
  const auto run = [&](std::vector<Key<T>> &keys, [[maybe_unused]] const std::string *name) {
    for (Key<T> &k : keys) {
      const auto map = [&](T &v) {
        if constexpr (std::is_invocable_v<F, T &, int, const std::string *>) {
          f(v, k.frame, name);
        }
        else {
          f(v);
        }
      };
      if (k.frame != 0 || k.posed) {
        map(k.value);
        n++;
      }
      /* A position key's control points and handles are in the keys' space too (the setup key's handles as well). */
      if constexpr (std::is_same_v<T, float2>) {
        key_path_shape_map(k, map);
      }
    }
  };
  run(ch.keys, nullptr);
  for (auto &[name, keys] : ch.actions.writable()) {
    if (!action_bone_actions.count(name) || name == keep_action_bones) {
      run(keys, &name);
    }
  }
  return n;
}

/* `ch`'s keys in a timeline: the one open (null), or action `name`'s ("" the mainline's). */
template<typename T> static const std::vector<Key<T>> *timeline_keys(const Channel<T> &ch, const std::string *name)
{
  if (!name) {
    return &ch.keys;
  }
  const auto it = ch.actions.find(*name);
  return it != ch.actions.end() ? &it->second : nullptr;
}

/* What `ch` holds on `frame` of a timeline, or `none` where nothing poses it there. */
template<typename T>
static bool timeline_value(const Channel<T> &ch, const std::string *name, int frame, const T &none, T &r_value)
{
  const std::vector<Key<T>> *keys = timeline_keys(ch, name);
  r_value = none;
  if (!keys || std::none_of(keys->begin(), keys->end(), [](const Key<T> &k) { return k.frame != 0 || k.posed; })) {
    return false;
  }
  Channel<T> at;
  at.keys = *keys;
  r_value = at.evaluate(frame_played(frame));
  return true;
}

/* The bones of a bone layer before its keys are changed: as they were keyed, and how they rested. */
struct RigBefore {
  std::vector<Bone> bones;
  const std::map<uint64_t, SetupSnapshot::BoneSetup> *rest = nullptr;
};
using RigsBefore = std::map<uint64_t, RigBefore>;

/* Keep End Distance: what the place of a bone resting at `x` along a parent `length` long is taken through where that is
 * `stretch` times its length (as bone_keep_end_by). */
static Transform2D end_kept(const Bone &child, float x, float length, float stretch)
{
  stretch = std::fabs(stretch);
  if (!bone_keeps_end(child) || bone_is_controller(child) || std::fabs(stretch - 1.0f) <= 1e-7f || stretch <= 1e-6f ||
      length <= 1e-9f)
  {
    return Transform2D();
  }
  const float end = x > 0.5f * length ? length : 0.0f;
  return {1.0f / stretch, 0.0f, 0.0f, 1.0f, end - end / stretch, 0.0f};
}

/* What `child` (a bone of `rig`) hangs from: that bone's size on `frame` of a timeline against its setup's (x along it, y
 * across), as keyed before and as it will be once its own scale keys make up for a new length; and those lengths. */
struct ParentSize {
  float2 was{1.0f, 1.0f}, now{1.0f, 1.0f};
  float length_was = 0.0f, length_now = 0.0f;
};

static float2 size_ratio(float2 scale, float2 setup)
{
  return {std::fabs(setup.y) > 1e-6f ? scale.y / setup.y : 1.0f, std::fabs(setup.x) > 1e-6f ? scale.x / setup.x : 1.0f};
}

static ParentSize parent_size(const Document &doc, const RigsBefore &before, const Layer &rig, const Bone &child,
                              const std::string *name, int frame)
{
  ParentSize size;
  const uint64_t id = child.parent != 0 ? child.parent : child.outer_bone;
  const Layer *layer = child.parent != 0 ? &rig : child.outer_bone != 0 ? layer_find(doc, child.outer_layer) : nullptr;
  const auto was = layer ? before.find(layer->id) : before.end();
  const Bone *now = was != before.end() ? bone_find(*layer, id) : nullptr;
  if (!now || bone_is_controller(*now)) {
    return size;
  }
  const std::vector<Bone> &bones = was->second.bones;
  const auto keyed = std::find_if(bones.begin(), bones.end(), [&](const Bone &b) { return b.id == id; });
  const auto rest = was->second.rest->find(id);
  if (keyed == bones.end() || rest == was->second.rest->end()) {
    return size;
  }
  float2 scale;
  const bool sized = timeline_value(keyed->scale_keys, name, frame, now->setup_scale, scale);
  size.was = size.now = size_ratio(scale, now->setup_scale);
  size.length_was = rest->second.length;
  size.length_now = now->length;
  if (sized && size.length_now > 1e-9f && std::fabs(size.length_now - size.length_was) > 1e-9f) {
    size.now.x *= size.length_was / size.length_now;
  }
  return size;
}

/* A bone's axes hang from its parent's without the parent's stretch (BonePose::carry), its place from the parent as it
 * shows, through `kept` (end_kept): what brings the one to the other, in that place's space. */
static Transform2D axes_unstretched(float2 size, const Transform2D &kept)
{
  const float along = std::fabs(size.x), across = std::fabs(size.y);
  return along < 1e-6f || across < 1e-6f ? Transform2D() : Transform2D::scaling({across / along / kept.a, 1.0f});
}

/* The size a bone that takes none of its parent's (Inherit Scale) sheds on `frame`: the widths of all it hangs from, up to
 * the next one that takes none. */
static float size_shed(const Document &doc, const RigsBefore &before, const Layer &rig, const Bone &child, const std::string *name,
                       int frame)
{
  float width = 1.0f;
  const Layer *layer = &rig;
  const Bone *bone = &child;
  for (int depth = 0; depth < 256; depth++) {
    width *= std::fabs(parent_size(doc, before, *layer, *bone, name, frame).was.y);
    const uint64_t up = bone->parent != 0 ? bone->parent : bone->outer_bone;
    layer = bone->parent != 0 ? layer : bone->outer_bone != 0 ? layer_find(doc, bone->outer_layer) : nullptr;
    bone = layer ? bone_find(*layer, up) : nullptr;
    if (!bone || bone->inherit_scale == InheritScale::None) {
      break;
    }
  }
  return width > 1e-6f ? width : 1.0f;
}

/* A bone posed on another frame hangs from its parent as that shows there. A parent with keys shows where it did (its
 * keys make up for the setup's move), but one with none goes along with its setup, and what hangs from it with it: how
 * the frame the parent of `child` (a bone of `rig`; its parent there, or in a bone layer around it) carries it in moved
 * on `frame` of a timeline, from the frame it is now to the one it was (nothing where it stayed). Parents with
 * constraints (but a Limit Angle not reached), or their own angle whatever their parent's, are left alone. `ways`: for
 * directions, which a bone's size leaves as they are (but where it flips them). */
static Transform2D parent_frame_back(const Document &doc, const RigsBefore &before, const Layer &rig, const Bone &child,
                                     const std::string *name, int frame, bool ways, int depth = 0)
{
  const uint64_t id = child.parent != 0 ? child.parent : child.outer_bone;
  const Layer *layer = child.parent != 0 ? &rig : child.outer_bone != 0 ? layer_find(doc, child.outer_layer) : nullptr;
  const auto was = layer ? before.find(layer->id) : before.end();
  if (id == 0 || depth >= 256 || was == before.end()) {
    return Transform2D();
  }
  const std::vector<Bone> &bones = was->second.bones;
  const Bone *now = bone_find(*layer, id);
  const auto keyed = std::find_if(bones.begin(), bones.end(), [&](const Bone &b) { return b.id == id; });
  const auto rest = was->second.rest->find(id);
  if (!now || keyed == bones.end() || rest == was->second.rest->end() || bone_is_controller(*now) || angle_from_parent_rest(*now)) {
    return Transform2D();
  }
  const Transform2D above = parent_frame_back(doc, before, *layer, *now, name, frame, ways, depth + 1);
  float2 t, scale;
  float u;
  const bool placed = timeline_value(keyed->position_keys, name, frame, float2{0.0f, 0.0f}, t);
  const bool turned = timeline_value(keyed->angle_keys, name, frame, 0.0f, u);
  timeline_value(keyed->scale_keys, name, frame, now->setup_scale, scale);
  const float2 at = rest->second.position + rotate(t, rest->second.angle);
  const float angle = rest->second.angle + u;
  /* (Its turn goes by directions alone, as its keys do.) */
  const Transform2D above_ways =
      ways || !turned ? above : parent_frame_back(doc, before, *layer, *now, name, frame, true, depth + 1);
  const float2 way = above_ways.apply_vector(rotate(float2{1.0f, 0.0f}, angle));
  const float angle_now = turned ? std::atan2(way.y, way.x) : now->setup_angle;
  const float u_now = turned ? u + std::remainder(angle_now - now->setup_angle - u, 2.0f * PI) : 0.0f;
  if (std::any_of(now->constraints.begin(), now->constraints.end(), [&](const BoneConstraint &c) {
        const auto free = [&](float by) { return by >= c.min_angle && by <= c.max_angle; };
        return c.enabled && !(c.type == BoneConstraintType::LimitAngle && free(u) && free(u_now));
      }))
  {
    return Transform2D();
  }
  Transform2D kept_was, kept_now, axes_was, axes_now;
  if (ways) {
    scale = {scale.x < 0.0f ? -1.0f : 1.0f, scale.y < 0.0f ? -1.0f : 1.0f};
  }
  float2 scale_now = scale;
  if (!ways && std::fabs(now->setup_scale.y) > 1e-6f) {
    const float stretch = scale.y / now->setup_scale.y;
    const auto own = before.find(rig.id);
    const auto child_rest = own != before.end() ? own->second.rest->find(child.id) : std::map<uint64_t, SetupSnapshot::BoneSetup>::const_iterator();
    const bool known = own != before.end() && child_rest != own->second.rest->end();
    kept_was = end_kept(child, known ? child_rest->second.position.x : child.setup_position.x, rest->second.length, stretch);
    const bool resized = std::fabs(now->length - rest->second.length) > 1e-9f;
    if (resized && depth > 0) {
      /* Longer or shorter, with what is asked about further down: as it will show, its scale keys changed. */
      scale_now.y *= parent_size(doc, before, rig, child, name, frame).now.x / stretch;
      kept_now = end_kept(child, child.setup_position.x, now->length, scale_now.y / now->setup_scale.y);
    }
    else {
      /* (children_keep_places puts right the keys of what hangs from it: not twice.) */
      kept_now = resized ? kept_was : end_kept(child, child.setup_position.x, now->length, stretch);
    }
  }
  if (!ways) {
    const ParentSize size = parent_size(doc, before, *layer, *now, name, frame);
    /* (One that takes its parent's stretch hangs from it as it shows.) */
    if (now->inherit_scale != InheritScale::Stretch) {
      axes_was = axes_unstretched(size.was, end_kept(*now, rest->second.position.x, size.length_was, size.was.x));
      axes_now = axes_unstretched(size.now, end_kept(*now, now->setup_position.x, size.length_now, size.now.x));
    }
    if (now->inherit_scale == InheritScale::None) {
      const float shed = 1.0f / size_shed(doc, before, *layer, *now, name, frame);
      axes_was = axes_was * Transform2D::scaling({shed, shed});
      axes_now = axes_now * Transform2D::scaling({shed, shed});
    }
  }
  const auto local = [&](float2 head, float turn, const Transform2D &axes, float2 size, const Transform2D &kept) {
    return Transform2D::translate(head) * axes * Transform2D::rotate(turn) * Transform2D::scaling({size.y, size.x}) * kept;
  };
  const Transform2D shown = local(at, angle, axes_was, scale, kept_was);
  const Transform2D shows = local(placed ? above.apply(at) : now->setup_position, angle_now, axes_now, scale_now, kept_now);
  if (std::fabs(shows.a * shows.d - shows.b * shows.c) < 1e-9f) {
    return Transform2D();
  }
  const Transform2D back = shows.inverted() * above * shown;
  const auto near = [](float a, float b) { return std::fabs(a - b) < 1e-5f; };
  return near(back.a, 1.0f) && near(back.b, 0.0f) && near(back.c, 0.0f) && near(back.d, 1.0f) && near(back.tx, 0.0f) &&
                 near(back.ty, 0.0f) ?
             Transform2D() :
             back;
}

/* How far along a parent (its own way, from its base) something in its space at `x` shows where the parent is `stretch`
 * times its length: spread with it, or with Keep End Distance as far from its nearer end `end` as it was. */
static float along_parent(float x, float stretch, bool keep_end, float end)
{
  return keep_end ? x + end * (stretch - 1.0f) : x * stretch;
}

/* A bone made longer or shorter on the setup frame keeps its posed length, its scale keys along it changed by as much
 * (`scale`: as they were, `length_was` its length then). What hangs from it is placed through that scale: the posed keys
 * along the bone of `b`, hung from it (resting at `x_was` along it then), are changed the other way, so they show where
 * they did. */
static int child_keeps_place(Bone &b, float x_was, const Bone &parent, float length_was, const Channel<float2> &scale,
                             const std::set<std::string> &adding)
{
  if (bone_is_controller(b) || bone_is_controller(parent) || std::fabs(parent.setup_scale.y) < 1e-6f) {
    return 0;
  }
  int changed = 0;
  const auto end_of = [](float x, float bone_length) { return x > 0.5f * bone_length ? bone_length : 0.0f; };
  const float end_was = end_of(x_was, length_was), end_now = end_of(b.setup_position.x, parent.length);
  const auto run = [&](std::vector<Key<float2>> &keys, const std::vector<Key<float2>> &old_scale,
                       const std::vector<Key<float2>> &new_scale) {
    if (old_scale.empty() || new_scale.empty()) {
      return;
    }
    Channel<float2> was_ch, now_ch;
    was_ch.keys = old_scale;
    now_ch.keys = new_scale;
    for (Key<float2> &k : keys) {
      const int at = frame_played(k.frame);
      const float s0 = was_ch.evaluate(at).y / parent.setup_scale.y, s1 = now_ch.evaluate(at).y / parent.setup_scale.y;
      if (std::fabs(s0 - s1) < 1e-7f || std::fabs(s1) < 1e-6f) {
        continue;
      }
      const auto placed = [&](float2 &t) {
        float2 p = b.setup_position + rotate(t, b.setup_angle);
        const float shown = along_parent(p.x, s0, bone_keeps_end(b), end_was);
        p.x = bone_keeps_end(b) ? shown - end_now * (s1 - 1.0f) : shown / s1;
        t = rotate(p - b.setup_position, -b.setup_angle);
      };
      if (k.frame != 0 || k.posed) {
        placed(k.value);
        changed++;
      }
      key_path_shape_map(k, placed);
    }
  };
  run(b.position_keys.keys, scale.keys, parent.scale_keys.keys);
  for (auto &[name, keys] : b.position_keys.actions.writable()) {
    if (const auto old_scale = scale.actions.find(name), new_scale = parent.scale_keys.actions.find(name);
        !adding.count(name) && old_scale != scale.actions.end() && new_scale != parent.scale_keys.actions.end())
    {
      run(keys, old_scale->second, new_scale->second);
    }
  }
  return changed;
}

/* child_keeps_place for everything hung from the bones of `rig` made longer or shorter (`scales`: their scale keys as
 * they were, by bone): its own bones, and those of the bone layers inside it hung from them. */
static int children_keep_places(Document &doc, const Layer &rig, const SetupSnapshot &before,
                                const std::map<uint64_t, Channel<float2>> &scales, const std::set<std::string> &adding)
{
  const auto setups_of = [&](uint64_t id) -> const std::map<uint64_t, SetupSnapshot::BoneSetup> * {
    for (const SetupSnapshot::LayerSetup &s : before.layers) {
      if (s.layer == id) {
        return &s.bones;
      }
    }
    return nullptr;
  };
  const std::map<uint64_t, SetupSnapshot::BoneSetup> &rig_was = *setups_of(rig.id);
  int changed = 0;
  for (const Layer *flat : document_layers_flat(doc)) {
    Layer *layer = flat->is_bone_layer() && !flat->is_reference() ? layer_find(doc, flat->id) : nullptr;
    if (!layer) {
      continue;
    }
    /* (A bone layer the move left alone may not be in the snapshot: its bones rest where they did.) */
    const std::map<uint64_t, SetupSnapshot::BoneSetup> *layer_was = setups_of(layer->id);
    for (Bone &b : layer->bones) {
      const uint64_t from = layer->id == rig.id ? b.parent : b.outer_layer == rig.id ? b.outer_bone : 0;
      const auto scale = from != 0 ? scales.find(from) : scales.end();
      const Bone *parent = scale != scales.end() ? bone_find(rig, from) : nullptr;
      if (!parent) {
        continue;
      }
      float x_was = b.setup_position.x;
      if (layer_was) {
        const auto own = layer_was->find(b.id);
        if (own == layer_was->end()) {
          continue;
        }
        x_was = own->second.position.x;
      }
      changed += child_keeps_place(b, x_was, *parent, rig_was.at(from).length, scale->second, adding);
    }
  }
  return changed;
}

int keep_poses(Document &doc, const SetupSnapshot &snapshot, bool held)
{
  /* (Copied only for the rigs with bones that show their own angle.) */
  SetupSnapshot hung;
  if (!snapshot.own_angles.empty()) {
    hung = snapshot;
    setup_snapshot_hang(doc, hung);
  }
  const SetupSnapshot &before = snapshot.own_angles.empty() ? snapshot : hung;
  int changed = 0;
  std::set<std::string> action_bone_actions;
  /* With them every fix: it plays its keys as their change from the setup, as an action bone action adds its keys, so
   * they stay as they are (but a fix's line, its keys on a bone it follows, which are where that bone is). */
  std::set<std::string> fixes;
  for (const Layer *l : document_layers_flat(doc)) {
    for (const std::string &name : l->actions) {
      if (l->is_bone_layer() && action_adds_or_plays(doc, *l, name)) {
        action_bone_actions.insert(name);
      }
    }
    for (const BoneFix &f : l->bone_fixes) {
      fixes.insert(f.name);
    }
  }
  std::set<std::string> adding = action_bone_actions;
  adding.insert(fixes.begin(), fixes.end());
  /* What a bone's channel `ch` leaves alone: the actions that add, but the fixes whose line it holds. */
  const auto adding_to = [&](const Layer &layer, const Bone &b, const void *ch) {
    std::set<std::string> out = adding;
    for (const std::string &name : fixes) {
      if (bone_fix_line_of(layer, name, b, ch)) {
        out.erase(name);
      }
    }
    return out;
  };
  /* The scale keys of the bones made longer or shorter, as they were, by bone layer. */
  std::vector<std::pair<const Layer *, std::map<uint64_t, Channel<float2>>>> resized;
  RigsBefore rigs_before;
  for (const SetupSnapshot::LayerSetup &s : before.layers) {
    if (const Layer *layer = layer_find(doc, s.layer); layer && !layer->bones.empty()) {
      rigs_before[layer->id] = {layer->bones, &s.bones};
    }
  }
  for (const SetupSnapshot::LayerSetup &s : before.layers) {
    Layer *layer = layer_find(doc, s.layer);
    if (!layer) {
      continue;
    }
    /* Points: a key holds the change from the setup position, so the setup's move comes off it. */
    for (MeshPoint &p : layer->drawing.points) {
      const auto it = s.points.find(p.id);
      if (it == s.points.end()) {
        continue;
      }
      const float2 moved = p.setup_pos - it->second;
      if (length(moved) > 1e-9f) {
        changed += each_posed_key(p.pos_keys, adding, [&](float2 &v) { v -= moved; });
      }
    }
    /* Handles: a key holds the turn and the length added to the setup handle; the handle it made is
     * worked out against the new setup handle. */
    VectorDrawing &d = layer->drawing;
    for (size_t c = 0; c < d.curves.size() && c < s.handles.size(); c++) {
      Curve &curve = d.curves[c];
      for (size_t k = 0; k < curve.points.size() && k < s.handles[c].size(); k++) {
        CurvePoint &cp = curve.points[k];
        for (const bool in : {true, false}) {
          const float2 was = in ? s.handles[c][k].first : s.handles[c][k].second;
          const float2 now = handle_setup(cp, in);
          if (length(now - was) <= 1e-9f) {
            continue;
          }
          changed += each_posed_key(in ? cp.handle_in_keys : cp.handle_out_keys, adding, [&](float2 &v) {
            v = handle_change(now, handle_from_change(was, v, in), v.x, in);
          });
        }
      }
    }
    /* Bones: a key holds the position along the setup's axes and the angle added to the setup's. */
    std::map<uint64_t, Channel<float2>> scales;
    /* Whether a bone above `b` rests elsewhere or is of another length, in its bone layer or one around it. */
    const auto parent_moved = [&](const Bone &b) {
      const Layer *rig = layer;
      const Bone *bone = &b;
      for (int depth = 0; depth < 256; depth++) {
        const uint64_t id = bone->parent != 0 ? bone->parent : bone->outer_bone;
        rig = bone->parent != 0 ? rig : bone->outer_bone != 0 ? layer_find(doc, bone->outer_layer) : nullptr;
        const auto was = rig ? rigs_before.find(rig->id) : rigs_before.end();
        const Bone *up = was != rigs_before.end() ? bone_find(*rig, id) : nullptr;
        if (!up) {
          return false;
        }
        const auto rest = was->second.rest->find(id);
        if (rest != was->second.rest->end() && (length(up->setup_position - rest->second.position) > 1e-9f ||
                                                std::fabs(up->setup_angle - rest->second.angle) > 1e-9f ||
                                                std::fabs(up->length - rest->second.length) > 1e-9f))
        {
          return true;
        }
        bone = up;
      }
      return false;
    };
    for (Bone &b : layer->bones) {
      const auto it = s.bones.find(b.id);
      /* A controller's keys are its knob's frames in its box, wherever the box is put. */
      if (it == s.bones.end() || bone_is_controller(b)) {
        continue;
      }
      const SetupSnapshot::BoneSetup &was = it->second;
      /* What its Copy constraints add changed with their targets' setups: its own values make up for it. */
      const BoneCopyShift copied = bone_copy_shift(*layer, b, s.bones);
      const bool moved = length(b.setup_position - was.position) > 1e-9f ||
                         std::fabs(b.setup_angle - was.angle) > 1e-9f || was.hung != 0.0f || copied.any() ||
                         (!held && parent_moved(b));
      /* An action bone's angle keys in its own action say which turn plays which frame: they keep
       * the turn's meaning as its mainline keys do. */
      std::string own_action_bones;
      for (const std::string &name : action_bone_actions) {
        if (action_bone_of(*layer, name) == &b) {
          own_action_bones = name;
        }
      }
      if (moved) {
        const auto back = [&](int frame, const std::string *name, bool ways) {
          /* (Its own action's keys say which turn of the mainline plays what: they go as the mainline's do.) */
          static const std::string mainline;
          const bool own = name && !own_action_bones.empty() && *name == own_action_bones;
          return held ? Transform2D() :
                        parent_frame_back(doc, rigs_before, *layer, b, !own ? name : doc.action.empty() ? nullptr : &mainline,
                                          own ? 1 : frame, ways);
        };
        changed += each_posed_key(b.position_keys, adding_to(*layer, b, &b.position_keys),
                                  [&](float2 &t, int frame, const std::string *name) {
                                    const float2 where = was.position + rotate(t, was.angle) + copied.position;
                                    t = rotate(back(frame, name, false).apply(where) - b.setup_position, -b.setup_angle);
                                  });
        /* What the others add is along the setup's axes too: turned back by as much as those turned, it goes the way it
         * went. (Not the slide of an action the bone itself plays by sliding: that picks the frame.) */
        const float turned = was.angle - b.setup_angle;
        if (std::fabs(turned) > 1e-9f) {
          for (const std::string &name : adding_to(*layer, b, &b.position_keys)) {
            if (name != own_action_bones && b.position_keys.actions.count(name) > 0) {
              for (Key<float2> &k : b.position_keys.actions.writable()[name]) {
                if (k.frame != 0) {
                  k.value = rotate(k.value, turned);
                  changed++;
                }
                key_path_shape_map(k, [&](float2 &v) { v = rotate(v, turned); });
              }
            }
          }
        }
        changed += each_posed_key(
            b.angle_keys, adding_to(*layer, b, &b.angle_keys),
            [&](float &u, int frame, const std::string *name) {
              u += was.angle + was.hung - b.setup_angle + copied.angle;
              if (!angle_from_parent_rest(b)) {
                const float angle = u + b.setup_angle;
                const float2 way = back(frame, name, true).apply_vector(rotate(float2{1.0f, 0.0f}, angle));
                const float by = std::remainder(std::atan2(way.y, way.x) - angle, 2.0f * PI);
                u += std::fabs(by) > 1e-6f ? by : 0.0f;
              }
            },
            own_action_bones);
      }
      /* Lengthened on the setup frame: its keyed scale along it shrinks to keep its posed length. */
      if (std::fabs(b.length - was.length) > 1e-9f && b.length > 1e-9f) {
        const float k = was.length / b.length;
        scales[b.id] = b.scale_keys;
        changed += each_posed_key(b.scale_keys, adding_to(*layer, b, &b.scale_keys), [&](float2 &v) { v.y *= k; });
      }
    }
    if (!scales.empty()) {
      resized.emplace_back(layer, std::move(scales));
    }
  }
  /* Once every bone's keys are measured from its new setup: what hangs from those bones may be in another layer. */
  for (const auto &[rig, scales] : resized) {
    changed += children_keep_places(doc, *rig, before, scales, adding);
  }
  return changed;
}

static bool same_skin(const Transform2D &a, const Transform2D &b)
{
  const float eps = 1e-6f;
  return std::fabs(a.a - b.a) < eps && std::fabs(a.b - b.b) < eps && std::fabs(a.c - b.c) < eps &&
         std::fabs(a.d - b.d) < eps && std::fabs(a.tx - b.tx) < eps && std::fabs(a.ty - b.ty) < eps;
}

/* Where a layer's points (and handles) show now: through each point's skin. */
static DrawingsShown::Layer layer_shown(const Document &doc, const Layer &layer)
{
  OANIM_PROFILE("keep_capture_layer");
  DrawingsShown::Layer st;
  st.id = layer.id;
  st.skins = layer_point_skins(doc, layer);
  st.whole = layer_whole_binder(doc, layer) != nullptr;
  st.world = layer_world_transform(doc, layer.id);
  const VectorDrawing &d = layer.drawing;
  for (size_t i = 0; i < d.points.size() && i < st.skins.size(); i++) {
    st.points.push_back(st.skins[i].apply(d.points[i].pos));
    st.points_added.push_back(d.points[i].pos_keys.from_action_bones);
  }
  for (const Curve &curve : d.curves) {
    for (const CurvePoint &cp : curve.points) {
      const Transform2D skin = size_t(cp.point) < st.skins.size() ? st.skins[size_t(cp.point)] : Transform2D();
      st.handles.push_back({skin.apply_vector(cp.handle_in), skin.apply_vector(cp.handle_out)});
      st.handles_added.push_back({cp.handle_in_keys.from_action_bones, cp.handle_out_keys.from_action_bones});
    }
  }
  return st;
}

bool armature_moved_on_first_frame(Document &doc, uint64_t armature)
{
  const int was = doc.frame_current;
  animation_record(doc);
  std::vector<BonePose> poses[2];
  for (const int i : {0, 1}) {
    doc.frame_current = i == 0 ? 0 : FRAME_POSE;
    animation_sync(doc);
    if (const Layer *rig = layer_find(doc, armature)) {
      poses[i] = armature_pose(*rig, false);
    }
  }
  doc.frame_current = was;
  animation_sync(doc);
  const auto same = [](const Transform2D &a, const Transform2D &b) {
    const auto near = [](float p, float q) { return std::fabs(p - q) < 1e-5f; };
    return near(a.a, b.a) && near(a.b, b.b) && near(a.c, b.c) && near(a.d, b.d) && near(a.tx, b.tx) && near(a.ty, b.ty);
  };
  return !std::equal(poses[0].begin(), poses[0].end(), poses[1].begin(), poses[1].end(),
                     [&](const BonePose &p, const BonePose &q) { return same(p.pose, q.pose) && same(p.knob, q.knob); });
}

/* What has been looked at for the frames something shows a pose of its own on: bones, and channels by their paths. */
struct PosedSeen {
  std::set<std::pair<uint64_t, uint64_t>> bones;
  std::set<std::pair<uint64_t, std::string>> channels;
};

static void posed_frames_add(const Document &doc, const Layer &rig, uint64_t id, std::set<int> &r_frames, PosedSeen &seen);

template<typename T> static void keyed_frames_add(const Channel<T> &ch, std::set<int> &r_frames)
{
  for (const Key<T> &k : ch.keys) {
    if (k.frame != 0 || k.posed) {
      /* (The pose on frame 0.) */
      r_frames.insert(k.frame != 0 ? k.frame : FRAME_POSE);
    }
  }
}

/* The frames what a driver of `layer`'s channels (those whose path `driven` says yes to) reads is keyed on: another bone's
 * pose, or a channel of any layer's, with what drives or plays that in turn. */
static void driver_frames_add(const Document &doc, const Layer &layer, const std::function<bool(const std::string &)> &driven,
                              std::set<int> &r_frames, PosedSeen &seen)
{
  for (const Driver &d : doc.drivers) {
    if (d.target.layer != layer.id || !driven(d.target.path)) {
      continue;
    }
    for (const DriverVar &var : d.vars) {
      const Layer *from = layer_find(doc, var.source.layer);
      const std::string &path = var.source.path;
      const size_t end = from && path.rfind("bones[\"", 0) == 0 ? bone_path_name_end(path) : std::string::npos;
      if (const Bone *b = end != std::string::npos ? bone_find_by_name(*from, path.substr(7, end - 7)) : nullptr) {
        posed_frames_add(doc, *from, b->id, r_frames, seen);
        continue;
      }
      if (!from || !seen.channels.insert({from->id, path}).second) {
        continue;
      }
      /* (A shape's place is its points'.) */
      const bool points = path.rfind("shapes[", 0) == 0;
      bool played = false;
      for (const ChannelRef &ref : layer_channels(*const_cast<Layer *>(from), points)) {
        if (!points && ref.path != path) {
          continue;
        }
        const auto add = [&](const auto &ch) {
          keyed_frames_add(ch, r_frames);
          played = played || !ch.actions.empty();
        };
        ref.scalar ? add(*ref.scalar) : ref.vector ? add(*ref.vector) : void();
      }
      driver_frames_add(doc, *from, [&](const std::string &to) { return to == path; }, r_frames, seen);
      /* An action moves it as a bone of a bone layer around it turns. */
      for (const Layer *rig = played ? layer_armature(doc, from->id) : nullptr; rig; rig = layer_armature(doc, rig->id)) {
        for (const Bone &b : rig->bones) {
          posed_frames_add(doc, *rig, b.id, r_frames, seen);
        }
      }
    }
  }
}

/* As bone_posed_frames, leaving out what is in `seen`. */
static void posed_frames_add(const Document &doc, const Layer &rig, uint64_t id, std::set<int> &r_frames, PosedSeen &seen)
{
  const Bone *bone = bone_find(rig, id);
  /* (A bone's id is its bone layer's own.) */
  if (!bone || !seen.bones.insert({rig.id, id}).second) {
    return;
  }
  std::set<std::string> actions;
  const auto add = [&](const auto &ch) {
    keyed_frames_add(ch, r_frames);
    for (const auto &[name, keys] : ch.actions) {
      actions.insert(name);
    }
  };
  add(bone->position_keys);
  add(bone->angle_keys);
  add(bone->scale_keys);
  if (bone_curve_has(*bone)) {
    bone_curve_channels(*bone, [&](std::string_view, const float &, const Channel<float> &keys) { add(keys); });
  }
  for (const BoneConstraint &c : bone->constraints) {
    if (c.enabled) {
      add(c.influence_keys);
      add(c.pin_keys);
      posed_frames_add(doc, rig, c.target, r_frames, seen);
    }
  }
  const std::string own = "bones[\"" + bone->name + "\"].";
  driver_frames_add(doc, rig, [&](const std::string &to) { return to.rfind(own, 0) == 0; }, r_frames, seen);
  /* An action played by keys on its own Frame moves it on those. */
  for (const Layer *owner = &rig; owner; owner = layer_armature(doc, owner->id)) {
    for (const ActionPlay &play : owner->action_plays) {
      const std::string path = action_frame_path(play.name);
      if (!play.mute && actions.count(play.name) && seen.channels.insert({owner->id, path}).second) {
        keyed_frames_add(play.frame_keys, r_frames);
        driver_frames_add(doc, *owner, [&](const std::string &to) { return to == path; }, r_frames, seen);
      }
    }
  }
  if (bone->parent != 0) {
    posed_frames_add(doc, rig, bone->parent, r_frames, seen);
  }
  else if (const Layer *around = bone->outer_bone != 0 ? layer_find(doc, bone->outer_layer) : nullptr) {
    posed_frames_add(doc, *around, bone->outer_bone, r_frames, seen);
    /* A knob, a turn, a pin or a driver there can move it on frames of its own. */
    for (const Bone &b : around->bones) {
      posed_frames_add(doc, *around, b.id, r_frames, seen);
    }
  }
}

void bone_posed_frames(const Document &doc, const Layer &rig, uint64_t id, std::set<int> &r_frames)
{
  PosedSeen seen;
  posed_frames_add(doc, rig, id, r_frames, seen);
}

template<typename T>
bool put_right_on(const Channel<T> &ch, int frame, bool lands, const std::optional<PlayedOver> &loop)
{
  const Key<T> *key = frame > 0 ? ch.key_at(frame) : nullptr;
  const bool cycle = key && key->interp == Interp::Cycle && (lands || cycle_start(ch, *key) < key->frame);
  if (lands) {
    return cycle || (loop && loop->end == frame);
  }
  return !cycle && !(loop && frame >= loop->end);
}

template<typename T> void channel_play_over(Channel<T> &ch, const PlayedOver &loop)
{
  if (ch.keys.empty() || ch.keys.back().frame > loop.end) {
    return;
  }
  const T begins = ch.evaluate(frame_played(loop.start));
  const auto off = [&](const T &v) {
    if constexpr (std::is_same_v<T, float>) {
      return std::fabs(v - begins);
    }
    else {
      return length(v - begins);
    }
  };
  if (std::all_of(ch.keys.begin(), ch.keys.end(),
                  [&](const Key<T> &k) { return k.frame <= loop.start || off(k.value) <= 1e-6f; }))
  {
    return;
  }
  Key<T> &last = ch.set_key(loop.end, ch.key_at(loop.end) ? ch.key_at(loop.end)->value : ch.evaluate(loop.end));
  if (last.interp == Interp::Cycle) {
    return;
  }
  last.interp = Interp::Cycle;
  last.hold = 0;
  last.interval = 1;
  last.cycle_absolute = false;
  last.cycle_back = ch.keys.front().frame == loop.start ? 0 : loop.end - loop.start;
  channel_keys_changed();
}

template bool put_right_on(const Channel<float> &, int, bool, const std::optional<PlayedOver> &);
template bool put_right_on(const Channel<float2> &, int, bool, const std::optional<PlayedOver> &);
template void channel_play_over(Channel<float> &, const PlayedOver &);
template void channel_play_over(Channel<float2> &, const PlayedOver &);

std::vector<PlayedOverLooks> played_over_looks(const Document &doc, const std::vector<int> &frames)
{
  std::vector<PlayedOverLooks> out;
  for (const PlayedOver &over : document_played_over(doc)) {
    if (!over.last || std::find(frames.begin(), frames.end(), over.end) == frames.end()) {
      continue;
    }
    const int round = over.end - over.start;
    std::vector<int> within, after;
    for (const int f : frames) {
      const int at = std::max(f, 0);
      if (at > over.start && at < over.end) {
        within.push_back(at + round);
      }
      else if (at > over.end) {
        after.push_back(at);
      }
    }
    /* (A long timeline's hundreds of keyed frames would each be looked at twice: some of them tell.) */
    constexpr size_t MOST = 8;
    std::vector<int> looked{over.end, over.end + 1, over.end + round / 2};
    for (size_t i = 0; i < std::min(within.size(), MOST); i++) {
      looked.push_back(within[i * within.size() / std::min(within.size(), MOST)]);
    }
    looked.insert(looked.end(), after.begin(), after.end());
    PlayedOverLooks looks{over, {}};
    for (const int f : looked) {
      looks.alike.push_back({f, frame_played(over.start + (f - over.start) % round)});
    }
    out.push_back(std::move(looks));
  }
  return out;
}

/* Which of the timeline's Cycles each of some things (bones, drawings) plays over with: the first from whose key on every
 * frame shows it as the frame it starts over from did. `look(frame)` is how they show there, `same(a, b, i)` whether thing
 * `i` shows alike in both, `frames` those anything they go by is keyed on. */
template<typename Look, typename Same>
static std::vector<std::optional<PlayedOver>> played_over_find(const Document &doc, const std::vector<int> &frames, size_t count,
                                                               Look &&look, Same &&same)
{
  std::vector<std::optional<PlayedOver>> out(count);
  for (const PlayedOverLooks &looks : played_over_looks(doc, frames)) {
    std::vector<char> plays(count, 1);
    for (const auto &[f, begins] : looks.alike) {
      if (std::find(plays.begin(), plays.end(), 1) == plays.end()) {
        break;
      }
      const auto &there = look(f);
      const auto &here = look(begins);
      for (size_t i = 0; i < count; i++) {
        plays[i] = plays[i] && same(there, here, i);
      }
    }
    for (size_t i = 0; i < count; i++) {
      if (plays[i] && !out[i]) {
        out[i] = looks.over;
      }
    }
  }
  return out;
}

static bool near_places(const std::vector<float2> &a, const std::vector<float2> &b)
{
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](float2 p, float2 q) {
    return length(p - q) <= 1e-5f * std::max(1.0f, length(p));
  });
}

static bool near_transforms(const Transform2D &a, const Transform2D &b)
{
  const auto near = [](float p, float q) { return std::fabs(p - q) <= 1e-5f * std::max(1.0f, std::fabs(p)); };
  return near(a.a, b.a) && near(a.b, b.b) && near(a.c, b.c) && near(a.d, b.d) && near(a.tx, b.tx) && near(a.ty, b.ty);
}

/* Whether a layer's points and handles show alike in both, in its own space. */
static bool near_shown(const DrawingsShown::Layer &a, const DrawingsShown::Layer &b)
{
  std::vector<float2> flat[2];
  for (const auto &[layer, to] : {std::pair{&a, &flat[0]}, std::pair{&b, &flat[1]}}) {
    *to = layer->points;
    for (const auto &[in, out] : layer->handles) {
      to->push_back(in);
      to->push_back(out);
    }
  }
  return near_places(flat[0], flat[1]);
}

/* Where the points of `kept` show on each of `frames`, and as their Cycle keys there are arrived at, into `out`. */
static void drawings_shown_on(Document &doc, const std::vector<uint64_t> &kept, const std::vector<int> &frames, DrawingsShown &out)
{
  using Per = std::vector<DrawingsShown::Layer>;
  const int was = doc.frame_current;
  animation_record(doc);
  const auto shown_now = [&] {
    Per per;
    for (const uint64_t id : kept) {
      per.push_back(layer_shown(doc, *layer_find(doc, id)));
    }
    return per;
  };
  const auto look = [&](int f) {
    doc.frame_current = f;
    animation_sync(doc);
    return shown_now();
  };
  for (const int f : frames) {
    out.frames.push_back(f);
    out.shown.push_back(look(f));
    out.lands.push_back(0);
  }
  const std::vector<PlayedOver> over = document_played_over(doc);
  if (!over.empty()) {
    /* (Only those looked at besides: the keyed frames' are in `out`.) */
    std::map<int, Per> more;
    const auto looked = [&](int f) -> const Per & {
      const auto at = std::find(frames.begin(), frames.end(), f);
      if (at != frames.end()) {
        return out.shown[size_t(at - frames.begin())];
      }
      const auto it = more.find(f);
      return it != more.end() ? it->second : more.emplace(f, look(f)).first->second;
    };
    const auto loops = played_over_find(doc, frames, kept.size(), looked, [](const Per &a, const Per &b, size_t i) {
      return near_shown(a[i], b[i]) && near_transforms(a[i].world, b[i].world) &&
             std::equal(a[i].skins.begin(), a[i].skins.end(), b[i].skins.begin(), b[i].skins.end(), near_transforms);
    });
    for (size_t i = 0; i < kept.size(); i++) {
      /* (Keys of its own after it play what they hold.) */
      bool later = false;
      const auto look_after = [&](const auto &ch) { later = later || (!ch.keys.empty() && ch.keys.back().frame > loops[i]->end); };
      if (loops[i]) {
        const VectorDrawing &d = layer_find(doc, kept[i])->drawing;
        for (const MeshPoint &p : d.points) {
          look_after(p.pos_keys);
        }
        for (const Curve &curve : d.curves) {
          for (const CurvePoint &cp : curve.points) {
            look_after(cp.handle_in_keys);
            look_after(cp.handle_out_keys);
          }
        }
      }
      if (loops[i] && !later) {
        out.loops.push_back({kept[i], *loops[i]});
      }
    }
    for (const int f : frames) {
      if (std::any_of(over.begin(), over.end(), [&](const PlayedOver &o) { return o.end == f; })) {
        const CyclesLanding landing(doc, f);
        out.frames.push_back(f);
        out.shown.push_back(shown_now());
        out.lands.push_back(1);
      }
    }
  }
  doc.frame_current = was;
  animation_sync(doc);
}

DrawingsShown drawings_shown_capture(Document &doc, const std::vector<uint64_t> &layers)
{
  DrawingsShown out;
  std::set<int> frames;
  const auto add = [&](const auto &ch) {
    for (const auto &k : ch.keys) {
      if (k.frame != 0) {
        frames.insert(k.frame);
      }
      else if (k.posed) {
        /* The pose on frame 0. */
        frames.insert(FRAME_POSE);
      }
    }
  };
  std::vector<uint64_t> kept;
  for (const uint64_t id : layers) {
    const Layer *layer = layer_find(doc, id);
    const Layer *armature = layer ? layer_armature(doc, id) : nullptr;
    if (!layer || !armature || !layer->has_drawing() || layer->is_reference()) {
      continue;
    }
    kept.push_back(id);
    for (const MeshPoint &p : layer->drawing.points) {
      add(p.pos_keys);
    }
    for (const Curve &curve : layer->drawing.curves) {
      for (const CurvePoint &cp : curve.points) {
        add(cp.handle_in_keys);
        add(cp.handle_out_keys);
      }
    }
    for (const Bone &b : armature->bones) {
      bone_posed_frames(doc, *armature, b.id, frames);
    }
    for (const uint64_t up : {id, armature->id}) {
      for (const Layer *l = layer_find(doc, up); l; l = layer_parent(doc, l->id)) {
        add(l->position_keys);
        add(l->rotation_keys);
        add(l->scale_keys);
      }
    }
  }
  std::set<uint64_t> rigs;
  for (const uint64_t id : kept) {
    const uint64_t armature = layer_armature(doc, id)->id;
    if (rigs.insert(armature).second && !frames.contains(FRAME_POSE) && armature_moved_on_first_frame(doc, armature)) {
      frames.insert(FRAME_POSE);
    }
  }
  if (kept.empty() || frames.empty()) {
    return out;
  }
  drawings_shown_on(doc, kept, {frames.begin(), frames.end()}, out);
  return out;
}

DrawingsShown drawings_shown_capture_frames(Document &doc, const std::vector<uint64_t> &layers,
                                            const std::vector<int> &frames)
{
  DrawingsShown out;
  std::vector<uint64_t> kept;
  for (const uint64_t id : layers) {
    const Layer *layer = layer_find(doc, id);
    if (layer && layer_armature(doc, id) && layer->has_drawing() && !layer->is_reference()) {
      kept.push_back(id);
    }
  }
  if (kept.empty() || frames.empty()) {
    return out;
  }
  drawings_shown_on(doc, kept, {frames.begin(), frames.end()}, out);
  return out;
}

/* The square of the skin's larger stretch. */
static float skin_stretch2(const Transform2D &skin)
{
  const float2 x = skin.apply_vector({1.0f, 0.0f}), y = skin.apply_vector({0.0f, 1.0f});
  const float xx = dot(x, x), xy = dot(x, y), yy = dot(y, y);
  return 0.5f * (xx + yy) + std::sqrt(0.25f * (xx - yy) * (xx - yy) + xy * xy);
}

/* The skin's larger stretch (never 0). */
static float skin_stretch(const Transform2D &skin)
{
  return std::max(std::sqrt(skin_stretch2(skin)), 1e-6f);
}

/* Where a point (a handle: `vector`) stored at `now` goes for `skin` to show it at `want`. Where the skin squashes it
 * nearly flat (an eye seen edge-on), the inverse would send it units away to make up a little across the squash: every
 * frame between its keys would show it flying there and back, a Boolean or a deform past it would work that far out
 * (for seconds a frame), and the skin, true only near where it was, says nothing of where it would show there. So it
 * goes the whole way along each of the skin's directions but by at most three times as far as an unsquashed skin
 * would need: exact wherever the skin squashes it less than threefold, as near as that allows where it squashes more. */
static float2 kept_place(const Transform2D &skin, float2 now, float2 want, bool vector)
{
  const float2 x = skin.apply_vector({1.0f, 0.0f}), y = skin.apply_vector({0.0f, 1.0f});
  const float2 off = want - (vector ? skin.apply_vector(now) : skin.apply(now));
  /* AᵀA's eigenvalues (the squares of the skin's stretches) and directions. */
  const float xx = dot(x, x), xy = dot(x, y), yy = dot(y, y);
  const float big = skin_stretch2(skin);
  if (!(big > 1e-12f) || length(off) < 1e-7f) {
    return now;
  }
  const float small = std::max(0.0f, xx + yy - big);
  const float2 v1 = std::fabs(xy) > 1e-6f * big ? normalize(float2(big - yy, xy)) :
                    xx >= yy                    ? float2(1.0f, 0.0f) :
                                                  float2(0.0f, 1.0f);
  const float2 v2(-v1.y, v1.x);
  const float most = 3.0f * length(off) / std::sqrt(big);
  float2 move(0.0f, 0.0f);
  for (const auto &[v, stretch2] : {std::pair{v1, big}, std::pair{v2, small}}) {
    if (stretch2 <= 1e-12f * big) {
      continue;
    }
    const float along = dot(x * v.x + y * v.y, off) / stretch2;
    move += v * std::clamp(along, -most, most);
  }
  return now + move;
}

/* What `ch`'s keys (or its value, with none) give on `frame`, without what the actions add there. */
template<typename T> static T keys_value(const Channel<T> &ch, int frame, bool lands = false)
{
  if (const Key<T> *key = lands ? ch.key_at(frame) : nullptr) {
    return key->value;
  }
  return ch.animated() ? ch.evaluate(frame) : ch.last - ch.from_action_bones;
}

/* The frame drawings are put right on, and how (put_right_on). */
struct PutRight {
  int frame = 0;
  bool lands = false;
  std::optional<PlayedOver> loop;
};

/* What a layer's points and handles are keyed to on a frame before any is put back: one the change doesn't bend otherwise
 * there needs no key of its own, unless one put back on another frame then draws it away. */
struct KeyedWas {
  /* Point by point, and each curve point's in and out, curve by curve. */
  std::vector<float2> points, handles;
  /* Put back on this frame. */
  std::vector<char> point_done, handle_done;
};

static KeyedWas keyed_was(const VectorDrawing &d, int frame, bool lands)
{
  KeyedWas was;
  for (const MeshPoint &p : d.points) {
    was.points.push_back(keys_value(p.pos_keys, frame, lands));
  }
  for (const Curve &curve : d.curves) {
    for (const CurvePoint &cp : curve.points) {
      was.handles.push_back(keys_value(cp.handle_in_keys, frame, lands));
      was.handles.push_back(keys_value(cp.handle_out_keys, frame, lands));
    }
  }
  was.point_done.resize(was.points.size());
  was.handle_done.resize(was.handles.size() / 2);
  return was;
}

/* Whether keys put on other frames draw point `i` (curve point `h`, counted curve by curve) away on `frame`. */
static bool drawn_away(const KeyedWas &was, const MeshPoint &p, size_t i, const PutRight &on)
{
  return i < was.points.size() && !was.point_done[i] && put_right_on(p.pos_keys, on.frame, on.lands, on.loop) &&
         length(keys_value(p.pos_keys, on.frame, on.lands) - was.points[i]) > 1e-7f;
}

static bool drawn_away(const KeyedWas &was, const CurvePoint &cp, size_t h, const PutRight &on)
{
  const auto away = [&](const Channel<float2> &ch, float2 then) {
    return put_right_on(ch, on.frame, on.lands, on.loop) && length(keys_value(ch, on.frame, on.lands) - then) > 1e-7f;
  };
  return h < was.handle_done.size() && !was.handle_done[h] &&
         (away(cp.handle_in_keys, was.handles[2 * h]) || away(cp.handle_out_keys, was.handles[2 * h + 1]));
}

static bool any_drawn_away(const KeyedWas &was, const VectorDrawing &d, const PutRight &on)
{
  for (size_t i = 0; i < d.points.size(); i++) {
    if (drawn_away(was, d.points[i], i, on)) {
      return true;
    }
  }
  size_t h = 0;
  for (const Curve &curve : d.curves) {
    for (const CurvePoint &cp : curve.points) {
      if (drawn_away(was, cp, h++, on)) {
        return true;
      }
    }
  }
  return false;
}

/* `shown`'s layer put back where it showed on the frame shown (its keys as they were in `was`). `again`: only what keys put
 * on other frames since draw away. `places`: also where the layer itself isn't where it was. Returns how many points and
 * handles it moved. */
static int drawing_put_back(Document &doc, const DrawingsShown::Layer &shown, KeyedWas &was, bool again, bool places,
                            const PutRight &on)
{
  Layer *layer = layer_find(doc, shown.id);
  if (!layer) {
    return 0;
  }
  DrawingsShown::Layer st = shown;
  /* Moved by its bone as a whole then and not now, or the other way, or with the group it is in: the layer itself isn't
   * where it was, so its points make up for that too. */
  const Transform2D world = layer_world_transform(doc, st.id);
  const auto apart = [](float a, float b) { return std::fabs(a - b) > 1e-5f; };
  const bool elsewhere = apart(world.a, st.world.a) || apart(world.b, st.world.b) || apart(world.c, st.world.c) ||
                         apart(world.d, st.world.d) || apart(world.tx, st.world.tx) || apart(world.ty, st.world.ty);
  const bool moved = st.whole != (layer_whole_binder(doc, *layer) != nullptr) || (places && elsewhere);
  if (moved) {
    const Transform2D back = world.inverted() * st.world;
    for (float2 &p : st.points) {
      p = back.apply(p);
    }
    for (auto &[in, out] : st.handles) {
      in = back.apply_vector(in);
      out = back.apply_vector(out);
    }
  }
  OANIM_PROFILE("keep_layer");
  const std::vector<Transform2D> skins = layer_point_skins(doc, *layer);
  VectorDrawing &d = layer->drawing;
  /* What stays as it is: what the change doesn't bend differently, where no key put back since draws it away. */
  const auto stays = [&](size_t point, bool away) {
    return !away && (again || (!moved && same_skin(skins[point], st.skins[point])));
  };
  /* (An action's keys put right before these may add something else here now.) */
  const auto added_else = [](float2 now, float2 then) { return length(now - then) > 1e-6f; };
  int keyed = 0;
  /* A deform's skin is right only around where a point was: such a point is settled on to where it showed, as
   * near as the deform lets it, and never left showing farther off than where it was. */
  std::vector<PointTarget> targets;
  for (size_t i = 0; i < d.points.size() && i < skins.size() && i < st.skins.size(); i++) {
    /* A detail point is bent by its own bones too, so it is put back as any point is (recording takes its offsets from
     * there). Once a frame: what an action adds to it is no reason to put it back again there, or a point that can't be
     * put exactly where it showed kept the frame, and this, going for ever. */
    if ((again && was.point_done[i]) || !put_right_on(d.points[i].pos_keys, on.frame, on.lands, on.loop) ||
        stays(i, drawn_away(was, d.points[i], i, on) ||
                     added_else(d.points[i].pos_keys.from_action_bones, st.points_added[i])) ||
        length(skins[i].apply(d.points[i].pos) - st.points[i]) < 1e-6f) {
      continue;
    }
    const float2 from = d.points[i].pos;
    d.points[i].pos = kept_place(skins[i], from, st.points[i], false);
    /* As far as kept_place lets it go. */
    const float reach = std::max(length(d.points[i].pos - from),
                                 3.0f * length(st.points[i] - skins[i].apply(from)) / skin_stretch(skins[i]));
    targets.push_back({int(i), st.points[i], skins[i].inverted(), length(d.points[i].pos - from), from, true, reach});
    was.point_done[i] = 1;
    keyed++;
  }
  {
    OANIM_PROFILE("keep_settle");
    layer_points_settle(doc, *layer, targets);
  }
  size_t h = 0;
  for (Curve &curve : d.curves) {
    for (CurvePoint &cp : curve.points) {
      const size_t pi = size_t(cp.point);
      if (cp.handles_set && !(again && h < was.handle_done.size() && was.handle_done[h]) && pi < skins.size() &&
          pi < st.skins.size() && h < st.handles.size() &&
          !stays(pi, drawn_away(was, cp, h, on) ||
                         added_else(cp.handle_in_keys.from_action_bones, st.handles_added[h].first) ||
                         added_else(cp.handle_out_keys.from_action_bones, st.handles_added[h].second)) &&
          (length(skins[pi].apply_vector(cp.handle_in) - st.handles[h].first) >= 1e-6f ||
           length(skins[pi].apply_vector(cp.handle_out) - st.handles[h].second) >= 1e-6f))
      {
        const bool in = put_right_on(cp.handle_in_keys, on.frame, on.lands, on.loop);
        const bool out = put_right_on(cp.handle_out_keys, on.frame, on.lands, on.loop);
        if (in) {
          cp.handle_in = kept_place(skins[pi], cp.handle_in, st.handles[h].first, true);
        }
        if (out) {
          cp.handle_out = kept_place(skins[pi], cp.handle_out, st.handles[h].second, true);
        }
        was.handle_done[h] = in || out;
        keyed += in || out;
      }
      h++;
    }
  }
  return keyed;
}

int drawings_shown_keep(Document &doc, const DrawingsShown &before, bool places)
{
  if (before.empty()) {
    return 0;
  }
  const int was = doc.frame_current;
  const bool auto_key = doc.auto_key;
  animation_record(doc);
  /* The points put back become keys on their frame, whatever the record button and its mode say (Replace adds none), and
   * in Edit Frame 0 too: taken into the setup as an edit made there is, they would move every other frame. */
  const AutoKeyMode mode = doc.auto_key_mode;
  const bool edit_frame_zero = doc.edit_frame_zero;
  doc.auto_key = true;
  doc.auto_key_mode = AutoKeyMode::AddReplace;
  doc.edit_frame_zero = false;
  const auto on_frame = [&](size_t fi, uint64_t layer) {
    PutRight on{before.frames[fi], before.lands[fi] != 0, std::nullopt};
    for (const auto &[id, loop] : before.loops) {
      if (id == layer) {
        on.loop = loop;
      }
    }
    return on;
  };
  std::vector<std::vector<KeyedWas>> keyed_were(before.frames.size());
  for (size_t fi = 0; fi < before.frames.size(); fi++) {
    for (const DrawingsShown::Layer &shown : before.shown[fi]) {
      const Layer *layer = layer_find(doc, shown.id);
      keyed_were[fi].push_back(layer ? keyed_was(layer->drawing, before.frames[fi], before.lands[fi] != 0) : KeyedWas());
    }
  }
  /* What the keys gave on each frame when it was last worked out: where they give the same still, nothing more is put back
   * there. (A long timeline's hundreds of frames were each worked out again for every few points put on one of them.) */
  std::vector<std::vector<KeyedWas>> looked(before.frames.size());
  const auto keys_now = [&](size_t fi) {
    std::vector<KeyedWas> now;
    for (const DrawingsShown::Layer &shown : before.shown[fi]) {
      const Layer *layer = layer_find(doc, shown.id);
      now.push_back(layer ? keyed_was(layer->drawing, before.frames[fi], before.lands[fi] != 0) : KeyedWas());
    }
    return now;
  };
  const auto same_keys = [](const std::vector<KeyedWas> &a, const std::vector<KeyedWas> &b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](const KeyedWas &x, const KeyedWas &y) { return x.points == y.points && x.handles == y.handles; });
  };
  int keyed = 0;
  /* Each frame once; then those a key put on another drew away, till none is (each point is put back once a frame). */
  bool any = true;
  for (bool again = false; any; again = true) {
    any = false;
    for (size_t fi = 0; fi < before.frames.size(); fi++) {
      const std::vector<DrawingsShown::Layer> &shown = before.shown[fi];
      const auto away = [&](size_t li) {
        const Layer *layer = layer_find(doc, shown[li].id);
        return layer && any_drawn_away(keyed_were[fi][li], layer->drawing, on_frame(fi, layer->id));
      };
      std::vector<size_t> on;
      for (size_t li = 0; li < shown.size(); li++) {
        if (!again || away(li)) {
          on.push_back(li);
        }
      }
      if (on.empty()) {
        continue;
      }
      if (std::vector<KeyedWas> now = keys_now(fi); again && same_keys(now, looked[fi])) {
        continue;
      }
      else {
        looked[fi] = std::move(now);
      }
      doc.frame_current = before.frames[fi];
      animation_sync(doc);
      int put = 0;
      {
        std::optional<CyclesLanding> landing;
        if (before.lands[fi]) {
          landing.emplace(doc, before.frames[fi]);
        }
        for (const size_t li : on) {
          put += drawing_put_back(doc, shown[li], keyed_were[fi][li], again, places, on_frame(fi, shown[li].id));
        }
        animation_record(doc);
      }
      keyed += put;
      any = any || !again || put > 0;
    }
  }
  /* What was put right from where its picture starts over on plays over with it. */
  for (const auto &[id, loop] : before.loops) {
    Layer *layer = layer_find(doc, id);
    if (!layer) {
      continue;
    }
    VectorDrawing &d = layer->drawing;
    std::vector<char> points(d.points.size()), handles;
    for (size_t fi = 0; fi < before.frames.size(); fi++) {
      for (size_t li = 0; li < before.shown[fi].size(); li++) {
        if (before.shown[fi][li].id != id || std::max(before.frames[fi], 0) < loop.start) {
          continue;
        }
        const KeyedWas &k = keyed_were[fi][li];
        handles.resize(std::max(handles.size(), k.handle_done.size()));
        for (size_t i = 0; i < std::min(points.size(), k.point_done.size()); i++) {
          points[i] = points[i] || k.point_done[i];
        }
        for (size_t h = 0; h < k.handle_done.size(); h++) {
          handles[h] = handles[h] || k.handle_done[h];
        }
      }
    }
    for (size_t i = 0; i < points.size(); i++) {
      if (points[i]) {
        channel_play_over(d.points[i].pos_keys, loop);
      }
    }
    size_t h = 0;
    for (Curve &curve : d.curves) {
      for (CurvePoint &cp : curve.points) {
        if (h < handles.size() && handles[h]) {
          channel_play_over(cp.handle_in_keys, loop);
          channel_play_over(cp.handle_out_keys, loop);
        }
        h++;
      }
    }
  }
  doc.auto_key = auto_key;
  doc.auto_key_mode = mode;
  if (!before.loops.empty()) {
    /* (The frame shown as the keys now have it: not an edit to record.) */
    animation_evaluate(doc, doc.frame_current);
  }
  doc.frame_current = was;
  animation_sync(doc);
  doc.edit_frame_zero = edit_frame_zero;
  return keyed;
}

/* Edits action `name` of `owner`, the mainline for "". (Two bone layers can each have an action of a name.) */
static void use_action(Document &doc, uint64_t owner, const std::string &name)
{
  if (doc.action != name || (!name.empty() && doc.action_layer != owner)) {
    document_set_action(doc, name.empty() ? 0 : owner, name);
  }
}

int action_put_right_turn(const Document &doc, uint64_t owner, const std::string &name)
{
  const Layer *rig = layer_find(doc, owner);
  if (!rig || name.empty()) {
    return 0;
  }
  switch (action_frame_by(*rig, name)) {
    case ActionFrameBy::Fix:
      return 1;
    case ActionFrameBy::Own: {
      const ActionPlay *play = action_play_find(*rig, name);
      return play && (play->frame != 0.0f || play->frame_keys.animated()) ? 0 : 2;
    }
    default:
      return 0;
  }
}

bool DrawingsShownAll::empty() const
{
  for (const Action &a : actions) {
    if (!a.shown.empty()) {
      return false;
    }
  }
  return true;
}

DrawingsShownAll drawings_shown_capture_all(Document &doc, const std::vector<uint64_t> &layers)
{
  DrawingsShownAll out;
  out.actions.push_back({0, "", {}});
  for (const uint64_t id : layers) {
    if (const Layer *owner = action_owner(doc, id)) {
      for (const std::string &name : owner->actions) {
        if (std::none_of(out.actions.begin(), out.actions.end(), [&](const DrawingsShownAll::Action &a) {
              return a.owner == owner->id && a.name == name;
            }))
        {
          out.actions.push_back({owner->id, name, {}});
        }
      }
    }
  }
  /* Put right from the back (drawings_shown_keep_all). */
  std::stable_sort(out.actions.begin() + 1, out.actions.end(),
                   [&](const DrawingsShownAll::Action &a, const DrawingsShownAll::Action &b) {
                     return action_put_right_turn(doc, a.owner, a.name) > action_put_right_turn(doc, b.owner, b.name);
                   });
  /* Looking changes nothing: done on a copy, so an edit not keyed (auto-key off: it shows till the frame changes) stays
   * and no action entered is touched. */
  animation_record(doc);
  Document look = doc;
  for (DrawingsShownAll::Action &a : out.actions) {
    use_action(look, a.owner, a.name);
    a.shown = drawings_shown_capture(look, layers);
  }
  return out;
}

/* The way a frame's X axis points, and an angle brought within half a turn. */
static float frame_angle(const Transform2D &t)
{
  return std::atan2(t.b, t.a);
}

static float within_half_turn(float a)
{
  return std::remainder(a, 2.0f * 3.14159265f);
}

static BonesShownAll::Shown bone_shown(const BonePose &p)
{
  return {frame_angle(p.pose), {length(p.pose.apply_vector({1.0f, 0.0f})), length(p.pose.apply_vector({0.0f, 1.0f}))}};
}

BonesShownAll bones_shown_capture_all(Document &doc, uint64_t armature, const std::vector<uint64_t> &bones)
{
  BonesShownAll out;
  out.armature = armature;
  out.bones = bones;
  const Layer *rig = layer_find(doc, armature);
  if (!rig) {
    return out;
  }
  std::vector<std::string> names{""};
  names.insert(names.end(), rig->actions.begin(), rig->actions.end());
  std::stable_sort(names.begin() + 1, names.end(), [&](const std::string &a, const std::string &b) {
    return action_put_right_turn(doc, armature, a) > action_put_right_turn(doc, armature, b);
  });
  /* On a copy, as drawings_shown_capture_all: looking changes nothing. */
  animation_record(doc);
  Document look = doc;
  for (const std::string &name : names) {
    use_action(look, armature, name);
    BonesShownAll::Action a;
    a.name = name;
    const Layer *now = layer_find(look, armature);
    std::set<int> frames;
    for (const uint64_t id : bones) {
      bone_posed_frames(look, *now, id, frames);
    }
    /* Without what springs add: they answer to where the keys put the bones, those put back too. */
    const auto poses_now = [&](Layer &here) {
      const auto springs = std::exchange(here.dynamics_now, {});
      const std::vector<BonePose> poses = armature_pose(here, false);
      here.dynamics_now = springs;
      return poses;
    };
    const auto shown_on = [&](int f, const std::vector<BonePose> &poses) {
      BonesShownAll::Frame frame;
      frame.frame = f;
      for (const uint64_t id : bones) {
        const BonePose *p = bone_pose_find(poses, id);
        frame.bones.push_back(p ? bone_shown(*p) : BonesShownAll::Shown{});
      }
      return frame;
    };
    for (const int f : frames) {
      look.frame_current = f;
      animation_sync(look);
      Layer &here = *layer_find(look, armature);
      const std::vector<BonePose> poses = poses_now(here);
      for (const BoneFix &fix : here.bone_fixes) {
        if (!name.empty() || std::none_of(fix.follows.begin(), fix.follows.end(), [&](uint64_t id) {
              return std::find(bones.begin(), bones.end(), id) != bones.end();
            }))
        {
          continue;
        }
        const BoneFixPlay play = bone_fix_play(here, fix);
        if (play.strength > 0.999f && std::fabs(play.frame - std::round(play.frame)) < 0.01f) {
          out.fixes.push_back({fix.name, f, int(std::lround(play.frame))});
        }
      }
      a.frames.push_back(shown_on(f, poses));
    }
    a.loops.resize(bones.size());
    if (const std::vector<PlayedOver> over = document_played_over(look); !over.empty()) {
      const std::vector<int> keyed(frames.begin(), frames.end());
      std::map<int, std::vector<BonePose>> looked;
      a.loops = played_over_find(
          look, keyed, bones.size(),
          [&](int f) -> const std::vector<BonePose> & {
            const auto it = looked.find(f);
            if (it != looked.end()) {
              return it->second;
            }
            look.frame_current = f;
            animation_sync(look);
            return looked.emplace(f, poses_now(*layer_find(look, armature))).first->second;
          },
          [&](const std::vector<BonePose> &there, const std::vector<BonePose> &here, size_t i) {
            /* It and what it hangs from. */
            const Bone *bone = bone_find(*layer_find(look, armature), bones[i]);
            const auto alike = [&](uint64_t id) {
              const BonePose *p = bone_pose_find(there, id), *q = bone_pose_find(here, id);
              return !p || !q || near_transforms(p->pose, q->pose);
            };
            return bone && alike(bone->id) && alike(bone->parent);
          });
      for (size_t i = 0; i < bones.size(); i++) {
        const Bone *bone = bone_find(*layer_find(look, armature), bones[i]);
        /* (Keys of its own after it play what they hold.) */
        const auto later = [&](const auto &ch) { return !ch.keys.empty() && ch.keys.back().frame > a.loops[i]->end; };
        if (a.loops[i] && (!bone || later(bone->angle_keys) || later(bone->scale_keys))) {
          a.loops[i].reset();
        }
      }
      for (const int f : keyed) {
        if (std::any_of(over.begin(), over.end(), [&](const PlayedOver &o) { return o.end == f; })) {
          const CyclesLanding landing(look, f);
          a.frames.push_back(shown_on(f, poses_now(*layer_find(look, armature))));
          a.frames.back().lands = true;
        }
      }
    }
    out.actions.push_back(std::move(a));
  }
  return out;
}

/* What a bone is keyed to on a frame before any is put right, and which of it is since: one that shows right needs no key,
 * unless one put on another frame draws it away. */
struct BoneKeyedWas {
  float angle = 0.0f;
  float2 scale;
  bool turned = false, scaled = false;
};

/* The bones put right on the frame shown (`frame`'s). Returns how many keys it set. */
static int bones_put_back(Document &doc, const BonesShownAll &before, const std::vector<std::optional<PlayedOver>> &loops,
                          const BonesShownAll::Frame &frame, std::vector<BoneKeyedWas> &keyed_were)
{
  Layer *rig = layer_find(doc, before.armature);
  if (!rig) {
    return 0;
  }
  int keyed = 0;
  /* (As they were taken: bones_shown_capture_all.) */
  auto springs = std::exchange(rig->dynamics_now, {});
  /* Parents first: a child is put right on its parent as the parent shows again. */
  std::vector<size_t> order(before.bones.size());
  for (size_t i = 0; i < order.size(); i++) {
    order[i] = i;
  }
  const auto depth = [&](uint64_t id) {
    int d = 0;
    for (const Bone *b = bone_find(*rig, id); b && d < 256; b = bone_find(*rig, b->parent)) {
      d++;
    }
    return d;
  };
  std::stable_sort(order.begin(), order.end(),
                   [&](size_t a, size_t b) { return depth(before.bones[a]) < depth(before.bones[b]); });
  for (const size_t i : order) {
    Bone *bone = bone_find(*rig, before.bones[i]);
    if (!bone) {
      continue;
    }
    const BonesShownAll::Shown was_shown = frame.bones[i];
    /* A stretched parent skews its children (Inherit Scale Full), so one correction can fall short:
     * measured again until it shows as it did. */
    bool turned = false, scaled = false;
    const bool turns = put_right_on(bone->angle_keys, frame.frame, frame.lands, loops[i]);
    const bool scales = put_right_on(bone->scale_keys, frame.frame, frame.lands, loops[i]);
    for (int pass = 0; pass < 8; pass++) {
      const std::vector<BonePose> poses = armature_pose(*rig, false);
      const BonePose *p = bone_pose_find(poses, bone->id);
      if (!p) {
        break;
      }
      const BonesShownAll::Shown now = bone_shown(*p);
      const float turn = turns ? within_half_turn(was_shown.angle - now.angle) : 0.0f;
      const bool off_x = scales && std::abs(now.size.x - was_shown.size.x) > 1e-6f && now.size.x > 1e-9f;
      const bool off_y = scales && std::abs(now.size.y - was_shown.size.y) > 1e-6f && now.size.y > 1e-9f;
      if (std::abs(turn) <= 1e-6f && !off_x && !off_y) {
        break;
      }
      if (std::abs(turn) > 1e-6f) {
        /* How far it shows turning for a turn of its own: the other way under a parent flipped, more or less under one
         * stretched one way. (Nothing where a constraint holds it: tried as it is.) */
        constexpr float NUDGE = 0.01f;
        const float own = bone->angle;
        bone->angle = own + NUDGE;
        bone_changes_from_values(*bone);
        const std::vector<BonePose> nudged = armature_pose(*rig, false);
        const BonePose *n = bone_pose_find(nudged, bone->id);
        const float rate = n ? within_half_turn(bone_shown(*n).angle - now.angle) / NUDGE : 1.0f;
        bone->angle = own + (std::abs(rate) > 0.05f ? turn / rate : turn);
        /* The key holds the turn from the setup pose. */
        bone_changes_from_values(*bone);
        turned = true;
      }
      /* Along the bone is its Y scale, across it its X. */
      if (off_x) {
        bone->scale.y *= was_shown.size.x / now.size.x;
        scaled = true;
      }
      if (off_y) {
        bone->scale.x *= was_shown.size.y / now.size.y;
        scaled = true;
      }
    }
    const std::string path = "bones[\"" + bone->name + "\"].";
    if (turned) {
      keyed += layer_insert_filtered_keys(*rig, KeyFilter{KEY_BONE_ANGLE, false, path + "angle", false}, frame.frame);
      keyed_were[i].turned = true;
    }
    if (scaled) {
      keyed += layer_insert_filtered_keys(*rig, KeyFilter{KEY_BONE_TRANSFORM, false, path + "scale", false}, frame.frame);
      keyed_were[i].scaled = true;
    }
  }
  rig->dynamics_now = std::move(springs);
  return keyed;
}

/* A fix goes by the turn a bone has of its own, which means something else once the bone hangs from its parent another way:
 * its line goes along to what the bone now has on each mainline frame it played whole on. Whether it changed. */
static bool fix_lines_follow(Document &doc, const BonesShownAll &before)
{
  bool changed = false;
  for (const BonesShownAll::FixWhole &whole : before.fixes) {
    doc.frame_current = whole.frame;
    animation_sync(doc);
    Layer *rig = layer_find(doc, before.armature);
    const BoneFix *fix = rig ? bone_fix_find(*rig, whole.fix) : nullptr;
    if (!fix) {
      continue;
    }
    for (const uint64_t id : before.bones) {
      Bone *bone = bone_find(*rig, id);
      if (!bone || bone_is_controller(*bone) || std::find(fix->follows.begin(), fix->follows.end(), id) == fix->follows.end() ||
          !bone->angle_keys.actions.contains(whole.fix))
      {
        continue;
      }
      for (Key<float> &key : bone->angle_keys.actions[whole.fix]) {
        if (key.frame == whole.at && std::fabs(key.value - bone->turn) > 1e-5f) {
          key.value = bone->turn;
          changed = true;
        }
      }
    }
  }
  return changed;
}

static int bones_shown_keep_in(Document &doc, const BonesShownAll &before, bool mainline_only);

int bones_shown_keep_all(Document &doc, const BonesShownAll &before)
{
  animation_record(doc);
  const EditedAction was = edited_action_save(doc);
  const int was_frame = doc.frame_current;
  int keyed = bones_shown_keep_in(doc, before, false);
  /* (A fix on the bones above changes what the bone itself needs: done over till both agree.) */
  for (int pass = 0; pass < 8 && fix_lines_follow(doc, before); pass++) {
    keyed = std::max(keyed, bones_shown_keep_in(doc, before, true));
  }
  edited_action_restore(doc, was);
  doc.frame_current = was_frame;
  animation_sync(doc);
  return keyed;
}

static int bones_shown_keep_in(Document &doc, const BonesShownAll &before, bool mainline_only)
{
  int keyed = 0;
  for (auto it = before.actions.rbegin(); it != before.actions.rend(); ++it) {
    if (it->frames.empty() || (mainline_only && !it->name.empty())) {
      continue;
    }
    use_action(doc, before.armature, it->name);
    std::vector<std::vector<BoneKeyedWas>> keyed_were(it->frames.size(), std::vector<BoneKeyedWas>(before.bones.size()));
    const auto bone_at = [&](size_t i) -> const Bone * {
      const Layer *rig = layer_find(doc, before.armature);
      return rig ? bone_find(*rig, before.bones[i]) : nullptr;
    };
    for (size_t fi = 0; fi < it->frames.size(); fi++) {
      for (size_t i = 0; i < before.bones.size(); i++) {
        if (const Bone *b = bone_at(i)) {
          keyed_were[fi][i].angle = keys_value(b->angle_keys, it->frames[fi].frame, it->frames[fi].lands);
          keyed_were[fi][i].scale = keys_value(b->scale_keys, it->frames[fi].frame, it->frames[fi].lands);
        }
      }
    }
    const auto drawn_away = [&](size_t fi) {
      const int f = it->frames[fi].frame;
      const bool lands = it->frames[fi].lands;
      for (size_t i = 0; i < before.bones.size(); i++) {
        const Bone *b = bone_at(i);
        const BoneKeyedWas &k = keyed_were[fi][i];
        if (b && ((!k.turned && put_right_on(b->angle_keys, f, lands, it->loops[i]) &&
                   std::fabs(keys_value(b->angle_keys, f, lands) - k.angle) > 1e-7f) ||
                  (!k.scaled && put_right_on(b->scale_keys, f, lands, it->loops[i]) &&
                   length(keys_value(b->scale_keys, f, lands) - k.scale) > 1e-7f)))
        {
          return true;
        }
      }
      return false;
    };
    /* Each frame once; then those a key put on another drew away, till none is. */
    bool any = true;
    for (bool again = false; any; again = true) {
      any = false;
      for (size_t fi = 0; fi < it->frames.size(); fi++) {
        if (again && !drawn_away(fi)) {
          continue;
        }
        doc.frame_current = it->frames[fi].frame;
        animation_sync(doc);
        std::optional<CyclesLanding> landing;
        if (it->frames[fi].lands) {
          landing.emplace(doc, it->frames[fi].frame);
        }
        const int put = bones_put_back(doc, before, it->loops, it->frames[fi], keyed_were[fi]);
        keyed += put;
        any = any || put > 0;
      }
    }
    /* What was put right from where it starts over on plays over with what it hangs from. */
    for (size_t i = 0; i < before.bones.size(); i++) {
      bool turned = false, scaled = false;
      for (size_t fi = 0; it->loops[i] && fi < it->frames.size(); fi++) {
        const bool from = std::max(it->frames[fi].frame, 0) >= it->loops[i]->start;
        turned = turned || (from && keyed_were[fi][i].turned);
        scaled = scaled || (from && keyed_were[fi][i].scaled);
      }
      if (Bone *b = const_cast<Bone *>(bone_at(i))) {
        if (turned) {
          channel_play_over(b->angle_keys, *it->loops[i]);
        }
        if (scaled) {
          channel_play_over(b->scale_keys, *it->loops[i]);
        }
      }
    }
    if (std::any_of(it->loops.begin(), it->loops.end(), [](const auto &loop) { return loop.has_value(); })) {
      animation_evaluate(doc, doc.frame_current);
    }
  }
  return keyed;
}

int drawings_shown_keep_all(Document &doc, const DrawingsShownAll &before, bool rest_moved)
{
  animation_record(doc);
  const EditedAction was = edited_action_save(doc);
  int keyed = 0;
  for (auto it = before.actions.rbegin(); it != before.actions.rend(); ++it) {
    if (!it->shown.empty()) {
      use_action(doc, it->owner, it->name);
      const Layer *owner = it->name.empty() ? nullptr : layer_find(doc, it->owner);
      const bool adds = owner && (action_adds_or_plays(doc, *owner, it->name) || bone_fix_find(*owner, it->name));
      keyed += drawings_shown_keep(doc, it->shown, !(rest_moved && adds));
    }
  }
  edited_action_restore(doc, was);
  return keyed;
}

}  // namespace oanim
