#include "anim/bone_curve.hh"
#include "anim/deform.hh"

#include "anim/controller.hh"

#include <algorithm>
#include <map>
#include <cmath>
#include <limits>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

#include "anim/bevel.hh"
#include "anim/draw_order.hh"
#include "anim/joint_patch.hh"
#include "anim/merge.hh"
#include "anim/shape_tree.hh"
#include "anim/subdivide.hh"
#include "anim/vector_deform.hh"
#include "anim/reference.hh"
#include "data/bones.hh"
#include "data/layer.hh"
#include "data/layer_mirror.hh"
#include "core/log.hh"
#include "core/parallel.hh"
#include "data/document.hh"

namespace oanim {

static VectorDrawing stack_evaluated(const Document &doc, const Layer &layer, bool render, Transform2D *r_rigid,
                                     const float2 *probe, const std::vector<StackPlace> *places = nullptr);

/* --- Armature ------------------------------------------------------------------------------- */

namespace {

struct Deformer {
  const Layer *armature = nullptr;
  std::vector<BonePose> poses;
  /* Layer space <-> bone layer space. */
  Transform2D to_armature, from_armature;
  /* Parent Bone moving the points (Deform: Curve): every point all this bone's, whatever its
   * weights. */
  uint64_t whole_bone = 0;
  /* Where it bends (layer_curve_chain): the Parent Bone's curve, or its chain's, as it rests and now (bone layer
   * space), and how its stretch is shared out; each point goes where its place on the rest line goes. */
  BoneCurveLine curve_rest, curve_now;
  BoneCurveFit curve_fit;
};

}  // namespace

/* The curve the bones bend the drawing along, by the deformer's poses (`by`: whose Parent Bone it is). */
static void deformer_curve(Deformer &r, const Layer &by, bool setup_frame)
{
  if (const std::vector<size_t> chain = layer_curve_chain(*r.armature, by); !chain.empty()) {
    r.curve_rest = bone_curve_line(*r.armature, r.poses, chain, true, setup_frame);
    r.curve_now = bone_curve_line(*r.armature, r.poses, chain, false, setup_frame);
    r.curve_fit = bone_curve_fit(r.curve_rest, r.curve_now, by.parent_bone_head, by.parent_bone_tail);
  }
}

static bool deformer_init(const Document &doc, const Layer &layer, Deformer &r)
{
  r.armature = layer_armature(doc, layer.id);
  /* A group above with a Parent Bone decides for everything inside: its Deform, its bone (the layer's own and its
   * weights left for when it lets go). */
  const Layer &by = layer_bone_binder(doc, layer);
  if (!r.armature || r.armature->bones.empty() || by.followed_bone() != 0) {
    /* A layer bound to one bone (or inside a group that is) as a whole moves by its transform, not point by point. */
    return false;
  }
  r.poses = armature_pose(*r.armature, doc.frame_current == 0);
  /* From the groups the two share down, so a shared group moving (the character walked, its top group scaled) leaves
   * the bent drawing exactly as it was, and what is kept of it (a deform's build, the drawing's triangles) stays. */
  r.to_armature = layer_relative_transform(doc, r.armature->id, layer.id);
  r.from_armature = r.to_armature.inverted();
  r.whole_bone = by.points_follow_bone() ? by.parent_bone : 0;
  deformer_curve(r, by, doc.frame_current == 0);
  return true;
}

/* Whether bones bend the layer's points: not a text's, which a group bending the drawings in it (Deform: Curve)
 * carries whole. */
static bool bones_bend_points(const Document &doc, const Layer &layer)
{
  return layer_bones_bend(doc, layer) && !layer_whole_binder(doc, layer);
}

/* As deformer_init, where an Armature modifier (its own, or a bound group's above) lets the bones bend it. */
static bool deformer_on(const Document &doc, const Layer &layer, Deformer &r)
{
  return bones_bend_points(doc, layer) && deformer_init(doc, layer, r);
}

/* Where in the layer's stack the bones bend it, as the index of the modifier they run before: its Armature modifier's
 * place (set aside or its eye off, when a group above bends it), else where one would go. -1: they don't. */
static int bones_place(const Document &doc, const Layer &layer)
{
  if (!bones_bend_points(doc, layer)) {
    return -1;
  }
  const int own = layer_armature_index(layer);
  return own >= 0 ? own : layer_armature_new_place(layer);
}

/* Which bones move a point and how much (summing to 1, or empty: it doesn't move). */
static std::vector<BoneWeight> point_weights(const Deformer &d, const MeshPoint &p)
{
  if (d.whole_bone != 0) {
    return bone_pose_find(d.poses, d.whole_bone) ? std::vector<BoneWeight>{{d.whole_bone, 1.0f}}
                                                 : std::vector<BoneWeight>{};
  }
  std::vector<BoneWeight> weights;
  float total = 0.0f;
  for (const BoneWeight &w : p.weights) {
    if (w.weight > 0.0f && bone_pose_find(d.poses, w.bone)) {
      weights.push_back(w);
      total += w.weight;
    }
  }
  for (BoneWeight &w : weights) {
    w.weight /= total;
  }
  return weights;
}

/* A reference with Match Original on: its original, whose modifiers and bones shape it. */
static const Layer *matched_original(const Document &doc, const Layer &layer)
{
  if (!layer.is_reference() || !layer.reference.match_original) {
    return nullptr;
  }
  return layer_find(doc, layer.reference_source);
}

/* Whether the bones of `armature` move this drawing: its points, or it (or a group around it) as a whole. Being inside
 * the bone layer isn't enough: with no weights, nothing there moves it. A reference goes by its original's. */
static bool bones_carry(const Document &doc, const Layer &layer, const Layer &armature)
{
  if (&layer == &armature) {
    return true;
  }
  Deformer d;
  const Layer *original = matched_original(doc, layer);
  if ((original || layer_bones_bend(doc, layer)) && deformer_init(doc, layer, d) && d.armature == &armature &&
      (d.whole_bone != 0 || layer_weighted(original ? *original : layer)))
  {
    return true;
  }
  Document &editable = const_cast<Document &>(doc);
  for (const Layer *l = &layer; l; l = layer_parent(editable, l->id)) {
    if (l->followed_bone() != 0 && layer_armature(doc, l->id) == &armature) {
      return true;
    }
  }
  return false;
}

/* Where a point is in the setup pose (layer space). */
static float2 setup_position(const MeshPoint &p)
{
  return point_setup_pos(p);
}

/* Automatic Weights, in 2D: every bone pulls, the nearer (in the setup pose) the harder,
 * and a bone's strength widens its reach (worked out once and kept).
 * `bones` limits it to some bones (empty: all). Pruned, a point keeps its 4 strongest bones and
 * drops weights under 0.01, which only add noise. */
static std::vector<BoneWeight> automatic_weights(const Deformer &d, const MeshPoint &p,
                                                 const std::vector<uint64_t> &bones, bool prune)
{
  const float2 q = d.to_armature.apply(setup_position(p));
  std::vector<BoneWeight> weights;
  float total = 0.0f;
  for (size_t i = 0; i < d.poses.size(); i++) {
    const BonePose &bp = d.poses[i];
    const Bone &bone = d.armature->bones[i];
    if (!bones.empty() && std::find(bones.begin(), bones.end(), bone.id) == bones.end()) {
      continue;
    }
    /* A controller moves no drawing. */
    if (bone_is_controller(bone)) {
      continue;
    }
    const float reach = std::max(bone.strength * std::max(distance(bp.setup_head, bp.setup_tail), 1e-3f), 1e-4f);
    const float dist = distance_to_segment(q, bp.setup_head, bp.setup_tail) / reach;
    const float w = 1.0f / std::pow(dist * dist + 1e-4f, 2.0f);
    weights.push_back({bone.id, w});
    total += w;
  }
  if (total <= 0.0f) {
    return {};
  }
  for (BoneWeight &w : weights) {
    w.weight /= total;
  }
  if (prune) {
    std::sort(weights.begin(), weights.end(), [](const BoneWeight &a, const BoneWeight &b) { return a.weight > b.weight; });
    if (weights.size() > 4) {
      weights.resize(4);
    }
    std::erase_if(weights, [](const BoneWeight &w) { return w.weight < 0.01f; });
    float kept = 0.0f;
    for (const BoneWeight &w : weights) {
      kept += w.weight;
    }
    for (BoneWeight &w : weights) {
      w.weight /= kept;
    }
  }
  return weights;
}

/* A point's move from its setup position, in layer space. */
/* Preserve Volume: the bones' skins blended as rigid motions (dual complex numbers, the 2D form of
 * dual quaternions), their stretch blended apart and applied first, so a point moved by bones
 * turned far apart keeps its distance instead of being pulled in toward them. */
static Transform2D skin_preserve_volume(const Deformer &d, const std::vector<BoneWeight> &weights)
{
  float k11 = 0.0f, k12 = 0.0f, k21 = 0.0f, k22 = 0.0f;
  float q0 = 0.0f, q1 = 0.0f, q2 = 0.0f, q3 = 0.0f;
  float first0 = 0.0f, first1 = 0.0f;
  bool first = true;
  for (const BoneWeight &w : weights) {
    const Transform2D &skin = bone_pose_find(d.poses, w.bone)->skin;
    const float angle = std::atan2(skin.b, skin.a);
    const float co = std::cos(angle), si = std::sin(angle);
    /* The stretch left once the turn is taken out. */
    k11 += w.weight * (co * skin.a + si * skin.b);
    k21 += w.weight * (-si * skin.a + co * skin.b);
    k12 += w.weight * (co * skin.c + si * skin.d);
    k22 += w.weight * (-si * skin.c + co * skin.d);
    /* The turn and move as a dual complex number: half-angle rotation, half the move turned back. */
    float r0 = std::cos(angle * 0.5f), r1 = std::sin(angle * 0.5f);
    float d0 = 0.5f * (r0 * skin.tx + r1 * skin.ty), d1 = 0.5f * (r0 * skin.ty - r1 * skin.tx);
    if (first) {
      first0 = r0, first1 = r1;
      first = false;
    }
    else if (r0 * first0 + r1 * first1 < 0.0f) {
      /* The same turn the short way round. */
      r0 = -r0, r1 = -r1, d0 = -d0, d1 = -d1;
    }
    q0 += w.weight * r0;
    q1 += w.weight * r1;
    q2 += w.weight * d0;
    q3 += w.weight * d1;
  }
  const float norm = std::sqrt(q0 * q0 + q1 * q1);
  if (norm < 1e-8f) {
    return {};
  }
  q0 /= norm, q1 /= norm, q2 /= norm, q3 /= norm;
  const float angle = 2.0f * std::atan2(q1, q0);
  const float co = std::cos(angle), si = std::sin(angle);
  Transform2D out;
  out.a = co * k11 - si * k21;
  out.b = si * k11 + co * k21;
  out.c = co * k12 - si * k22;
  out.d = si * k12 + co * k22;
  out.tx = 2.0f * (q0 * q2 - q1 * q3);
  out.ty = 2.0f * (q1 * q2 + q0 * q3);
  return out;
}

static Transform2D point_skin(const Deformer &d, const MeshPoint &p)
{
  if (!d.curve_rest.empty() && !d.curve_now.empty()) {
    return d.from_armature * bone_curve_line_skin(d.curve_rest, d.curve_now, d.curve_fit, d.to_armature.apply(p.pos)) *
           d.to_armature;
  }
  const std::vector<BoneWeight> weights = point_weights(d, p);
  if (weights.empty()) {
    return {};
  }
  if (p.preserve_volume && weights.size() > 1) {
    return d.from_armature * skin_preserve_volume(d, weights) * d.to_armature;
  }
  Transform2D blended{0, 0, 0, 0, 0, 0};
  for (const BoneWeight &w : weights) {
    const Transform2D &skin = bone_pose_find(d.poses, w.bone)->skin;
    blended.a += skin.a * w.weight;
    blended.b += skin.b * w.weight;
    blended.c += skin.c * w.weight;
    blended.d += skin.d * w.weight;
    blended.tx += skin.tx * w.weight;
    blended.ty += skin.ty * w.weight;
  }
  return d.from_armature * blended * d.to_armature;
}

/* Whether every skin is the same turn and move (no stretch): the bones carry the whole drawing as one
 * piece, and `r_move` is how. */
static bool skins_rigid(const std::vector<Transform2D> &skins, Transform2D &r_move)
{
  if (skins.empty()) {
    return false;
  }
  const Transform2D &t = skins.front();
  constexpr float eps = 1e-5f;
  if (std::abs(t.a * t.a + t.b * t.b - 1.0f) > eps * 10.0f || std::abs(t.c * t.c + t.d * t.d - 1.0f) > eps * 10.0f ||
      std::abs(t.a * t.c + t.b * t.d) > eps * 10.0f)
  {
    return false;
  }
  for (const Transform2D &o : skins) {
    if (std::abs(o.a - t.a) > eps || std::abs(o.b - t.b) > eps || std::abs(o.c - t.c) > eps ||
        std::abs(o.d - t.d) > eps || std::abs(o.tx - t.tx) > eps || std::abs(o.ty - t.ty) > eps)
    {
      return false;
    }
  }
  r_move = t;
  return true;
}

/* Moves the drawing's points and handles as the bones have them. With `r_rigid`, a drawing the bones
 * carry as one piece (only turned and moved) is left as it is and the move goes there instead. */
static void deform(const Deformer &d, VectorDrawing &drawing, Transform2D *r_rigid = nullptr)
{
  std::vector<Transform2D> skins(drawing.points.size());
  for (size_t i = 0; i < drawing.points.size(); i++) {
    skins[i] = point_skin(d, drawing.points[i]);
  }
  if (r_rigid && skins_rigid(skins, *r_rigid)) {
    return;
  }
  std::vector<float2> moved(drawing.points.size());
  for (size_t i = 0; i < drawing.points.size(); i++) {
    moved[i] = skins[i].apply(drawing.points[i].pos);
  }
  for (Curve &curve : drawing.curves) {
    const int n = int(curve.points.size());
    for (int k = 0; k < n; k++) {
      CurvePoint &cp = curve.points[size_t(k)];
      if (cp.handles_follow_curve && n > 1) {
        /* Turned and stretched as the line through its neighbours is (Resample's handles for points
         * whose handles the curve works out). */
        const int prev = curve.closed ? (k - 1 + n) % n : std::max(k - 1, 0);
        const int next = curve.closed ? (k + 1) % n : std::min(k + 1, n - 1);
        const int a = curve.points[size_t(prev)].point, b = curve.points[size_t(next)].point;
        const float2 was = drawing.points[size_t(b)].pos - drawing.points[size_t(a)].pos;
        const float2 now = moved[size_t(b)] - moved[size_t(a)];
        const float len_was = length(was);
        if (len_was > 1e-9f) {
          const float turn = std::atan2(was.x * now.y - was.y * now.x, dot(was, now));
          const float stretch = length(now) / len_was;
          const float co = std::cos(turn) * stretch, si = std::sin(turn) * stretch;
          /* (Turned over too where the drawing is there, a flipped bone: about the line itself.) */
          const Transform2D &skin = skins[size_t(cp.point)];
          const bool over = skin.a * skin.d - skin.b * skin.c < 0.0f;
          const float2 way = was / len_was;
          const auto follow = [&](float2 h) {
            h = over ? way * (2.0f * dot(h, way)) - h : h;
            return float2{co * h.x - si * h.y, si * h.x + co * h.y};
          };
          cp.handle_in = follow(cp.handle_in);
          cp.handle_out = follow(cp.handle_out);
          continue;
        }
      }
      /* Stored handles turn and stretch with their point. */
      cp.handle_in = skins[cp.point].apply_vector(cp.handle_in);
      cp.handle_out = skins[cp.point].apply_vector(cp.handle_out);
    }
  }
  for (size_t i = 0; i < drawing.points.size(); i++) {
    drawing.points[i].pos = moved[i];
  }
}

static bool modifier_on(const Modifier &m, bool /*render*/)
{
  return m.show;
}

/* --- Deforms on groups ---------------------------------------------------------------------- */

/* The drawings reading another as a deform's shape, while they do. */
static thread_local std::vector<uint64_t> g_group_readers;

GroupDeformReading::GroupDeformReading(uint64_t layer)
{
  g_group_readers.push_back(layer);
}

GroupDeformReading::~GroupDeformReading()
{
  g_group_readers.pop_back();
}

/* Whether a reader is in the group: or its original is, for a Match Original reference, which those groups bend as they
 * bend the original (group_deforms). Reading its shape with them as well, the reference was bent by them twice. */
static bool reader_in(const Document &doc, uint64_t reader, uint64_t group)
{
  if (layer_inside(doc, reader, group)) {
    return true;
  }
  const Layer *layer = layer_find(doc, reader);
  const Layer *original = layer ? matched_original(doc, *layer) : nullptr;
  return original && layer_inside(doc, original->id, group);
}

struct GroupDeform {
  const Layer *group;
  const Modifier *modifier;
};

/* The deforms on the groups around a drawing, nearest group first (a bone layer: its own first, for its bones). A Match
 * Original reference goes by the groups around its original too, wherever it is itself, as it does by the original's
 * bones. */
static std::vector<GroupDeform> group_deforms(const Document &doc, const Layer &layer, bool render)
{
  std::vector<GroupDeform> found;
  const Layer *original = matched_original(doc, layer);
  if ((layer.type != LayerType::Vector && !layer.is_bone_layer()) || layer.ignore_group_deforms ||
      (original && original->ignore_group_deforms))
  {
    return found;
  }
  const std::vector<Modifier> &stack = original ? original->modifiers : layer.modifiers;
  const auto gather = [&](const Layer &from) {
    Document &d = const_cast<Document &>(doc);
    for (const Layer *group = from.is_bone_layer() ? &from : layer_parent(d, from.id); group;
         group = layer_parent(d, group->id))
    {
      if (group->modifiers.empty() ||
          std::any_of(g_group_readers.begin(), g_group_readers.end(),
                      [&](uint64_t reader) { return reader_in(doc, reader, group->id); }) ||
          std::any_of(found.begin(), found.end(), [&](const GroupDeform &g) { return g.group == group; }))
      {
        continue;
      }
      for (const Modifier &m : group->modifiers) {
        /* The shape itself, kept inside the group, stays as it is drawn. */
        /* A drawing following this shape with a Follow Deform stays rigid on it: the group doesn't bend it as well. */
        const bool followed = std::any_of(stack.begin(), stack.end(), [&](const Modifier &own) {
          return own.type == ModifierType::FollowDeform && modifier_on(own, render) &&
                 own.deform_layer == m.deform_layer && own.deform_shape == m.deform_shape;
        });
        if (modifier_bends(m.type) && modifier_on(m, render) && m.deform_layer != 0 && m.deform_layer != layer.id &&
            !(original && m.deform_layer == original->id) && !followed)
        {
          found.push_back({group, &m});
        }
      }
    }
  };
  if (original) {
    gather(*original);
  }
  gather(layer);
  return found;
}

bool layer_has_group_deforms(const Document &doc, const Layer &layer, bool render)
{
  return !group_deforms(doc, layer, render).empty();
}

bool layer_has_modifier_effect(const Document &doc, const Layer &layer, bool render)
{
  /* Shown at rest in a posed copy: not the drawing it has there. */
  if (doc.rests(layer.id)) {
    return true;
  }
  if (matched_original(doc, layer)) {
    return true;
  }
  if (layer_has_group_deforms(doc, layer, render)) {
    return true;
  }
  if (layer.type == LayerType::Vector && merge_takes_from(doc, layer, render)) {
    return true;
  }
  /* Sub shapes, and shapes with their eye closed (anim/shape_tree.hh). */
  if (layer.type == LayerType::Vector && drawing_has_shape_tree(layer_drawing(doc, layer))) {
    return true;
  }
  for (const Modifier &m : layer.modifiers) {
    if (!modifier_on(m, render)) {
      continue;
    }
    if (m.type == ModifierType::Boolean || (m.type == ModifierType::Bevel && m.bevel_amount > 0.0f) ||
        m.type == ModifierType::Resample || (modifier_is_deform(m.type) && m.deform_layer != 0))
    {
      return true;
    }
  }
  if (layer.type == LayerType::Vector && layer_bones_bend(doc, layer)) {
    const Layer *armature = layer_armature(doc, layer.id);
    return armature && !armature->bones.empty();
  }
  return false;
}

/* Moves a drawing's points and handles by `t`, and the edges an Envelope Deform drew its lines by. */
static void transform_drawing(VectorDrawing &drawing, const Transform2D &t)
{
  for (MeshPoint &p : drawing.points) {
    p.pos = t.apply(p.pos);
  }
  for (Shape &shape : drawing.shapes) {
    for (std::vector<float2> &ring : shape.line_edges) {
      for (float2 &p : ring) {
        p = t.apply(p);
      }
    }
  }
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      cp.handle_in = t.apply_vector(cp.handle_in);
      cp.handle_out = t.apply_vector(cp.handle_out);
    }
  }
}

