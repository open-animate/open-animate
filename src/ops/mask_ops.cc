/* Mask operators: a layer's masks are cards (data/layer.hh LayerMask), each starting with everything
 * or nothing shown and its steps, naming other layers, painting on it top to bottom (Add white,
 * Subtract black). Add, remove, reorder and change cards and their steps, Join Lines, Clip to Below
 * (Ctrl Alt G), and picking the mask layer by clicking it (mask.pick, with the layer eyedropper). */

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <string>

#include "anim/draw_order.hh"
#include "anim/frame_by_frame.hh"
#include "anim/joint_patch.hh"
#include "core/log.hh"
#include "data/document.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "wm/context.hh"

namespace oanim {

Layer *layer_by_name_or_id(Document &doc, const std::string &text)
{
  if (text.empty()) {
    return nullptr;
  }
  char *end = nullptr;
  const unsigned long long id = std::strtoull(text.c_str(), &end, 10);
  if (end && *end == '\0' && id != 0) {
    return layer_find(doc, uint64_t(id));
  }
  for (const Layer *l : document_layers_flat(doc)) {
    if (l->name == text) {
      return layer_find(doc, l->id);
    }
  }
  return nullptr;
}

/* The layers an operator acts on: its `layer` argument, else the active and picked layers. */
static std::vector<Layer *> mask_targets(Context &C)
{
  Document &doc = *C.document;
  std::vector<Layer *> layers;
  if (op_has_arg(C, "layer")) {
    if (Layer *l = layer_by_name_or_id(doc, op_arg(C, "layer"))) {
      layers.push_back(l);
    }
    return layers;
  }
  for (const Layer *l : document_layers_flat(doc)) {
    if (l->id == doc.active_layer || l->selected) {
      layers.push_back(layer_find(doc, l->id));
    }
  }
  return layers;
}

/* `sources` ("|"-separated ids or names) as layer ids; false (and a report) for one that isn't there. */
static bool mask_sources(Context &C, std::vector<uint64_t> *r_ids)
{
  Document &doc = *C.document;
  const std::string list = op_arg(C, "sources");
  size_t at = 0;
  while (at <= list.size()) {
    const size_t bar = std::min(list.find('|', at), list.size());
    const std::string part = list.substr(at, bar - at);
    at = bar + 1;
    if (part.empty()) {
      continue;
    }
    const Layer *l = layer_by_name_or_id(doc, part);
    if (!l || l->id == SIMULATION_LAYER_ID) {
      report(ReportType::Warning, "There's no layer \"" + part + "\" to mask with");
      return false;
    }
    if (std::find(r_ids->begin(), r_ids->end(), l->id) == r_ids->end()) {
      r_ids->push_back(l->id);
    }
  }
  return true;
}

/* The Shape a step masks with, by name: AS_DRAWN (fills and strokes), FILLS_ONLY or STROKES_ONLY;
 * Fill Every Shape (`filled`) is set apart. */
static bool mask_shape_set(const std::string &shape, MaskStep *m)
{
  if (shape == "AS_DRAWN" || shape == "FILLS_ONLY" || shape == "STROKES_ONLY") {
    m->fills_only = shape == "FILLS_ONLY";
    m->strokes_only = shape == "STROKES_ONLY";
    return true;
  }
  report(ReportType::Error, "shape is AS_DRAWN, FILLS_ONLY or STROKES_ONLY");
  return false;
}

/* End Lines at Edge's Ends, by name: BRUSH (the brush's taper and fade) or FLAT. */
static bool mask_ends_set(const std::string &ends, LayerMask *m)
{
  if (ends == "BRUSH" || ends == "FLAT") {
    m->end_lines_flat = ends == "FLAT";
    return true;
  }
  report(ReportType::Error, "ends is BRUSH or FLAT");
  return false;
}

/* The Shape and Fill Every Shape together, as the menu had them before (scripts still use it):
 * AS_DRAWN, FILLS_ONLY, STROKES_ONLY (not filled), FILLED (As Drawn, filled) or FILLED_NO_STROKE
 * (Fills Only, filled). */
static bool mask_use_set(const std::string &use, MaskStep *m)
{
  if (use == "FILLED" || use == "FILLED_NO_STROKE") {
    m->filled = true;
    return mask_shape_set(use == "FILLED" ? "AS_DRAWN" : "FILLS_ONLY", m);
  }
  if (use == "AS_DRAWN" || use == "FILLS_ONLY" || use == "STROKES_ONLY") {
    m->filled = false;
    return mask_shape_set(use, m);
  }
  report(ReportType::Error, "use is AS_DRAWN, FILLS_ONLY, STROKES_ONLY, FILLED or FILLED_NO_STROKE");
  return false;
}

/* A step's settings every operator that makes or changes steps takes: mode=, invert=, combine=
 * (UNION, DIFFERENCE, INTERSECTION: how its layers make the shape), grow=, shape=
 * (and use=, fills_only=, strokes_only=), filled=, line= (MIDDLE, INSIDE, UNDER; inside_stroke= as before), extend=, muted= (its eye shut: masks nothing), hidden_masks= (masks while its layer
 * is hidden), and the older outside=
 * (Subtract; inside is Add for a first step, else Subtract of the outside, as before rows),
 * mode=INTERSECT (Subtract of the outside) and expand= (grow a pixel). `first`: the card's first step
 * (for the outside= rule). */
static bool mask_step_args(Context &C, MaskStep *m, bool first)
{
  if (op_has_arg(C, "outside")) {
    m->invert = false;
    mask_step_from_old_mode("", op_arg_bool(C, "outside"), first, m);
  }
  if (op_has_arg(C, "invert")) {
    m->invert = op_arg_bool(C, "invert");
  }
  if (op_has_arg(C, "mode")) {
    const std::string mode = op_arg(C, "mode");
    if (mode == "INTERSECT") {
      /* Keep only inside (outside with invert=1): hide the other side. */
      m->mode = MaskMode::Subtract;
      m->invert = !op_arg_bool(C, "invert");
    }
    else if (!mask_mode_from_identifier(mode, &m->mode)) {
      report(ReportType::Error, "mode is ADD or SUBTRACT (invert=1 for the outside)");
      return false;
    }
  }
  if (op_has_arg(C, "combine") && !mask_combine_from_identifier(op_arg(C, "combine"), &m->combine)) {
    report(ReportType::Error, "combine is UNION, DIFFERENCE or INTERSECTION");
    return false;
  }
  if (op_has_arg(C, "expand")) {
    m->grow = op_arg_bool(C, "expand") ? 1.0f : 0.0f;
  }
  if (op_has_arg(C, "grow")) {
    /* One that isn't a number (nan, text, past ten million) is refused, not read as 0. */
    const float grow = op_arg_float(C, "grow", NAN);
    if (std::isnan(grow)) {
      report(ReportType::Error, "grow= is a number of pixels");
      return false;
    }
    m->grow = std::clamp(grow, -64.0f, 64.0f);
  }
  if (op_has_arg(C, "fills_only")) {
    m->fills_only = op_arg_bool(C, "fills_only");
    m->strokes_only = m->strokes_only && !m->fills_only;
  }
  if (op_has_arg(C, "strokes_only")) {
    m->strokes_only = op_arg_bool(C, "strokes_only");
    m->fills_only = m->fills_only && !m->strokes_only;
  }
  if (op_has_arg(C, "filled")) {
    m->filled = op_arg_bool(C, "filled");
  }
  if (op_has_arg(C, "inside_stroke")) {
    m->inside_stroke = op_arg_bool(C, "inside_stroke");
    m->under = m->under && !m->inside_stroke;
  }
  if (op_has_arg(C, "line")) {
    /* Where a Fills Only area's edge is against the masking layer's line: its middle, its inner edge (Inside the
     * Stroke), or its middle with the line drawn again over the masked layer (Under). */
    const std::string line = op_arg(C, "line");
    if (line != "MIDDLE" && line != "INSIDE" && line != "UNDER") {
      report(ReportType::Error, "line is MIDDLE, INSIDE or UNDER");
      return false;
    }
    m->inside_stroke = line == "INSIDE";
    m->under = line == "UNDER";
  }
  if (op_has_arg(C, "hidden_masks")) {
    m->hidden_masks = op_arg_bool(C, "hidden_masks");
  }
  if (op_has_arg(C, "muted")) {
    m->muted = op_arg_bool(C, "muted");
  }
  if (op_has_arg(C, "use") && !mask_use_set(op_arg(C, "use"), m)) {
    return false;
  }
  if (op_has_arg(C, "shape") && !mask_shape_set(op_arg(C, "shape"), m)) {
    return false;
  }
  if (op_has_arg(C, "extend") && !mask_extend_from_identifier(op_arg(C, "extend"), &m->extend)) {
    report(ReportType::Error, "extend is NONE, UP, DOWN, LEFT or RIGHT");
    return false;
  }
  return true;
}

/* Settings only a Shape Mask has (an Alpha Mask's Fills always end at their lines' inner edge, and it has no Cut): one
 * given for an Alpha Mask is refused, as Convert To drops them. False (reported) when `kind` is Alpha and one is given. */
static bool mask_kind_takes_args(Context &C, MaskKind kind)
{
  if (kind != MaskKind::Alpha) {
    return true;
  }
  static const char *const SHAPE_ONLY[] = {"inside_stroke", "line",      "extend", "cuts",
                                           "lines_only",    "end_lines", "ends",   "reach"};
  for (const char *name : SHAPE_ONLY) {
    if (op_has_arg(C, name)) {
      report(ReportType::Error, std::string("An Alpha Mask has no ") + name + "=: it is a Shape Mask's");
      return false;
    }
  }
  return true;
}

/* A Clip to Layers card's areas are masked with one way, `under` the layers' lines or over them; an Alpha Mask's as the
 * layers are drawn. */
static void mask_clip_step_set(const LayerMask &card, bool under, MaskStep *step)
{
  step->fills_only = step->under = under && card.kind == MaskKind::Shape;
  step->strokes_only = step->inside_stroke = step->filled = false;
}

/* `card` as a Clip to Layers: a plain list of the layers it adds, all under their lines (where it stopped at any of the
 * lines) or all over them. True when it had more to it, which goes. */
static bool mask_card_make_clip(LayerMask &card)
{
  bool under = false, more = card.cuts != MaskCuts::All || card.end_lines;
  std::vector<uint64_t> ids;
  const auto take = [&](auto &&self, const MaskStep &s) -> void {
    if (s.muted || s.mode != MaskMode::Add) {
      more = true;
      return;
    }
    more |= s.grow != 0.0f || s.strokes_only || s.filled || s.inside_stroke || s.fills_only != s.under ||
            s.extend != MaskExtend::None || (s.combine != MaskCombine::Union && s.layers.size() > 1);
    under |= s.fills_only;
    for (const uint64_t id : s.layers) {
      if (std::find(ids.begin(), ids.end(), id) == ids.end()) {
        ids.push_back(id);
      }
      /* (A Difference is on its first layer.) */
      if (s.combine == MaskCombine::Difference) {
        break;
      }
    }
    for (const MaskStep &child : s.children) {
      self(self, child);
    }
  };
  for (const MaskStep &s : card.steps) {
    take(take, s);
  }
  card.steps.clear();
  for (const uint64_t id : ids) {
    MaskStep step;
    step.mode = MaskMode::Add;
    step.layers = {id};
    step.hidden_masks = false;
    mask_clip_step_set(card, under, &step);
    card.steps.push_back(std::move(step));
  }
  card.cuts = MaskCuts::All;
  card.end_lines = card.end_lines_flat = false;
  card.line_reach = 0.0f;
  card.line_reach_keys = Channel<float>::by_hand();
  return more;
}

/* A card's settings: name=, start= (EVERYTHING or NOTHING), cuts= (ALL, FILLS, LINES; lines_only=1 as
 * before), end_lines=, ends= (BRUSH or FLAT), reach=, follow_order=, enabled=, render=, toggle=1. */
static bool mask_card_args(Context &C, LayerMask *m)
{
  if (op_has_arg(C, "name")) {
    m->name = op_arg(C, "name");
  }
  if (op_has_arg(C, "start")) {
    const std::string start = op_arg(C, "start");
    if (start != "EVERYTHING" && start != "NOTHING") {
      report(ReportType::Error, "start is EVERYTHING or NOTHING");
      return false;
    }
    m->start_shown = start == "EVERYTHING";
  }
  if (op_has_arg(C, "lines_only")) {
    m->cuts = op_arg_bool(C, "lines_only") ? MaskCuts::Lines : MaskCuts::All;
  }
  if (op_has_arg(C, "cuts") && !mask_cuts_from_identifier(op_arg(C, "cuts"), &m->cuts)) {
    report(ReportType::Error, "cuts is ALL, FILLS or LINES");
    return false;
  }
  if (op_has_arg(C, "end_lines")) {
    m->end_lines = op_arg_bool(C, "end_lines");
  }
  if (op_has_arg(C, "ends") && !mask_ends_set(op_arg(C, "ends"), m)) {
    return false;
  }
  if (op_has_arg(C, "reach")) {
    const float reach = op_arg_float(C, "reach", NAN);
    if (std::isnan(reach)) {
      report(ReportType::Error, "reach= is a number of line widths");
      return false;
    }
    m->line_reach = std::clamp(reach, -2.0f, 2.0f);
  }
  if (op_has_arg(C, "follow_order")) {
    m->follow_order = op_arg_bool(C, "follow_order");
    if (m->follow_order && !m->steps.empty() && !mask_card_can_follow(*m)) {
      report(ReportType::Warning, "Clip to Layers is for a mask that starts from Hide All and adds layers to it");
      return false;
    }
    if (m->follow_order && mask_card_make_clip(*m)) {
      report(ReportType::Info, "Clip to Layers keeps only the layers it adds: the mask's other settings were dropped");
    }
  }
  if (op_has_arg(C, "enabled")) {
    m->enabled = op_arg_bool(C, "enabled");
  }
  if (op_has_arg(C, "render")) {
    m->render = op_arg_bool(C, "render");
  }
  if (op_arg_bool(C, "toggle")) {
    m->enabled = !m->enabled;
  }
  return true;
}

/* The rows a key over masking area `row` works on: the picked ones when it is one of them. A Clip to Layers card shows none
 * picked, so those picked before it became one don't count. */
static std::vector<int> mask_rows_hovered(Context &C, int row)
{
  const WindowManager::MaskAreaHover &hover = C.wm->mask_area_hover;
  const std::vector<int> &picked = C.wm->mask_area_rows;
  const Layer *layer = layer_find(std::as_const(*C.document), hover.layer);
  const bool clip = layer && hover.card >= 0 && hover.card < int(layer->masks.size()) &&
                    mask_card_is_clip(layer->masks[size_t(hover.card)]);
  const bool many = !clip && C.wm->mask_area_pick.layer == hover.layer && C.wm->mask_area_pick.card == hover.card &&
                    std::find(picked.begin(), picked.end(), row) != picked.end();
  return many ? picked : std::vector<int>{row};
}

static bool mask_poll(Context &C)
{
  return C.document && document_active_layer(*C.document) != nullptr;
}

static std::string layer_names(const Document &doc, const std::vector<uint64_t> &ids, const char *between)
{
  std::string names;
  for (const uint64_t id : ids) {
    const Layer *l = layer_find(doc, id);
    names += (names.empty() ? "" : between) + (l ? l->name : std::string("(missing)"));
  }
  return names;
}

/* Between a step's layers' names, by how they make its shape: "head + hat", "head - mouth" (the first
 * minus the rest), "head & hat" (where both are). */
static const char *mask_combine_joiner(MaskCombine combine)
{
  switch (combine) {
    case MaskCombine::Difference:
      return " - ";
    case MaskCombine::Intersection:
      return " & ";
    case MaskCombine::Union:
      break;
  }
  return " + ";
}

std::string mask_label(const Document &doc, const LayerMask &m)
{
  static const char *const BEYOND[] = {"", " and above", " and below", " and left of it", " and right of it"};
  std::string text;
  for (const MaskStep &s : m.steps) {
    const std::string names = layer_names(doc, s.layers, s.combine == MaskCombine::Union ? ", " : mask_combine_joiner(s.combine));
    const MaskVerb verb = mask_step_verb(s);
    if (s.whole) {
      text += std::string(text.empty() ? (m.start_shown ? "Show All, " : "Hide All, ") : ", ") +
              (s.mode == MaskMode::Add ? "Show All" : "Hide All");
      continue;
    }
    text += std::string(text.empty() ? (m.start_shown ? "Show All, " : "Hide All, ") : ", ") +
            (verb == MaskVerb::KeepOnly ? "Intersect " : verb == MaskVerb::Remove ? "- " : s.invert ? "+ outside " : "+ ") +
            (s.group ? (s.name.empty() ? std::string("Group") : s.name) : names.empty() ? std::string("nothing") : names) +
            BEYOND[int(s.extend)];
  }
  return text.empty() ? std::string("Empty mask") : text;
}

std::vector<std::string> mask_row_phrases(const Document &doc, const Layer &layer)
{
  std::vector<std::string> phrases;
  bool shape_said = false, alpha_said = false;
  for (const LayerMask &m : layer_mask_cards_both(doc, layer)) {
    std::string text;
    if (!m.enabled) {
      phrases.push_back(text);
      continue;
    }
    if (m.clip) {
      /* Clip to Below: "clipped to Face", "clipped to Face's fills". */
      const std::vector<uint64_t> &base = m.steps.front().layers;
      const Layer *l = base.empty() ? nullptr : layer_find(doc, base.front());
      phrases.push_back(l ? "clipped to " + l->name + (m.steps.front().fills_only ? "'s fills" : "") : text);
      continue;
    }
    /* A shape hidden whole, when it's built by more than adding: "everything but (mouth, minus cut, within lip)". */
    bool nested = false;
    bool first = true;
    for (const MaskStep &s : m.steps) {
      if (std::none_of(s.layers.begin(), s.layers.end(), [&](uint64_t id) { return layer_find(doc, id) != nullptr; })) {
        continue;
      }
      if (first && !(m.start_shown && mask_step_cuts(s))) {
        break;
      }
      nested = !first && s.mode == MaskMode::Add;
      first = false;
      if (nested) {
        break;
      }
    }
    bool any = false;
    for (const MaskStep &s : m.steps) {
      std::string names;
      for (const uint64_t id : s.layers) {
        if (const Layer *l = layer_find(doc, id)) {
          names += (names.empty() ? "" : mask_combine_joiner(s.combine)) + l->name;
        }
      }
      /* A group kept whole: its own steps, in brackets. */
      if (s.group) {
        std::string inner;
        for (const MaskStep &child : s.children) {
          if (child.whole) {
            inner = child.mode == MaskMode::Add ? "everything" : "nothing";
            continue;
          }
          const std::string words = layer_names(doc, child.layers, mask_combine_joiner(child.combine));
          const MaskVerb verb = mask_step_verb(child);
          inner += (inner.empty() ? "" : ", ") +
                   std::string(inner.empty() && verb == MaskVerb::Add ? "" : verb == MaskVerb::Add ? "plus " : verb == MaskVerb::Remove ? "minus " : "within ") +
                   (child.invert && verb == MaskVerb::Add ? "outside " : "") + words;
        }
        names = "(" + inner + ")";
      }
      if (s.whole) {
        text = s.mode == MaskMode::Add ? "everything" : "nothing";
        any = true;
        continue;
      }
      if (names.empty()) {
        continue;
      }
      /* Strokes Only masks with lines, not insides: "on ring's lines". */
      const char *in = "inside ";
      if (s.strokes_only) {
        names += "'s lines";
        in = "on ";
      }
      /* Extend: "minus mouth and above". */
      static const char *const BEYOND[] = {"", " and above", " and below", " and left of it", " and right of it"};
      names += BEYOND[int(s.extend)];
      const std::string where = (s.invert ? "outside " : "") + names;
      const bool add = s.mode == MaskMode::Add;
      if (!any && add != m.start_shown) {
        /* The first step on everything cuts from it ("everything but head"; hiding what's outside
         * leaves "inside head"); on nothing it shows ("inside head", "outside head"). */
        text = add ? (s.invert ? "outside " : in) + names
               : s.invert ? in + names
                          : (nested ? "everything but (" : "everything but ") + names;
      }
      else {
        if (!any) {
          /* A first step that changes nothing by itself: what it starts from first. */
          text = m.start_shown ? "everything, " : "nothing, ";
        }
        else {
          text += ", ";
        }
        /* Hiding what's outside: "within mouth". Inside a shape hidden whole, each paint means its opposite. */
        const bool adds = nested ? !add : add;
        text += adds ? "plus " + where : s.invert ? "within " + names : "minus " + where;
      }
      any = true;
    }
    if (nested) {
      text += ")";
    }
    if (!any) {
      phrases.push_back(std::string());
      continue;
    }
    /* Affects: "lines: everything but ear"; a named card says its name first ("Ear join: lines: ..."). */
    if (m.cuts != MaskCuts::All && !m.clip) {
      text = (m.cuts == MaskCuts::Lines ? "lines: " : "fills: ") + text;
    }
    if (!m.name.empty()) {
      text = m.name + ": " + text;
    }
    bool flat = false;
    if (mask_card_ends_lines(m, &flat)) {
      /* End Lines at Edge: "..., lines ending at the edge". */
      text += flat ? ", lines cut flat at the edge" : ", lines ending at the edge";
    }
    if (m.kind == MaskKind::Shape && std::any_of(m.steps.begin(), m.steps.end(), [](const MaskStep &s) {
          return s.fills_only && s.under && !s.layers.empty();
        }))
    {
      /* Line: Under: "inside head, under its line". */
      text += ", under its line";
    }
    if (m.kind == MaskKind::Alpha) {
      /* The Alpha Masks fade what the Shape Masks leave: "then everything but shadow, faded by its alpha". */
      text = (shape_said && !alpha_said ? "then " : "") + text + ", faded by its alpha";
      alpha_said = true;
    }
    else {
      shape_said = true;
    }
    phrases.push_back(text);
  }
  return phrases;
}

std::string mask_summary(const Document &doc, const Layer &layer)
{
  /* "Shows: inside head, minus mouth; lines: everything but ear": each card in words. */
  std::string text;
  for (const std::string &phrase : mask_row_phrases(doc, layer)) {
    if (!phrase.empty()) {
      text += (text.empty() ? "" : "; ") + phrase;
    }
  }
  return text.empty() ? "Shows everything" : "Shows: " + text;
}

/* verb=: what the step does to the shape the card builds, ADD, REMOVE or INTERSECT (KEEP_ONLY), whichever way the card is
 * saved. */
static bool mask_step_verb_arg(Context &C, MaskStep &step)
{
  if (!op_has_arg(C, "verb")) {
    return true;
  }
  MaskVerb verb;
  if (!mask_verb_from_identifier(op_arg(C, "verb"), &verb)) {
    report(ReportType::Error, "verb is ADD, REMOVE or INTERSECT (KEEP_ONLY as before)");
    return false;
  }
  mask_step_set_verb(step, verb);
  return true;
}

/* A global area's shape, from `source` to every other step with its number: all but each one's own paint. */
void mask_area_sync(Document &doc, const MaskStep &source)
{
  if (source.global == 0) {
    return;
  }
  const MaskStep shared = source;
  for (const Layer *found : document_layers_flat(doc)) {
    Layer *layer = layer_find(doc, found->id);
    for (LayerMask &card : layer->masks) {
      for (MaskStep &s : card.steps) {
        if (s.global == shared.global) {
          const MaskMode mode = s.mode;
          const bool invert = s.invert, expanded = s.show_expanded, muted = s.muted;
          const uint64_t uid = s.uid;
          s = shared;
          s.uid = uid;
          s.mode = mode;
          s.invert = invert;
          s.show_expanded = expanded;
          s.muted = muted;
        }
      }
    }
  }
}

/* The steps of a global area, anywhere, and how many. */
const MaskStep *mask_area_find(const Document &doc, uint64_t global, int *r_users)
{
  const MaskStep *first = nullptr;
  int users = 0;
  for (const Layer *layer : document_layers_flat(doc)) {
    for (const LayerMask &card : layer->masks) {
      for (const MaskStep &s : card.steps) {
        if (s.global == global) {
          first = first ? first : &s;
          users++;
        }
      }
    }
  }
  if (r_users) {
    *r_users = users;
  }
  return first;
}

int mask_area_users(const Document &doc, uint64_t global)
{
  int users = 0;
  mask_area_find(doc, global, &users);
  return global != 0 ? users : 0;
}

std::vector<MaskAreaName> mask_areas(const Document &doc)
{
  std::vector<MaskAreaName> areas;
  for (const Layer *layer : document_layers_flat(doc)) {
    for (const LayerMask &card : layer->masks) {
      for (const MaskStep &s : card.steps) {
        if (s.global != 0 && std::none_of(areas.begin(), areas.end(), [&](const MaskAreaName &a) { return a.id == s.global; })) {
          areas.push_back({s.global, s.name});
        }
      }
    }
  }
  return areas;
}

/* rows=, | between them, else the picked ones: lowest first, each once. */
static std::vector<int> mask_rows_arg(Context &C)
{
  std::vector<int> rows;
  if (!op_has_arg(C, "rows")) {
    rows = C.wm ? C.wm->mask_area_rows : std::vector<int>();
  }
  const std::string list = op_arg(C, "rows");
  for (size_t at = 0; at < list.size();) {
    const size_t bar = std::min(list.find('|', at), list.size());
    const std::string part = list.substr(at, bar - at);
    char *end = nullptr;
    const long row = std::strtol(part.c_str(), &end, 10);
    /* A row is never negative (its step's place, shifted, and a child's plus one), nor text: one that is refuses
     * them all (an empty list), rather than reaching past the stack or meaning the first area. */
    if (part.empty() || !end || *end != 0 || row < 0 || row >= long(INT_MAX)) {
      return {};
    }
    rows.push_back(int(row));
    at = bar + 1;
  }
  std::sort(rows.begin(), rows.end());
  rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
  return rows;
}

/* index=, step=, child=, card=, to= and group= are places in lists: one given that isn't a whole number (abc, 1e6)
 * refuses the operator, rather than reading as the first place or as not given. */
static bool mask_places_ok(Context &C)
{
  for (const char *name : {"index", "step", "child", "card", "to", "group"}) {
    if (op_has_arg(C, name) && op_arg_int(C, name, INT_MIN) == INT_MIN) {
      report(ReportType::Error, std::string(name) + "= is a whole number");
      return false;
    }
  }
  return true;
}

static std::string mask_rows_text(const std::vector<int> &rows)
{
  std::string text;
  for (const int row : rows) {
    text += (text.empty() ? "" : "|") + std::to_string(row);
  }
  return text;
}

/* The card `index=` (and its step `step=`, default 0) of a layer, or null. */
static LayerMask *card_at(Layer &layer, int index)
{
  return index >= 0 && index < int(layer.masks.size()) ? &layer.masks[size_t(index)] : nullptr;
}

/* "is a raster layer", "is a media layer": what a layer with pixels and no shapes is. */
static std::string mask_pixel_layer_words(const Layer &layer)
{
  return layer.name + (layer.type == LayerType::Media ? " is a media layer" : " is a raster layer");
}

/* Whether a Shape Mask on `layer` can mask with `ids` (none of them a raster or media layer, and `layer` not one
 * either): false with a report saying why. */
static bool mask_shape_fits(const Document &doc, const Layer &layer, const std::vector<uint64_t> &ids)
{
  if (!layer_takes_shape_masks(layer)) {
    report(ReportType::Warning, mask_pixel_layer_words(layer) + ": it takes Alpha Masks only");
    return false;
  }
  if (const Layer *l = mask_layers_shapeless(doc, ids)) {
    report(ReportType::Warning, mask_pixel_layer_words(*l) + ": it masks in Alpha Masks only");
    return false;
  }
  return true;
}

/* kind= (SHAPE or ALPHA) of a new card on `layer` masking with `sources`: without it a Shape Mask, or an Alpha Mask
 * where a Shape Mask can't be (on a raster or media layer, or masking with one). False with a report for one
 * refused. */
static bool mask_kind_arg(Context &C, const Document &doc, const Layer &layer, const std::vector<uint64_t> &sources,
                          MaskKind *r_kind)
{
  const bool shapes = layer_takes_shape_masks(layer) && !mask_layers_shapeless(doc, sources);
  *r_kind = shapes ? MaskKind::Shape : MaskKind::Alpha;
  if (!op_has_arg(C, "kind")) {
    return true;
  }
  if (!mask_kind_from_identifier(op_arg(C, "kind"), r_kind)) {
    report(ReportType::Error, "kind is SHAPE or ALPHA");
    return false;
  }
  return *r_kind == MaskKind::Alpha || mask_shape_fits(doc, layer, sources);
}

/* One more layer a pattern is clipped to (Follow Draw Order) is masked with as the last one there is: under its line or
 * over it, and gone with it when hidden or not. */
static void mask_step_as_others(const LayerMask &card, MaskStep *step)
{
  for (auto s = card.steps.rbegin(); s != card.steps.rend(); ++s) {
    if (s->mode == MaskMode::Add && !s->group && !s->whole) {
      step->fills_only = s->fills_only;
      step->strokes_only = s->strokes_only;
      step->inside_stroke = s->inside_stroke;
      step->under = s->under;
      step->filled = s->filled;
      step->hidden_masks = s->hidden_masks;
      return;
    }
  }
}

/* What only Shape Masks have, taken off a card made an Alpha Mask: the names of what it had. (Mask With, Fill Every Shape
 * and Grow go along; its Fills then end at their lines' inner edge, as an Alpha Mask's do.) */
static std::vector<std::string> mask_card_drop_shape_settings(LayerMask &card)
{
  std::vector<std::string> dropped;
  const auto drop = [&](bool had, const char *name) {
    if (had && std::find(dropped.begin(), dropped.end(), name) == dropped.end()) {
      dropped.push_back(name);
    }
  };
  const auto plain = [&](auto &&self, MaskStep &s) -> void {
    drop(s.under || (s.fills_only && !s.inside_stroke), "Line");
    drop(s.extend != MaskExtend::None, "Extend");
    s.inside_stroke = s.under = false;
    s.extend = MaskExtend::None;
    for (MaskStep &child : s.children) {
      self(self, child);
    }
  };
  for (MaskStep &s : card.steps) {
    plain(plain, s);
  }
  drop(card.cuts != MaskCuts::All || card.end_lines, "Cut");
  card.cuts = MaskCuts::All;
  card.end_lines = card.end_lines_flat = false;
  card.line_reach = 0.0f;
  card.line_reach_keys = Channel<float>::by_hand();
  return dropped;
}

/* Whether any of what a layer draws is see-through, on this frame or another: itself or something in it faded, or a colour. */
static bool layer_see_through(const Layer &layer)
{
  const auto faded = [](const std::vector<Key<float>> &keys) {
    return std::any_of(keys.begin(), keys.end(), [](const Key<float> &k) { return k.value < 1.0f; });
  };
  if (layer.opacity < 1.0f || faded(layer.opacity_keys.keys) ||
      std::any_of(layer.opacity_keys.actions.begin(), layer.opacity_keys.actions.end(),
                  [&](const auto &action) { return faded(action.second); }))
  {
    return true;
  }
  bool see_through = false;
  const auto look = [&](const VectorDrawing &d) {
    see_through |= std::any_of(d.shapes.begin(), d.shapes.end(), [](const Shape &s) {
      return !s.hidden && ((s.has_fill && s.style.fill.a < 1.0f) || (s.has_outline && s.style.line.a < 1.0f));
    });
  };
  look(layer.drawing);
  /* (Only read.) */
  frame_drawings_each(const_cast<Layer &>(layer), [&](VectorDrawing &d) { look(d); });
  return see_through || std::any_of(layer.children.begin(), layer.children.end(), layer_see_through);
}

/* `own`, card `index` of `base`, as it masks a layer that was clipped to `base` (Convert Clip to Alpha Mask), which showed
 * only where `base` did: false where nothing need go along. What it can't be on that layer goes into `r_not_kept`. */
static bool mask_card_through_clip(const Document &doc, const Layer &base, size_t index, const Layer &layer, LayerMask &own,
                                   std::vector<std::string> &r_not_kept)
{
  const auto not_kept = [&](const char *name) {
    if (std::find(r_not_kept.begin(), r_not_kept.end(), name) == r_not_kept.end()) {
      r_not_kept.push_back(name);
    }
  };
  own.enabled = own.enabled && layer.clip_show;
  own.render = own.render && layer.clip_show;
  if (!own.enabled && !own.render) {
    return false;
  }
  if (own.kind == MaskKind::Alpha) {
    return true;
  }
  /* What it does to the base's lines alone isn't for this layer's: a mask on the lines leaves the fills to show it through. */
  if (own.cuts == MaskCuts::Lines) {
    not_kept("Affects Lines");
    return false;
  }
  if (own.cuts == MaskCuts::Fills) {
    not_kept("Affects Fills");
  }
  own.cuts = MaskCuts::All;
  own.end_lines = own.end_lines_flat = false;
  own.line_reach = 0.0f;
  own.line_reach_keys = Channel<float>::by_hand();
  /* (Line: Under draws the masking layer's lines over the base: this layer ends at their middle, as it did.) */
  const auto under = [](auto &&self, MaskStep &s) -> void {
    s.under = false;
    for (MaskStep &child : s.children) {
      self(self, child);
    }
  };
  for (MaskStep &s : own.steps) {
    under(under, s);
  }
  if (layer_takes_shape_masks(layer)) {
    return true;
  }
  /* (With every layer it masks by hidden, a Shape Mask masks nothing, where an Alpha Mask hides all.) */
  const std::vector<LayerMask> cards = layer_mask_cards(doc, base);
  if (index < cards.size() && cards[index].steps.empty()) {
    return false;
  }
  own.kind = MaskKind::Alpha;
  for (const std::string &name : mask_card_drop_shape_settings(own)) {
    not_kept(name.c_str());
  }
  for (const uint64_t id : mask_card_layers(own)) {
    const Layer *l = layer_find(doc, id);
    if (l && layer_see_through(*l)) {
      not_kept("Shape Mask by a see-through layer");
    }
  }
  return true;
}

/* A card put in among a layer's cards where its kind goes (layer_masks_place); its place. */
static int mask_card_insert(Layer &layer, LayerMask card)
{
  const size_t at = layer_masks_place(layer.masks, card.kind);
  layer.masks.insert(layer.masks.begin() + ptrdiff_t(at), std::move(card));
  return int(at);
}

/* An operator over several layers' masks that is refused part of the way (a Shape Mask one of them can't take) puts back
 * what it had written: refused, it makes no undo step, so the layers done before would have stayed changed. */
static OperatorType masks_or_none(OperatorType ot)
{
  ot.exec = [exec = std::move(ot.exec)](Context &C) {
    std::vector<std::pair<uint64_t, std::vector<LayerMask>>> were;
    for (const Layer *layer : document_layers_flat(*C.document)) {
      were.push_back({layer->id, layer->masks});
    }
    const OpStatus status = exec(C);
    if (status == OpStatus::Cancelled) {
      for (auto &[id, masks] : were) {
        if (Layer *layer = layer_find(*C.document, id); layer && !(layer->masks == masks)) {
          layer->masks = std::move(masks);
        }
      }
    }
    return status;
  };
  return ot;
}

/* The layers of layers="id|id" (names too), or those picked. */
static std::vector<Layer *> mask_pair(Context &C)
{
  if (!op_has_arg(C, "layers")) {
    return mask_targets(C);
  }
  std::vector<Layer *> pair;
  const std::string list = op_arg(C, "layers");
  size_t at = 0;
  while (at <= list.size()) {
    const size_t bar = std::min(list.find('|', at), list.size());
    if (Layer *l = layer_by_name_or_id(*C.document, list.substr(at, bar - at))) {
      if (std::find(pair.begin(), pair.end(), l) == pair.end()) {
        pair.push_back(l);
      }
    }
    at = bar + 1;
  }
  return pair;
}

/* The Joint Patch patch= names (its id), or the one between layers=. Null with a report when there is none. */
static JointPatch *joint_patch_arg(Context &C)
{
  Document &doc = *C.document;
  JointPatch *found = nullptr;
  if (op_has_arg(C, "patch")) {
    found = joint_patch_find(doc, std::strtoull(op_arg(C, "patch").c_str(), nullptr, 10));
  }
  else if (const std::vector<Layer *> pair = mask_pair(C); pair.size() == 2) {
    found = joint_patch_between(doc, pair[0]->id, pair[1]->id);
  }
  if (!found) {
    report(ReportType::Warning, "No such Joint Patch");
  }
  return found;
}

/* Both layers of a patch are drawn anew. */
static void joint_patch_touch(Document &doc, const JointPatch &patch)
{
  for (const uint64_t id : {patch.a, patch.b}) {
    if (Layer *l = layer_find(doc, id)) {
      layer_touch(*l);
    }
  }
}

static std::string joint_patch_names(Document &doc, const JointPatch &patch)
{
  const Layer *a = layer_find(doc, patch.a), *b = layer_find(doc, patch.b);
  return (a ? a->name : std::string()) + " and " + (b ? b->name : std::string());
}

/* length=, side=, ends=, crease=, shape=, enabled=, render= onto `patch` and its `settings`; false with a report for one
 * that can't be read. */
static bool joint_patch_args(Context &C, JointPatch &patch, JointSettings &settings)
{
  Document &doc = *C.document;
  for (const auto &[name, value] : {std::pair<const char *, float *>{"length", &settings.length}, {"side", &settings.side}}) {
    if (op_has_arg(C, name)) {
      const float given = op_arg_float(C, name, -1.0f);
      if (!(given >= 0.0f && given <= 1.0f)) {
        report(ReportType::Error, std::string(name) + " is 0 to 1");
        return false;
      }
      *value = given;
    }
  }
  if (op_has_arg(C, "ends")) {
    const std::string ends = op_arg(C, "ends");
    if (ends != "BRUSH" && ends != "FLAT") {
      report(ReportType::Error, "ends is BRUSH or FLAT");
      return false;
    }
    patch.flat = ends == "FLAT";
  }
  if (op_has_arg(C, "crease")) {
    const std::string crease = op_arg(C, "crease");
    if (crease != "WHEN_BENT" && crease != "ALWAYS" && crease != "SHAPE") {
      report(ReportType::Error, "crease is WHEN_BENT, ALWAYS or SHAPE");
      return false;
    }
    patch.crease = crease == "ALWAYS" ? JointCrease::Always :
                   crease == "SHAPE"  ? JointCrease::Shape :
                                        JointCrease::WhenBent;
  }
  if (op_has_arg(C, "shape")) {
    const Layer *shape = layer_by_name_or_id(doc, op_arg(C, "shape"));
    if (!shape || !shape->has_shapes() || shape->is_gradient() || shape->id == patch.a || shape->id == patch.b) {
      report(ReportType::Warning, "A patch shape is another vector layer");
      return false;
    }
    patch.shape = shape->id;
    patch.crease = op_has_arg(C, "crease") ? patch.crease : JointCrease::Shape;
  }
  patch.enabled = op_has_arg(C, "enabled") ? op_arg_bool(C, "enabled") : patch.enabled;
  patch.render = op_has_arg(C, "render") ? op_arg_bool(C, "render") : patch.render;
  return true;
}

/* `patch`'s shape: marked as one, or made where its crease wants one and it has none. False with a report where the two
 * don't overlap. */
static bool joint_patch_shape(Document &doc, JointPatch &patch)
{
  if (patch.crease == JointCrease::Shape && patch.shape == 0) {
    patch.shape = joint_shape_add(doc, patch);
    if (patch.shape == 0) {
      report(ReportType::Warning, "The two don't overlap on frame 0, where a patch shape goes");
      return false;
    }
  }
  if (Layer *shape = layer_find(doc, patch.shape); shape && !shape->patch_shape) {
    shape->patch_shape = true;
    layer_touch(*shape);
  }
  return true;
}

/* Whether the two share a fill colour, or neither has one. */
static bool joint_same_colour(const Document &doc, const Layer &a, const Layer &b)
{
  const auto colours = [&](const Layer &l) {
    std::vector<Color> out;
    for (const Shape &s : layer_drawing(doc, l).shapes) {
      if (s.has_fill && !s.merged_fill && !s.hidden) {
        out.push_back(s.style.fill);
      }
    }
    return out;
  };
  const std::vector<Color> p = colours(a), q = colours(b);
  const auto near = [](const Color &c, const Color &d) {
    constexpr float STEP = 0.75f / 255.0f;
    return std::abs(c.r - d.r) < STEP && std::abs(c.g - d.g) < STEP && std::abs(c.b - d.b) < STEP;
  };
  return (p.empty() && q.empty()) || std::any_of(p.begin(), p.end(), [&](const Color &c) {
           return std::any_of(q.begin(), q.end(), [&](const Color &d) { return near(c, d); });
         });
}

static std::string counted(int n, const char *one, const char *several)
{
  return std::to_string(n) + " " + (n == 1 ? one : several);
}

static std::string joint_number(float value)
{
  char text[32];
  std::snprintf(text, sizeof(text), "%g", double(value));
  return text;
}

/* A new patch between `a` and `b`, by the operator's arguments; its id, or 0 with a report. */
static uint64_t joint_patch_make(Context &C, uint64_t a, uint64_t b)
{
  Document &doc = *C.document;
  JointPatch patch;
  patch.a = a;
  patch.b = b;
  /* Pieces that bones move bend; others lie over each other, their crease always there and part of the way. */
  const bool bends = joint_patch_bends(doc, *layer_find(doc, a)) && joint_patch_bends(doc, *layer_find(doc, b));
  patch.crease = bends ? JointCrease::WhenBent : JointCrease::Always;
  JointSettings settings;
  if (!joint_patch_args(C, patch, settings)) {
    return 0;
  }
  if (!op_has_arg(C, "length")) {
    settings.length = patch.crease == JointCrease::Always ? 0.55f : 1.0f;
  }
  if (!op_has_arg(C, "side") || op_arg_bool(C, "side_by_corners")) {
    settings.side = joint_side_default(doc, patch);
  }
  if (!joint_patch_shape(doc, patch)) {
    return 0;
  }
  patch.id = doc.next_joint_patch++;
  settings.patch = patch.id;
  doc.joint_patches.push_back(patch);
  *joint_settings_of(doc, patch) = settings;
  joint_patch_touch(doc, patch);
  return patch.id;
}

static std::vector<OpProperty> joint_patch_props()
{
  const auto given = [](const OpArgs &args, const char *name, const char *value) {
    const auto it = args.find(name);
    return it != args.end() && it->second == value;
  };
  std::vector<OpProperty> props;
  props.push_back(op_bool_property("same_colour", "Same Colour Only",
                                   "Leave out pairs whose fills are different colours: joined, the fill would change colour "
                                   "at a crease's end",
                                   "1"));
  props.back().visible = [given](const OpArgs &args) { return given(args, "several", "1"); };
  for (const bool several : {false, true}) {
    OpProperty crease;
    crease.name = "crease";
    crease.label = "Crease";
    crease.description = "When the line inside the joined shape shows";
    crease.items = {{"WHEN_BENT", "When Bent"}, {"ALWAYS", "Always"}};
    crease.item_descriptions = {"None on frame 0: it appears and grows as the two bend, as an elbow's",
                                "Always there, running on from the corners between the two, as between locks of hair"};
    if (!several) {
      crease.items.push_back({"SHAPE", "Shape"});
      crease.item_descriptions.push_back("Joined only inside a shape of its own, and drawn as usual outside it");
    }
    crease.fallback = "WHEN_BENT";
    crease.expand = true;
    crease.visible = [given, several](const OpArgs &args) { return given(args, "several", "1") == several; };
    props.push_back(std::move(crease));
  }
  props.push_back(op_float_property("length", "Length", "How long the crease is on frame 0", "1", 0.0f, 1.0f, 0.01f));
  props.push_back(op_bool_property("side_by_corners", "Side by Corners",
                                   "Each crease grows from the clearer of its two corners, or from both where they are alike", "0"));
  props.back().visible = [given](const OpArgs &args) {
    return given(args, "several", "1") && !given(args, "crease", "SHAPE");
  };
  props.push_back(op_float_property("side", "Side", "Which corner the crease grows from: 0 the left one, 1 the right one, "
                                    "0.5 both the same", "0.5", 0.0f, 1.0f, 0.01f));
  for (OpProperty &p : props) {
    if (p.name == "length" || p.name == "side") {
      const bool side = p.name == "side";
      p.visible = [given, side](const OpArgs &args) {
        return !given(args, "crease", "SHAPE") && !(side && given(args, "side_by_corners", "1"));
      };
    }
  }
  return props;
}

void mask_operators_register()
{
  {
    OperatorType ot;
    ot.idname = "mask.joint_add";
    ot.name = "Joint Patch";
    ot.description = "Draw layers that overlap as one shape, with creases that grow as they bend";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.props = joint_patch_props();
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      std::vector<uint64_t> picked;
      for (const Layer *l : mask_pair(C)) {
        picked.push_back(l->id);
      }
      if (picked.size() < 2) {
        report(ReportType::Warning, "Pick two or more layers");
        return OpStatus::Cancelled;
      }
      const bool several = picked.size() > 2;
      std::vector<uint64_t> made;
      int other_colours = 0;
      if (!several) {
        const Layer &a = *layer_find(doc, picked[0]), &b = *layer_find(doc, picked[1]);
        if (const char *why = joint_patch_refused(a, b)) {
          report(ReportType::Warning, why);
          return OpStatus::Cancelled;
        }
        if (joint_patch_between(doc, a.id, b.id)) {
          report(ReportType::Info, a.name + " and " + b.name + " have a Joint Patch already");
          return OpStatus::Cancelled;
        }
      }
      for (size_t i = 0; i < picked.size(); i++) {
        for (size_t k = i + 1; k < picked.size(); k++) {
          const Layer &a = *layer_find(doc, picked[i]), &b = *layer_find(doc, picked[k]);
          if (several) {
            if (joint_patch_refused(a, b) || joint_patch_between(doc, a.id, b.id) || !joint_pieces_meet(doc, a, b)) {
              continue;
            }
            if ((!op_has_arg(C, "same_colour") || op_arg_bool(C, "same_colour")) && !joint_same_colour(doc, a, b)) {
              other_colours++;
              continue;
            }
          }
          const uint64_t id = joint_patch_make(C, picked[i], picked[k]);
          if (id == 0) {
            return OpStatus::Cancelled;
          }
          made.push_back(id);
        }
      }
      const std::string left_out =
          other_colours ? "Left out " + counted(other_colours, "pair", "pairs") + " with different colours" : "";
      if (made.empty()) {
        report(ReportType::Warning, other_colours ? left_out : "None of these overlap without a patch");
        return OpStatus::Cancelled;
      }
      const JointPatch first = *joint_patch_find(doc, made.front());
      const JointSettings settings = joint_settings(doc, first);
      op_arg_used(C, "several", several ? "1" : "0");
      op_arg_used(C, "crease", joint_crease_identifier(first.crease));
      op_arg_used(C, "side_by_corners", !op_has_arg(C, "side") || op_arg_bool(C, "side_by_corners") ? (several ? "1" : "0") : "0");
      op_arg_used(C, "length", joint_number(settings.length));
      if (!several) {
        op_arg_used(C, "side", joint_number(settings.side));
        for (int k = 0; k < 2; k++) {
          const Layer &l = *layer_find(doc, picked[size_t(k)]), &o = *layer_find(doc, picked[size_t(1 - k)]);
          const auto names = [&](const LayerMask &m) {
            return (m.enabled || m.render) && std::any_of(m.steps.begin(), m.steps.end(), [&](const MaskStep &s) {
              return std::find(s.layers.begin(), s.layers.end(), o.id) != s.layers.end();
            });
          };
          if (std::any_of(l.masks.begin(), l.masks.end(), names)) {
            report(ReportType::Info, l.name + " also has a mask by " + o.name +
                                         ", which still cuts it: turn it off if the joint looks cut");
          }
        }
        C.undo_name = "Joint Patch: " + joint_patch_names(doc, first);
        return OpStatus::Finished;
      }
      const std::string added = "Added " + counted(int(made.size()), "Joint Patch", "Joint Patches");
      report(ReportType::Info, left_out.empty() ? added : added + ". " + left_out);
      op_note(left_out.empty() ? added : added + ". " + left_out);
      C.undo_name = "Joint Patches";
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "mask.joint_set";
    ot.name = "Set Joint Patch";
    ot.description = "Change a Joint Patch, on both its layers";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document && !C.document->joint_patches.empty(); };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const JointPatch *patch = joint_patch_arg(C);
      if (!patch) {
        return OpStatus::Cancelled;
      }
      JointPatch now = *patch;
      JointSettings settings = joint_settings(doc, now);
      if (!joint_patch_args(C, now, settings) || !joint_patch_shape(doc, now)) {
        return OpStatus::Cancelled;
      }
      const uint64_t was = patch->shape;
      *joint_patch_find(doc, now.id) = now;
      JointSettings &kept = *joint_settings_of(doc, now);
      kept.length = settings.length;
      kept.side = settings.side;
      if (was != now.shape) {
        document_remove_patch_shape(doc, was);
      }
      joint_patch_touch(doc, now);
      C.undo_name = "Joint Patch: " + joint_patch_names(doc, now);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "mask.joint_remove";
    ot.name = "Remove Joint Patch";
    ot.description = "Remove a Joint Patch from both its layers, and its shape";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document && !C.document->joint_patches.empty(); };
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      const JointPatch *patch = joint_patch_arg(C);
      if (!patch) {
        return OpStatus::Cancelled;
      }
      const JointPatch gone = *patch;
      std::erase_if(doc.joint_patches, [&](const JointPatch &p) { return p.id == gone.id; });
      document_remove_patch_shape(doc, gone.shape);
      joint_patch_touch(doc, gone);
      C.undo_name = "Remove Joint Patch: " + joint_patch_names(doc, gone);
      return OpStatus::Finished;
    };
    operators().add(std::move(ot));
  }
  {
    OperatorType ot;
    ot.idname = "mask.add";
    ot.name = "Add Mask";
    ot.description = "Add a mask card to a layer, or a step to a card";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      Document &doc = *C.document;
      const int into = op_arg_int(C, "card", -1);
      /* empty=1: a card with nothing on it yet (Show All), for its areas to be added to. */
      if (op_arg_bool(C, "empty") && into < 0) {
        int added = 0;
        for (Layer *layer : mask_targets(C)) {
          LayerMask fresh;
          if (!mask_kind_arg(C, doc, *layer, {}, &fresh.kind) || !mask_kind_takes_args(C, fresh.kind) ||
              !mask_card_args(C, &fresh))
          {
            return OpStatus::Cancelled;
          }
          mask_card_insert(*layer, fresh);
          added++;
        }
        if (added == 0) {
          return OpStatus::Cancelled;
        }
        C.undo_name = "Add Mask";
        return OpStatus::Finished;
      }
      MaskStep step;
      if (!mask_sources(C, &step.layers)) {
        return OpStatus::Cancelled;
      }
      /* whole=SHOW or HIDE: the whole canvas, at the bottom of the stack or the group, where it's of use. */
      const std::string whole = op_arg(C, "whole");
      if (!whole.empty() && (whole != "SHOW" && whole != "HIDE")) {
        report(ReportType::Error, "whole is SHOW or HIDE");
        return OpStatus::Cancelled;
      }
      if (step.layers.empty() && whole.empty()) {
        report(ReportType::Warning, "Name the layers to mask with (sources=)");
        return OpStatus::Cancelled;
      }
      int count = 0;
      std::string undo;
      for (Layer *layer : mask_targets(C)) {
        LayerMask *card = into >= 0 ? card_at(*layer, into) : nullptr;
        if (into >= 0 && !card) {
          continue;
        }
        MaskStep own = step;
        const bool first = !card || card->steps.empty();
        if (card && card->follow_order && op_arg(C, "verb") == "ADD") {
          mask_step_as_others(*card, &own);
        }
        if (!op_has_arg(C, "mode") && !op_has_arg(C, "outside")) {
          /* Without a mode, as before rows: a first step adds, a later one keeps only inside. */
          mask_step_from_old_mode("", false, first, &own);
        }
        if (!mask_step_args(C, &own, first)) {
          return OpStatus::Cancelled;
        }
        if (card && (!mask_step_verb_arg(C, own) || !mask_kind_takes_args(C, card->kind))) {
          return OpStatus::Cancelled;
        }
        std::erase(own.layers, layer->id);
        if (!whole.empty()) {
          own = {};
          own.whole = true;
          own.mode = whole == "SHOW" ? MaskMode::Add : MaskMode::Subtract;
        }
        else if (own.layers.empty()) {
          report(ReportType::Warning, "A layer can't be its own mask");
          continue;
        }
        if (card && card->kind == MaskKind::Shape && !mask_shape_fits(doc, *layer, own.layers)) {
          return OpStatus::Cancelled;
        }
        if (card) {
          /* group=: into that group of the card, else on top of the stack. */
          const int into_group = op_arg_int(C, "group", -1);
          if (into_group >= 0 && into_group < int(card->steps.size()) && card->steps[size_t(into_group)].group) {
            MaskStep &group = card->steps[size_t(into_group)];
            group.children.insert(own.whole ? group.children.begin() : group.children.end(), own);
            mask_area_sync(doc, group);
          }
          else {
            card->steps.insert(own.whole ? card->steps.begin() : card->steps.end(), own);
          }
          undo = "Mask " + layer->name + ": " + mask_label(doc, *card);
          count++;
          continue;
        }
        LayerMask fresh;
        fresh.steps.push_back(own);
        mask_card_start_from_steps(fresh);
        if (!mask_kind_arg(C, doc, *layer, own.layers, &fresh.kind) || !mask_kind_takes_args(C, fresh.kind) ||
            !mask_card_args(C, &fresh))
        {
          return OpStatus::Cancelled;
        }
        if (std::find(layer->masks.begin(), layer->masks.end(), fresh) != layer->masks.end()) {
          continue;
        }
        mask_card_insert(*layer, fresh);
        undo = "Mask " + layer->name + ": " + mask_label(doc, fresh);
        count++;
      }
      if (count == 0) {
        return OpStatus::Cancelled;
      }
      C.undo_name = count == 1 ? undo : "Add Mask";
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.remove";
    ot.name = "Remove Mask";
    ot.description = "Remove a mask card, or one of its steps";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      Document &doc = *C.document;
      const int index = op_arg_int(C, "index", -1);
      const int step = op_arg_int(C, "step", -1);
      const int child = op_arg_int(C, "child", -1);
      /* -1 is "not given" here (all the cards, or the whole card): given, it is no place. */
      if ((op_has_arg(C, "index") && index < 0) || (op_has_arg(C, "step") && step < 0) ||
          (op_has_arg(C, "child") && child < 0))
      {
        return OpStatus::Cancelled;
      }
      int count = 0;
      std::string undo;
      for (Layer *layer : mask_targets(C)) {
        if (index >= 0 && step >= 0 && child >= 0) {
          LayerMask *inside = card_at(*layer, index);
          if (inside && step < int(inside->steps.size()) && child < int(inside->steps[size_t(step)].children.size())) {
            MaskStep &group = inside->steps[size_t(step)];
            group.children.erase(group.children.begin() + child);
            mask_area_sync(doc, group);
            undo = "Remove Masking Area " + layer->name + ": " + mask_label(doc, *inside);
            count++;
          }
          continue;
        }
        if (index < 0) {
          count += int(layer->masks.size());
          layer->masks.clear();
          undo = "Remove " + layer->name + "'s Masks";
          continue;
        }
        LayerMask *card = card_at(*layer, index);
        if (!card) {
          continue;
        }
        if (step >= 0 && step < int(card->steps.size()) && card->steps.size() > 1) {
          card->steps.erase(card->steps.begin() + step);
          undo = "Remove Mask Step " + layer->name + ": " + mask_label(doc, *card);
          count++;
          continue;
        }
        if (step >= int(card->steps.size())) {
          continue;
        }
        undo = "Remove Mask " + layer->name + ": " + mask_label(doc, *card);
        layer->masks.erase(layer->masks.begin() + index);
        count++;
      }
      if (count == 0) {
        return OpStatus::Cancelled;
      }
      C.undo_name = undo;
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.set";
    ot.name = "Change Mask";
    ot.description = "Change a mask card or one of its steps";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      Document &doc = *C.document;
      const int index = op_arg_int(C, "index", 0);
      const int step_index = op_arg_int(C, "step", 0);
      const int child = op_arg_int(C, "child", -1);
      if (op_has_arg(C, "child") && child < 0) {
        report(ReportType::Error, "child= is the place of a step inside a group, from 0");
        return OpStatus::Cancelled;
      }
      std::vector<uint64_t> sources;
      if (op_has_arg(C, "sources") && !mask_sources(C, &sources)) {
        return OpStatus::Cancelled;
      }
      int count = 0;
      std::string undo;
      /* Each card changed on a copy, put back only once every argument is taken: one refused leaves them all as
       * they were (a setting before it already written in, with no undo step, was a change Cancel didn't undo). */
      std::vector<std::pair<LayerMask *, LayerMask>> edits;
      std::vector<std::pair<LayerMask *, size_t>> syncs;
      for (Layer *layer : mask_targets(C)) {
        LayerMask *live = card_at(*layer, index);
        if (live && live->steps.empty() && step_index == 0 && child < 0) {
          /* An empty mask (Add Mask) has its own settings, its name, switches, Cut and Start With, but no step to
           * take a step's: those are checked on a spare one, so a refused one still refuses. */
          edits.emplace_back(live, *live);
          LayerMask *card = &edits.back().second;
          MaskStep spare;
          if (!mask_kind_takes_args(C, card->kind) || !mask_step_args(C, &spare, true) || !mask_card_args(C, card) ||
              !mask_step_verb_arg(C, spare))
          {
            return OpStatus::Cancelled;
          }
          undo = op_has_arg(C, "name") ? "Rename Mask: " + mask_card_name(*card, index)
                                       : std::string(card->enabled ? "Mask " : "Mask Off ") + layer->name + ": " +
                                             mask_label(doc, *card);
          count++;
          continue;
        }
        if (!live || step_index < 0 || step_index >= int(live->steps.size())) {
          continue;
        }
        if (child >= int(live->steps[size_t(step_index)].children.size())) {
          continue;
        }
        edits.emplace_back(live, *live);
        LayerMask *card = &edits.back().second;
        MaskStep &top = card->steps[size_t(step_index)];
        MaskStep &step = child >= 0 ? top.children[size_t(child)] : top;
        const MaskMode was = step.mode;
        if (!mask_kind_takes_args(C, card->kind) || !mask_step_args(C, &step, step_index == 0) ||
            !mask_card_args(C, card) || !mask_step_verb_arg(C, step))
        {
          return OpStatus::Cancelled;
        }
        /* A lone step's mode is the whole card's: Subtract alone starts from everything. */
        if (step.mode != was && card->steps.size() == 1 && !op_has_arg(C, "start") && !op_has_arg(C, "verb")) {
          mask_card_start_from_steps(*card);
        }
        if (op_has_arg(C, "sources")) {
          step.layers = sources;
          std::erase(step.layers, layer->id);
          /* As mask.add: an area naming nothing (only the layer masked, or no layer) is refused, not left empty. */
          if (step.layers.empty() && !step.whole && !step.group) {
            report(ReportType::Warning, "A layer can't be its own mask");
            return OpStatus::Cancelled;
          }
          if (card->kind == MaskKind::Shape && !mask_shape_fits(doc, *layer, step.layers)) {
            return OpStatus::Cancelled;
          }
        }
        if (op_has_arg(C, "area_name")) {
          step.name = op_arg(C, "area_name");
        }
        syncs.emplace_back(live, size_t(step_index));
        undo = op_has_arg(C, "name") ? "Rename Mask: " + mask_card_name(*card, index)
               : op_has_arg(C, "follow_order")
                   ? std::string(card->follow_order ? "Convert to Clip to Layers" : "Convert to Mask")
                   : std::string(card->enabled ? "Mask " : "Mask Off ") + layer->name + ": " + mask_label(doc, *card);
        count++;
      }
      if (count == 0) {
        return OpStatus::Cancelled;
      }
      for (auto &[live, edited] : edits) {
        *live = std::move(edited);
      }
      /* One card of a layer says where its pieces go: the last one ticked. */
      if (op_arg_bool(C, "follow_order")) {
        for (Layer *layer : mask_targets(C)) {
          const LayerMask *ticked = card_at(*layer, index);
          for (LayerMask &m : layer->masks) {
            m.follow_order = m.follow_order && (!ticked || !ticked->follow_order || &m == ticked);
          }
        }
      }
      /* A shared area's other uses follow once the cards are back: synced before, a use in the card edited was
       * written over by its copy. */
      for (const auto &[live, at] : syncs) {
        mask_area_sync(doc, live->steps[at]);
      }
      C.undo_name = undo;
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.move";
    ot.name = "Move Mask";
    ot.description = "Move a mask card, or one of its steps, to another place";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      const int from = op_arg_int(C, "index", -1), to = op_arg_int(C, "to", -1);
      std::vector<Layer *> targets = mask_targets(C);
      if (targets.empty()) {
        return OpStatus::Cancelled;
      }
      Layer &layer = *targets.front();
      if (op_has_arg(C, "step")) {
        LayerMask *card = card_at(layer, from);
        const int step = op_arg_int(C, "step", -1);
        const int n = card ? int(card->steps.size()) : 0;
        if (step < 0 || step >= n || to < 0 || to >= n || step == to) {
          return OpStatus::Cancelled;
        }
        const MaskStep s = card->steps[size_t(step)];
        card->steps.erase(card->steps.begin() + step);
        card->steps.insert(card->steps.begin() + to, s);
        C.undo_name = "Move Mask Step";
        return OpStatus::Finished;
      }
      const int n = int(layer.masks.size());
      if (from < 0 || from >= n || to < 0 || to >= n || from == to) {
        return OpStatus::Cancelled;
      }
      /* Each kind keeps to its own part of the list: Shape Masks above, Alpha Masks below. */
      if (layer.masks[size_t(to)].kind != layer.masks[size_t(from)].kind) {
        return OpStatus::Cancelled;
      }
      LayerMask m = layer.masks[size_t(from)];
      layer.masks.erase(layer.masks.begin() + from);
      layer.masks.insert(layer.masks.begin() + to, m);
      C.undo_name = "Move Mask";
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.duplicate";
    ot.name = "Duplicate Mask";
    ot.description = "Duplicate a mask card just below it";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      const int index = op_arg_int(C, "index", -1);
      std::vector<Layer *> targets = mask_targets(C);
      if (targets.empty() || index < 0 || index >= int(targets.front()->masks.size())) {
        return OpStatus::Cancelled;
      }
      Layer &layer = *targets.front();
      LayerMask copy = layer.masks[size_t(index)];
      /* Drivers follow the original. */
      copy.uid = 0;
      /* (A layer has one Clip to Layers.) */
      copy.follow_order = false;
      layer.masks.insert(layer.masks.begin() + index + 1, copy);
      C.undo_name = "Duplicate Mask " + layer.name + ": " + mask_label(*C.document, copy);
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.convert";
    ot.name = "Convert Mask";
    ot.description = "Make a mask card a Shape Mask or an Alpha Mask; Alpha drops shape settings";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      Document &doc = *C.document;
      const int index = op_arg_int(C, "index", -1);
      std::vector<Layer *> targets = mask_targets(C);
      LayerMask *card = targets.empty() ? nullptr : card_at(*targets.front(), index);
      if (!card) {
        return OpStatus::Cancelled;
      }
      Layer &layer = *targets.front();
      MaskKind kind = card->kind == MaskKind::Shape ? MaskKind::Alpha : MaskKind::Shape;
      if (op_has_arg(C, "kind") && !mask_kind_from_identifier(op_arg(C, "kind"), &kind)) {
        report(ReportType::Error, "kind is SHAPE or ALPHA");
        return OpStatus::Cancelled;
      }
      if (kind == card->kind) {
        return OpStatus::Cancelled;
      }
      LayerMask converted = *card;
      converted.kind = kind;
      if (kind == MaskKind::Shape) {
        /* Its Fills end where they did, at their lines' inner edge. */
        const auto inside = [](auto &&self, MaskStep &s) -> void {
          s.inside_stroke = s.fills_only;
          for (MaskStep &child : s.children) {
            self(self, child);
          }
        };
        for (MaskStep &s : converted.steps) {
          inside(inside, s);
        }
        if (!layer_mask_fits(doc, layer, converted)) {
          std::vector<uint64_t> named;
          const auto gather = [&](auto &&self, const MaskStep &s) -> void {
            named.insert(named.end(), s.layers.begin(), s.layers.end());
            for (const MaskStep &child : s.children) {
              self(self, child);
            }
          };
          for (const MaskStep &s : converted.steps) {
            gather(gather, s);
          }
          mask_shape_fits(doc, layer, named);
          return OpStatus::Cancelled;
        }
      }
      else {
        const std::vector<std::string> dropped = mask_card_drop_shape_settings(converted);
        if (!dropped.empty()) {
          std::string names;
          for (size_t i = 0; i < dropped.size(); i++) {
            names += (i == 0 ? "" : i + 1 == dropped.size() ? " and " : ", ") + dropped[i];
          }
          report(ReportType::Info, "Its " + names + (dropped.size() == 1 ? " was" : " were") +
                                       " dropped: an Alpha Mask has none");
        }
      }
      layer.masks.erase(layer.masks.begin() + index);
      const int at = mask_card_insert(layer, converted);
      if (C.wm && C.wm->mask_area_pick.layer == layer.id && C.wm->mask_area_pick.card == index) {
        C.wm->mask_area_pick.card = at;
      }
      C.undo_name = std::string("Convert to ") + (kind == MaskKind::Shape ? "Shape Mask" : "Alpha Mask");
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.copy";
    ot.name = "Copy Mask";
    ot.description = "Copy a mask card, for Paste Mask";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C) || !C.wm) {
        return OpStatus::Cancelled;
      }
      std::vector<Layer *> targets = mask_targets(C);
      const LayerMask *card = targets.empty() ? nullptr : card_at(*targets.front(), op_arg_int(C, "index", -1));
      if (!card) {
        return OpStatus::Cancelled;
      }
      C.wm->mask_clipboard = {*card};
      C.wm->mask_clipboard_layers = CopiedLayers::of(*C.document);
      report(ReportType::Info, "Copied " + mask_card_name(*card, op_arg_int(C, "index", 0)));
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.paste";
    ot.name = "Paste Mask";
    ot.description = "Paste the copied mask card; Shape Masks can't go on raster or media layers";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return mask_poll(C) && C.wm && !C.wm->mask_clipboard.empty(); };
    ot.exec = [](Context &C) {
      if (!C.wm || C.wm->mask_clipboard.empty()) {
        return OpStatus::Cancelled;
      }
      Document &doc = *C.document;
      int count = 0;
      std::string undo;
      for (Layer *layer : mask_targets(C)) {
        LayerMask card = C.wm->mask_clipboard.front();
        /* Drivers follow the original. */
        card.uid = 0;
        /* Layers deleted since, or of another file, go from it: their ids are nothing here, or another layer's. */
        int gone = 0;
        const auto there = [&](std::vector<uint64_t> &ids) {
          gone += int(std::erase_if(ids, [&](uint64_t id) { return !C.wm->mask_clipboard_layers.holds(doc, id); }));
          std::erase(ids, layer->id);
        };
        const bool had_steps = !card.steps.empty();
        for (MaskStep &step : card.steps) {
          there(step.layers);
          for (MaskStep &child : step.children) {
            there(child.layers);
          }
          std::erase_if(step.children, mask_step_empty);
        }
        std::erase_if(card.steps, [](const MaskStep &s) { return mask_step_empty(s) && !s.group; });
        if (gone > 0 && had_steps && card.steps.empty()) {
          report(ReportType::Warning, "The layers the copied mask uses aren't in this file");
          continue;
        }
        if (!layer_mask_fits(doc, *layer, card)) {
          report(ReportType::Warning, layer_takes_shape_masks(*layer)
                                          ? "A Shape Mask can't mask with a raster or media layer"
                                          : mask_pixel_layer_words(*layer) + ": it takes Alpha Masks only");
          continue;
        }
        card.follow_order = card.follow_order && std::none_of(layer->masks.begin(), layer->masks.end(), mask_card_is_clip);
        mask_card_insert(*layer, card);
        undo = "Paste Mask " + layer->name + ": " + mask_label(doc, card);
        count++;
      }
      if (count == 0) {
        return OpStatus::Cancelled;
      }
      C.undo_name = count == 1 ? undo : "Paste Mask";
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    /* Two layers that meet (a head and an ear) each cut the other's lines where they join, so they
     * read as one shape: what took two rows and five settings each. */
    OperatorType ot;
    ot.idname = "mask.join_lines";
    ot.name = "Join Lines";
    ot.description = "Join two layers' lines so they end where they meet";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document != nullptr; };
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      Document &doc = *C.document;
      std::vector<Layer *> pair;
      if (op_has_arg(C, "layers")) {
        const std::string list = op_arg(C, "layers");
        size_t at = 0;
        while (at <= list.size()) {
          const size_t bar = std::min(list.find('|', at), list.size());
          if (Layer *l = layer_by_name_or_id(doc, list.substr(at, bar - at))) {
            if (std::find(pair.begin(), pair.end(), l) == pair.end()) {
              pair.push_back(l);
            }
          }
          at = bar + 1;
        }
      }
      else {
        pair = mask_targets(C);
      }
      if (pair.size() != 2) {
        report(ReportType::Warning, "Join Lines takes two layers (pick both)");
        return OpStatus::Cancelled;
      }
      /* Each gets a Shape Mask by the other. */
      if (!mask_shape_fits(doc, *pair[0], {pair[1]->id}) || !mask_shape_fits(doc, *pair[1], {pair[0]->id})) {
        return OpStatus::Cancelled;
      }
      /* Which is drawn lower: it keeps its whole fill. */
      const std::vector<const Layer *> order = draw_order_layers(doc, [](const Layer &) { return true; });
      const auto place = [&](const Layer *l) {
        return int(std::find(order.begin(), order.end(), l) - order.begin());
      };
      if (place(pair[0]) > place(pair[1])) {
        std::swap(pair[0], pair[1]);
      }
      for (int k = 0; k < 2; k++) {
        Layer &target = *pair[size_t(k)];
        const uint64_t source = pair[size_t(1 - k)]->id;
        /* A card of its own: hide the other's fills (inside their lines), ending lines there. */
        LayerMask *card = nullptr;
        for (LayerMask &m : target.masks) {
          /* (An Alpha Mask by the same layer is something else, left as it is, and so is a clip to it.) */
          if (m.kind == MaskKind::Shape && !mask_card_is_clip(m) && m.steps.size() == 1 &&
              m.steps.front().layers == std::vector<uint64_t>{source})
          {
            card = &m;
            break;
          }
        }
        if (!card) {
          LayerMask fresh;
          fresh.steps.emplace_back();
          fresh.steps.front().layers = {source};
          card = &target.masks[size_t(mask_card_insert(target, std::move(fresh)))];
        }
        MaskStep &step = card->steps.front();
        step.mode = MaskMode::Subtract;
        step.invert = false;
        step.fills_only = true;
        step.strokes_only = false;
        step.filled = false;
        step.inside_stroke = true;
        step.extend = MaskExtend::None;
        card->start_shown = true;
        card->enabled = true;
        card->render = true;
        card->end_lines = true;
        card->end_lines_flat = false;
        card->cuts = k == 0 ? MaskCuts::Lines : MaskCuts::All;
      }
      C.undo_name = "Join Lines: " + pair[0]->name + " and " + pair[1]->name;
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  /* Clip to Below on the targets: set 1 or 0, or -1 to turn it over (on unless all that can be are). */
  static const auto clip_to_below = [](Context &C, int set) {
    Document &doc = *C.document;
    std::vector<Layer *> targets = mask_targets(C);
    if (targets.empty()) {
      return OpStatus::Cancelled;
    }
    const bool on = set >= 0 ? set == 1 : !layers_clip_state(doc, {targets.begin(), targets.end()}).on;
    int count = 0;
    std::string undo;
    for (Layer *layer : targets) {
      if (layer->clip_to_below == on) {
        continue;
      }
      if (on && !layer_clip_base(doc, *layer)) {
        report(ReportType::Info, layer->name + " has no layer below to clip to");
        continue;
      }
      layer->clip_to_below = on;
      layer->clip_show = true;
      const Layer *base = layer_clip_base(doc, *layer);
      undo = on ? "Clip " + layer->name + " to " + (base ? base->name : std::string("Below"))
                : "Release " + layer->name + "'s Clip";
      count++;
    }
    if (count == 0) {
      return OpStatus::Cancelled;
    }
    C.undo_name = count == 1 ? undo : (on ? "Clip to Below" : "Release Clips");
    return OpStatus::Finished;
  };
  {
    OperatorType ot;
    ot.idname = "mask.clip_to_below";
    ot.name = "Clip to Below";
    ot.description = "Show the layer only where the layer below shows, as faint as it is there";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      if (op_has_arg(C, "exclude_strokes") && !op_has_arg(C, "set")) {
        const bool exclude = op_arg_bool(C, "exclude_strokes");
        int count = 0;
        for (Layer *layer : mask_targets(C)) {
          count += layer->clip_exclude_strokes != exclude ? 1 : 0;
          layer->clip_exclude_strokes = exclude;
        }
        if (count == 0) {
          return OpStatus::Cancelled;
        }
        C.undo_name = exclude ? "Clip Excluding Strokes" : "Clip Including Strokes";
        return OpStatus::Finished;
      }
      /* The card's eye. */
      if (op_has_arg(C, "show") && !op_has_arg(C, "set")) {
        const bool show = op_arg_bool(C, "show");
        int count = 0;
        for (Layer *layer : mask_targets(C)) {
          count += layer->clip_show != show ? 1 : 0;
          layer->clip_show = show;
        }
        if (count == 0) {
          return OpStatus::Cancelled;
        }
        C.undo_name = show ? "Show Clip" : "Hide Clip";
        return OpStatus::Finished;
      }
      /* Exclude Strokes with set=: as part of the clip, put back if the clip changes nothing. */
      std::vector<std::pair<Layer *, bool>> was;
      if (op_has_arg(C, "exclude_strokes")) {
        for (Layer *layer : mask_targets(C)) {
          was.emplace_back(layer, layer->clip_exclude_strokes);
          layer->clip_exclude_strokes = op_arg_bool(C, "exclude_strokes");
        }
      }
      const OpStatus status = clip_to_below(C, op_has_arg(C, "set") ? int(op_arg_bool(C, "set")) : -1);
      if (status != OpStatus::Finished) {
        for (const auto &[layer, exclude] : was) {
          layer->clip_exclude_strokes = exclude;
        }
      }
      return status;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    /* A pattern on several layers: a mask adding them all that follows Draw Order, so each piece goes with its layer.
     * line= (OVER or UNDER the layers' lines) is the card's, for all of them; given without sources=, it sets the card
     * there is. */
    OperatorType ot;
    ot.idname = "mask.clip_to_layers";
    ot.name = "Clip to Layers";
    ot.description = "Show a layer only on the layers named, each piece in that layer's place";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      Layer *layer = op_has_arg(C, "layer") ? layer_by_name_or_id(doc, op_arg(C, "layer")) : document_active_layer(doc);
      if (!layer) {
        return OpStatus::Cancelled;
      }
      const std::string line = op_arg(C, "line");
      if (op_has_arg(C, "line") && line != "OVER" && line != "UNDER") {
        report(ReportType::Error, "line is OVER or UNDER");
        return OpStatus::Cancelled;
      }
      if (!line.empty() && !op_has_arg(C, "sources")) {
        const auto clip = std::find_if(layer->masks.begin(), layer->masks.end(), mask_card_is_clip);
        if (clip == layer->masks.end()) {
          report(ReportType::Warning, layer->name + " isn't clipped to layers yet (sources=)");
          return OpStatus::Cancelled;
        }
        LayerMask card = *clip;
        if (line == "UNDER" && card.kind == MaskKind::Alpha) {
          if (!mask_shape_fits(doc, *layer, mask_card_layers(card))) {
            return OpStatus::Cancelled;
          }
          card.kind = MaskKind::Shape;
        }
        for (MaskStep &s : card.steps) {
          mask_clip_step_set(card, line == "UNDER", &s);
        }
        if (card == *clip) {
          return OpStatus::Cancelled;
        }
        layer->masks.erase(clip);
        mask_card_insert(*layer, std::move(card));
        C.undo_name = line == "UNDER" ? "Clip Under Lines" : "Clip Over Lines";
        return OpStatus::Finished;
      }
      std::vector<uint64_t> named;
      if (!mask_sources(C, &named)) {
        return OpStatus::Cancelled;
      }
      /* The lowest first, as the layers are drawn; one inside a group named too goes by the group. */
      std::vector<uint64_t> sources;
      for (const Layer *l : document_layers_flat(doc)) {
        bool wanted = l->id != layer->id && std::find(named.begin(), named.end(), l->id) != named.end();
        for (const Layer *p = layer_parent(doc, l->id); wanted && p; p = layer_parent(doc, p->id)) {
          wanted = p->id != layer->id && std::find(named.begin(), named.end(), p->id) == named.end();
        }
        if (wanted) {
          sources.insert(sources.begin(), l->id);
        }
      }
      if (sources.empty()) {
        report(ReportType::Warning, "Name other layers to clip " + layer->name + " to (sources=)");
        return OpStatus::Cancelled;
      }
      MaskKind kind = MaskKind::Shape;
      if (!mask_kind_arg(C, doc, *layer, sources, &kind)) {
        return OpStatus::Cancelled;
      }
      /* Clipped to layers already: these join them. (In a mask of the other kind they would cut what the first leaves.) */
      int at = -1;
      for (size_t i = 0; i < layer->masks.size() && at < 0; i++) {
        const LayerMask &m = layer->masks[i];
        const bool fits = m.kind == kind || !op_has_arg(C, "kind");
        at = fits && mask_card_is_clip(m) ? int(i) : -1;
      }
      if (at >= 0) {
        kind = layer->masks[size_t(at)].kind;
        if (kind == MaskKind::Shape && mask_layers_shapeless(doc, sources)) {
          if (op_has_arg(C, "kind")) {
            mask_shape_fits(doc, *layer, sources);
            return OpStatus::Cancelled;
          }
          /* One with pixels only: the card masks with all of them as they are drawn from then on. */
          LayerMask card = layer->masks[size_t(at)];
          kind = card.kind = MaskKind::Alpha;
          if (std::any_of(card.steps.begin(), card.steps.end(), [](const MaskStep &s) { return s.under; })) {
            report(ReportType::Info, mask_pixel_layer_words(*mask_layers_shapeless(doc, sources)) +
                                         ": the clip goes over the lines with it");
          }
          for (MaskStep &s : card.steps) {
            mask_clip_step_set(card, false, &s);
          }
          layer->masks.erase(layer->masks.begin() + at);
          at = mask_card_insert(*layer, std::move(card));
        }
      }
      if (at < 0) {
        LayerMask card;
        card.kind = kind;
        card.start_shown = false;
        card.follow_order = true;
        for (LayerMask &m : layer->masks) {
          m.follow_order = false;
        }
        at = mask_card_insert(*layer, std::move(card));
      }
      LayerMask &card = layer->masks[size_t(at)];
      int added = 0;
      for (const uint64_t id : sources) {
        if (std::any_of(card.steps.begin(), card.steps.end(), [&](const MaskStep &s) {
              return s.mode == MaskMode::Add && s.layers == std::vector<uint64_t>{id};
            }))
        {
          continue;
        }
        MaskStep step;
        step.mode = MaskMode::Add;
        step.layers = {id};
        /* Its layer hidden, the piece on it goes too. */
        step.hidden_masks = false;
        mask_clip_step_set(card, true, &step);
        mask_step_as_others(card, &step);
        added++;
        card.steps.push_back(std::move(step));
      }
      if (added == 0) {
        report(ReportType::Info, layer->name + " is clipped to them already");
        return OpStatus::Cancelled;
      }
      if (!line.empty()) {
        for (MaskStep &s : card.steps) {
          mask_clip_step_set(card, line == "UNDER", &s);
        }
      }
      if (C.wm) {
        /* (Its list has no rows to pick: X over one is that one alone.) */
        C.wm->mask_area_pick = {layer->id, at, -1, -1};
        C.wm->mask_area_rows.clear();
      }
      C.undo_name = "Clip to Layers";
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    /* Clip to Below made an Alpha Mask of the layer it clips to, which stays on that layer. */
    OperatorType ot;
    ot.idname = "mask.clip_convert";
    ot.name = "Convert Clip to Alpha Mask";
    ot.description = "Make the clip an Alpha Mask, kept on that layer wherever either goes";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      Document &doc = *C.document;
      int count = 0;
      bool fills_lost = false;
      std::vector<std::string> not_kept;
      std::vector<std::pair<Layer *, const Layer *>> clips;
      const auto add = [&](Layer &layer) {
        const Layer *base = layer.clip_to_below ? layer_clip_base(doc, layer) : nullptr;
        if (base && std::none_of(clips.begin(), clips.end(), [&](const auto &c) { return c.first == &layer; })) {
          clips.emplace_back(&layer, base);
        }
      };
      for (Layer *layer : mask_targets(C)) {
        add(*layer);
      }
      /* Those clipped above one converted go with it: left, they would be clipped to that one instead. */
      const size_t picked = clips.size();
      for (size_t i = 0; i < picked; i++) {
        int at = 0;
        std::vector<Layer> *list = layer_container(doc, clips[i].first->id, &at);
        for (int k = at - 1; list && k >= 0 && (*list)[size_t(k)].clip_to_below; k--) {
          add((*list)[size_t(k)]);
        }
      }
      for (const auto &[layer, base] : clips) {
        LayerMask card;
        card.kind = MaskKind::Alpha;
        card.name = "Clip to " + base->name;
        card.start_shown = false;
        card.enabled = card.render = layer->clip_show;
        MaskStep step;
        step.mode = MaskMode::Add;
        step.layers = {base->id};
        /* Hidden, it hides this layer, as the clip does. */
        step.hidden_masks = false;
        card.steps.push_back(std::move(step));
        fills_lost |= layer->clip_exclude_strokes;
        layer->masks.push_back(std::move(card));
        /* That layer showed only through its own masks, which an Alpha Mask by it leaves out: they are this one's too. */
        for (size_t i = 0; i < base->masks.size(); i++) {
          LayerMask own = base->masks[i];
          if (mask_card_through_clip(doc, *base, i, *layer, own, not_kept)) {
            mask_card_insert(*layer, std::move(own));
          }
        }
        layer->clip_to_below = false;
        count++;
      }
      if (count == 0) {
        report(ReportType::Info, "No clip to convert");
        return OpStatus::Cancelled;
      }
      if (clips.size() > picked) {
        report(ReportType::Info, "The layers clipped above were converted too, as they were clipped to the same layer");
      }
      if (fills_lost) {
        report(ReportType::Info, "Fills Only was left out: an Alpha Mask takes the layer whole");
      }
      if (!not_kept.empty()) {
        std::string names;
        for (size_t i = 0; i < not_kept.size(); i++) {
          names += (i == 0 ? "" : i + 1 == not_kept.size() ? " and " : ", ") + not_kept[i];
        }
        report(ReportType::Warning, "The masks of the layer clipped to can't all be this layer's as they are (" + names +
                                        "): it may show a little differently");
      }
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    /* The older name: turns Clip to Below on. */
    OperatorType ot;
    ot.idname = "mask.with_layer_below";
    ot.name = "Mask With Layer Below";
    ot.description = "Clip to Below, on (see mask.clip_to_below)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) { return clip_to_below(C, 1); };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.group";
    ot.name = "Add Masking Group";
    ot.description = "Add a group to the top of a mask card's stack";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      const int index = op_arg_int(C, "index", 0);
      int count = 0;
      for (Layer *layer : mask_targets(C)) {
        LayerMask *card = card_at(*layer, index);
        if (!card) {
          continue;
        }
        MaskStep group;
        group.group = true;
        group.show_expanded = true;
        group.name = op_arg(C, "name", "Group");
        mask_step_set_verb(group, card->start_shown ? MaskVerb::Remove : MaskVerb::Add);
        if (!mask_step_verb_arg(C, group)) {
          return OpStatus::Cancelled;
        }
        card->steps.push_back(std::move(group));
        count++;
      }
      return count ? OpStatus::Finished : OpStatus::Cancelled;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.area_move";
    ot.name = "Move Masking Area";
    ot.description = "Move a mask step to another place in its stack";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      Document &doc = *C.document;
      const std::vector<Layer *> targets = mask_targets(C);
      LayerMask *card = targets.empty() ? nullptr : card_at(*targets.front(), op_arg_int(C, "index", 0));
      const int step = op_arg_int(C, "step", -1), child = op_arg_int(C, "child", -1);
      int to = op_arg_int(C, "to", 0), group = op_arg_int(C, "group", -1);
      if (!card) {
        return OpStatus::Cancelled;
      }
      std::vector<MaskStep> &steps = card->steps;
      /* rows=: several in the stack together, keeping their order. */
      if (op_has_arg(C, "rows")) {
        const std::vector<int> rows = mask_rows_arg(C);
        for (const int row : rows) {
          const int at = row >> 8;
          if ((row & 0xff) != 0 || at >= int(steps.size()) || at == group || (group >= 0 && steps[size_t(at)].group)) {
            return OpStatus::Cancelled;
          }
        }
        if (rows.empty() || (group >= 0 && (group >= int(steps.size()) || !steps[size_t(group)].group))) {
          return OpStatus::Cancelled;
        }
        std::vector<MaskStep> moved;
        for (const int row : rows) {
          moved.push_back(steps[size_t(row >> 8)]);
        }
        for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
          const int at = *it >> 8;
          steps.erase(steps.begin() + at);
          group -= group > at ? 1 : 0;
          to -= group < 0 && to > at ? 1 : 0;
        }
        std::vector<MaskStep> &into = group >= 0 ? steps[size_t(group)].children : steps;
        for (MaskStep &s : moved) {
          s.global = group >= 0 ? 0 : s.global;
        }
        into.insert(into.begin() + std::clamp(to, 0, int(into.size())), moved.begin(), moved.end());
        if (group >= 0) {
          mask_area_sync(doc, steps[size_t(group)]);
        }
        if (C.wm) {
          C.wm->mask_area_rows.clear();
          C.wm->mask_area_pick.layer = 0;
        }
        C.undo_name = "Move Masking Areas";
        return OpStatus::Finished;
      }
      if (step < 0 || step >= int(steps.size())) {
        return OpStatus::Cancelled;
      }
      if (child >= int(steps[size_t(step)].children.size()) || (child < 0 && group == step) ||
          (group >= 0 && (group >= int(steps.size()) || !steps[size_t(group)].group)) ||
          (group >= 0 && child < 0 && steps[size_t(step)].group))
      {
        return OpStatus::Cancelled;
      }
      /* Out of its place, keeping `group` and `to` meaning what they meant. */
      MaskStep moved;
      if (child >= 0) {
        std::vector<MaskStep> &kids = steps[size_t(step)].children;
        moved = kids[size_t(child)];
        kids.erase(kids.begin() + child);
        mask_area_sync(doc, steps[size_t(step)]);
        if (group == step && to > child) {
          to--;
        }
      }
      else {
        moved = steps[size_t(step)];
        steps.erase(steps.begin() + step);
        if (group > step) {
          group--;
        }
        if (group < 0 && to > step) {
          to--;
        }
      }
      if (group >= 0) {
        std::vector<MaskStep> &kids = steps[size_t(group)].children;
        moved.global = 0;
        kids.insert(kids.begin() + std::clamp(to, 0, int(kids.size())), moved);
        mask_area_sync(doc, steps[size_t(group)]);
      }
      else {
        steps.insert(steps.begin() + std::clamp(to, 0, int(steps.size())), moved);
      }
      C.undo_name = "Move Masking Area";
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.area_delete_hovered";
    ot.name = "Delete Masking Area";
    ot.description = "Delete the masking area under the mouse";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document && C.wm && C.wm->mask_area_hover.layer != 0; };
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      const WindowManager::MaskAreaHover hover = C.wm->mask_area_hover;
      const int row = (hover.step << 8) | (hover.child + 1);
      const std::vector<int> rows = mask_rows_hovered(C, row);
      const OpStatus status = operator_call(C, "mask.areas_delete", {{"layer", std::to_string(hover.layer)},
                                                                     {"index", std::to_string(hover.card)},
                                                                     {"rows", mask_rows_text(rows)}});
      C.wm->mask_area_hover = {};
      return status;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.areas_delete";
    ot.name = "Delete Masking Areas";
    ot.description = "Delete the picked masking areas";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      const std::vector<int> rows = mask_rows_arg(C);
      const std::string index = op_arg(C, "index", "0");
      const std::vector<Layer *> targets = mask_targets(C);
      if (rows.empty() || targets.empty()) {
        return OpStatus::Cancelled;
      }
      /* From the top down, so what's left keeps its place: inside a group before the group. */
      for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
        OpArgs args = {{"layer", std::to_string(targets.front()->id)}, {"index", index}, {"step", std::to_string(*it >> 8)}};
        if ((*it & 0xff) != 0) {
          args["child"] = std::to_string((*it & 0xff) - 1);
        }
        operator_call(C, "mask.remove", args);
      }
      if (C.wm) {
        C.wm->mask_area_rows.clear();
        C.wm->mask_area_pick.layer = 0;
      }
      C.undo_name = "Delete Masking Areas";
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.areas_duplicate";
    ot.name = "Duplicate Masking Areas";
    ot.description = "Duplicate the picked masking areas";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      Document &doc = *C.document;
      const std::vector<int> rows = mask_rows_arg(C);
      const std::vector<Layer *> targets = mask_targets(C);
      const int index = op_arg_int(C, "index", 0);
      LayerMask *card = targets.empty() ? nullptr : card_at(*targets.front(), index);
      if (rows.empty() || !card) {
        return OpStatus::Cancelled;
      }
      if (mask_card_is_clip(*card)) {
        report(ReportType::Info, "Clip to Layers lists each layer once");
        return OpStatus::Cancelled;
      }
      for (const int row : rows) {
        const int step = row >> 8, child = (row & 0xff) - 1;
        if (step >= int(card->steps.size()) ||
            (child >= 0 && child >= int(card->steps[size_t(step)].children.size())))
        {
          return OpStatus::Cancelled;
        }
      }
      /* From the top down, so the places below stay as they were: inside a group before the group. */
      for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
        const int step = *it >> 8, child = (*it & 0xff) - 1;
        if (child >= 0) {
          std::vector<MaskStep> &kids = card->steps[size_t(step)].children;
          const MaskStep copy = kids[size_t(child)];
          kids.insert(kids.begin() + child + 1, copy);
          mask_area_sync(doc, card->steps[size_t(step)]);
        }
        else {
          const MaskStep copy = card->steps[size_t(step)];
          card->steps.insert(card->steps.begin() + step + 1, copy);
        }
      }
      /* The copies picked, where they are now: each moved up by the copies made below it. */
      if (C.wm) {
        std::vector<int> picked;
        for (const int row : rows) {
          const int step = row >> 8, child = (row & 0xff) - 1;
          const int stacks_below = int(std::count_if(rows.begin(), rows.end(), [&](int r) {
            return (r & 0xff) == 0 && (r >> 8) < step;
          }));
          if (child < 0) {
            picked.push_back((step + 1 + stacks_below) << 8);
          }
          else {
            const int kids_below = int(std::count_if(rows.begin(), rows.end(), [&](int r) {
              return (r >> 8) == step && (r & 0xff) != 0 && (r & 0xff) - 1 < child;
            }));
            picked.push_back(((step + stacks_below) << 8) | (child + 2 + kids_below));
          }
        }
        C.wm->mask_area_rows = picked;
        const int top = picked.back();
        C.wm->mask_area_pick = {targets.front()->id, index, top >> 8, (top & 0xff) - 1};
      }
      C.undo_name = rows.size() == 1 ? "Duplicate Masking Area" : "Duplicate Masking Areas";
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.area_duplicate_hovered";
    ot.name = "Duplicate Masking Area";
    ot.description = "Duplicate the masking area under the mouse";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) { return C.document && C.wm && C.wm->mask_area_hover.layer != 0; };
    ot.exec = [](Context &C) {
      const WindowManager::MaskAreaHover hover = C.wm->mask_area_hover;
      const int row = (hover.step << 8) | (hover.child + 1);
      const std::vector<int> rows = mask_rows_hovered(C, row);
      return operator_call(C, "mask.areas_duplicate", {{"layer", std::to_string(hover.layer)},
                                                      {"index", std::to_string(hover.card)},
                                                      {"rows", mask_rows_text(rows)}});
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.areas_set";
    ot.name = "Convert Masking Areas";
    ot.description = "Change all the picked masking areas at once";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      const std::vector<int> rows = mask_rows_arg(C);
      const std::vector<Layer *> targets = mask_targets(C);
      if (rows.empty() || targets.empty()) {
        return OpStatus::Cancelled;
      }
      const int index = op_arg_int(C, "index", 0);
      const auto step_at = [&](int row) -> const MaskStep * {
        const LayerMask *card = card_at(*targets.front(), index);
        if (!card || (row >> 8) >= int(card->steps.size())) {
          return nullptr;
        }
        const MaskStep &top = card->steps[size_t(row >> 8)];
        const int child = (row & 0xff) - 1;
        return child < 0 ? &top : child < int(top.children.size()) ? &top.children[size_t(child)] : nullptr;
      };
      /* All the rows or none: one refused puts back those converted before it. */
      const std::vector<LayerMask> was = targets.front()->masks;
      int count = 0;
      bool given = false;
      for (const int row : rows) {
        OpArgs args = {{"layer", std::to_string(targets.front()->id)}, {"index", std::to_string(index)},
                       {"step", std::to_string(row >> 8)}};
        /* What an area can't have it is passed over for: a group or the whole canvas has no shape of its own, and Line
         * goes with Fills. */
        const MaskStep *step = step_at(row);
        const bool shape = step && !step->group && !step->whole;
        for (const char *name : {"verb", "invert", "grow", "shape", "filled", "line"}) {
          if (!op_has_arg(C, name)) {
            continue;
          }
          given = true;
          const std::string key = name;
          const bool fills = op_has_arg(C, "shape") ? op_arg(C, "shape") == "FILLS_ONLY" : step && step->fills_only;
          const bool takes = key == "verb"                       ? true :
                             key == "invert" || key == "grow" ? step && !step->whole :
                             key == "line"                       ? shape && fills :
                                                                   shape;
          if (takes) {
            args[key] = op_arg(C, name);
          }
        }
        if (args.size() == 3) {
          continue;
        }
        if ((row & 0xff) != 0) {
          args["child"] = std::to_string((row & 0xff) - 1);
        }
        if (operator_call(C, "mask.set", args) != OpStatus::Finished) {
          targets.front()->masks = was;
          return OpStatus::Cancelled;
        }
        count++;
      }
      if (count == 0) {
        if (!given) {
          report(ReportType::Error, "Say what to change: verb=, shape=, line=, filled=, invert= or grow=");
        }
        return OpStatus::Cancelled;
      }
      C.undo_name = op_has_arg(C, "verb") ? "Convert Masking Areas" : "Change Masking Layers";
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.areas_group";
    ot.name = "Join as Group";
    ot.description = "Group the picked masking areas (Ctrl G)";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = [](Context &C) {
      return mask_poll(C) && (op_has_arg(C, "rows") || !C.wm || (C.wm->mask_tab_shown && !C.wm->mask_area_rows.empty()));
    };
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      std::vector<int> rows = mask_rows_arg(C);
      const std::vector<Layer *> targets = mask_targets(C);
      const int index = op_has_arg(C, "index") || !C.wm ? op_arg_int(C, "index", 0) : C.wm->mask_area_pick.card;
      LayerMask *card = targets.empty() ? nullptr : card_at(*targets.front(), index);
      if (!card || rows.empty()) {
        return OpStatus::Cancelled;
      }
      if (mask_card_is_clip(*card)) {
        report(ReportType::Info, "Clip to Layers has no groups: its layers are a plain list");
        return OpStatus::Cancelled;
      }
      for (const int row : rows) {
        if ((row & 0xff) != 0 || (row >> 8) >= int(card->steps.size()) || card->steps[size_t(row >> 8)].group) {
          report(ReportType::Warning, "Groups don't go inside groups: pick areas that are in the stack, not in a group");
          return OpStatus::Cancelled;
        }
      }
      MaskStep group;
      group.group = true;
      group.show_expanded = true;
      group.name = "Group";
      const MaskVerb first = mask_step_verb(card->steps[size_t(rows.front() >> 8)]);
      const bool alike = first != MaskVerb::KeepOnly && std::all_of(rows.begin(), rows.end(), [&](int row) {
        return mask_step_verb(card->steps[size_t(row >> 8)]) == first;
      });
      mask_step_set_verb(group, alike ? first : card->start_shown ? MaskVerb::Remove : MaskVerb::Add);
      for (const int row : rows) {
        MaskStep s = card->steps[size_t(row >> 8)];
        s.global = 0;
        if (alike) {
          s.mode = MaskMode::Add;
        }
        group.children.push_back(std::move(s));
      }
      const int low = rows.front() >> 8;
      for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
        card->steps.erase(card->steps.begin() + (*it >> 8));
      }
      card->steps.insert(card->steps.begin() + low, std::move(group));
      if (C.wm) {
        C.wm->mask_area_pick = {targets.front()->id, index, low, -1};
        C.wm->mask_area_rows = {low << 8};
      }
      C.undo_name = "Join as Group";
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    OperatorType ot;
    ot.idname = "mask.area_global";
    ot.name = "Global Masking Area";
    ot.description = "Make a mask step a shared global area, link it to one, or unlink it";
    ot.flag = OPTYPE_REGISTER | OPTYPE_UNDO;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      Document &doc = *C.document;
      const std::vector<Layer *> targets = mask_targets(C);
      LayerMask *card = targets.empty() ? nullptr : card_at(*targets.front(), op_arg_int(C, "index", 0));
      const int index = op_arg_int(C, "step", -1);
      if (!card || index < 0 || index >= int(card->steps.size())) {
        return OpStatus::Cancelled;
      }
      MaskStep &step = card->steps[size_t(index)];
      const std::string action = op_arg(C, "action");
      if (action == "MAKE") {
        uint64_t next = 1;
        for (const MaskAreaName &a : mask_areas(doc)) {
          next = std::max(next, a.id + 1);
        }
        step.global = next;
        std::string base = op_arg(C, "name", step.name);
        if (base.empty()) {
          for (const uint64_t id : step.layers) {
            if (const Layer *l = layer_find(doc, id)) {
              base = l->name;
              break;
            }
          }
        }
        std::string name = base.empty() ? std::string("Area") : base;
        const std::vector<MaskAreaName> taken = mask_areas(doc);
        for (int n = 1; std::any_of(taken.begin(), taken.end(), [&](const MaskAreaName &a) { return a.name == name; }); n++) {
          char suffix[16];
          std::snprintf(suffix, sizeof(suffix), ".%03d", n);
          name = base + suffix;
        }
        step.name = name;
      }
      else if (action == "LINK") {
        const uint64_t global = std::strtoull(op_arg(C, "global").c_str(), nullptr, 10);
        const MaskStep *shared = mask_area_find(doc, global);
        if (!shared) {
          report(ReportType::Warning, "There's no such global masking area");
          return OpStatus::Cancelled;
        }
        const MaskMode mode = step.mode;
        const bool invert = step.invert;
        const MaskStep copy = *shared;
        step = copy;
        step.mode = mode;
        step.invert = invert;
      }
      else if (action == "UNLINK") {
        step.global = 0;
      }
      else {
        report(ReportType::Error, "action is MAKE, LINK or UNLINK");
        return OpStatus::Cancelled;
      }
      return OpStatus::Finished;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
  {
    /* Inside... / Outside...: the viewport or the Layers editor gives the layer clicked. */
    OperatorType ot;
    ot.idname = "mask.pick";
    ot.name = "Pick Mask Layer";
    ot.description = "Click a layer to mask with";
    ot.flag = OPTYPE_REGISTER;
    ot.poll = mask_poll;
    ot.exec = [](Context &C) {
      if (!mask_places_ok(C)) {
        return OpStatus::Cancelled;
      }
      std::string mode = op_arg(C, "mode", "INSIDE");
      MaskMode parsed;
      if (mode == "OUTSIDE") {
        mode = "SUBTRACT";
      }
      if (mode != "INSIDE" && !mask_mode_from_identifier(mode, &parsed)) {
        report(ReportType::Error, "mode is ADD, SUBTRACT, INSIDE or OUTSIDE");
        return OpStatus::Cancelled;
      }
      WindowManager::MaskPick &pick = C.wm->mask_pick;
      pick = {};
      pick.mode = mode == "INSIDE" ? std::string() : mode;
      pick.verb = op_arg(C, "verb");
      pick.kind = op_arg(C, "kind");
      pick.clip = op_arg_bool(C, "clip");
      pick.group = op_arg_int(C, "group", -1);
      pick.index = op_arg_int(C, "index", -1);
      pick.step = op_arg_int(C, "step", -1);
      for (const Layer *l : mask_targets(C)) {
        pick.layers.push_back(l->id);
      }
      pick.active = !pick.layers.empty();
      return pick.active ? OpStatus::Finished : OpStatus::Cancelled;
    };
    operators().add(masks_or_none(std::move(ot)));
  }
}

}  // namespace oanim
