#include "anim/onion.hh"

#include <algorithm>
#include <functional>
#include <set>

#include "anim/animation.hh"
#include "anim/edit_pose.hh"
#include "anim/frame_by_frame.hh"
#include "anim/deform.hh"
#include "data/document.hh"
#include "data/vector.hh"
#include "core/profile.hh"

namespace oanim {

namespace {

/* The layer and every group above it shown and rendered (a hidden group hides what is in it; guides,
 * such as bones' custom shapes and camera boxes, aren't part of the drawing). */
bool shown_through_parents(const Document &doc, const Layer &layer)
{
  if (!layer.visible || !layer.render_visible || layer.patch_shape) {
    return false;
  }
  for (const Layer *p = layer_parent(const_cast<Document &>(doc), layer.id); p;
       p = layer_parent(const_cast<Document &>(doc), p->id))
  {
    if (!p->visible || !p->render_visible) {
      return false;
    }
  }
  return true;
}

/* A layer that can have ghosts: vector drawings, and faded, whatever else is drawn or typed (raster layers and text,
 * which have no wires). */
bool ghosted(const Document &doc, const Layer &layer)
{
  return layer.has_drawing() || (doc.onion_style == OnionStyle::Faded && (layer.is_raster() || layer.has_shapes()));
}

}  // namespace

std::vector<uint64_t> onion_layers(const Document &doc, const std::vector<Layer *> &editing)
{
  std::vector<uint64_t> ids;
  if (doc.onion_all_layers) {
    for (const Layer *l : document_layers_flat(doc)) {
      if (ghosted(doc, *l) && shown_through_parents(doc, *l)) {
        ids.push_back(l->id);
      }
    }
    return ids;
  }
  const auto add = [&](const Layer &l) {
    if (ghosted(doc, l) && std::find(ids.begin(), ids.end(), l.id) == ids.end()) {
      ids.push_back(l.id);
    }
  };
  for (const Layer *l : editing) {
    if (l) {
      add(*l);
    }
  }
  /* Raster layers and text are edited without being among the drawings with points. */
  for (const Layer *l : document_layers_flat(doc)) {
    if ((l->selected || l->id == doc.active_layer) && !l->has_drawing() && !l->locked && shown_through_parents(doc, *l)) {
      add(*l);
    }
  }
  /* A layer of a frame-by-frame group: the group's drawings are drawn together, so all of them. */
  for (const uint64_t id : std::vector<uint64_t>(ids)) {
    if (const Layer *group = frames_owner(doc, id); group && group->is_group() && shown_through_parents(doc, *group)) {
      for (const Layer &child : group->children) {
        if (child.visible && child.render_visible && !child.patch_shape) {
          add(child);
        }
      }
    }
  }
  /* A bone layer or group picked (posing with the bones, say): the drawings inside it. */
  const std::function<void(const Layer &)> inside = [&](const Layer &group) {
    for (const Layer &child : group.children) {
      if (child.visible && child.render_visible && !child.patch_shape) {
        add(child);
        inside(child);
      }
    }
  };
  for (const Layer *l : document_layers_flat(doc)) {
    if ((l->selected || l->id == doc.active_layer) && !l->has_drawing() && shown_through_parents(doc, *l)) {
      inside(*l);
    }
  }
  return ids;
}

std::vector<OnionGhost> onion_ghosts(const Document &doc, const std::vector<uint64_t> &layers)
{
  std::vector<OnionGhost> ghosts;
  if (!doc.onion_skin || layers.empty()) {
    return ghosts;
  }
  const int now = document_frame(doc);
  const int first = std::max(1, doc.frame_start), last = std::max(first, doc.frame_end);
  if (doc.onion_mode == OnionMode::Frames) {
    const int step = std::max(1, doc.onion_step);
    for (int k = 1; k <= doc.onion_before && now - k * step >= first; k++) {
      ghosts.push_back({now - k * step, false, k});
    }
    for (int k = 1; k <= doc.onion_after && now + k * step <= last; k++) {
      ghosts.push_back({now + k * step, true, k});
    }
    return ghosts;
  }
  /* The keys of the layers, and of the bone layers and groups that move them. */
  std::set<int> keys;
  /* Keys outside the range (the setup frame's, say), and any on or after the frame shown. */
  bool key_before_range = false, key_after_range = false, key_from_now = false;
  std::set<uint64_t> seen;
  std::vector<uint64_t> movers = layers;
  for (size_t m = 0; m < movers.size(); m++) {
    for (const Layer *l = layer_find(doc, movers[m]); l; l = layer_parent(const_cast<Document &>(doc), l->id)) {
      if (!seen.insert(l->id).second) {
        break;
      }
      /* A reference moves as its original does, and a driven layer with what drives it. */
      if (l->is_reference() && l->reference.follow_animation) {
        movers.push_back(l->reference_source);
      }
      for (const Driver &d : doc.drivers) {
        if (d.target.layer == l->id) {
          for (const DriverVar &v : d.vars) {
            movers.push_back(v.source.layer);
          }
        }
      }
      for (const int f : layer_key_frames(*l)) {
        key_before_range |= f < first;
        key_after_range |= f > last;
        key_from_now |= f >= now;
        if (f >= first && f <= last && f != now) {
          keys.insert(f);
        }
      }
    }
  }
  int k = 0;
  for (auto it = keys.lower_bound(now); it != keys.begin() && k < doc.onion_before;) {
    --it;
    ghosts.push_back({*it, false, ++k});
  }
  /* The frame shown in a stretch from a key before the range (frame 0, the setup, is never a ghost): the range's
   * first frame, where that move starts on screen, stands in for the key. Not for drawings that never move from it. */
  if (k < doc.onion_before && key_before_range && key_from_now && now > first && !keys.contains(first) &&
      keys.lower_bound(now) == keys.begin())
  {
    ghosts.push_back({first, false, ++k});
  }
  k = 0;
  for (auto it = keys.upper_bound(now); it != keys.end() && k < doc.onion_after; ++it) {
    ghosts.push_back({*it, true, ++k});
  }
  /* And the last frame for a stretch on to a key past the range. */
  if (k < doc.onion_after && key_after_range && now < last && !keys.contains(last) &&
      keys.upper_bound(now) == keys.end())
  {
    ghosts.push_back({last, true, ++k});
  }
  return ghosts;
}

std::vector<OnionWires> onion_wires(const Document &doc, const std::vector<uint64_t> &layers,
                                    const std::vector<OnionGhost> &ghosts)
{
  OANIM_PROFILE("onion_wires");
  std::vector<OnionWires> out;
  if (ghosts.empty() || layers.empty()) {
    return out;
  }
  /* Edits not yet keyed stay on the frame they were made on: the copy shows each ghost frame from
   * its keys alone. */
  Document copy = doc;
  for (const OnionGhost &ghost : ghosts) {
    copy.frame_current = ghost.frame;
    animation_evaluate(copy, ghost.frame);
    OnionWires wires;
    wires.ghost = ghost;
    for (const uint64_t id : layers) {
      const Layer *layer = layer_find(copy, id);
      if (!layer || !layer->has_drawing() || !shown_through_parents(copy, *layer)) {
        continue;
      }
      const VectorDrawing drawing = layer_evaluated_drawing(copy, *layer, false);
      const Transform2D to_document = layer_world_transform(copy, id);
      /* Only the segments a shown shape draws (its fill's edge or its line): not construction curves
       * or hidden shapes. Runs of them along a curve make one line each. */
      std::set<std::pair<int, int>> drawn;
      for (const Shape &shape : drawing.shapes) {
        if (!shape.hidden && (shape.has_fill || shape.has_outline)) {
          for (const ShapeEdge &e : shape.edges) {
            drawn.insert({e.curve, e.segment});
          }
        }
      }
      for (int ci = 0; ci < int(drawing.curves.size()); ci++) {
        const Curve &curve = drawing.curves[size_t(ci)];
        if (curve.points.size() < 2) {
          continue;
        }
        std::vector<float2> line;
        const auto finish = [&]() {
          if (line.size() > 1) {
            wires.lines.push_back(std::move(line));
          }
          line.clear();
        };
        for (int s = 0; s < curve.segment_count(); s++) {
          if (!drawn.contains({ci, s})) {
            finish();
            continue;
          }
          float2 ctrl[4];
          curve_segment_bezier(drawing, curve, s, ctrl);
          for (float2 &c : ctrl) {
            c = to_document.apply(c);
          }
          const int steps = bezier_steps(ctrl, 4, 0.0005f);
          for (int i = line.empty() ? 0 : 1; i <= steps; i++) {
            line.push_back(bezier_eval(ctrl, float(i) / float(steps)));
          }
        }
        finish();
      }
    }
    out.push_back(std::move(wires));
  }
  return out;
}

float onion_ghost_alpha(const Document &doc, const OnionGhost &ghost)
{
  if (!doc.onion_fade) {
    return 0.8f;
  }
  const int count = std::max(1, ghost.after ? doc.onion_after : doc.onion_before);
  /* The nearest strong, the furthest still readable. */
  return 0.85f - 0.6f * float(ghost.distance - 1) / float(std::max(1, count - 1));
}

float onion_ghost_opacity(const Document &doc, const OnionGhost &ghost)
{
  if (!doc.onion_fade) {
    return doc.onion_opacity;
  }
  const int count = std::max(1, ghost.after ? doc.onion_after : doc.onion_before);
  /* The furthest at three tenths of the nearest's. */
  return doc.onion_opacity * (1.0f - 0.7f * float(ghost.distance - 1) / float(std::max(1, count - 1)));
}

}  // namespace oanim