/* A reference's drawing put where its original shows, `match` (reference_match_transform), its lines as much wider there. */
static void drawing_matched(VectorDrawing &drawing, const Transform2D &match)
{
  transform_drawing(drawing, match);
  const float by = match.scale();
  if (by > 1e-6f && std::isfinite(by) && std::fabs(by - 1.0f) > 1e-5f) {
    for (Shape &shape : drawing.shapes) {
      style_lengths_scale(shape.style, by);
    }
  }
}

/* Whether a Match Original reference can be drawn with where its original shows, not its points moved there: nothing bends or
 * joins them where the reference itself is. A bone that sizes or stretches the original does its lines and brushes the same then. */
static bool match_drawn_with(const Document &doc, const Layer &layer, const std::vector<GroupDeform> &around, bool render)
{
  return std::none_of(around.begin(), around.end(),
                      [&](const GroupDeform &g) { return layer_inside(doc, layer.id, g.group->id); }) &&
         std::none_of(layer.modifiers.begin(), layer.modifiers.end(),
                      [&](const Modifier &m) { return modifier_on(m, render) && m.type == ModifierType::Boolean; });
}

/* Resample, with From Bones: the new points weighted from the nearest bones of `layer`'s bone layer. */
static VectorDrawing subdivided(const Document &doc, const Layer &layer, VectorDrawing drawing, const Modifier &m,
                                bool render)
{
  std::vector<int> fresh;
  VectorDrawing out = drawing_subdivide_kept(layer.id, m.name, std::move(drawing), m, render, &fresh);
  Deformer d;
  if (m.subdiv_from_bones && !fresh.empty() && layer.type == LayerType::Vector && deformer_init(doc, layer, d)) {
    for (const int i : fresh) {
      out.points[size_t(i)].weights = automatic_weights(d, out.points[size_t(i)], {}, true);
    }
  }
  return out;
}

