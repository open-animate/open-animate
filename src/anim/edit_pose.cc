#include "anim/edit_pose.hh"

#include <memory>
#include <unordered_map>

#include "anim/animation.hh"
#include "anim/controller_preview.hh"
#include "anim/frame_by_frame.hh"
#include "core/profile.hh"

namespace oanim {

const char *edit_mode_identifier(EditMode mode)
{
  return mode == EditMode::Edit ? "EDIT" : mode == EditMode::Pose ? "POSE" : "EDIT_FRAME_0";
}

const char *edit_mode_name(EditMode mode)
{
  return mode == EditMode::Edit ? "Edit" : mode == EditMode::Pose ? "Pose" : "Edit Frame 0";
}

bool edit_mode_from_identifier(const std::string &identifier, EditMode *r_mode)
{
  for (const EditMode mode : {EditMode::Edit, EditMode::Pose, EditMode::EditFrameZero}) {
    if (identifier == edit_mode_identifier(mode)) {
      *r_mode = mode;
      return true;
    }
  }
  return false;
}

EditMode document_edit_mode(const Document &doc)
{
  if (doc.frame_current == 0) {
    return EditMode::Edit;
  }
  return doc.frame_current != FRAME_POSE && doc.edit_frame_zero ? EditMode::EditFrameZero : EditMode::Pose;
}

bool document_edits_setup(const Document &doc)
{
  const EditMode mode = document_edit_mode(doc);
  const Layer *active = layer_find(doc, doc.active_layer);
  return mode == EditMode::Edit || (mode == EditMode::EditFrameZero && !(active && active->frame_by_frame));
}

const char *document_edit_mode_name(const Document &doc)
{
  const EditMode mode = document_edit_mode(doc);
  const Layer *active = layer_find(doc, doc.active_layer);
  return mode == EditMode::EditFrameZero && active && active->frame_by_frame ? "Edit Drawing" : edit_mode_name(mode);
}

bool document_artwork_editable(const Document &doc)
{
  return doc.frame_current == 0 || (doc.edit_frame_zero && frame_number(doc.frame_current) != 0) || frames_empty_here(doc);
}

/* Whether Edit Drawing is the frame's own mode: off frame 0, with a frame-by-frame layer active (a group of them has no
 * drawing of its own). */
static bool edit_drawing_by_default(const Document &doc)
{
  if (frame_number(doc.frame_current) == 0) {
    return false;
  }
  const Layer *active = layer_find(doc, doc.active_layer);
  return active && active->frame_by_frame && !active->is_group();
}

bool document_edits_drawing(const Document &doc)
{
  const Layer *layer = doc.edit_frame_zero ? layer_find(doc, doc.edit_mode_layer) : nullptr;
  return layer && layer->frame_by_frame;
}

void document_edit_mode_keep(Document &doc)
{
  doc.edit_mode_frame = doc.frame_current;
  doc.edit_mode_layer = doc.active_layer;
  doc.edit_mode_drawing = edit_drawing_by_default(doc);
}

void document_edit_mode_drop(Document &doc)
{
  doc.edit_frame_zero = false;
  doc.edit_mode_frame = FRAME_NONE;
}

bool document_edit_mode_set(Document &doc, EditMode mode)
{
  const bool zero = document_frame(doc) == 0;
  if (zero ? mode == EditMode::EditFrameZero : mode == EditMode::Edit) {
    return false;
  }
  if (zero) {
    doc.frame_current = mode == EditMode::Pose ? FRAME_POSE : 0;
  }
  doc.edit_frame_zero = mode == EditMode::EditFrameZero;
  document_edit_mode_keep(doc);
  return true;
}

bool document_edit_mode_settle(Document &doc)
{
  /* (In the middle of an artwork edit the document is on frame 0 only for a while: anim/edit_frame_zero.hh.) */
  if (doc.frames_held) {
    return false;
  }
  const bool drawing = edit_drawing_by_default(doc);
  if (doc.edit_mode_frame == doc.frame_current && doc.edit_mode_layer == doc.active_layer && doc.edit_mode_drawing == drawing) {
    return false;
  }
  const bool posing = doc.frame_current == FRAME_POSE;
  const bool changes = posing || doc.edit_frame_zero != drawing;
  /* What was changed so far belongs to the mode it was changed in. */
  if (changes && doc.evaluated_frame != FRAME_NONE) {
    animation_record(doc);
  }
  if (posing) {
    doc.frame_current = 0;
  }
  doc.edit_frame_zero = drawing;
  document_edit_mode_keep(doc);
  return changes;
}

void document_frame_go(Document &doc, int frame)
{
  if (frame != document_frame(doc)) {
    doc.frame_current = frame;
  }
}

bool document_posed(const Document &doc)
{
  const auto any = [](auto &&self, const std::vector<Layer> &layers) -> bool {
    for (const Layer &layer : layers) {
      if (layer_posed(layer) || self(self, layer.children)) {
        return true;
      }
    }
    return false;
  };
  return any(any, doc.layers) || layer_posed(doc.camera) || layer_posed(doc.simulation);
}

bool layer_posed_kept(const Layer &layer)
{
  static std::unordered_map<uint64_t, std::pair<uint64_t, bool>> kept;
  const auto [it, added] = kept.try_emplace(layer.id);
  if (added || it->second.first != layer.revision.value) {
    it->second = {layer.revision.value, layer_posed(layer)};
  }
  return it->second.second;
}

/* --- The posed copy the viewports draw in Edit --------------------------------------------- */

static struct {
  std::unique_ptr<Document> copy;
  const Document *of = nullptr;
  std::vector<uint64_t> resting;
  uint64_t stamp = 0, changes = 0, revision = 0, made = 0;
  bool known = false;
} g_rest_shown;

void document_rest_shown_drop()
{
  g_rest_shown.copy.reset();
  g_rest_shown.of = nullptr;
  g_rest_shown.known = false;
}

const Document &document_as_shown(const Document &doc)
{
  return g_rest_shown.copy && g_rest_shown.of == &doc && doc.frame_current == 0 ? *g_rest_shown.copy : doc;
}

/* The copy's layers as the renderer knows them (Layer::revision: a layer that shows otherwise needs a new one, which
 * working a frame out doesn't give): as in the document or the copy before, that one's; else a new one. */
static void revisions_settle(std::vector<Layer> &layers, const Document &base, const Document *before)
{
  for (Layer &layer : layers) {
    const Layer *same = layer_find(base, layer.id);
    if (!same || !(*same == layer)) {
      const Layer *was = before ? layer_find(*before, layer.id) : nullptr;
      if (was && *was == layer && !(same && was->revision.value == same->revision.value)) {
        layer.revision = was->revision;
      }
      else {
        layer_touch(layer);
      }
    }
    revisions_settle(layer.children, base, before);
  }
}

const Document *document_rest_shown(const Document &base, const Document &doc, const std::vector<uint64_t> &resting,
                                    uint64_t stamp, uint64_t changes, uint64_t *r_stamp)
{
  auto &kept = g_rest_shown;
  *r_stamp = 0;
  if (!(kept.known && kept.of == &doc && kept.stamp == stamp && kept.changes == changes &&
        kept.revision == revision_latest() && kept.resting == resting))
  {
    OANIM_PROFILE("document_rest_shown");
    std::unique_ptr<Document> before = std::move(kept.copy);
    if (document_posed(base)) {
      controller_document_generation();
      auto copy = std::make_unique<Document>(base);
      copy->rest_from = nullptr;
      copy->rest_layers.clear();
      /* A drag under way isn't recorded yet. */
      animation_record(*copy);
      copy->frame_current = FRAME_POSE;
      copy->child_edited.carry(FRAME_POSE);
      animation_evaluate(*copy, FRAME_POSE);
      for (const uint64_t id : resting) {
        const Layer *rest = layer_find(base, id);
        Layer *layer = layer_find(*copy, id);
        if (!rest || !layer) {
          continue;
        }
        layer->opacity = rest->opacity;
        if (layer->is_group()) {
          /* A group shows as what is in it does, where the group is at rest. */
          layer->position = rest->position;
          layer->rotation = rest->rotation;
          layer->scale = rest->scale;
          layer->shear = rest->shear;
        }
        if (layer->is_switch()) {
          for (size_t i = 0; i < layer->children.size() && i < rest->children.size(); i++) {
            layer->children[i].switched_out = rest->children[i].switched_out;
            layer->children[i].edit_out = rest->children[i].edit_out;
          }
        }
      }
      revisions_settle(copy->layers, base, before.get());
      copy->rest_from = &base;
      copy->rest_layers = resting;
      kept.copy = std::move(copy);
      kept.made++;
      controller_document_generation_settle();
    }
    kept.known = true;
    kept.of = &doc;
    kept.stamp = stamp;
    kept.changes = changes;
    kept.resting = resting;
    kept.revision = revision_latest();
  }
  if (!kept.copy) {
    return nullptr;
  }
  *r_stamp = kept.made;
  return kept.copy.get();
}

int document_frame_played(const Document &doc, int frame)
{
  return frame == 0 && document_posed(doc) ? FRAME_POSE : frame;
}

std::string setup_only_text(const Document &doc, const std::string &does, bool from_here)
{
  if (doc.frame_current == FRAME_POSE) {
    return does.empty() ? "Edit only: press ` to switch from Pose to Edit" : "Switch to Edit (`) to " + does;
  }
  if (!from_here) {
    return does.empty() ? "Setup frame only: press Tab to go to frame 0" : "Press Tab for frame 0 to " + does;
  }
  if (const Layer *active = layer_find(doc, doc.active_layer); active && active->frame_by_frame) {
    return does.empty() ? "Edit only: press ` to switch from Pose to Edit" : "Pose: switch to Edit (`) to " + does;
  }
  return does.empty() ? "Setup frame only: press Tab to go to frame 0, or ` to edit it from here" :
                        "Press Tab for frame 0, or ` to edit frame 0 from here, to " + does;
}

}  // namespace oanim
