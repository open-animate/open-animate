#include "anim/shape_limit.hh"

#include <algorithm>

#include "anim/bone_curve.hh"
#include "anim/deform.hh"
#include "anim/follow_point.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "core/profile.hh"

namespace oanim {

/* A shape's outline as drawn (layer space): `id`, or the first closed one when 0. */
static std::vector<float2> drawn_outline(const VectorDrawing &drawing, uint64_t id)
{
  for (const Shape &shape : drawing.shapes) {
    if (id != 0 && shape.id != id) {
      continue;
    }
    std::vector<float2> points;
    bool closed = false;
    if (shape_outline(drawing, shape, 12, points, nullptr, &closed) && closed && points.size() >= 3) {
      return points;
    }
    if (id != 0) {
      break;
    }
  }
  return {};
}

/* The convex hull (Andrew's monotone chain): a footprint keeps its outline, fewer points to test. */
static std::vector<float2> convex_hull(std::vector<float2> p)
{
  if (p.size() < 3) {
    return p;
  }
  std::sort(p.begin(), p.end(), [](float2 a, float2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
  const auto cross = [](float2 o, float2 a, float2 b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
  std::vector<float2> h(2 * p.size());
  size_t k = 0;
  for (size_t i = 0; i < p.size(); i++) {
    while (k >= 2 && cross(h[k - 2], h[k - 1], p[i]) <= 0.0f) {
      k--;
    }
    h[k++] = p[i];
  }
  for (size_t i = p.size() - 1, t = k + 1; i > 0; i--) {
    while (k >= t && cross(h[k - 2], h[k - 1], p[i - 1]) <= 0.0f) {
      k--;
    }
    h[k++] = p[i - 1];
  }
  h.resize(k > 1 ? k - 1 : k);
  return h;
}

/* Whether a constraint keeps its bone inside a shape, or looks about inside one: what it measures is worked out below. */
static bool measures_shape(const BoneConstraint &c)
{
  return c.type == BoneConstraintType::LimitShape || (c.type == BoneConstraintType::LookAt && c.shape_layer != 0);
}

/* Whether the bone layer `rig`'s bone carries `l` for a Limit to Shape with Whole. */
static bool carried_by(const Document &doc, const BoneConstraint &c, const Layer &rig, const Bone &b, const Layer &l)
{
  const bool picked = c.fit_layer != 0 ? l.id == c.fit_layer : l.bound_bone() == b.id;
  return picked && l.has_drawing() && l.shown_in_render() && layer_armature(doc, l.id) == &rig;
}

/* Whether what a limit measures hangs on where a limit puts a bone: another one's (an eye moved by a head kept inside a
 * shape), or its own where what it carries doesn't just go along. */
static bool shape_limits_linked(const Document &doc)
{
  struct Limited {
    const Layer *rig;
    const Bone *bone;
    const BoneConstraint *limit;
  };
  std::vector<Limited> all;
  for (const Layer *rig : document_layers_flat(doc)) {
    for (const Bone &b : rig->bones) {
      for (const BoneConstraint &c : b.constraints) {
        if (measures_shape(c) && c.enabled && c.shape_region.size() >= 3) {
          all.push_back({rig, &b, &c});
        }
      }
    }
  }
  for (const Limited &at : all) {
    std::vector<const Layer *> measured;
    if (const Layer *target = layer_find(const_cast<Document &>(doc), at.limit->shape_layer)) {
      measured.push_back(target);
    }
    if (at.limit->type == BoneConstraintType::LimitShape && at.limit->shape_fit == ShapeFit::Whole) {
      for (const Layer *l : document_layers_flat(doc)) {
        if (carried_by(doc, *at.limit, *at.rig, *at.bone, *l)) {
          if (at.limit->fit_layer != 0 || layer_bends_along_curve(doc, *l) || l->modifiers.size() > 1) {
            return true;
          }
          measured.push_back(l);
        }
      }
    }
    for (const Limited &other : all) {
      if (other.bone != at.bone && std::any_of(measured.begin(), measured.end(), [&](const Layer *l) {
            return layer_moved_by_bone(doc, *l, other.rig->id, other.bone->id);
          }))
      {
        return true;
      }
    }
  }
  return false;
}

static void shape_limits_measure(Document &doc)
{
  for (const Layer *rig_c : document_layers_flat(doc)) {
    if (!rig_c->is_bone_layer()) {
      continue;
    }
    Layer &rig = *layer_find(doc, rig_c->id);
    bool any = false;
    for (const Bone &b : rig.bones) {
      for (const BoneConstraint &c : b.constraints) {
        any = any || c.type == BoneConstraintType::LimitShape || c.type == BoneConstraintType::LookAt;
      }
    }
    if (!any) {
      continue;
    }
    const Transform2D to_rig = layer_world_transform(doc, rig.id).inverted();
    for (Bone &b : rig.bones) {
      for (BoneConstraint &c : b.constraints) {
        c.shape_error.clear();
        /* Limit to Shape, and Look At with its own eye shape. */
        if (c.type != BoneConstraintType::LimitShape && !(c.type == BoneConstraintType::LookAt && c.shape_layer != 0)) {
          if (c.type == BoneConstraintType::LookAt) {
            c.shape_region.clear();
            c.shape_footprint.clear();
            c.look_reach = {};
          }
          continue;
        }
        const Layer *target = layer_find(doc, c.shape_layer);
        const bool loop = target && target->has_drawing() && layer_moved_by_bone(doc, *target, rig.id, b.id);
        if (loop) {
          c.shape_error = c.type == BoneConstraintType::LookAt ? "Loop: this bone moves its Eye Shape"
                                                               : "Loop: this bone moves the shape it stays inside";
        }
        if (!target || !target->has_drawing() || !c.enabled || loop) {
          c.shape_region.clear();
          c.shape_footprint.clear();
          c.look_reach = {};
          continue;
        }
        const Transform2D to = to_rig * layer_world_transform(doc, target->id);
        std::vector<float2> region;
        OANIM_PROFILE("shape_limit_region");
        for (const float2 p : drawn_outline(layer_evaluated_drawing(doc, *target, false), c.shape_id)) {
          region.push_back(to.apply(p));
        }
        if (c.type == BoneConstraintType::LookAt) {
          /* The ball the pupil sits on: half the eye shape's width and height at frame 0, as drawn there. */
          OANIM_PROFILE("shape_limit_reach");
          const Transform2D rest = layer_setup_world_transform(doc, rig.id).inverted() *
                                   layer_setup_world_transform(doc, target->id);
          float2 lo{1e30f, 1e30f}, hi{-1e30f, -1e30f};
          for (const float2 p : drawn_outline(layer_setup_drawing_placed(doc, *target, false), c.shape_id)) {
            const float2 q = rest.apply(p);
            lo = {std::min(lo.x, q.x), std::min(lo.y, q.y)};
            hi = {std::max(hi.x, q.x), std::max(hi.y, q.y)};
          }
          c.look_reach = hi.x > lo.x ? (hi - lo) * 0.5f : float2();
        }
        if (c.shape_fit != ShapeFit::Whole) {
          c.shape_region = std::move(region);
          c.shape_footprint.clear();
          continue;
        }
        /* What the bone carries (the fit layer, or the drawings following this bone) around its head,
         * worked out with the limits as measured so far (none, at first). */
        const std::vector<BonePose> now = armature_pose(rig, doc.frame_current == 0);
        const BonePose *pose = bone_pose_find(now, b.id);
        if (!pose) {
          continue;
        }
        /* About the place the fit tests: a 2 Axis Controller's knob, which carries the drawings, not its box's head
         * (the knob's own way from the head was in the footprint, holding it back by as much: the frame swung between
         * two places and showed whichever the frame before left it on). The head for any other bone. */
        const float2 at = {pose->knob.tx, pose->knob.ty};
        std::vector<float2> carried;
        OANIM_PROFILE("shape_limit_footprint");
        for (const Layer *l : document_layers_flat(doc)) {
          if (!carried_by(doc, c, rig, b, *l)) {
            continue;
          }
          const VectorDrawing drawn = layer_evaluated_drawing(doc, *l, false);
          const Transform2D lt = to_rig * layer_world_transform(doc, l->id);
          for (const Shape &shape : drawn.shapes) {
            std::vector<float2> points;
            bool closed = false;
            if (shape.hidden || !shape_outline(drawn, shape, 8, points, nullptr, &closed)) {
              continue;
            }
            for (const float2 p : points) {
              carried.push_back(lt.apply(p) - at);
            }
          }
        }
        c.shape_region = std::move(region);
        c.shape_footprint = convex_hull(carried);
      }
    }
  }
}

void shape_limits_update(Document &doc)
{
  OANIM_PROFILE("shape_limits_update");
  /* Measured from no limits at all, never with those of the frame shown before still on: they left what a bone carries
   * a hair's breadth elsewhere, and where a shape is too tight one way and the other alike, that is enough to send the
   * bone to its other side, so a frame showed what the way it was come to made of it. */
  bool any = false;
  for (const Layer *flat : document_layers_flat(doc)) {
    if (!flat->is_bone_layer()) {
      continue;
    }
    for (Bone &b : layer_find(doc, flat->id)->bones) {
      for (BoneConstraint &c : b.constraints) {
        if (measures_shape(c)) {
          c.shape_region.clear();
          c.shape_footprint.clear();
          c.look_reach = {};
          any = true;
        }
      }
    }
  }
  shape_limits_measure(doc);
  /* Again with every limit on, where one hangs on another. */
  if (any && shape_limits_linked(doc)) {
    shape_limits_measure(doc);
  }
}

}  // namespace oanim