void layer_pose_drawing(const Document &doc, const Layer &layer, VectorDrawing &drawing)
{
  Deformer d;
  if (deformer_on(doc, layer, d)) {
    deform(d, drawing);
  }
}

/* Follow Deform: the whole drawing goes where the deform puts its point. What the bones have done stays; those that move
 * the shape as well count once, the shape's rest posed by them as for a group's deform. */
static void follow_deform_run(const Document &doc, const Layer &layer, const Modifier &m, VectorDrawing &drawing,
                              const VectorDrawing *before_bones, bool render)
{
  /* With a Limit Method only the points it takes in move, each by its share. */
  const std::vector<float> share = vector_deform_follow_share(doc, layer, m, drawing);
  const auto share_of = [&](size_t i) { return share.empty() ? 1.0f : share[i]; };
  Modifier run = m;
  const Layer *shape = layer_find(doc, m.deform_layer);
  const Layer *armature = shape ? layer_armature(doc, shape->id) : nullptr;
  run.deform_rest_posed = armature && !armature->bones.empty() && bones_carry(doc, layer, *armature);
  float2 carry;
  if (before_bones && !drawing.points.empty() && before_bones->points.size() == drawing.points.size()) {
    float shares = 0.0f;
    for (size_t i = 0; i < drawing.points.size(); i++) {
      carry = carry + (drawing.points[i].pos - before_bones->points[i].pos) * share_of(i);
      shares += share_of(i);
    }
    carry = shares > 0.0f ? carry / shares : float2();
  }
  const Transform2D move = vector_deform_follow(doc, layer, run, carry, render);
  if (share.empty()) {
    transform_drawing(drawing, move);
    return;
  }
  for (size_t i = 0; i < drawing.points.size(); i++) {
    MeshPoint &p = drawing.points[i];
    p.pos = p.pos + (move.apply(p.pos) - p.pos) * share[i];
  }
  for (Curve &curve : drawing.curves) {
    for (CurvePoint &cp : curve.points) {
      const float s = share[size_t(cp.point)];
      cp.handle_in = cp.handle_in + (move.apply_vector(cp.handle_in) - cp.handle_in) * s;
      cp.handle_out = cp.handle_out + (move.apply_vector(cp.handle_out) - cp.handle_out) * s;
    }
  }
}

/* What the groups around it make of the drawing as its own stack left it. Each runs as a copy of the group's modifier,
 * for this drawing: its automatic weights, and what it keeps apart from the other drawings' under its own name. */
static void group_deforms_run(const Document &doc, const Layer &layer, const std::vector<GroupDeform> &deforms,
                              VectorDrawing &drawing, bool render)
{
  const Layer *original = matched_original(doc, layer);
  for (const GroupDeform &g : deforms) {
    if (original && !layer_inside(doc, layer.id, g.group->id)) {
      /* A group its original is in and it isn't bends it as it does the original, where that is: moved aside, it was bent
       * by the shape left there. */
      const Transform2D match = reference_match_transform(doc, layer);
      if (std::fabs(match.a * match.d - match.b * match.c) > 1e-12f) {
        transform_drawing(drawing, match.inverted());
        group_deforms_run(doc, *original, {g}, drawing, render);
        transform_drawing(drawing, match);
      }
      continue;
    }
    Modifier run = *g.modifier;
    run.name = g.modifier->name + "@" + std::to_string(g.group->id);
    run.deform_from_group = g.group->id;
    const Layer *shape = layer_find(doc, run.deform_layer);
    const Layer *armature = shape ? layer_armature(doc, shape->id) : nullptr;
    run.deform_rest_posed = armature && !armature->bones.empty() && bones_carry(doc, layer, *armature);
    /* Its new points are marked by the group's modifier (Show Points). */
    const size_t had = drawing.points.size();
    vector_deform_apply(doc, layer, run, drawing, drawing, render);
    for (size_t k = had; k < drawing.points.size(); k++) {
      drawing.points[k].made_by = int(g.modifier - g.group->modifiers.data());
      drawing.points[k].made_by_layer = g.group->id;
    }
  }
}

std::vector<float2> layer_group_deform_points(const Document &doc, const Layer &layer, std::vector<float2> points)
{
  const std::vector<GroupDeform> around = group_deforms(doc, layer, false);
  if (around.empty()) {
    return points;
  }
  VectorDrawing drawing;
  drawing.points.resize(points.size());
  for (size_t i = 0; i < points.size(); i++) {
    drawing.points[i].pos = points[i];
  }
  group_deforms_run(doc, layer, around, drawing, false);
  for (size_t i = 0; i < points.size(); i++) {
    points[i] = drawing.points[i].pos;
  }
  return points;
}

/* How far a step is taken to see how something moves around a place: a small part of a mouth. */
static constexpr float STRETCH_STEP = 0.002f;

/* ResampleLeftOutScope's layer on this thread (0: none). */
static thread_local uint64_t g_resample_left_out = 0;

ResampleLeftOutScope::ResampleLeftOutScope(uint64_t layer) : was(g_resample_left_out)
{
  g_resample_left_out = layer;
}

ResampleLeftOutScope::~ResampleLeftOutScope()
{
  g_resample_left_out = was;
}

/* The turn and stretch between a place and where a step each way from it went. False when it collapses there, with
 * nothing to take a drag back through. */
static bool stretch_from_steps(float2 at, float2 step_x, float2 step_y, Transform2D &r)
{
  const float2 x = (step_x - at) / STRETCH_STEP, y = (step_y - at) / STRETCH_STEP;
  if (std::fabs(x.x * y.y - x.y * y.x) <= 1e-4f) {
    return false;
  }
  r.a = x.x;
  r.b = x.y;
  r.c = y.x;
  r.d = y.y;
  return true;
}

Transform2D layer_group_deform_at(const Document &doc, const Layer &layer, float2 at)
{
  const std::vector<float2> p = layer_group_deform_points(
      doc, layer, {at, at + float2(STRETCH_STEP, 0.0f), at + float2(0.0f, STRETCH_STEP)});
  Transform2D t;
  stretch_from_steps(p[0], p[1], p[2], t);
  const float2 moved = t.apply_vector(at);
  t.tx = p[0].x - moved.x;
  t.ty = p[0].y - moved.y;
  return t;
}

VectorDrawing layer_evaluated_drawing(const Document &doc, const Layer &layer, bool render, Transform2D *r_rigid)
{
  const Layer *rest = doc.rests(layer.id) ? layer_find(*doc.rest_from, layer.id) : nullptr;
  VectorDrawing drawing = rest ? stack_evaluated(*doc.rest_from, *rest, render, r_rigid, nullptr) :
                                 stack_evaluated(doc, layer, render, r_rigid, nullptr);
  /* A Joint Patch cuts a line along its curve: one an Envelope Deform bent by its edges has none to cut. */
  if (joint_patched(doc, layer, render)) {
    drawing_line_edges_drop(drawing);
  }
  return drawing;
}

VectorDrawing layer_evaluated_drawing_posed(const Document &doc, const Layer &layer, bool render, Transform2D *r_rigid)
{
  return stack_evaluated(doc, layer, render, r_rigid, nullptr);
}

std::vector<EvaluatedDrawing> layers_evaluated_drawings(const Document &doc, const std::vector<const Layer *> &layers,
                                                        bool render, int *r_threads)
{
  /* One pose of each bone layer and one index of the layers for them all, the index lent to each thread. (A drawing's
   * own work, shared out over the threads when it is worked out alone, is done on its thread here.) */
  const ArmaturePoseCacheScope poses;
  const LayerIndexScope layer_index(doc);
  const void *index = layer_index_current();
  const void *pose_cache = armature_pose_cache_current();
  std::vector<EvaluatedDrawing> out(layers.size());
  std::mutex mutex;
  std::set<std::thread::id> threads;
  parallel_for(layers.size(), 1, [&](size_t begin, size_t end) {
    const LayerIndexBorrow borrowed(index);
    const ArmaturePoseCacheBorrow borrowed_poses(pose_cache);
    for (size_t i = begin; i < end; i++) {
      out[i].drawing = layer_evaluated_drawing(doc, *layers[i], render, &out[i].rigid);
    }
    const std::lock_guard lock(mutex);
    threads.insert(std::this_thread::get_id());
  });
  if (r_threads) {
    *r_threads = int(threads.size());
  }
  return out;
}

/* What the whole stack does right around each of the drawing's own points, in `skins`: its points alone moved a small
 * step each way and worked out again, so bones, deforms and each point's weights between them all count. */
static void stack_stretches(const Document &doc, const Layer &layer, std::vector<Transform2D> &skins, size_t count)
{
  const auto stepped = [&](float2 shift, int kind) {
    const VectorDeformProbeScope kept(kind);
    return stack_evaluated(doc, layer, false, nullptr, &shift);
  };
  const VectorDrawing here = stepped({}, 1), x = stepped({STRETCH_STEP, 0.0f}, 2), y = stepped({0.0f, STRETCH_STEP}, 3);
  for (size_t i = 0; i < count && i < here.points.size() && i < x.points.size() && i < y.points.size(); i++) {
    stretch_from_steps(here.points[i].pos, x.points[i].pos, y.points[i].pos, skins[i]);
  }
}

/* The stack, on the layer's drawing. `probe`: on its points alone moved by that, with nothing to fit between them, and
 * without a Boolean's joining, so each is where the rest of the stack puts it whatever becomes of the outline. `places`:
 * with these after them, each a copy of its point. */
