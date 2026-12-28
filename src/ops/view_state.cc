#include "ops/view_state.hh"

#include <utility>

namespace oanim {

ViewState view_state_get(const Document &doc)
{
  return {doc.frame_current, doc.texts,     doc.overlays,      doc.shading, doc.ui_open,
          doc.view,          doc.motion_paths, doc.onion_skin, doc.onion_style, doc.onion_tint,
          doc.onion_opacity, doc.onion_mode, doc.onion_before, doc.onion_after, doc.onion_color_before,
          doc.onion_color_after, doc.auto_key, doc.auto_key_mode, doc.time_together,
          doc.timeline_only_selected, doc.timeline_lock, doc.timeline_locked, doc.timeline_show,
          doc.timeline_kinds, doc.timeline_search, document_folds(doc)};
}

void view_state_restore(Document &doc, ViewState &view)
{
  doc.frame_current = view.frame_current;
  doc.texts = std::move(view.texts);
  doc.overlays = view.overlays;
  doc.shading = view.shading;
  doc.ui_open = std::move(view.ui_open);
  doc.view = view.view;
  doc.motion_paths = view.motion_paths;
  doc.onion_skin = view.onion_skin;
  doc.onion_style = view.onion_style;
  doc.onion_tint = view.onion_tint;
  doc.onion_opacity = view.onion_opacity;
  doc.onion_mode = view.onion_mode;
  doc.onion_before = view.onion_before;
  doc.onion_after = view.onion_after;
  doc.onion_color_before = view.onion_color_before;
  doc.onion_color_after = view.onion_color_after;
  doc.auto_key = view.auto_key;
  doc.auto_key_mode = view.auto_key_mode;
  doc.time_together = view.time_together;
  doc.timeline_only_selected = view.timeline_only_selected;
  doc.timeline_lock = view.timeline_lock;
  doc.timeline_locked = std::move(view.timeline_locked);
  doc.timeline_show = view.timeline_show;
  doc.timeline_kinds = view.timeline_kinds;
  doc.timeline_search = std::move(view.timeline_search);
  document_folds_set(doc, view.folds);
}

}  // namespace oanim