static VectorDrawing stack_evaluated(const Document &doc, const Layer &layer, bool render, Transform2D *r_rigid,
                                     const float2 *probe, const std::vector<StackPlace> *places)
{
  if (r_rigid) {
    *r_rigid = Transform2D();
  }
  const std::vector<GroupDeform> around = group_deforms(doc, layer, render);
  if (const Layer *original = matched_original(doc, layer)) {
    /* Match Original: shaped by the original's modifiers and posed by its bones, where it is. */
    VectorDrawing drawing = layer.drawing;
    if (probe) {
      drawing.curves.clear();
      drawing.shapes.clear();
      drawing_keys_drop(drawing);
      for (MeshPoint &p : drawing.points) {
        p.pos = p.pos + *probe;
      }
      for (const StackPlace &place : places ? *places : std::vector<StackPlace>()) {
        MeshPoint q = drawing.points[size_t(place.point)];
        q.pos = place.at + *probe;
        drawing.points.push_back(q);
      }
    }
    /* As the stack below keeps it: what a deform measures from. */
    VectorDrawing before_bones;
    bool bones_moved = false;
    const int bones_at = bones_place(doc, *original);
    for (size_t index = 0; index <= original->modifiers.size(); index++) {
      if (int(index) == bones_at) {
        drawing_line_edges_drop(drawing);
        Deformer d;
        if (deformer_init(doc, *original, d)) {
          before_bones = drawing;
          bones_moved = true;
          deform(d, drawing);
        }
      }
      if (index == original->modifiers.size()) {
        break;
      }
      const Modifier &m = original->modifiers[index];
      if (!modifier_on(m, render) || m.type == ModifierType::Armature) {
        continue;
      }
      /* Only a deform carries the edges an Envelope Deform above drew its lines by (vector_deform_apply). */
      if (m.type != ModifierType::Resample && !modifier_bends(m.type)) {
        drawing_line_edges_drop(drawing);
      }
      /* A gradient's points are its stops: nothing adds any (it would show nothing). */
      if (m.type == ModifierType::Bevel && !original->is_gradient()) {
        drawing = drawing_bevel(drawing, m);
      }
      else if (m.type == ModifierType::Resample && !original->is_gradient()) {
        drawing = subdivided(doc, *original, std::move(drawing), m, render);
      }
      else if (m.type == ModifierType::FollowDeform) {
        follow_deform_run(doc, *original, m, drawing, bones_moved ? &before_bones : nullptr, render);
      }
      else if (modifier_is_deform(m.type)) {
        vector_deform_apply(doc, *original, m, drawing, bones_moved ? before_bones : drawing, render);
      }
    }
    const Transform2D match = reference_match_transform(doc, layer);
    if (r_rigid && !probe && match_drawn_with(doc, layer, around, render)) {
      /* (The groups around its original alone bend it where that is.) */
      group_deforms_run(doc, *original, around, drawing, render);
      *r_rigid = match;
    }
    else {
      drawing_matched(drawing, match);
      group_deforms_run(doc, layer, around, drawing, render);
    }
    if (probe) {
      return drawing;
    }
    drawing_shape_tree_apply(drawing);
    /* Its own Merges still come last (an outline copy of a fill joining another layer's line). */
    for (const Modifier &m : layer.modifiers) {
      if (modifier_on(m, render) && m.type == ModifierType::Boolean) {
        merge_modifier_apply(doc, layer, m, drawing, render);
      }
    }
    merge_mark_taken(doc, layer, drawing, render);
    return drawing;
  }
  VectorDrawing drawing = layer_drawing(doc, layer);
  if (probe) {
    drawing.curves.clear();
    drawing.shapes.clear();
    drawing_keys_drop(drawing);
    for (MeshPoint &p : drawing.points) {
      p.pos = p.pos + *probe;
    }
    for (const StackPlace &place : places ? *places : std::vector<StackPlace>()) {
      MeshPoint q = drawing.points[size_t(place.point)];
      q.pos = place.at + *probe;
      drawing.points.push_back(q);
    }
  }
  /* The bones' move can be left out (for the caller to draw with) only when nothing else in the stack
   * works on where the points are. */
  const bool only_bones = around.empty() &&
                          std::all_of(layer.modifiers.begin(), layer.modifiers.end(), [&](const Modifier &m) {
                            return !modifier_on(m, render) || m.type == ModifierType::Armature;
                          });
  /* The drawing as it was before the bones moved it: what a deform modifier below them measures from (each
   * point's weight shares it between the deform and the bones). Kept only while a deform modifier follows. */
  VectorDrawing before_bones;
  bool bones_moved = false;
  const bool deforms = std::any_of(layer.modifiers.begin(), layer.modifiers.end(), [&](const Modifier &m) {
    return modifier_on(m, render) && modifier_is_deform(m.type);
  });
  const int bones_at = bones_place(doc, layer);
  for (size_t index = 0; index <= layer.modifiers.size(); index++) {
    if (int(index) == bones_at) {
      drawing_line_edges_drop(drawing);
      Deformer d;
      if (deformer_init(doc, layer, d)) {
        if (deforms) {
          before_bones = drawing;
          bones_moved = true;
        }
        deform(d, drawing, only_bones ? r_rigid : nullptr);
      }
    }
    if (index == layer.modifiers.size()) {
      break;
    }
    const Modifier &m = layer.modifiers[index];
    if (!modifier_on(m, render) || m.type == ModifierType::Armature) {
      continue;
    }
    /* Only a deform carries the edges an Envelope Deform above drew its lines by (vector_deform_apply). */
    if (m.type != ModifierType::Resample && !modifier_bends(m.type)) {
      drawing_line_edges_drop(drawing);
    }
    /* A modifier's new points come after the drawing's (Show Points marks them by it). */
    const size_t had = drawing.points.size();
    const auto mark_new = [&]() {
      for (size_t k = had; k < drawing.points.size(); k++) {
        drawing.points[k].made_by = int(index);
      }
    };
    /* A gradient's points are its stops: nothing adds any (it would show nothing). */
    if (m.type == ModifierType::Bevel && !layer.is_gradient()) {
      drawing = drawing_bevel(drawing, m);
    }
    else if (m.type == ModifierType::Resample && !layer.is_gradient()) {
      if (g_resample_left_out != layer.id) {
        drawing = subdivided(doc, layer, std::move(drawing), m, render);
      }
    }
    else if (m.type == ModifierType::FollowDeform) {
      follow_deform_run(doc, layer, m, drawing, bones_moved ? &before_bones : nullptr, render);
    }
    else if (modifier_is_deform(m.type)) {
      vector_deform_apply(doc, layer, m, drawing, bones_moved ? before_bones : drawing, render);
    }
    else if (m.type == ModifierType::Boolean && !probe) {
      /* At its place in the stack, top to bottom: it joins the drawing as the modifiers above leave it
       * (its handles as they finally are), and those below work on the joined outline. */
      merge_modifier_apply(doc, layer, m, drawing, render);
    }
    mark_new();
  }
  group_deforms_run(doc, layer, around, drawing, render);
  if (probe) {
    return drawing;
  }
  /* Sub shapes into their parents, on the drawing as it finally shows. */
  drawing_shape_tree_apply(drawing);
  /* Shapes another layer's Boolean draws as part of its outline don't draw here too. */
  merge_mark_taken(doc, layer, drawing, render);
  return drawing;
}

static VectorDrawing setup_drawing(const Document &doc, const Layer &layer, bool render, bool placed)
{
  if (layer.is_reference()) {
    /* As built on the setup frame; matched, with the original's Bevel and Resample and where it is: what the
     * stack shows on it, point for point (a cage bending by it reads its rest against that sample for sample). */
    VectorDrawing drawing = reference_build(doc, layer, true);
    if (const Layer *original = matched_original(doc, layer)) {
      for (const Modifier &m : original->modifiers) {
        if (modifier_on(m, render) && m.type == ModifierType::Bevel) {
          drawing = drawing_bevel(drawing, m);
        }
        else if (modifier_on(m, render) && m.type == ModifierType::Resample) {
          drawing = drawing_subdivide_kept(layer.id, m.name + "\tsetup", std::move(drawing), m, render);
        }
      }
      if (placed || !match_drawn_with(doc, layer, group_deforms(doc, layer, render), render)) {
        drawing_matched(drawing, reference_match_transform(doc, layer));
      }
      return drawing;
    }
    for (const Modifier &m : layer.modifiers) {
      if (modifier_on(m, render) && m.type == ModifierType::Bevel) {
        drawing = drawing_bevel(drawing, m);
      }
      else if (modifier_on(m, render) && m.type == ModifierType::Resample) {
        drawing = drawing_subdivide_kept(layer.id, m.name + "\tsetup", std::move(drawing), m, render);
      }
    }
    return drawing;
  }
  VectorDrawing drawing = drawing_setup_pose(layer_drawing(doc, layer));
  for (const Modifier &m : layer.modifiers) {
    if (modifier_on(m, render) && m.type == ModifierType::Bevel) {
      drawing = drawing_bevel(drawing, m);
    }
    else if (modifier_on(m, render) && m.type == ModifierType::Resample) {
      /* Kept: each deform bending by this layer's shape reads its setup on every update. */
      drawing = drawing_subdivide_kept(layer.id, m.name + "\tsetup", std::move(drawing), m, render);
    }
  }
  return drawing;
}

VectorDrawing layer_setup_drawing(const Document &doc, const Layer &layer, bool render)
{
  return setup_drawing(doc, layer, render, false);
}

VectorDrawing layer_setup_drawing_placed(const Document &doc, const Layer &layer, bool render)
{
  return setup_drawing(doc, layer, render, true);
}

/* Bent along a bone's or a chain's curve (Parent Bone Deform: Curve, its own or a group's above): a point's skin there
 * is a guess round where it was, as under a deform modifier. */
static bool layer_bone_curve_bent(const Document &doc, const Layer &layer)
{
  const Layer *armature = layer_bones_bend(doc, layer) ? layer_armature(doc, layer.id) : nullptr;
  if (!armature || armature->bones.empty()) {
    return false;
  }
  const Layer &by = layer_bone_binder(doc, layer);
  return !layer_curve_chain(*armature, by).empty();
}

bool layer_is_deformed(const Document &doc, const Layer &layer)
{
  return layer_has_group_deforms(doc, layer, false) || layer_bone_curve_bent(doc, layer) ||
         std::any_of(layer.modifiers.begin(), layer.modifiers.end(), [](const Modifier &m) {
           return m.show && modifier_is_deform(m.type) && m.deform_layer != 0;
         });
}

/* Whether what is edited on it is bent on: a Match Original reference's points (its Edit Points on) by its original's
 * deforms. */
static bool edited_deformed(const Document &doc, const Layer &layer)
{
  const Layer *original = matched_original(doc, layer);
  return original ? layer.reference.edit_points && (layer_is_deformed(doc, *original) || layer_is_deformed(doc, layer)) :
                    layer_is_deformed(doc, layer);
}

/* The layer's own points where the stack puts them. */
static VectorDrawing stack_points(const Document &doc, const Layer &layer)
{
  const VectorDeformProbeScope kept(1);
  const float2 here(0.0f, 0.0f);
  return stack_evaluated(doc, layer, false, nullptr, &here);
}

void layer_points_settle(const Document &doc, Layer &layer, const std::vector<PointTarget> &targets)
{
  /* Nothing bends on the setup frame. */
  if (doc.frame_current == 0 || targets.empty() || !edited_deformed(doc, layer)) {
    return;
  }
  /* The same steps at every update of a drag, none chosen over another, so a point changes smoothly with the mouse, each
   * by the stretch where it now is: that can change many times over on the way, at the side of a squeezed cell. Limited
   * to a dozen times the move, more than the worst squeeze wants: past a fold or the end of a line there is nowhere
   * nearer to go. */
  std::vector<float2> from(targets.size());
  for (size_t i = 0; i < targets.size(); i++) {
    from[i] = layer.drawing.points[size_t(targets[i].point)].pos;
  }
  /* The nearest each has shown to its target so far, and where it was stored then. */
  std::vector<float2> best(targets.size());
  std::vector<float> best_off(targets.size(), std::numeric_limits<float>::infinity());
  std::vector<bool> settled(targets.size(), false);
  /* After a step that showed farther off, a ring of places around the nearest yet is tried too, this far from it (halved
   * each time the ring finds nothing nearer). Where the deform folds back (outside a cage whose corner is bent past
   * straight) the stretch at a place points the wrong way past it, so every step goes farther off and halving back alone
   * leaves the point where it began, however far the mouse goes: the ring finds the way on, as near as the fold lets it. */
  std::vector<float> ring(targets.size());
  std::vector<bool> failed(targets.size(), false);
  /* Found on the ring: the next step goes on from there. */
  std::vector<bool> found(targets.size(), false);
  /* From a place that showed farther off, where one more step by the stretch there goes: well beside a bone widening along
   * its length a step can be right along the bone and far off across it, which the next puts right. Tried beside the step
   * taken back, and taken only when it is well nearer. */
  std::vector<std::optional<float2>> onward(targets.size());
  for (size_t i = 0; i < targets.size(); i++) {
    ring[i] = std::max(targets[i].moved, STRETCH_STEP);
  }
  constexpr int ring_count = 8;
  std::vector<StackPlace> places;
  std::vector<size_t> first(targets.size());
  /* A few steps settle most. Where the cell is squeezed more and more on the way each step only gets part of the way
   * there, or the ring has to grow small before it finds the way on, so there are 16, and more, four at a time, while any
   * point still gets a tenth nearer in four: a point held by a fold gets no nearer, and stops them. */
  constexpr int passes_most = 48;
  int passes = 16;
  std::vector<float> off_before = best_off;
  for (int pass = 0; pass < passes; pass++) {
    if (pass > 0 && pass % 4 == 3) {
      if (pass + 1 == passes && passes < passes_most) {
        for (size_t i = 0; i < targets.size(); i++) {
          if (!settled[i] && best_off[i] < 0.9f * off_before[i]) {
            passes += 4;
            break;
          }
        }
      }
      off_before = best_off;
    }
    places.clear();
    for (size_t i = 0; i < targets.size(); i++) {
      if (settled[i]) {
        continue;
      }
      const PointTarget &t = targets[i];
      const float2 at = layer.drawing.points[size_t(t.point)].pos;
      first[i] = places.size();
      /* The first time, where it was before the move too. */
      for (const float2 p : {at, pass == 0 && t.has_from ? t.from : at}) {
        places.push_back({t.point, p});
        places.push_back({t.point, p + float2(STRETCH_STEP, 0.0f)});
        places.push_back({t.point, p + float2(0.0f, STRETCH_STEP)});
      }
      if (failed[i]) {
        for (int k = 0; k < ring_count; k++) {
          const float a = float(k) * (2.0f * PI / float(ring_count));
          places.push_back({t.point, best[i] + float2(std::cos(a), std::sin(a)) * ring[i]});
        }
      }
      if (onward[i]) {
        places.push_back({t.point, *onward[i]});
      }
    }
    const std::vector<float2> shown = layer_places_shown(doc, layer, places);
    bool done = true;
    for (size_t i = 0; i < targets.size(); i++) {
      const PointTarget &t = targets[i];
      if (settled[i]) {
        continue;
      }
      float2 &stored = layer.drawing.points[size_t(t.point)].pos;
      const size_t base = first[i];
      size_t at = base;
      if (pass == 0 && t.has_from && length(t.at - shown[base + 3]) < length(t.at - shown[base])) {
        /* The move's own skin sent it somewhere showing farther off than where it began. */
        stored = t.from;
        from[i] = t.from;
        at = base + 3;
      }
      const float2 off = t.at - shown[at];
      const bool ringed = failed[i];
      failed[i] = false;
      const bool reach = t.has_from && t.reach > 0.0f;
      const float2 origin = reach ? t.from : from[i];
      const float most = reach ? t.reach : t.moved * 12.0f;
      /* A step from there back through the stretch there, damped (Levenberg's): where the deform squashes the place nearly
       * flat the plain inverse would go far for little, and the stretch says nothing true that far away. */
      const auto stepped = [&] {
        const float2 x = (shown[at + 1] - shown[at]) / STRETCH_STEP, y = (shown[at + 2] - shown[at]) / STRETCH_STEP;
        const float xx = dot(x, x), xy = dot(x, y), yy = dot(y, y);
        const float big = 0.5f * (xx + yy) + std::sqrt(0.25f * (xx - yy) * (xx - yy) + xy * xy);
        const float damp = big * 0.0025f;
        const float m00 = xx + damp, m11 = yy + damp, det = m00 * m11 - xy * xy;
        float2 step;
        if (det > 1e-20f && big > 1e-12f) {
          const float gx = dot(x, off), gy = dot(y, off);
          step = float2((m11 * gx - xy * gy) / det, (m00 * gy - xy * gx) / det);
        }
        else {
          step = t.unskin.apply_vector(off);
        }
        const float2 next = stored + step;
        const float went = length(next - origin);
        return went > most && went > 0.0f ? origin + (next - origin) * (most / went) : next;
      };
      const size_t onward_at = base + 6 + (ringed ? size_t(ring_count) : 0);
      const bool on = onward[i] && length(t.at - shown[onward_at]) < 0.8f * std::min(best_off[i], length(off));
      onward[i].reset();
      if (on) {
        stored = best[i] = places[onward_at].at;
        best_off[i] = length(t.at - shown[onward_at]);
        found[i] = true;
        done = false;
        continue;
      }
      const bool there = found[i];
      found[i] = false;
      if (length(off) >= best_off[i] && !there) {
        size_t nearest = 0;
        float nearest_off = best_off[i];
        for (size_t k = 0; ringed && k < size_t(ring_count); k++) {
          const size_t p = base + 6 + k;
          const float o = length(t.at - shown[p]);
          if (o < nearest_off && length(places[p].at - origin) <= most) {
            nearest = p;
            nearest_off = o;
          }
        }
        if (nearest != 0) {
          /* Nearer on the ring: on from there, by the stretch there. */
          best[i] = places[nearest].at;
          best_off[i] = nearest_off;
          stored = best[i];
          found[i] = true;
          if (nearest_off <= std::max(1e-6f, 1e-5f * length(t.at))) {
            settled[i] = true;
            continue;
          }
          done = false;
          continue;
        }
        /* Farther off than before: halfway back to the nearest place yet (at the last pass, that place), and the ring
         * tried round it, smaller each time it found nothing. */
        if (ringed) {
          ring[i] *= 0.5f;
        }
        failed[i] = true;
        if (length(off) > best_off[i]) {
          onward[i] = stepped();
        }
        stored = pass + 1 < passes ? best[i] + (stored - best[i]) * 0.5f : best[i];
        done = false;
        continue;
      }
      best[i] = stored;
      best_off[i] = length(off);
      if (length(off) <= std::max(1e-6f, 1e-5f * length(t.at)) || pass + 1 == passes) {
        settled[i] = true;
        continue;
      }
      done = false;
      stored = stepped();
    }
    if (done) {
      break;
    }
  }
  /* Left where it showed nearest (a step never measured is not taken). */
  for (size_t i = 0; i < targets.size(); i++) {
    if (std::isfinite(best_off[i])) {
      layer.drawing.points[size_t(targets[i].point)].pos = best[i];
    }
  }
}

std::vector<float2> layer_places_shown(const Document &doc, const Layer &layer, const std::vector<StackPlace> &places)
{
  const VectorDeformProbeScope kept(4);
  const float2 here(0.0f, 0.0f);
  const size_t count = layer_drawing(doc, layer).points.size();
  const VectorDrawing shown = stack_evaluated(doc, layer, false, nullptr, &here, &places);
  std::vector<float2> r(places.size());
  for (size_t i = 0; i < places.size(); i++) {
    r[i] = count + i < shown.points.size() ? shown.points[count + i].pos : places[i].at;
  }
  return r;
}

bool layer_bone_move(const Document &doc, const Layer &layer, Transform2D &r_move, bool *r_rigid)
{
  if (doc.placed_from) {
    const Layer *there = layer_find(*doc.placed_from, layer.id);
    return there && layer_bone_move(*doc.placed_from, *there, r_move, r_rigid);
  }
  if (doc.frame_current == 0 || !layer.has_drawing()) {
    return false;
  }
  Deformer d;
  if (!deformer_on(doc, layer, d) || d.whole_bone == 0 || !d.curve_now.points.empty() ||
      std::any_of(layer.modifiers.begin(), layer.modifiers.end(),
                  [](const Modifier &m) { return m.show && m.type != ModifierType::Armature; }) ||
      !group_deforms(doc, layer, false).empty())
  {
    return false;
  }
  const BonePose *bone = bone_pose_find(d.poses, d.whole_bone);
  if (!bone) {
    return false;
  }
  r_move = d.from_armature * bone->skin * d.to_armature;
  if (Transform2D as; r_rigid) {
    *r_rigid = skins_rigid({r_move}, as);
  }
  /* (Squashed flat, nothing shows where a line rests.) */
  return std::fabs(r_move.a * r_move.d - r_move.b * r_move.c) > 1e-6f;
}

bool layer_mirror_shown_line_to(const Document &doc, const Layer &layer, Transform2D &r_to)
{
  if (!layer_mirror_line_to(doc, layer, r_to)) {
    return false;
  }
  if (Transform2D from; layer_bone_move(doc, layer, from)) {
    r_to = r_to * from.inverted();
  }
  const Layer *partner = layer_mirror_partner(const_cast<Document &>(doc), layer.id);
  const Layer &onto = partner ? *partner : layer;
  if (Transform2D there; layer_bone_move(doc, onto, there)) {
    /* The other side's bone moves its own space. */
    const Transform2D across = partner ? layer_world_transform(doc, layer.id).inverted() * layer_world_transform(doc, onto.id)
                                       : Transform2D();
    r_to = across * there * across.inverted() * r_to;
  }
  return true;
}

const Layer *layer_mirror_shown_onto(const Document &doc, const Layer &layer, Transform2D &r_to)
{
  Transform2D to;
  const Layer *partner = layer_mirror_partner(const_cast<Document &>(doc), layer.id);
  if (!partner || !layer_mirror_shown_line_to(doc, layer, to)) {
    return nullptr;
  }
  r_to = layer_world_transform(doc, partner->id).inverted() * layer_world_transform(doc, layer.id) * to;
  return partner;
}

Transform2D layer_place_unskin(const Document &doc, const Layer &layer, const StackPlace &place)
{
  const std::vector<float2> p = layer_places_shown(doc, layer,
                                                   {place,
                                                    {place.point, place.at + float2(STRETCH_STEP, 0.0f)},
                                                    {place.point, place.at + float2(0.0f, STRETCH_STEP)}});
  Transform2D t;
  stretch_from_steps(p[0], p[1], p[2], t);
  return t.inverted();
}

bool layer_handles_fitted(const Document &doc, const Layer &layer)
{
  const auto fits = [](const Modifier &m) { return modifier_is_deform(m.type) && m.deform_resample_self; };
  if (doc.frame_current == 0) {
    return false;
  }
  const std::vector<GroupDeform> around = group_deforms(doc, layer, false);
  return std::any_of(around.begin(), around.end(), [&](const GroupDeform &g) { return fits(*g.modifier); }) ||
         std::any_of(layer.modifiers.begin(), layer.modifiers.end(), [&](const Modifier &m) {
           return m.show && m.deform_layer != 0 && fits(m);
         });
}

/* Each target's handle as the viewport shows and drags it, relative to its point as shown (`r_points`: where that is):
 * bent at its own point, less the length the edit wire fitted it to (CurvePoint::wire_fit_in), the layer's own Resample
 * left out (its points between would leave no such handle). Empty where none compares (a Bevel's points). */
static std::vector<std::optional<float2>> handles_shown_bent(const Document &doc, const Layer &layer,
                                                             const std::vector<HandleTarget> &targets,
                                                             std::vector<float2> *r_points = nullptr)
{
  const ResampleLeftOutScope own(layer.id);
  const VectorDeformWireScope wire;
  const VectorDrawing shown = layer_evaluated_drawing(doc, layer, false);
  const VectorDrawing &stored = layer.drawing;
  std::vector<std::optional<float2>> r(targets.size());
  for (size_t i = 0; i < targets.size(); i++) {
    const HandleTarget &t = targets[i];
    const size_t c = size_t(t.curve), k = size_t(t.index);
    if (c >= shown.curves.size() || shown.curves[c].points.size() != stored.curves[c].points.size()) {
      continue;
    }
    const CurvePoint &cp = shown.curves[c].points[k];
    r[i] = curve_handle(shown, shown.curves[c], t.index, t.in) - (t.in ? cp.wire_fit_in : cp.wire_fit_out) -
           shown.points[size_t(cp.point)].pos;
    if (r_points) {
      r_points->resize(targets.size());
      (*r_points)[i] = shown.points[size_t(cp.point)].pos;
    }
  }
  return r;
}

/* layer_handles_settle through a deform that bends each handle at its own point. A deform bends a handle by where it
 * points, and at a cage's corner (or wherever the deform isn't smooth) differently each way, so the point's one
 * stretch can't say how a stored handle shows: a small move on screen there could turn and stretch the stored handle
 * far, and the line with it. Bent at its point, a handle shows in proportion to its length, so each step finds its
 * way by how the shown handle turns as the stored one is turned a little, and its length by how much shorter or longer
 * it shows than it is to: a few steps put the end where it is dragged, the stored handle turned and stretched no more
 * than that takes. */
static void handles_settle_bent(const Document &doc, Layer &layer, const std::vector<HandleTarget> &targets)
{
  VectorDrawing &drawing = layer.drawing;
  constexpr float NUDGE = 0.05f;
  const auto stored_of = [&](const HandleTarget &t) {
    const Curve &curve = drawing.curves[size_t(t.curve)];
    const float2 at = drawing.points[size_t(curve.points[size_t(t.index)].point)].pos;
    return std::make_pair(at, curve_handle(drawing, curve, t.index, t.in) - at);
  };
  for (int pass = 0; pass < 5; pass++) {
    /* Where each is to show, relative to its point as shown. */
    std::vector<float2> points;
    const std::vector<std::optional<float2>> now = handles_shown_bent(doc, layer, targets, &points);
    std::vector<float2> to(targets.size());
    for (size_t i = 0; i < targets.size(); i++) {
      if (now[i]) {
        to[i] = targets[i].at - points[i];
      }
    }
    bool settled = true;
    for (size_t i = 0; i < targets.size(); i++) {
      if (now[i] && length(*now[i] - to[i]) > 1e-6f * std::max(length(to[i]), 1e-3f)) {
        settled = false;
      }
    }
    if (settled) {
      return;
    }
    /* How each shown handle turns as its stored one turns a little. */
    const std::vector<Curve> kept = drawing.curves;
    for (size_t i = 0; i < targets.size(); i++) {
      const HandleTarget &t = targets[i];
      const auto [at, h] = stored_of(t);
      if (now[i] && length(h) > 1e-9f) {
        curve_point_move_handle(drawing, drawing.curves[size_t(t.curve)], t.index, t.in, at + rotate(h, NUDGE),
                                t.keep_other);
      }
    }
    const std::vector<std::optional<float2>> turned = handles_shown_bent(doc, layer, targets);
    drawing.curves = kept;
    const auto angle_of = [](float2 v) { return std::atan2(v.y, v.x); };
    const auto wrapped = [](float a) { return std::atan2(std::sin(a), std::cos(a)); };
    const auto rate_of = [&](const std::vector<std::optional<float2>> &nudged, size_t i, float by) {
      return wrapped(angle_of(*nudged[i]) - angle_of(*now[i])) / by;
    };
    /* One that turned the other way, turned a little back too: over all the way round, or only at a corner of a deform. */
    std::vector<std::optional<float2>> back;
    for (size_t i = 0; i < targets.size() && back.empty(); i++) {
      if (now[i] && turned[i] && rate_of(turned, i, NUDGE) < -0.1f) {
        for (const HandleTarget &t : targets) {
          const auto [at, h] = stored_of(t);
          if (length(h) > 1e-9f) {
            curve_point_move_handle(drawing, drawing.curves[size_t(t.curve)], t.index, t.in, at + rotate(h, -NUDGE), t.keep_other);
          }
        }
        back = handles_shown_bent(doc, layer, targets);
        drawing.curves = kept;
      }
    }
    for (size_t i = 0; i < targets.size(); i++) {
      const HandleTarget &t = targets[i];
      const auto [at, h] = stored_of(t);
      Curve &curve = drawing.curves[size_t(t.curve)];
      if (!now[i]) {
        continue;
      }
      const float shown_len = length(*now[i]), want_len = length(to[i]);
      if (length(h) <= 1e-9f || shown_len <= 1e-9f || !turned[i] || length(*turned[i]) <= 1e-9f) {
        /* Nothing to turn: the point's stretch says where. */
        curve_point_move_handle(drawing, curve, t.index, t.in, at + h + t.unskin.apply_vector(to[i] - *now[i]),
                                t.keep_other);
        continue;
      }
      /* A deform keeps the way round, so the shown handle turns the way the stored one does (the other way along a bone
       * turned over): by how much, measured. */
      const float measured = rate_of(turned, i, NUDGE);
      const bool over = measured < -0.1f && i < back.size() && back[i] &&
                        std::fabs(rate_of(back, i, -NUDGE) - measured) < 0.25f * std::fabs(measured);
      const float rate = over ? std::max(measured, -10.0f) : std::clamp(measured, 0.1f, 10.0f);
      const float turn = std::clamp(wrapped(angle_of(to[i]) - angle_of(*now[i])) / rate, -1.0f, 1.0f);
      const float grow = std::clamp(want_len / shown_len, 0.25f, 4.0f);
      curve_point_move_handle(drawing, curve, t.index, t.in, at + rotate(h, turn) * grow, t.keep_other);
    }
  }
}

std::vector<SegmentShown> layer_segments_shown(const Document &doc, Layer &layer)
{
  /* Without its shapes, so nothing joins or cuts the outlines (Boolean, sub shapes): the curves alone. */
  std::vector<Shape> shapes;
  std::swap(shapes, layer.drawing.shapes);
  const VectorDrawing shown = layer_evaluated_drawing(doc, layer, false);
  std::swap(shapes, layer.drawing.shapes);
  constexpr int steps = 12, places = 9;
  std::vector<SegmentShown> r;
  const std::vector<Curve> &curves = layer.drawing.curves;
  for (size_t c = 0; c < curves.size() && c < shown.curves.size(); c++) {
    const Curve &stored = curves[c], &curve = shown.curves[c];
    const int n = int(stored.points.size()), m = int(curve.points.size());
    /* Where each stored point is in the curve shown: in the same order, with what the stack added between them. */
    std::vector<int> at;
    for (int j = 0; j < m && int(at.size()) < n; j++) {
      if (curve.points[size_t(j)].point == stored.points[at.size()].point) {
        at.push_back(j);
      }
    }
    if (n < 2 || int(at.size()) < n || curve.closed != stored.closed) {
      continue;
    }
    for (int k = 0; k < (stored.closed ? n : n - 1); k++) {
      const int from = at[size_t(k)], to = k + 1 < n ? at[size_t(k + 1)] : at[0] + m;
      std::vector<float2> line;
      std::vector<float> along;
      for (int j = from; j < to; j++) {
        const int a = j % m, b = (j + 1) % m;
        const float2 p0 = shown.points[size_t(curve.points[size_t(a)].point)].pos;
        const float2 p3 = shown.points[size_t(curve.points[size_t(b)].point)].pos;
        const float2 p1 = curve_handle(shown, curve, a, false), p2 = curve_handle(shown, curve, b, true);
        for (int i = line.empty() ? 0 : 1; i <= steps; i++) {
          const float t = float(i) / float(steps), u = 1.0f - t;
          const float2 p = p0 * (u * u * u) + p1 * (3.0f * u * u * t) + p2 * (3.0f * u * t * t) + p3 * (t * t * t);
          along.push_back(line.empty() ? 0.0f : along.back() + length(p - line.back()));
          line.push_back(p);
        }
      }
      SegmentShown segment;
      segment.curve = int(c);
      segment.index = k;
      segment.length = along.back();
      size_t i = 0;
      for (int q = 1; q <= places; q++) {
        const float want = along.back() * float(q) / float(places + 1);
        while (i + 2 < along.size() && along[i + 1] < want) {
          i++;
        }
        const float part = along[i + 1] - along[i];
        segment.at.push_back(line[i] + (line[i + 1] - line[i]) * (part > 0.0f ? (want - along[i]) / part : 0.0f));
      }
      r.push_back(std::move(segment));
    }
  }
  return r;
}

/* layer_segments_settle for the segments off by more than `fine` of their length. `turn`: at smooth points too, handles
 * may turn. */
static void segments_fit(const Document &doc, Layer &layer, const std::vector<SegmentShown> &targets, float fine, bool turn)
{
  VectorDrawing &drawing = layer.drawing;
  /* A segment's handles, and the ways they may move: along itself (`ways` 1), or both ways. */
  struct Handle {
    float2 *stored = nullptr;
    float2 way;
    int ways = 0;
    float2 start;
  };
  struct Fit {
    const SegmentShown *to = nullptr;
    Handle handles[2];
    /* What a small move of each of the four values does to the places. */
    std::vector<float2> by[4];
    float x[4] = {}, best_x[4] = {};
    std::vector<float2> off;
    float error = std::numeric_limits<float>::infinity();
    float chord = 0.0f;
    bool on = false;
  };
  std::vector<Fit> fits;
  for (const SegmentShown &t : targets) {
    if (t.curve < 0 || t.curve >= int(drawing.curves.size()) || t.length <= 1e-6f) {
      continue;
    }
    Curve &curve = drawing.curves[size_t(t.curve)];
    const int n = int(curve.points.size());
    if (t.index < 0 || t.index >= (curve.closed ? n : n - 1)) {
      continue;
    }
    const auto handle_of = [&](int k, bool in) {
      Handle h;
      CurvePoint &cp = curve.points[size_t(k)];
      if (!cp.handles_set) {
        return h;
      }
      h.stored = in ? &cp.handle_in : &cp.handle_out;
      h.start = *h.stored;
      const float2 other = in ? cp.handle_out : cp.handle_in;
      const float mine = length(h.start), theirs = length(other);
      const bool end = !curve.closed && (k == 0 || k == n - 1);
      const bool smooth = !end && mine > 1e-7f && theirs > 1e-7f && dot(h.start, other) < -0.998f * mine * theirs;
      h.ways = !turn && (smooth || (cp.aligned && !end)) ? (mine > 1e-7f ? 1 : 0) : 2;
      h.way = mine > 1e-7f ? h.start / mine : float2(1.0f, 0.0f);
      return h;
    };
    Fit fit;
    fit.to = &t;
    fit.handles[0] = handle_of(t.index, false);
    fit.handles[1] = handle_of((t.index + 1) % n, true);
    fit.chord = length(drawing.points[size_t(curve.points[size_t((t.index + 1) % n)].point)].pos -
                       drawing.points[size_t(curve.points[size_t(t.index)].point)].pos);
    if (fit.handles[0].stored && fit.handles[1].stored && fit.chord > 1e-6f) {
      fits.push_back(std::move(fit));
    }
  }
  const auto place = [](Fit &fit, const float x[4]) {
    for (int h = 0; h < 2; h++) {
      Handle &handle = fit.handles[h];
      const float2 way = handle.way;
      const float a = x[h * 2], b = handle.ways == 2 ? x[h * 2 + 1] : 0.0f;
      *handle.stored = handle.ways == 0 ? handle.start : handle.start + way * a + float2(-way.y, way.x) * b;
    }
  };
  /* Where the places are off (across the line counts whole, along it little: the line is the same line). */
  const auto measured = [&](std::vector<std::vector<float2>> &r_at) {
    const std::vector<SegmentShown> now = layer_segments_shown(doc, layer);
    std::map<std::pair<int, int>, const SegmentShown *> by;
    for (const SegmentShown &s : now) {
      by[{s.curve, s.index}] = &s;
    }
    r_at.assign(fits.size(), {});
    for (size_t f = 0; f < fits.size(); f++) {
      const std::vector<float2> &to = fits[f].to->at;
      const auto it = by.find({fits[f].to->curve, fits[f].to->index});
      if (it == by.end() || it->second->at.size() != to.size() || to.size() < 3) {
        continue;
      }
      for (size_t i = 0; i < to.size(); i++) {
        const float2 d = to[std::min(i + 1, to.size() - 1)] - to[i == 0 ? 0 : i - 1];
        const float len = length(d);
        const float2 along = len > 1e-9f ? d / len : float2(1.0f, 0.0f), off = it->second->at[i] - to[i];
        r_at[f].push_back({dot(off, along) * 0.2f, dot(off, float2(-along.y, along.x))});
      }
    }
  };
  const auto error_of = [](const std::vector<float2> &off) {
    float e = 0.0f;
    for (const float2 &o : off) {
      e += dot(o, o);
    }
    return e;
  };
  std::vector<std::vector<float2>> now;
  measured(now);
  bool any = false;
  for (size_t f = 0; f < fits.size(); f++) {
    Fit &fit = fits[f];
    fit.off = now[f];
    fit.error = error_of(fit.off);
    const float most = fit.to->length * fine;
    fit.on = !fit.off.empty() && fit.error > most * most * float(fit.off.size());
    any = any || fit.on;
  }
  if (!any) {
    return;
  }
  /* A segment is changed by its own handles alone, so one try moves a value of every segment at once. */
  for (int v = 0; v < 4; v++) {
    for (Fit &fit : fits) {
      if (fit.on && v % 2 < fit.handles[v / 2].ways) {
        float x[4] = {};
        x[v] = fit.chord * 0.02f;
        place(fit, x);
      }
    }
    measured(now);
    for (size_t f = 0; f < fits.size(); f++) {
      Fit &fit = fits[f];
      if (fit.on && v % 2 < fit.handles[v / 2].ways && now[f].size() == fit.off.size()) {
        for (size_t i = 0; i < fit.off.size(); i++) {
          fit.by[v].push_back((now[f][i] - fit.off[i]) / (fit.chord * 0.02f));
        }
      }
      place(fit, fit.best_x);
    }
  }
  /* The best move by those (least squares, damped), from the nearest place yet; one that ends farther off is tried
   * again at half its size. */
  std::vector<float> share(fits.size(), 1.0f);
  for (int pass = 0; pass < 6; pass++) {
    for (size_t f = 0; f < fits.size(); f++) {
      Fit &fit = fits[f];
      if (!fit.on) {
        continue;
      }
      double m[4][5] = {};
      double most = 0.0;
      for (int a = 0; a < 4; a++) {
        for (size_t i = 0; i < fit.by[a].size(); i++) {
          for (int b = 0; b < 4; b++) {
            m[a][b] += fit.by[b].empty() ? 0.0 : double(dot(fit.by[a][i], fit.by[b][i]));
          }
          m[a][4] -= double(dot(fit.by[a][i], fit.off[i]));
        }
        most = std::max(most, m[a][a]);
      }
      for (int a = 0; a < 4; a++) {
        m[a][a] += most * 1e-3 + 1e-12;
      }
      for (int a = 0; a < 4; a++) {
        /* (Positive definite: no row needs swapping.) */
        for (int b = 0; b < 4; b++) {
          const double k = b == a ? 0.0 : m[b][a] / m[a][a];
          for (int i = a; b != a && i < 5; i++) {
            m[b][i] -= k * m[a][i];
          }
        }
      }
      for (int a = 0; a < 4; a++) {
        const float step = std::clamp(float(m[a][4] / m[a][a]), -0.3f * fit.chord, 0.3f * fit.chord);
        fit.x[a] = fit.best_x[a] + step * share[f];
        const Handle &h = fit.handles[a / 2];
        if (a % 2 == 0 && h.ways == 1) {
          /* Never turned round, nor shortened to nothing. */
          fit.x[a] = std::max(fit.x[a], -0.9f * length(h.start));
        }
      }
      place(fit, fit.x);
    }
    measured(now);
    any = false;
    for (size_t f = 0; f < fits.size(); f++) {
      Fit &fit = fits[f];
      if (!fit.on) {
        continue;
      }
      const float error = now[f].size() == fit.off.size() ? error_of(now[f]) : std::numeric_limits<float>::infinity();
      if (error < fit.error) {
        /* Done once a step hardly helps. */
        fit.on = error < 0.9f * fit.error;
        fit.error = error;
        fit.off = now[f];
        std::copy(std::begin(fit.x), std::end(fit.x), std::begin(fit.best_x));
      }
      else {
        share[f] *= 0.5f;
      }
      any = any || fit.on;
      place(fit, fit.best_x);
    }
    if (!any) {
      break;
    }
  }
}

void layer_segments_settle(const Document &doc, Layer &layer, const std::vector<SegmentShown> &targets)
{
  if (doc.frame_current == 0 || targets.empty() || !edited_deformed(doc, layer)) {
    return;
  }
  /* (Off by less than a two thousandth of its length shows nowhere.) */
  segments_fit(doc, layer, targets, 5e-4f, false);
  /* Where the deform bends sharply by a smooth point (a cell's edge, a squeezed fold) its line shows smooth only by
   * handles turned a little out of line. */
  segments_fit(doc, layer, targets, 1e-3f, true);
}

void layer_handles_settle(const Document &doc, Layer &layer, const std::vector<HandleTarget> &targets)
{
  if (doc.frame_current == 0 || targets.empty() || !edited_deformed(doc, layer)) {
    return;
  }
  if (!layer_handles_fitted(doc, layer)) {
    handles_settle_bent(doc, layer, targets);
    return;
  }
  VectorDrawing &drawing = layer.drawing;
  /* The end goes through the deform as a place of its own. The same few steps for every update of a drag, none chosen
   * over another, so the handle changes smoothly with the mouse: the best of several tries could differ from one update
   * to the next by a long way. Adding at most twice the move: where a handle shows far shorter than it is stored, a
   * small difference on screen is a long way stored, and chasing it would fling the handle about. */
  std::vector<float2> from(targets.size());
  std::vector<bool> started(targets.size(), false);
  for (int pass = 0; pass < 6; pass++) {
    std::vector<StackPlace> ends;
    for (const HandleTarget &t : targets) {
      const Curve &curve = drawing.curves[size_t(t.curve)];
      ends.push_back({curve.points[size_t(t.index)].point, curve_handle(drawing, curve, t.index, t.in)});
    }
    const std::vector<float2> placed = layer_places_shown(doc, layer, ends);
    for (size_t i = 0; i < targets.size(); i++) {
      const HandleTarget &t = targets[i];
      Curve &curve = drawing.curves[size_t(t.curve)];
      const float2 stored = curve_handle(drawing, curve, t.index, t.in);
      /* By the stretch where the end now is: it can change sharply on the way, at a squeezed cell's side. */
      const float2 off = layer_place_unskin(doc, layer, ends[i]).apply_vector(t.at - placed[i]);
      if (!started[i]) {
        started[i] = true;
        from[i] = stored;
      }
      float2 next = stored + off;
      const float went = length(next - from[i]), most = t.moved * 2.0f;
      if (went > most && went > 0.0f) {
        next = from[i] + (next - from[i]) * (most / went);
      }
      curve_point_move_handle(drawing, curve, t.index, t.in, next, t.keep_other);
    }
  }
}

static std::vector<Transform2D> layer_point_skins_bones(const Document &doc, const Layer &layer);

std::vector<Transform2D> layer_point_skins(const Document &doc, const Layer &layer)
{
  std::vector<Transform2D> skins = layer_point_skins_bones(doc, layer);
  const bool grouped = layer_has_group_deforms(doc, layer, false);
  /* On to where the deforms show it. */
  const auto onto_shown = [&](const VectorDrawing &stored) {
    const size_t count = std::min(skins.size(), stored.points.size());
    const VectorDrawing shown = stack_points(doc, layer);
    for (size_t i = 0; i < count && i < shown.points.size(); i++) {
      skins[i] = Transform2D::translate(shown.points[i].pos - skins[i].apply(stored.points[i].pos)) * skins[i];
    }
  };
  if (const Layer *original = matched_original(doc, layer)) {
    const bool deformed = layer_is_deformed(doc, *original);
    if (deformed && doc.frame_current != 0) {
      stack_stretches(doc, layer, skins, std::min(skins.size(), layer.drawing.points.size()));
    }
    if (grouped || deformed) {
      onto_shown(layer.drawing);
    }
    return skins;
  }
  const VectorDrawing &drawing = layer_drawing(doc, layer);
  /* Bent by a deform modifier: on to where it shows. */
  if (layer.type == LayerType::Vector && layer_is_deformed(doc, layer)) {
    /* Turned and stretched as they do there, so a drag lands under the cursor. (Nothing bends on the setup frame.) */
    if (doc.frame_current != 0) {
      stack_stretches(doc, layer, skins, std::min(skins.size(), drawing.points.size()));
    }
    onto_shown(drawing);
  }
  return skins;
}

/* What the bones alone make of each point. */
static std::vector<Transform2D> layer_point_skins_bones(const Document &doc, const Layer &layer)
{
  const VectorDrawing &drawing = layer_drawing(doc, layer);
  std::vector<Transform2D> skins(drawing.points.size());
  if (const Layer *original = matched_original(doc, layer)) {
    /* Match Original: posed by the original's bones, then put where the original is. */
    const Transform2D match = reference_match_transform(doc, layer);
    Deformer d;
    const bool posed = deformer_on(doc, *original, d);
    for (size_t i = 0; i < drawing.points.size(); i++) {
      skins[i] = posed ? match * point_skin(d, drawing.points[i]) : match;
    }
    return skins;
  }
  Deformer d;
  if (deformer_on(doc, layer, d)) {
    for (size_t i = 0; i < drawing.points.size(); i++) {
      skins[i] = point_skin(d, drawing.points[i]);
    }
  }
  return skins;
}

float2 layer_point_shown(const Document &doc, const Layer &layer, const size_t i)
{
  const float2 stored = layer.drawing.points[i].pos;
  const VectorDrawing &drawing = layer_drawing(doc, layer);
  if (!matched_original(doc, layer) && i < drawing.points.size()) {
    if (!(layer.type == LayerType::Vector && layer_is_deformed(doc, layer))) {
      return layer_point_skins_bones_some(doc, layer, {int(i)})[0].apply(stored);
    }
    /* Bent by a deform: its skin takes it on to where the deforms show it (as layer_point_skins' onto_shown). */
    if (drawing.points[i].pos == stored) {
      const VectorDrawing shown = stack_points(doc, layer);
      if (i < shown.points.size()) {
        return shown.points[i].pos;
      }
    }
  }
  const std::vector<Transform2D> skins = layer_point_skins(doc, layer);
  return i < skins.size() ? skins[i].apply(stored) : stored;
}

std::vector<Transform2D> layer_point_skins_bones_some(const Document &doc, const Layer &layer,
                                                     const std::vector<int> &points)
{
  std::vector<Transform2D> skins(points.size());
  if (matched_original(doc, layer)) {
    const std::vector<Transform2D> all = layer_point_skins_bones(doc, layer);
    for (size_t k = 0; k < points.size(); k++) {
      skins[k] = size_t(points[k]) < all.size() ? all[size_t(points[k])] : Transform2D();
    }
    return skins;
  }
  const VectorDrawing &drawing = layer_drawing(doc, layer);
  Deformer d;
  if (deformer_on(doc, layer, d)) {
    for (size_t k = 0; k < points.size(); k++) {
      if (points[k] >= 0 && size_t(points[k]) < drawing.points.size()) {
        skins[k] = point_skin(d, drawing.points[size_t(points[k])]);
      }
    }
  }
  return skins;
}

std::vector<Transform2D> layer_point_skins_posed(const Document &doc, const Layer &layer,
                                                 const std::vector<BonePose> &poses)
{
  const VectorDrawing &drawing = layer_drawing(doc, layer);
  std::vector<Transform2D> skins(drawing.points.size());
  Deformer d;
  if (!layer.is_reference() && deformer_on(doc, layer, d)) {
    d.poses = poses;
    /* A curve bend by these poses, not the frame's: both lines with the curves' rest shapes. */
    deformer_curve(d, layer_bone_binder(doc, layer), true);
    for (size_t i = 0; i < drawing.points.size(); i++) {
      skins[i] = point_skin(d, drawing.points[i]);
    }
  }
  return skins;
}

std::vector<float> layer_point_bone_weights(const Document &doc, const Layer &layer, uint64_t bone)
{
  const VectorDrawing &drawing = layer_drawing(doc, layer);
  std::vector<float> result(drawing.points.size(), 0.0f);
  /* (With its Armature modifier off or none, the weights it keeps are still shown and painted.) */
  Deformer d;
  if (!deformer_init(doc, layer, d)) {
    return result;
  }
  for (size_t i = 0; i < drawing.points.size(); i++) {
    for (const BoneWeight &w : point_weights(d, drawing.points[i])) {
      if (w.bone == bone) {
        result[i] = w.weight;
      }
    }
  }
  return result;
}

/* A layer whose points get weights follows them, not a parent bone. */
static void weights_take_over(Layer &layer)
{
  if (layer.parent_bone != 0) {
    layer.parent_bone = 0;
    report(ReportType::Info, "\"" + layer.name + "\" now follows its weights instead of its parent bone");
  }
}

int layer_weight_paint(const Document &doc, Layer &layer, const WeightPaintBrush &brush)
{
  if (brush.radius > 0.0f && brush.bone != 0) {
    weights_take_over(layer);
  }
  Deformer d;
  if (brush.radius <= 0.0f || !deformer_init(doc, layer, d) || !bone_pose_find(d.poses, brush.bone)) {
    return 0;
  }
  int changed = 0;
  for (size_t index = 0; index < layer.drawing.points.size(); index++) {
    MeshPoint &p = layer.drawing.points[index];
    const bool shown = brush.positions && index < brush.positions->size();
    const float dist = distance(shown ? (*brush.positions)[index] : p.pos, brush.center);
    if (dist > brush.radius) {
      continue;
    }
    /* A smooth falloff (smoothstep): full at the middle, easing to 0 at the edge. */
    const float x = 1.0f - dist / brush.radius;
    const float falloff = x * x * (3.0f - 2.0f * x);
    const float amount = std::clamp(brush.strength, 0.0f, 1.0f) * falloff;
    if (brush.selected_only && !p.selected) {
      continue;
    }
    if (p.weights.empty()) {
      p.weights = automatic_weights(d, p, {}, true);
    }
    auto it = std::find_if(p.weights.begin(), p.weights.end(), [&](const BoneWeight &w) { return w.bone == brush.bone; });
    if (it == p.weights.end()) {
      p.weights.push_back({brush.bone, 0.0f});
      it = std::prev(p.weights.end());
    }
    const float before = it->weight;
    float after = before;
    switch (brush.mode) {
      case WeightPaintMode::Draw:
        after = before + (std::clamp(brush.weight, 0.0f, 1.0f) - before) * amount;
        break;
      case WeightPaintMode::Add:
        after = std::min(1.0f, before + brush.weight * amount);
        break;
      case WeightPaintMode::Subtract:
        after = std::max(0.0f, before - brush.weight * amount);
        break;
    }
    it->weight = after;
    if (brush.normalize) {
      /* The other bones share what's left, keeping their proportions. */
      float others = 0.0f;
      for (const BoneWeight &w : p.weights) {
        others += w.bone == brush.bone ? 0.0f : w.weight;
      }
      const float rest = 1.0f - after;
      for (BoneWeight &w : p.weights) {
        if (w.bone == brush.bone) {
          continue;
        }
        w.weight = others > 1e-6f ? w.weight / others * rest : 0.0f;
      }
    }
    std::erase_if(p.weights, [](const BoneWeight &w) { return w.weight <= 1e-5f; });
    if (p.weights.empty()) {
      /* Painted down to nothing: the point stays put rather than getting automatic weights. */
      p.weights.push_back({brush.bone, 0.0f});
    }
    changed += after != before ? 1 : 0;
  }
  if (changed > 0 && layer_armature_add(layer)) {
    report(ReportType::Info, "Weights added, with an Armature modifier on " + layer.name);
  }
  return changed;
}

static bool weightable(const Document &doc, const Layer &layer, Deformer &d)
{
  return layer.type == LayerType::Vector && deformer_init(doc, layer, d);
}

int layer_automatic_weights(const Document &doc, Layer &layer, const std::vector<uint64_t> &bones,
                            bool selected_only)
{
  /* With no points to weigh it goes on following its parent bone. */
  if (layer.drawing.points.empty()) {
    return 0;
  }
  if (layer.type == LayerType::Vector) {
    weights_take_over(layer);
  }
  Deformer d;
  if (!weightable(doc, layer, d)) {
    return 0;
  }
  int changed = 0;
  for (MeshPoint &p : layer.drawing.points) {
    if (selected_only && !p.selected) {
      continue;
    }
    p.weights = automatic_weights(d, p, bones, true);
    if (p.weights.empty()) {
      p.weights.push_back({bones.empty() ? 0 : bones.front(), 0.0f});
    }
    changed++;
  }
  return changed;
}

/* The weights of the nearest weighted points along the curves through point `index`, blended by
 * how many steps away they are; empty when its curves have none. */
static std::vector<BoneWeight> neighbour_weights(const VectorDrawing &drawing, int index,
                                                 const std::vector<bool> &weighted)
{
  std::vector<std::pair<int, int>> found;  // (point, steps)
  for (const Curve &curve : drawing.curves) {
    const int n = int(curve.points.size());
    for (int at = 0; at < n; at++) {
      if (curve.points[at].point != index) {
        continue;
      }
      for (const int dir : {-1, 1}) {
        for (int step = 1; step < n; step++) {
          int k = at + dir * step;
          if (curve.closed) {
            k = ((k % n) + n) % n;
          }
          else if (k < 0 || k >= n) {
            break;
          }
          const int point = curve.points[k].point;
          if (weighted[point]) {
            found.push_back({point, step});
            break;
          }
        }
      }
    }
  }
  std::vector<BoneWeight> blended;
  float total = 0.0f;
  for (const auto &[point, steps] : found) {
    const float share = 1.0f / float(steps);
    total += share;
    for (const BoneWeight &w : drawing.points[point].weights) {
      auto it = std::find_if(blended.begin(), blended.end(), [&](const BoneWeight &b) { return b.bone == w.bone; });
      if (it == blended.end()) {
        blended.push_back({w.bone, 0.0f});
        it = std::prev(blended.end());
      }
      it->weight += w.weight * share;
    }
  }
  for (BoneWeight &w : blended) {
    w.weight /= total;
  }
  return blended;
}

static bool weigh_new_points(const Document &doc, Layer &layer, bool exact)
{
  /* A reference matching its original moves by the original's weights. */
  if (layer.is_reference() && layer.reference.match_original) {
    return false;
  }
  /* Asked of every layer before every undo step and frame change: whether it has new points first, which
   * costs little, before working out its bones' pose. */
  VectorDrawing &drawing = layer.drawing;
  if (layer.type != LayerType::Vector ||
      std::none_of(drawing.points.begin(), drawing.points.end(), [](const MeshPoint &p) { return p.weights.empty(); }))
  {
    return false;
  }
  Deformer d;
  if (!weightable(doc, layer, d)) {
    return false;
  }
  std::vector<bool> weighted(drawing.points.size());
  for (size_t i = 0; i < drawing.points.size(); i++) {
    weighted[i] = !drawing.points[i].weights.empty();
  }
  std::vector<std::vector<BoneWeight>> found(drawing.points.size());
  for (size_t i = 0; i < drawing.points.size(); i++) {
    if (weighted[i]) {
      continue;
    }
    found[i] = exact ? automatic_weights(d, drawing.points[i], {}, false) : neighbour_weights(drawing, int(i), weighted);
    if (found[i].empty()) {
      found[i].push_back({0, 0.0f});
    }
  }
  for (size_t i = 0; i < drawing.points.size(); i++) {
    if (!weighted[i]) {
      drawing.points[i].weights = std::move(found[i]);
    }
  }
  return true;
}

bool document_weight_new_points(Document &doc, bool exact, bool (*skip)(const Layer &))
{
  /* Asked before every undo step: each layer's bone layer found by an index, and each bone layer posed once
   * (weighing changes no layers, nor bones). */
  const LayerIndexScope layer_index(doc);
  const ArmaturePoseCacheScope poses;
  bool changed = false;
  const auto visit = [&](auto &&self, std::vector<Layer> &layers) -> void {
    for (Layer &layer : layers) {
      if (skip && skip(layer)) {
        continue;
      }
      changed |= weigh_new_points(doc, layer, exact);
      self(self, layer.children);
    }
  };
  visit(visit, doc.layers);
  return changed;
}

}  // namespace oanim
