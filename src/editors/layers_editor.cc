/* The Layers editor: a layer panel laid out as an outliner. A tree of layers (top of
 * the stack first) with visibility and lock toggles, label colours, type icons, rename on
 * double-click, drag to reorder or drop into a group, and a right-click menu. */

#define IMGUI_DEFINE_MATH_OPERATORS
#include "anim/animation.hh"
#include "anim/frame_by_frame.hh"
#include "anim/edit_pose.hh"
#include "anim/layer_pick.hh"
#include "anim/switch.hh"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <optional>
#include <cstring>

#include "anim/draw_order.hh"
#include "anim/reference.hh"
#include "assets/asset_library.hh"
#include "data/camera.hh"
#include "data/bones.hh"
#include "data/document.hh"
#include "data/media_layer.hh"
#include "editors/header_row.hh"
#include "editors/editors.hh"
#include "editors/ui.hh"
#include "ui/icons.hh"
#include "data/layer_mirror.hh"
#include "core/log.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "wm/context.hh"
#include "wm/keymap.hh"
#include "core/profile.hh"
#include "ui/theme.hh"
#include "ui/ui_colors.hh"

namespace oanim {

static constexpr const char *LAYER_PAYLOAD = "OANIM_LAYER";
/* A drawing layer dragged in the draw-order view. */
static constexpr const char *ORDER_PAYLOAD = "OANIM_DRAW_ORDER";
/* Draw Order markers and the draw-order view's insertion line. */
#define COL_ORDER ui_col(UiColor::MeaningWarningFill)

/* An arrow up (in front of a layer) or down (behind one). */
static void icon_order(ImDrawList *dl, ImVec2 c, float s, bool front, ImU32 col)
{
  const float d = front ? -1.0f : 1.0f;
  dl->AddTriangleFilled(ImVec2(c.x, c.y + d * s), ImVec2(c.x + s * 0.8f, c.y - d * s * 0.1f),
                        ImVec2(c.x - s * 0.8f, c.y - d * s * 0.1f), col);
  dl->AddRectFilled(ImVec2(c.x - s * 0.28f, c.y - d * s * 0.1f), ImVec2(c.x + s * 0.28f, c.y - d * s * 0.9f), col);
}

/* A layer drawn out of its Layers-editor place right now: its arrow, and on hover what it's in front
 * of or behind; clicking selects that layer. `x`: where it goes. */
/* Where a row's draw order mark starts, with the toggle columns (or the row's end) starting at `columns_x`. */
static float order_marker_x(float columns_x, float h)
{
  return columns_x - h * 0.85f;
}

/* Text in a row, cut off at `end` (where the row's icons start), with no dots. */
static void row_text(ImDrawList *dl, float x, float cy, float end, ImU32 color, const char *text)
{
  const float top = cy - ImGui::GetFontSize() * 0.5f;
  if (end <= x) {
    return;
  }
  dl->PushClipRect(ImVec2(x - 1.0f, top - 4.0f), ImVec2(end, top + ImGui::GetFontSize() + 4.0f), true);
  dl->AddText(ImVec2(x, top), color, text);
  dl->PopClipRect();
}

static void order_marker(Context &C, const Layer &layer, float x, float y, float h)
{
  if (layer.draw_order == 0.0f) {
    return;
  }
  Document &doc = *C.document;
  const DrawOrderRule rule = draw_order_rule(layer.draw_order);
  ImGui::SetCursorScreenPos(ImVec2(x, y));
  ImGui::PushID("##order_marker");
  const bool clicked = ImGui::InvisibleButton("##order", ImVec2(h * 0.8f, h));
  const bool over = ImGui::IsItemHovered();
  ImGui::PopID();
  const Layer *target = layer_find(doc, rule.target);
  icon_order(ImGui::GetWindowDrawList(), ImVec2(x + h * 0.4f, y + h * 0.5f), h * 0.22f,
             rule.mode == DrawOrderMode::Front, target ? (over ? ui_col(UiColor::MeaningWarningFillHover) : COL_ORDER)
                                                       : ui_col(UiColor::MeaningErrorFill));
  if (over) {
    std::string tip = "Drawn " + draw_order_label(doc, layer.draw_order) + " on this frame (Draw Order)";
    if (const Layer *faded = draw_order_faded_group(doc, layer.id); faded && target && !layer_inside(doc, target->id, faded->id)) {
      tip += "\nMoves \"" + faded->name + "\" as a whole (it's " + (faded->blend_mode != 0 ? "blended" : "faded") + ")";
    }
    tip += target ? "\nClick to select " + target->name : "\nThat layer is gone, so it's drawn as Normal";
    ImGui::SetTooltip("%s", tip.c_str());
  }
  if (clicked && target) {
    doc.active_layer = target->id;
    C.undo->push("Active Layer", doc);
  }
}
/* Whether the row being drawn is filled with the Accent Color (picked): its names and icons then take the colours
 * named for that, light ones in a light theme. Set for one row by RowOnAccent. */
static bool g_row_on_accent = false;
/* Where each switch's child's dot was last drawn. */
static std::map<uint64_t, ImVec2> g_switch_dots;
/* And with the picked rows' fill (not the active row's): names in Lists' On Picked. */
static bool g_row_picked = false;
#define COL_ICON ui_col(g_row_on_accent ? UiColor::IconOnAccent : UiColor::ListIconQuiet)
#define COL_ICON_OFF ui_col(g_row_on_accent ? UiColor::IconFaintOnAccent : UiColor::ListIconFaint)
UiColor picked_row_text(bool active, bool off)
{
  if (off) {
    return active ? UiColor::TextOffOnAccent : UiColor::TextOffOnPicked;
  }
  return active ? UiColor::AccentListsOn : UiColor::AccentListsPickedOn;
}

UiColor layers_row_text(bool on_accent, bool picked, bool shown)
{
  if (!shown) {
    return on_accent ? UiColor::TextHiddenOnAccent : UiColor::TextHidden;
  }
  return on_accent ? picked_row_text(!picked, false) : UiColor::Text;
}
#define COL_ROW_TEXT ui_col(layers_row_text(g_row_on_accent, g_row_picked, true))
#define COL_ROW_TEXT_HIDDEN ui_col(layers_row_text(g_row_on_accent, g_row_picked, false))

UiColor layers_symbol_color(bool on_accent, bool on)
{
  return !on         ? layers_row_text(on_accent, false, false)
         : on_accent ? UiColor::IconHighlightOnAccent
                     : UiColor::MeaningHighlightLine;
}

/* For one row filled with a shade of the Accent Color, `fill`: its names and icons in the colours for that, its icons
 * taking Icon on Accent and their shadows judged against the row. Ended before anything else is drawn (a menu, the
 * rows inside a group). */
class RowOnAccent {
 public:
  explicit RowOnAccent(bool on, ImU32 fill) : fill_(fill)
  {
    if (on) {
      start();
    }
  }
  ~RowOnAccent()
  {
    end();
  }
  RowOnAccent(const RowOnAccent &) = delete;
  RowOnAccent &operator=(const RowOnAccent &) = delete;
  void start()
  {
    g_row_on_accent = true;
    g_row_picked = fill_ == ui_col(UiColor::AccentListsPicked);
    icons_.emplace(IconOn::Accent);
    back_.emplace(((fill_ & 0xff) << 16) | (fill_ & 0xff00) | ((fill_ >> 16) & 0xff));
  }
  void end()
  {
    g_row_on_accent = false;
    g_row_picked = false;
    back_.reset();
    icons_.reset();
  }
  bool on() const
  {
    return icons_.has_value();
  }

 private:
  ImU32 fill_;
  std::optional<IconOnScope> icons_;
  std::optional<IconBackScope> back_;
};
/* The active and selected rows: darker shades of the Accent Color. */
#define COL_ACTIVE_ROW ui_col(UiColor::AccentListsFill)
#define COL_SELECTED_ROW ui_col(UiColor::AccentListsPicked)
/* Rows on a dark ground, every other one a little lighter. */
#define COL_LIST_BG ui_col(UiColor::ListBack)
#define COL_LIST_ALT ui_col(UiColor::ListRowAlt)
/* The line down an open group's children, under its arrow. */
#define COL_TREE_LINE ui_col(UiColor::TreeLine)
#define COL_REFERENCE ui_col(UiColor::MeaningInfoFill)

/* --- Icons. --- */

/* A row's icons: 16 pixels at the interface's scale. */
static float row_icon_size()
{
  return std::round(ui_space(16.0f));
}

/* The eye: open while the layer shows, shut (dimmer) while hidden. */
/* Restriction Toggles: the toggle columns a Layers editor shows (Area::layers_restrict), left to right. */
enum {
  LAYERS_RESTRICT_EYE = 1,
  LAYERS_RESTRICT_RENDER = 2,
  LAYERS_RESTRICT_LOCK = 4,
  LAYERS_RESTRICT_LINE_ART = 8,
  LAYERS_RESTRICT_SELECTABLE = 16
};
static constexpr int LAYERS_RESTRICT_ORDER[] = {LAYERS_RESTRICT_LINE_ART, LAYERS_RESTRICT_SELECTABLE,
                                                LAYERS_RESTRICT_EYE, LAYERS_RESTRICT_RENDER, LAYERS_RESTRICT_LOCK};

static int restrict_count(int restrict)
{
  int n = 0;
  for (const int bit : LAYERS_RESTRICT_ORDER) {
    n += (restrict & bit) ? 1 : 0;
  }
  return n;
}

/* How many columns from the right edge the column `bit` starts: those shown after it, plus its own. */
static float restrict_slot(int restrict, int bit)
{
  int from_right = 0;
  bool reached = false;
  for (const int b : LAYERS_RESTRICT_ORDER) {
    reached = reached || b == bit;
    from_right += (reached && (restrict & b)) ? 1 : 0;
  }
  return float(std::max(from_right, 1));
}

static void icon_eye(ImDrawList *dl, ImVec2 c, bool open)
{
  ui_icon_centered(dl, open ? "eye_open" : "eye_closed", c, row_icon_size(), open ? COL_ICON : COL_ICON_OFF);
}

/* The render toggle: its camera while the layer renders; crossed out while it is a guide, in the guides'
 * light blue (brighter while the viewport hides guides, saying why the layer isn't there). */
#define COL_GUIDE ui_col(UiColor::MeaningGuideFill)
static void icon_camera(ImDrawList *dl, ImVec2 c, bool on, bool guides_hidden)
{
  const ImU32 col = on ? COL_ICON : guides_hidden ? ui_col(UiColor::LayersGuideHidden) : COL_GUIDE;
  ui_icon_centered(dl, on ? "render_on" : "render_off", c, row_icon_size(), col);
}

/* The padlock: shut while locked, open (dimmer) while not. */
static void icon_lock(ImDrawList *dl, ImVec2 c, bool locked)
{
  ui_icon_centered(dl, locked ? "lock_on" : "lock_off", c, row_icon_size(), locked ? COL_ICON : COL_ICON_OFF);
}

/* Layer icons' colours, the theme's Layer Types: the text's for what holds layers (groups, switches) and the camera,
 * purple for bone layers, green for drawn layers (vector, text, gradient), red for pixel layers (raster, media), blue
 * for a reference of any of them. */
#define COL_LAYER_HOLDER COL_ROW_TEXT
#define COL_LAYER_PIXELS ui_col(UiColor::LayerRaster)
#define COL_LAYER_BONES ui_col(UiColor::LayerBone)

/* A switch icon's swatch on top (the drawing it shows): a light shade of the Accent Color, as what is picked or shown
 * elsewhere in the interface. */
static ImU32 switch_shown_color()
{
  return ui_col(UiColor::AccentShown);
}

static ImU32 layer_icon_color(const Layer &layer)
{
  if (layer.is_reference()) {
    return ICON_COL_LAYER;
  }
  if (layer.is_media() || layer.is_raster()) {
    return COL_LAYER_PIXELS;
  }
  if (layer.is_bone_layer()) {
    return COL_LAYER_BONES;
  }
  return layer.is_group() ? COL_LAYER_HOLDER : ICON_COL_DATA;
}

/* A layer's kind as its icon (scripts/icons), centred on `c` at `size`: a picture, film or sound for media, with a red
 * mark when a file is missing; the link for a reference. The Layers editor's rows and Properties' Name field. */
void ui_layer_kind_icon(ImDrawList *dl, ImVec2 c, float size, const Layer &layer)
{
  const float s = size * 0.5f;
  const char *name = "tab_vector";
  if (layer.is_media()) {
    const MediaKind kind = layer.media.clips.empty() ? MediaKind::Image : media_clip_info(layer.media.clips[0]).kind;
    name = kind == MediaKind::Audio                                    ? "media_sound"
           : kind == MediaKind::Video || kind == MediaKind::Sequence ? "media_movie"
                                                                       : "tab_media";
  }
  else if (layer.is_gradient()) {
    name = "tab_gradient";
  }
  else if (layer.is_text()) {
    name = "tab_text";
  }
  else if (layer.is_raster()) {
    name = "tab_raster";
  }
  else if (layer.is_bone_layer()) {
    /* A cartoon bone: a bone layer (sub bone groups too), told apart from a plain group's folder. */
    name = "tab_bone";
  }
  else if (layer.is_switch()) {
    /* A swatch book fanned out, the swatch on top (the layer shown) in the accent as the toolbar's tools have it. */
    name = "layer_switch";
  }
  else if (layer.is_group()) {
    name = "layer_group";
  }
  if (layer.frame_by_frame) {
    /* The same with three timeline blocks in its corner. */
    name = layer.is_group() ? "frames_group" : layer.is_raster() ? "frames_raster" : "frames_vector";
  }
  ui_icon_centered(dl, name, c, size, layer_icon_color(layer));
  if (layer.is_switch()) {
    ui_icon_centered(dl, "layer_switch_shown", c, size,
                     layer.is_reference() ? layer_icon_color(layer) : switch_shown_color());
  }
  if (layer.is_media() && std::any_of(layer.media.clips.begin(), layer.media.clips.end(), media_clip_missing)) {
    dl->AddCircleFilled(c + ImVec2(s * 0.7f, s * 0.55f), s * 0.42f, ui_col(UiColor::MeaningErrorFill), 12);
    dl->AddLine(c + ImVec2(s * 0.7f, s * 0.32f), c + ImVec2(s * 0.7f, s * 0.6f), ui_col(UiColor::LayersWarningInk), 1.4f);
    dl->AddCircleFilled(c + ImVec2(s * 0.7f, s * 0.75f), 1.1f, ui_col(UiColor::LayersWarningInk));
  }
  if (layer.is_reference()) {
    /* The link icon, small, for a reference. */
    ui_link_icon(dl, c + ImVec2(s * 0.7f, s * 0.6f), s * 0.42f, COL_REFERENCE);
  }
}

/* The operator picked in a row's menu, run once the rows are drawn: it may take away or move the layers they are drawn from. */
static bool g_menu_op_waits = false;
static std::pair<std::string, OpArgs> g_menu_op;

static bool menu_op(Context &C, const char *label, const char *idname, const OpArgs &args = {})
{
  const OperatorType *ot = operators().find(idname);
  if (!ot) {
    return false;
  }
  const std::string shortcut = keymaps().shortcut_for(idname);
  if (ui_menu_item(label, shortcut.empty() ? nullptr : shortcut.c_str(), false, operator_poll(C, *ot))) {
    if (g_menu_op_waits) {
      g_menu_op = {idname, args};
    }
    else {
      operator_call(C, idname, args);
    }
    return true;
  }
  return false;
}

/* Changes made directly by the editor (not through operators) get their undo step here. */
static void push_undo(Context &C, const char *name)
{
  C.undo->push(name, *C.document);
}

struct DropRequest {
  uint64_t moving = 0;
  uint64_t target = 0;
  /* -1 above the target, +1 below it, 0 into it (groups). */
  int where = 0;
  /* Alt held: a mask row of the dragged layer on the target instead of moving it (Add; Shift:
   * Subtract). */
  bool mask = false;
  bool subtract = false;
};

/* This frame's rows as drawn, for working a drop out from the pointer after them. */
static std::vector<LayerShownRow> g_shown_rows;
static float g_shown_x = 0.0f;

const std::vector<LayerShownRow> &layers_rows_drawn(float *r_x)
{
  *r_x = g_shown_x;
  return g_shown_rows;
}
/* What the drag's name says (the last frame's drop): the dragged name, where it goes, and how. */
static std::string g_drop_name, g_drop_words;
static bool g_drop_valid = true, g_drop_leaves = false;
static int g_drop_frame = -10;
/* Esc pressed mid-drag: no drag starts again until the button is up. */
static bool g_drag_cancelled = false;
/* A closed group held under a drag: which, and since when (it opens after DROP_OPEN_WAIT). */
static uint64_t g_hover_group = 0;
/* The Layers editor it is held in. */
static ImGuiID g_hover_list = 0;
static double g_hover_since = 0.0;
static constexpr double DROP_OPEN_WAIT = 0.6;

/* A small circle, its left half filled (inside a layer) or its right half (outside it). */
static void icon_mask(ImDrawList *dl, ImVec2 c, float r, bool outside, ImU32 col)
{
  dl->AddCircle(c, r, col, 16, 1.2f);
  const float a0 = outside ? -PI * 0.5f : PI * 0.5f;
  dl->PathArcTo(c, r, a0, a0 + PI, 12);
  dl->PathFillConvex(col);
}

/* Layer `id` alone picked, and its Masking tab in Properties. */
static void open_masking_tab(Context &C, uint64_t id)
{
  Document &doc = *C.document;
  for (const Layer *l : document_layers_flat(doc)) {
    layer_find(doc, l->id)->selected = l->id == id;
  }
  doc.active_layer = id;
  C.wm->properties_tab_request = 6; /* The Masking tab. */
}

/* A masked layer: one mask symbol after its name, no text (the Masking tab has the rest).
 * Hovering lists its masks and outlines their layers in the viewport; clicking opens the Masking
 * tab on it. Returns where it ends. */
static float mask_symbol(Context &C, Layer &layer, float x, float y, float h, float right)
{
  if (layer.masks.empty()) {
    return x;
  }
  Document &doc = *C.document;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const float fs = ImGui::GetFontSize();
  const float w = fs * 1.1f;
  if (x + w > right) {
    return x;
  }
  bool any_on = false;
  for (const LayerMask &m : layer.masks) {
    any_on |= m.enabled;
  }
  const ImVec2 a(x, y), b(x + w, y + h);
  ImGui::SetCursorScreenPos(a);
  const bool clicked = ImGui::InvisibleButton("##mask_symbol", b - a);
  const bool over = ImGui::IsItemHovered();
  /* The mask orange (as the viewport's mask outlines); grey with every mask off. */
  const ImU32 col = any_on && over && !g_row_on_accent ? ui_col(UiColor::MeaningHighlightFillHover)
                                                       : ui_col(layers_symbol_color(g_row_on_accent, any_on));
  icon_mask(dl, ImVec2(x + w * 0.5f, y + h * 0.5f), fs * 0.3f, layer.masks.size() == 1 && mask_cuts(layer.masks[0]),
            col);
  if (over) {
    std::string tip;
    for (const LayerMask &m : layer.masks) {
      const std::vector<uint64_t> named = mask_card_layers(m);
      C.wm->mask_hover.insert(C.wm->mask_hover.end(), named.begin(), named.end());
      tip += mask_label(doc, m) + (m.enabled ? "" : " (off)") + "\n";
    }
    tip += mask_summary(doc, layer) + "\nClick: open the Masking tab";
    ImGui::SetTooltip("%s", tip.c_str());
  }
  if (clicked) {
    open_masking_tab(C, layer.id);
  }
  return x + w + 4.0f;
}

/* menu_op, shown only where the operator can run (a menu of what this layer can do, nothing greyed). */
static void menu_op_if(Context &C, const char *label, const char *idname, const OpArgs &args = {})
{
  const OperatorType *ot = operators().find(idname);
  if (ot && operator_poll(C, *ot)) {
    menu_op(C, label, idname, args);
  }
}

/* The layer right-click menu: a title (its name, kind and where it is), then the
 * layer itself (Rename, copies, Symmetrize), what it is inside (Wrap In, Convert To, Ungroup, Link Switches), how it
 * shows (Draw Order, Clip to Below, its switch), rigs, and Delete last. Masks are in the Masking tab. */
static void layer_context_menu(Context &C, Area &area, Layer &layer)
{
  Document &doc = *C.document;
  int picked = 0;
  for (const Layer *l : document_layers_flat(doc)) {
    picked += l->selected || l->id == doc.active_layer ? 1 : 0;
  }

  /* The title. */
  ImGui::TextUnformatted(layer.name.c_str());
  {
    std::string kind = layer.is_bone_layer() ? "Bone group"
                       : layer.is_group()    ? layer_type_name(layer.type)
                       : layer.is_gradient() ? "Gradient layer"
                                             : std::string(layer_type_name(layer.type)) + " layer";
    if (layer.is_reference()) {
      kind = "Reference " + kind;
      kind[10] = char(std::tolower(kind[10]));
    }
    std::string where;
    if (picked > 1) {
      where = std::to_string(picked) + " layers picked";
    }
    else if (layer.is_group()) {
      const size_t n = layer.children.size();
      where = std::to_string(n) + (n == 1 ? " layer inside" : " layers inside");
    }
    else if (const Layer *parent = layer_parent(doc, layer.id)) {
      where = "in " + parent->name;
    }
    const std::string sub = where.empty() ? kind : kind + " \xC2\xB7 " + where;
    ImGui::TextDisabled("%s", sub.c_str());
  }
  ImGui::Separator();

  if (area.layers_only_shown_switch && layer.is_switch()) {
    /* This switch's layers all listed, the option kept for the rest (saved with the view). */
    std::vector<uint64_t> &all = area.layers_switch_all;
    const auto at = std::find(all.begin(), all.end(), layer.id);
    if (ImGui::MenuItem("Show All Its Layers", nullptr, at != all.end())) {
      if (at != all.end()) {
        all.erase(at);
      }
      else {
        all.push_back(layer.id);
      }
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("List every layer of this switch here");
    }
    ImGui::Separator();
  }

  /* The layer itself, and copies of it. */
  if (ui_menu_item("Rename", "F2")) {
    area.renaming_layer = layer.id;
  }
  menu_op(C, "Duplicate", "layer.duplicate");
  menu_op(C, "Duplicate as Reference", "layer.make_reference");
  if (layer_posed_kept(layer)) {
    menu_op(C, "Clear Pose on Frame 0", "anim.pose_clear");
  }
  if (const Layer *source = layer_symmetrize_source(doc)) {
    /* Named for a side: copied onto its other one. */
    int sources = 0;
    for (const Layer *l : document_layers_flat(doc)) {
      sources += l->id == source->id || ((l->selected || l->id == doc.active_layer) && !layer_inside(doc, l->id, source->id));
    }
    const std::string other = sources > 1 ? "Other Side" : bone_mirror_name(source->name);
    menu_op(C, ("Symmetrize to " + other + "###symmetrize").c_str(), "layer.symmetrize");
    if (sources == 1 && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s", layer_symmetrize_tells(doc, source->id).c_str());
    }
  }
  else if (ui_submenu_begin("Symmetrize")) {
    /* The sides as seen, as point Symmetrize names them: + is the right. */
    menu_op(C, "Left to Right", "layer.symmetrize", {{"direction", "NEGATIVE_TO_POSITIVE"}});
    menu_op(C, "Right to Left", "layer.symmetrize", {{"direction", "POSITIVE_TO_NEGATIVE"}});
    ui_submenu_end();
  }
  ImGui::Separator();

  /* What it is inside. */
  if (ui_submenu_begin("Wrap In")) {
    menu_op(C, "Group", "layer.group");
    menu_op(C, "Switch", "layer.wrap_in_switch");
    menu_op(C, "Bone Group", "layer.wrap_in_bone_group");
    ui_submenu_end();
  }
  {
    bool raster = false, vector = false, plain_group = false, frames = false, framed = false;
    for (const Layer *l : document_layers_flat(doc)) {
      if (l->selected || l->id == doc.active_layer) {
        raster |= !l->frame_by_frame && (l->is_media() || (l->type == LayerType::Vector && !l->is_gradient()));
        vector |= !l->frame_by_frame && (l->is_media() || l->is_raster());
        plain_group |= l->type == LayerType::Group || layer_is_frames(*l);
        frames |= !l->frame_by_frame && ((l->type == LayerType::Vector && !l->is_gradient()) || l->is_raster() || l->is_switch());
        framed |= layer_is_frames(*l) && !l->is_group() && !(layer_parent(doc, l->id) && layer_parent(doc, l->id)->frame_by_frame);
      }
    }
    const bool to_bone = layer.type == LayerType::Group && !layer.frame_by_frame, to_group = layer.is_bone_layer();
    if ((raster || vector || plain_group || to_group || frames) && ui_submenu_begin("Convert To")) {
      if (raster) {
        menu_op(C, "Raster", "layer.convert_to_raster");
      }
      if (vector) {
        menu_op(C, "Vector (Trace)", "layer.trace_to_vector");
      }
      if (frames) {
        menu_op(C, "Frame by Frame", "layer.convert_to_fbf");
      }
      if (plain_group) {
        menu_op(C, "Switch", "layer.convert_to_switch");
      }
      if (to_bone) {
        menu_op(C, "Bone Group", "layer.convert_to_bone");
      }
      if (to_group) {
        menu_op(C, "Group", "layer.convert_to_group");
      }
      ui_submenu_end();
    }
    if (framed) {
      menu_op(C, "Group as Frame by Frame", "layer.group_as_fbf");
    }
  }
  menu_op_if(C, "Ungroup", "layer.ungroup");
  {
    int switches = 0;
    for (const Layer *l : document_layers_flat(doc)) {
      switches += l->is_switch() && (l->selected || l->id == doc.active_layer) && !l->switch_link ? 1 : 0;
    }
    if (switches >= 2) {
      menu_op(C, "Link Switches", "layer.switch_link");
    }
  }
  ImGui::Separator();

  /* How it shows. */
  if (ui_submenu_begin("Draw Order")) {
    ui_draw_order_menu_items(C, 0);
    ui_submenu_end();
  }
  ui_clip_menu_item(C, 0);
  if (const Layer *sw = switch_of(doc, layer.id)) {
    if (ui_submenu_begin(("Switch: " + sw->name).c_str())) {
      ui_switch_menu_items(C, sw->id);
      ui_submenu_end();
    }
  }

  /* Rigs. */
  if (layer.has_drawing() && layer_armature(doc, layer.id)) {
    ImGui::Separator();
    menu_op(C, "Select Bones This Drawing Uses", "armature.select_used_bones");
  }
  ImGui::Separator();
  const std::string del = picked > 1 ? "Delete " + std::to_string(picked) + " Layers" : "Delete Layer";
  ImGui::PushStyleColor(ImGuiCol_Text, ui_col(UiColor::MenuDanger));
  menu_op(C, del.c_str(), "layer.delete");
  ImGui::PopStyleColor();
}

/* Clears the extra selection, so only the active layer is picked. */
/* A plain press on an already picked layer: the layer whose release (without a drag) narrows
 * the selection to it. */
static uint64_t g_narrow_on_release = 0;

static void layers_deselect(std::vector<Layer> &layers)
{
  for (Layer &layer : layers) {
    layer.selected = false;
    layers_deselect(layer.children);
  }
}

/* Whether `layer` is picked (active or selected) or holds a layer that is. */
static bool holds_picked(const Document &doc, const Layer &layer)
{
  if (layer.selected || layer.id == doc.active_layer) {
    return true;
  }
  for (const Layer &c : layer.children) {
    if (holds_picked(doc, c)) {
      return true;
    }
  }
  return false;
}

bool layers_row_hidden(const Document &doc, const Layer &layer, bool only_shown, const std::vector<uint64_t> &all)
{
  if (!only_shown) {
    return false;
  }
  const Layer *sw = layer_parent(const_cast<Document &>(doc), layer.id);
  if (!sw || !sw->is_switch() || std::find(all.begin(), all.end(), sw->id) != all.end()) {
    return false;
  }
  /* Shown on this frame, or shown only while edited (its edit_out off, the orange ring). */
  if (sw->switch_shown == layer.id || !layer.edit_out) {
    return false;
  }
  return !holds_picked(doc, layer);
}

std::vector<const Layer *> layers_switch_hidden(const Document &doc, const Layer &sw, bool only_shown,
                                                const std::vector<uint64_t> &all)
{
  std::vector<const Layer *> out;
  for (const Layer &c : sw.children) {
    if (layers_row_hidden(doc, c, only_shown, all)) {
      out.push_back(&c);
    }
  }
  return out;
}

static void editor_rows(Document &doc, std::vector<Layer> &layers, bool only_shown, const std::vector<uint64_t> &all,
                        std::vector<Layer *> &r_rows)
{
  for (Layer &layer : layers) {
    if (layers_row_hidden(doc, layer, only_shown, all)) {
      continue;
    }
    r_rows.push_back(&layer);
    if (layer.is_group() && layer.expanded) {
      editor_rows(doc, layer.children, only_shown, all, r_rows);
    }
  }
}

bool layers_switch_dot(uint64_t layer, float2 *r_at)
{
  const auto it = g_switch_dots.find(layer);
  if (it == g_switch_dots.end()) {
    return false;
  }
  *r_at = {it->second.x, it->second.y};
  return true;
}

void layers_editor_rows(Document &doc, bool only_shown, const std::vector<uint64_t> &all, std::vector<Layer *> &r_rows)
{
  editor_rows(doc, doc.layers, only_shown, all, r_rows);
}

/* The camera, pinned above the layers (it isn't one of them: it can't be moved, hidden or locked).
 * A click picks it, as clicking its frame in the viewport does; Ctrl or Shift click toggles it. */
static void camera_row(Context &C)
{
  Document &doc = *C.document;
  Layer &camera = document_camera(doc);
  const float h = ImGui::GetFrameHeight();
  const ImVec2 row_min = ImGui::GetCursorScreenPos();
  const float row_w = ImGui::GetContentRegionAvail().x;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  ImGui::PushID("##camera_row");
  ImGui::InvisibleButton("##row", ImVec2(row_w, h));
  const bool hovered = ImGui::IsItemHovered();
  if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
    const ImGuiIO &io = ImGui::GetIO();
    camera.selected = io.KeyCtrl || io.KeyShift ? !camera.selected : true;
  }
  if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
    /* Its settings: the Camera tab. */
    C.wm->properties_tab_request = 7;
  }
  if (hovered) {
    ImGui::SetTooltip("The camera: what renders show");
  }
  if (camera.selected) {
    dl->AddRectFilled(row_min, row_min + ImVec2(row_w, h), COL_ACTIVE_ROW);
  }
  else if (hovered) {
    dl->AddRectFilled(row_min, row_min + ImVec2(row_w, h), ui_col(UiColor::ListRowGlow, 14));
  }
  {
    const RowOnAccent on_accent(camera.selected, COL_ACTIVE_ROW);
    const float cy = row_min.y + h * 0.5f;
    const float x = row_min.x + 8.0f + h * 0.7f;
    ui_icon_centered(dl, "layer_camera", ImVec2(x + h * 0.4f, cy), row_icon_size(), COL_LAYER_HOLDER);
    dl->AddText(ImVec2(x + h * 0.9f, cy - ImGui::GetFontSize() * 0.5f), COL_ROW_TEXT, "Camera");
  }
  ImGui::PopID();
  /* A line between it and the layers. */
  const float y = row_min.y + h + 1.0f;
  dl->AddLine(ImVec2(row_min.x, y), ImVec2(row_min.x + row_w, y), ui_col(UiColor::LayersRule), 1.0f);
  ImGui::SetCursorScreenPos(ImVec2(row_min.x, row_min.y + h + 3.0f));
}

static void layer_row(Context &C, Area &area, Layer &layer, int depth, DropRequest &drop,
                      bool &r_context_open)
{
  Document &doc = *C.document;
  const ImGuiStyle &style = ImGui::GetStyle();
  const float h = ImGui::GetFrameHeight();
  const float icon = h * 0.32f;
  const ImVec2 row_min = ImGui::GetCursorScreenPos();
  const float row_w = ImGui::GetContentRegionAvail().x;
  ImDrawList *dl = ImGui::GetWindowDrawList();
  ImGui::PushID(int(layer.id));
  g_shown_rows.push_back({layer.id, depth, row_min.y, layer.is_group(), layer.is_group() && layer.expanded});
  g_shown_x = row_min.x;

  /* Show Active (.): scroll so this row is in the middle, and flash it. */
  if (C.wm->layers_show_active == layer.id && area.show_active_seen != C.wm->layers_show_active_serial) {
    area.show_active_seen = C.wm->layers_show_active_serial;
    area.show_active_layer = layer.id;
    area.show_active_time = ImGui::GetTime();
    area.show_active_frames = 4;
    area.show_active_only_if_hidden = false;
  }
  if (area.show_active_layer == layer.id && area.show_active_frames > 0) {
    area.show_active_frames--;
    const float top = ImGui::GetWindowPos().y, bottom = top + ImGui::GetWindowHeight();
    if (row_min.y < top || row_min.y + h > bottom) {
      /* Out of sight: on to the middle like Show Active, the list's height settling over these frames. */
      area.show_active_only_if_hidden = false;
    }
    if (!area.show_active_only_if_hidden) {
      /* By its own place: SetScrollHereY goes by the last row drawn, and the rows out of sight above it aren't. */
      ImGui::SetScrollFromPosY(row_min.y + h * 0.5f - top, 0.5f);
    }
  }

  /* Scrolled out of sight: only its place is kept (a long list otherwise costs every frame), unless
   * it is being dragged, renamed or has its menu open. */
  const ImGuiPayload *carried = ImGui::GetDragDropPayload();
  const bool carrying_this = carried && carried->IsDataType(LAYER_PAYLOAD) &&
                             std::memcmp(carried->Data, &layer.id, sizeof(layer.id)) == 0;
  if (!ImGui::IsRectVisible(row_min, row_min + ImVec2(row_w, h)) && !carrying_this && area.renaming_layer != layer.id &&
      g_narrow_on_release != layer.id && !ImGui::IsPopupOpen("##layer_menu"))
  {
    ImGui::SetCursorScreenPos(ImVec2(row_min.x, row_min.y + h));
    ImGui::PopID();
    if (layer.is_group() && layer.expanded) {
      for (Layer &child : layer.children) {
        layer_row(C, area, child, depth + 1, drop, r_context_open);
      }
    }
    return;
  }

  /* The row itself: click to make active, drag to move, double-click to rename. */
  ImGui::SetNextItemAllowOverlap();
  ImGui::InvisibleButton("##row", ImVec2(row_w, h));
  const bool row_hovered = ImGui::IsItemHovered();
  /* Alt over the line under a row (its lower part): clicking clips it to the layer below, or
   * releases it (Alt-click between layers). */
  const bool clip_zone = row_hovered && ImGui::GetIO().KeyAlt && !ImGui::GetDragDropPayload() &&
                         ImGui::GetIO().MousePos.y > row_min.y + h * 0.6f &&
                         (layer.clip_to_below || layer_clip_base(doc, layer));
  if (clip_zone) {
    const float line_y = row_min.y + h;
    dl->AddLine(ImVec2(row_min.x, line_y), ImVec2(row_min.x + row_w, line_y), ui_col(UiColor::MeaningHighlightLine), 2.0f);
    ImGui::SetTooltip(layer.clip_to_below ? "Release %s's clip" : "Clip %s to the layer below", layer.name.c_str());
  }
  if (clip_zone && ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
    operator_call(C, "mask.clip_to_below", {{"layer", std::to_string(layer.id)}});
  }
  else if (row_hovered && C.wm->draw_order_pick.mode != 0) {
    /* In Front Of... / Behind...: pointing at a row shows the result in the viewport. */
    C.wm->draw_order_pick.hover = layer.id;
  }
  /* Pick Layer (P): the row pointed at is lit up and named at the mouse. */
  if (row_hovered && C.wm->move_pick.started) {
    C.wm->move_pick.hover = layer.id;
    C.wm->move_pick.hover_frame = ImGui::GetFrameCount();
    C.wm->move_pick.hover_name = layer.name;
    C.wm->move_pick.hover_bone = 0;
  }
  if (clip_zone) {
    /* The click was the clip's. */
  }
  else if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && ui_layer_eyedropper_active()) {
    /* The layer eyedropper takes the click: this layer becomes the bone's custom shape. */
    ui_layer_eyedropper_pick(C, layer.id, ImGui::GetIO().KeyShift);
  }
  else if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && ImGui::GetIO().KeyShift && !ImGui::GetIO().KeyCtrl &&
           layer_find(doc, doc.active_layer))
  {
    /* Shift click picks the rows from the active layer to this one, as file lists
     * do; the active layer stays, so the next Shift click ranges from it too. */
    std::vector<Layer *> rows;
    layers_editor_rows(doc, area.layers_only_shown_switch, area.layers_switch_all, rows);
    const auto at = [&](uint64_t id) {
      return int(std::find_if(rows.begin(), rows.end(), [&](const Layer *l) { return l->id == id; }) - rows.begin());
    };
    const int from = at(doc.active_layer), to = at(layer.id);
    layers_deselect(doc.layers);
    if (from < int(rows.size())) {
      for (int i = std::min(from, to); i <= std::max(from, to); i++) {
        rows[size_t(i)]->selected = true;
      }
    }
    else {
      /* The active layer is in a closed group: just this one joins it. */
      layer.selected = true;
    }
    doc.camera.selected = false;
    doc.active_unpicked = 0;
  }
  else if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && ImGui::GetIO().KeyCtrl &&
           (layer.selected || (doc.active_layer == layer.id && doc.active_unpicked != layer.id)))
  {
    /* Ctrl click on a picked layer unpicks just it; the active one hands that to another picked
     * layer, if there is one. */
    layer.selected = false;
    if (doc.active_layer == layer.id) {
      for (const Layer *l : document_layers_flat(doc)) {
        if (l->selected && l->id != layer.id) {
          doc.active_layer = l->id;
          layer_find(doc, l->id)->selected = false;
          break;
        }
      }
      if (doc.active_layer == layer.id) {
        /* The only one picked: it stays active, for editing, but unpicked (Deselect All Layers). */
        layer.selected = false;
        doc.active_unpicked = layer.id;
      }
    }
  }
  else if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
    /* Ctrl click adds this layer to the picked ones (it becomes active); a plain click picks just
     * this one. */
    const ImGuiIO &io = ImGui::GetIO();
    if (io.KeyCtrl) {
      /* (The active layer joins the picked ones only if it was picked itself.) */
      if (Layer *previous = layer_find(doc, doc.active_layer);
          previous && previous != &layer && doc.active_unpicked != previous->id)
      {
        previous->selected = true;
      }
    }
    else if (layer.selected || doc.active_layer == layer.id) {
      /* Pressing on a picked layer may start dragging the whole selection: keep it, and only
       * narrow it to this layer if the button comes up without a drag. */
      g_narrow_on_release = layer.id;
      layer_pick_keep(doc, layer.id);
    }
    else {
      layers_deselect(doc.layers);
    }
    if (!io.KeyCtrl) {
      doc.camera.selected = false;
    }
    doc.active_layer = layer.id;
    doc.active_unpicked = 0;
  }
  if (g_narrow_on_release == layer.id && ImGui::IsItemDeactivated()) {
    const ImGuiIO &io = ImGui::GetIO();
    const bool dragged = io.MouseDragMaxDistanceSqr[0] > io.MouseDragThreshold * io.MouseDragThreshold;
    if (!dragged && !ImGui::GetDragDropPayload()) {
      layers_deselect(doc.layers);
    }
    g_narrow_on_release = 0;
  }
  if (row_hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
    area.renaming_layer = layer.id;
  }
  if (!g_drag_cancelled && ImGui::BeginDragDropSource()) {
    ImGui::SetDragDropPayload(LAYER_PAYLOAD, &layer.id, sizeof(layer.id));
    /* Where it goes, as the last frame's drop worked it out (layer_drop_plan): leaving its group in the highlight's
     * colour, a drop it can't make in the error's. */
    const bool fresh = g_drop_frame >= ImGui::GetFrameCount() - 1;
    ImGui::TextUnformatted(fresh && !g_drop_name.empty() ? g_drop_name.c_str() : layer.name.c_str());
    if (fresh && !g_drop_words.empty()) {
      ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
      const UiColor col = !g_drop_valid ? UiColor::MeaningErrorText :
                          g_drop_leaves ? UiColor::ListDropLeaves :
                                          UiColor::ListDropText;
      ImGui::PushStyleColor(ImGuiCol_Text, ui_col(col));
      ImGui::TextUnformatted((std::string("\u2192 ") + g_drop_words).c_str());
      ImGui::PopStyleColor();
    }
    ImGui::EndDragDropSource();
  }
  if (ImGui::GetIO().KeyAlt && ImGui::BeginDragDropTarget()) {
    /* Alt: a mask row of the dragged layer on this one (Add; Shift: Subtract). */
    const ImGuiPayload *peek = ImGui::GetDragDropPayload();
    uint64_t moving = 0;
    if (peek && peek->IsDataType(LAYER_PAYLOAD)) {
      std::memcpy(&moving, peek->Data, sizeof(moving));
    }
    const Layer *source = layer_find(doc, moving);
    const bool subtract = ImGui::GetIO().KeyShift;
    dl->AddRect(row_min, row_min + ImVec2(row_w, h), ui_col(UiColor::MeaningHighlightLine), 3.0f, 0, 2.0f);
    if (source && source->id != layer.id) {
      C.wm->mask_hover.push_back(source->id);
      ImGui::SetTooltip(subtract ? "Mask %s: Subtract %s (cut it out)" : "Mask %s: Add %s (show inside it)%s",
                        layer.name.c_str(), source->name.c_str(), subtract ? "" : "\nShift: Subtract");
    }
    if (ImGui::AcceptDragDropPayload(LAYER_PAYLOAD, ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
      drop.moving = moving;
      drop.target = layer.id;
      drop.mask = true;
      drop.subtract = subtract;
    }
    ImGui::EndDragDropTarget();
  }
  /* Without Alt the list itself takes the drop (layer_drop_plan, after the rows). */
  if (row_hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
    /* For every picked layer on one of them; on another, that one is picked first. */
    layer_pick_keep(doc, layer.id);
    ImGui::OpenPopup("##layer_menu");
  }
  if (ui_menu_begin("##layer_menu")) {
    r_context_open = true;
    g_menu_op_waits = true;
    layer_context_menu(C, area, layer);
    g_menu_op_waits = false;
    ui_menu_end();
  }

  /* The active layer is a copy (reference layer): its original stands out, outlined in the
   * reference colour (or the folded group it is in). */
  const Layer *active_layer = document_active_layer(doc);
  const uint64_t original = active_layer && active_layer->is_reference() ? active_layer->reference_source : 0;
  const auto holds = [&](auto &&self, const Layer &l) -> bool {
    for (const Layer &child : l.children) {
      if (child.id == original || self(self, child)) {
        return true;
      }
    }
    return false;
  };
  if (original != 0 && (layer.id == original || (layer.is_group() && !layer.expanded && holds(holds, layer)))) {
    dl->AddRectFilled(row_min, row_min + ImVec2(row_w, h), ui_col(UiColor::MeaningInfoSubtle), 3.0f);
    dl->AddRect(row_min, row_min + ImVec2(row_w, h), COL_REFERENCE, 3.0f, 0, 1.5f);
    if (row_hovered) {
      ImGui::SetTooltip(layer.id == original ? "The original of the selected copy" : "Holds the original of the selected copy");
    }
  }
  /* A layer named by the mask field under the mouse in Properties (or the folded group it's in). */
  const std::vector<uint64_t> &hover = C.wm->layers_hover;
  if (C.wm->layers_hover_frame >= ImGui::GetFrameCount() - 1 && !hover.empty()) {
    const auto hovered = [&](uint64_t id) { return std::find(hover.begin(), hover.end(), id) != hover.end(); };
    const auto holds_hovered = [&](auto &&self, const Layer &l) -> bool {
      for (const Layer &child : l.children) {
        if (hovered(child.id) || self(self, child)) {
          return true;
        }
      }
      return false;
    };
    if (hovered(layer.id) || (layer.is_group() && !layer.expanded && holds_hovered(holds_hovered, layer))) {
      dl->AddRectFilled(row_min, row_min + ImVec2(row_w, h), ui_col(UiColor::MeaningHighlightSubtle), 3.0f);
      dl->AddRect(row_min, row_min + ImVec2(row_w, h), ui_col(UiColor::MeaningHighlightLine), 3.0f, 0, 1.5f);
    }
  }
  /* The fill the row ends with, when it is the Accent Color's. */
  ImU32 accent_fill = 0;
  if (doc.active_layer == layer.id && doc.active_unpicked == layer.id) {
    /* Active but unpicked (Deselect All Layers): only outlined. */
    dl->AddRect(row_min, row_min + ImVec2(row_w, h), COL_ACTIVE_ROW, 3.0f, 0, 1.5f);
  }
  else if (doc.active_layer == layer.id) {
    /* While the camera is picked the active layer waits, shown lighter. */
    accent_fill = doc.camera.selected ? COL_SELECTED_ROW : COL_ACTIVE_ROW;
    dl->AddRectFilled(row_min, row_min + ImVec2(row_w, h), accent_fill);
  }
  else if (layer.selected) {
    accent_fill = COL_SELECTED_ROW;
    dl->AddRectFilled(row_min, row_min + ImVec2(row_w, h), accent_fill);
  }
  if (row_hovered && !layer.selected) {
    dl->AddRectFilled(row_min, row_min + ImVec2(row_w, h), ui_col(UiColor::ListRowGlow, 14));
  }
  /* Just shown with Show Active: a white outline fading over a second, over the row's own fill. */
  if (area.show_active_layer == layer.id) {
    const float fade = 1.0f - float(ImGui::GetTime() - area.show_active_time);
    if (fade > 0.0f) {
      dl->AddRect(row_min, row_min + ImVec2(row_w, h), ui_col(UiColor::LayersFound, int(255 * fade)), 3.0f, 0, 2.0f);
    }
  }
  RowOnAccent on_accent(accent_fill != 0, accent_fill);

  /* Expand arrow, type icon and name. */
  float x = row_min.x + 8.0f + float(depth) * h * 0.8f;
  const float cy = row_min.y + h * 0.5f;
  const float arrow_x = std::floor(x + h * 0.35f) + 0.5f;
  if (layer.is_group()) {
    ImGui::SetCursorScreenPos(ImVec2(x, row_min.y));
    if (ImGui::InvisibleButton("##expand", ImVec2(h * 0.7f, h))) {
      layer.expanded = !layer.expanded;
    }
    /* A rounded arrow, as the panels'. */
    ui_icon_centered(dl, layer.expanded ? "arrow_down" : "arrow_right", ImVec2(arrow_x, cy),
                     std::round(ui_space(12.0f)), COL_ICON);
  }
  x += h * 0.7f;
  if (layer.clip_to_below) {
    /* Clipped: indented, with the clip symbol, its tip over the icon of the layer below, dim while it does
     * nothing. Hovering outlines the layer it clips to, clicking opens its card. */
    const Layer *base = layer_clip_base(doc, layer);
    const float size = std::round(h * 0.75f);
    ImGui::SetCursorScreenPos(ImVec2(x, row_min.y));
    if (ImGui::InvisibleButton("##clip_symbol", ImVec2(h * 0.8f, h))) {
      open_masking_tab(C, layer.id);
    }
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) {
      if (base) {
        C.wm->mask_hover.push_back(base->id);
        ImGui::SetTooltip("Clipped to %s%s\nClick: open the Masking tab", base->name.c_str(),
                          layer.clip_show ? "" : " (off)");
      }
      else {
        ImGui::SetTooltip("Clip to Below: no layer below to clip to");
      }
    }
    ui_icon_centered(dl, "clip_to_below", ImVec2(std::round(x + h * 0.4f + size * 0.06f), cy), size,
                     ui_col(layers_symbol_color(g_row_on_accent, base && layer.clip_show)));
    x += h * 0.8f;
  }
  if (const Layer *sw = layer_parent(doc, layer.id); sw && sw->is_switch()) {
    /* Radio buttons: filled for the child the switch shows (as renders show it), a ring for the
     * others; one shown only for editing gets an orange ring. A click picks it, keyed at this frame
     * (Alt: for the whole hold); the eye stays the viewport's own. */
    const bool picked = sw->switch_shown == layer.id;
    const bool peeked = !picked && !layer.edit_out;
    const ImVec2 c(x + h * 0.3f, cy);
    ImGui::SetCursorScreenPos(ImVec2(x, row_min.y));
    const uint64_t sw_id = sw->id;
    const std::string name = switch_child_text(*sw, layer.id);
    if (ImGui::InvisibleButton("##switch_pick", ImVec2(h * 0.6f, h))) {
      operator_call(C, "layer.switch_set",
                    {{"layer", std::to_string(sw_id)}, {"child", name}, {"hold", ImGui::GetIO().KeyAlt ? "1" : "0"}});
    }
    g_switch_dots[layer.id] = c;
    const bool dot_hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip(picked   ? "Shown by the switch now"
                        : peeked ? "Shown while you edit it, not keyed.\nClick to key it here (Alt: the whole hold)"
                                 : "Show this child here, keyed (Alt: the whole hold)");
    }
    const ImU32 ring = peeked ? ui_col(UiColor::MeaningHighlightLine) : dot_hovered ? ui_col(UiColor::LayersDotHover) : COL_ICON;
    if (picked) {
      dl->AddCircleFilled(c, icon * 0.75f, COL_LAYER_HOLDER);
    }
    else {
      dl->AddCircle(c, icon * 0.7f, ring, 0, 1.5f);
    }
    x += h * 0.6f;
  }
  ui_layer_kind_icon(dl, ImVec2(x + h * 0.4f, cy), row_icon_size(), layer);
  if (layer.is_reference() && reference_change_count(layer) > 0) {
    /* A copy with changes of its own (the Reference tab lists them). */
    dl->AddCircleFilled(ImVec2(x + h * 0.4f + icon * 1.1f, cy - icon * 0.9f), icon * 0.32f, ui_col(UiColor::LayersReferenceChanged));
  }
  x += h * 0.9f;

  const int restrict = area.layers_restrict;
  const float toggles_w = h * float(restrict_count(restrict));
  if (area.renaming_layer == layer.id) {
    ImGui::SetCursorScreenPos(ImVec2(x, row_min.y));
    ImGui::SetNextItemWidth(row_min.x + row_w - toggles_w - x - style.ItemSpacing.x);
    if (ImGui::IsWindowAppearing() || !ImGui::IsAnyItemActive()) {
      ImGui::SetKeyboardFocusHere();
    }
    ImGui::InputText("##rename", &layer.name, ImGuiInputTextFlags_AutoSelectAll);
    if (ImGui::IsItemDeactivated()) {
      if (layer.name.empty()) {
        layer.name = document_layer_unique_name(doc, "Layer");
      }
      push_undo(C, "Rename Layer");
      area.renaming_layer = 0;
    }
  }
  else {
    /* Faded while hidden: by its eye, or as a guide while the viewport hides guides. */
    const bool guide_hidden = !layer.render_visible && !(doc.overlays.show && doc.overlays.guides);
    const ImU32 text = layer.shown() && !guide_hidden ? COL_ROW_TEXT : COL_ROW_TEXT_HIDDEN;
    const float columns_x = row_min.x + row_w - style.ItemSpacing.x - toggles_w;
    row_text(dl, x, cy, layer.draw_order != 0.0f ? order_marker_x(columns_x, h) : columns_x, text, layer.name.c_str());
    float after = x + ImGui::CalcTextSize(layer.name.c_str()).x + 8.0f;
    const float limit = row_min.x + row_w - toggles_w - h;
    if (layer.is_switch()) {
      /* The layer it shows, a click opening the list of its layers to pick another (keyed at this frame, Alt: the
       * whole hold), as the dots do: with Only Shown Switch Layers on, the dots of the others are hidden. */
      const std::string pick = switch_value_label(layer, float(layer.switch_shown));
      const float pick_w = ImGui::CalcTextSize(pick.c_str()).x;
      if (after + pick_w < limit) {
        ImGui::SetCursorScreenPos(ImVec2(after, row_min.y));
        if (ImGui::InvisibleButton("##pick_menu", ImVec2(pick_w, h))) {
          ImGui::OpenPopup("##switch_pick_menu");
        }
        const bool pick_hovered = ImGui::IsItemHovered();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          ImGui::SetTooltip("Shown by the switch now.\nClick to pick another (Alt: the whole hold)");
        }
        dl->AddText(ImVec2(after, cy - ImGui::GetFontSize() * 0.5f),
                    pick_hovered ? COL_ROW_TEXT : ui_col(UiColor::TextMissing), pick.c_str());
        after += pick_w + 8.0f;
      }
      /* The menu is a window of its own, not on the row. */
      const bool was_on_accent = on_accent.on();
      on_accent.end();
      if (ui_menu_begin("##switch_pick_menu")) {
        std::string chosen;
        for (const Layer &c : layer.children) {
          if (ImGui::MenuItem(c.name.c_str(), nullptr, layer.switch_shown == c.id)) {
            chosen = switch_child_text(layer, c.id);
          }
        }
        ui_menu_end();
        if (!chosen.empty()) {
          operator_call(C, "layer.switch_set",
                        {{"layer", std::to_string(layer.id)}, {"child", chosen},
                         {"hold", ImGui::GetIO().KeyAlt ? "1" : "0"}});
        }
      }
      if (was_on_accent) {
        on_accent.start();
      }
      /* How many of its layers Only Shown Switch Layers leaves out, named on hover. */
      const std::vector<const Layer *> hidden =
          layers_switch_hidden(doc, layer, area.layers_only_shown_switch, area.layers_switch_all);
      if (!hidden.empty()) {
        const std::string count = "+" + std::to_string(hidden.size());
        const float count_w = ImGui::CalcTextSize(count.c_str()).x;
        if (after + count_w < limit) {
          dl->AddText(ImVec2(after, cy - ImGui::GetFontSize() * 0.5f), ui_col(UiColor::LayersMoreCount), count.c_str());
          ImGui::SetCursorScreenPos(ImVec2(after, row_min.y));
          ImGui::InvisibleButton("##hidden_count", ImVec2(count_w, h));
          if (ImGui::IsItemHovered()) {
            std::string names;
            for (const Layer *l : hidden) {
              names += "\n    " + l->name;
            }
            ImGui::SetTooltip("Not listed:%s",
                              names.c_str());
          }
          after += count_w + 8.0f;
        }
      }
      if (const SwitchLink *link = switch_link_of(doc, layer); link && after + h < limit) {
        /* Linked by name: a chain (teal); a click selects its partners. A warning beside it when its keys
         * pick names it has no drawing for. */
        const ImVec2 c(after + h * 0.4f, cy);
        const ImU32 teal = ui_col(UiColor::LayersLink);
        ui_link_icon(dl, c, icon * 0.95f, teal);
        ImGui::SetCursorScreenPos(ImVec2(after, row_min.y));
        const uint64_t link_id = link->id;
        if (ImGui::InvisibleButton("##link", ImVec2(h * 0.8f, h))) {
          for (Layer *m : switch_link_members(doc, link_id)) {
            m->selected = m->id != doc.active_layer;
          }
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
          std::string with;
          for (const Layer *m : switch_link_members(doc, link_id)) {
            const Layer *p = layer_parent(doc, m->id);
            with += "\n    " + (p ? p->name + " > " : std::string()) + m->name;
          }
          ImGui::SetTooltip("Linked by name with:%s\nClick to select them", with.c_str());
        }
        after += h * 0.8f;
        const std::vector<std::string> lacks = switch_link_lacks(doc, layer);
        if (!lacks.empty() && after + h < limit) {
          const ImVec2 w(after + h * 0.35f, cy);
          const float r = icon * 0.75f;
          dl->AddTriangleFilled(w + ImVec2(0, -r), w + ImVec2(r, r * 0.8f), w + ImVec2(-r, r * 0.8f), ui_col(UiColor::MeaningHighlightLine));
          ImGui::SetCursorScreenPos(ImVec2(after, row_min.y));
          ImGui::InvisibleButton("##lacks", ImVec2(h * 0.7f, h));
          if (ImGui::IsItemHovered()) {
            std::string names;
            for (const std::string &n : lacks) {
              names += (names.empty() ? "" : ", ") + n;
            }
            ImGui::SetTooltip("No drawing for %s, picked by its keys", names.c_str());
          }
          after += h * 0.7f;
        }
      }
    }
    /* A pose on frame 0: a hollow diamond, as its key's in the timeline. */
    if (after + h * 0.7f < limit && layer_posed_kept(layer)) {
      const ImVec2 c(after + h * 0.35f, row_min.y + h * 0.5f);
      const float r = h * 0.2f;
      dl->AddQuad(c - ImVec2(0, r), c + ImVec2(r, 0), c + ImVec2(0, r), c - ImVec2(r, 0), ui_col(UiColor::CanvasPoseFrame), 1.5f);
      ImGui::SetCursorScreenPos(ImVec2(after, row_min.y));
      ImGui::InvisibleButton("##posed", ImVec2(h * 0.7f, h));
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("Has a pose on frame 0: ` there switches between Edit and Pose");
      }
      after += h * 0.7f;
    }
    mask_symbol(C, layer, after, row_min.y, h, limit);
  }

  /* Visibility, render and lock toggles on the right, those the Restriction Toggles show. */
  const float right = row_min.x + row_w - style.ItemSpacing.x;
  order_marker(C, layer, order_marker_x(right - toggles_w, h), row_min.y, h);
  /* Line Art, on the layers Stay Inside Line Art and the Fill Bucket read: a filled star, hollow and grey when off. */
  if ((restrict & LAYERS_RESTRICT_LINE_ART) && (layer.type == LayerType::Vector || layer.is_raster())) {
    const float line_art_x = right - h * restrict_slot(restrict, LAYERS_RESTRICT_LINE_ART);
    ImGui::SetCursorScreenPos(ImVec2(line_art_x, row_min.y));
    if (ImGui::InvisibleButton("##line_art", ImVec2(h, h))) {
      layer.line_art = !layer.line_art;
      push_undo(C, layer.line_art ? "Make Line Art" : "Not Line Art");
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip(layer.line_art ? "Line Art: fills stop at its lines"
                                       : "Make it Line Art: fills stop at its lines");
    }
    ui_icon_centered(dl, layer.line_art ? "line_art_on" : "line_art_off", ImVec2(line_art_x + h * 0.5f, cy),
                     row_icon_size(), layer.line_art ? COL_ICON : COL_ICON_OFF);
  }
  /* Selectable: the Select Box tool's arrow, filled, or an outline when clicks in the viewport go through it; dim
   * when a group around it isn't. */
  if (restrict & LAYERS_RESTRICT_SELECTABLE) {
    const float select_x = right - h * restrict_slot(restrict, LAYERS_RESTRICT_SELECTABLE);
    ImGui::SetCursorScreenPos(ImVec2(select_x, row_min.y));
    if (ImGui::InvisibleButton("##selectable", ImVec2(h, h))) {
      layer.selectable = !layer.selectable;
      push_undo(C, layer.selectable ? "Make Selectable" : "Make Not Selectable");
    }
    const bool inherited = layer.selectable && !layer_selectable(doc, layer.id);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
      ImGui::SetTooltip("%s", !layer.selectable ? "Not Selectable: clicks in the viewport go through it"
                              : inherited ? "Selectable, but a group around it isn't"
                                          : "Selectable: clicks in the viewport pick it");
    }
    ui_icon_centered(dl, layer.selectable ? "select_on" : "select_off", ImVec2(select_x + h * 0.5f, cy),
                     row_icon_size(), layer.selectable && !inherited ? COL_ICON : COL_ICON_OFF);
  }
  const float eye_x = right - h * restrict_slot(restrict, LAYERS_RESTRICT_EYE);
  const float render_x = right - h * restrict_slot(restrict, LAYERS_RESTRICT_RENDER);
  const float lock_x = right - h * restrict_slot(restrict, LAYERS_RESTRICT_LOCK);
  ImGui::SetCursorScreenPos(ImVec2(eye_x, row_min.y));
  if ((restrict & LAYERS_RESTRICT_EYE) && ImGui::InvisibleButton("##visible", ImVec2(h, h))) {
    layer.visible = !layer.visible;
    push_undo(C, layer.visible ? "Show Layer" : "Hide Layer");
  }
  if ((restrict & LAYERS_RESTRICT_EYE) && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Show or hide the layer");
  }
  if (restrict & LAYERS_RESTRICT_EYE) {
    icon_eye(dl, ImVec2(eye_x + h * 0.5f, cy), layer.visible);
  }
  ImGui::SetCursorScreenPos(ImVec2(render_x, row_min.y));
  if ((restrict & LAYERS_RESTRICT_RENDER) && ImGui::InvisibleButton("##render", ImVec2(h, h))) {
    layer.render_visible = !layer.render_visible;
    push_undo(C, layer.render_visible ? "Show in Renders" : "Make Guide");
  }
  if ((restrict & LAYERS_RESTRICT_RENDER) && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip(layer.render_visible
                          ? "Rendered.\nClick to make it a guide, never rendered"
                          : "Guide: shown while you work, never rendered.\nClick to render it");
  }
  if (restrict & LAYERS_RESTRICT_RENDER) {
    icon_camera(dl, ImVec2(render_x + h * 0.5f, cy), layer.render_visible,
                !(doc.overlays.show && doc.overlays.guides));
  }
  ImGui::SetCursorScreenPos(ImVec2(lock_x, row_min.y));
  if ((restrict & LAYERS_RESTRICT_LOCK) && ImGui::InvisibleButton("##lock", ImVec2(h, h))) {
    layer.locked = !layer.locked;
    push_undo(C, layer.locked ? "Lock Layer" : "Unlock Layer");
  }
  if ((restrict & LAYERS_RESTRICT_LOCK) && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Lock the layer's drawing against edits");
  }
  if (restrict & LAYERS_RESTRICT_LOCK) {
    icon_lock(dl, ImVec2(lock_x + h * 0.5f, cy), layer.locked);
  }

  ImGui::SetCursorScreenPos(ImVec2(row_min.x, row_min.y + h));
  ImGui::PopID();
  on_accent.end();

  if (layer.is_group() && layer.expanded) {
    for (Layer &child : layer.children) {
      if (!layers_row_hidden(doc, child, area.layers_only_shown_switch, area.layers_switch_all)) {
        layer_row(C, area, child, depth + 1, drop, r_context_open);
      }
    }
    if (!layer.children.empty()) {
      /* A line from under the arrow down beside what is inside, over the rows' shades. */
      const float inset = std::round(h * 0.2f);
      const float bottom = ImGui::GetCursorScreenPos().y - inset;
      ImGui::GetWindowDrawList()->AddLine(ImVec2(arrow_x, row_min.y + h + inset), ImVec2(arrow_x, bottom),
                                          COL_TREE_LINE, 1.0f);
    }
  }
}

/* The layers a drag moves: the dragged one, or, when it is picked (active or Ctrl/Shift
 * selected), every picked layer, top first; a layer inside a picked group goes with the group. */
static std::vector<uint64_t> dragged_layers(Document &doc, uint64_t dragged)
{
  const Layer *dragged_layer = layer_find(doc, dragged);
  if (!dragged_layer || !(dragged_layer->selected || dragged == doc.active_layer)) {
    return {dragged};
  }
  const auto picked = [&](const Layer &l) { return l.selected || l.id == doc.active_layer; };
  std::vector<uint64_t> ids;
  for (const Layer *layer : document_layers_flat(doc)) {
    if (!picked(*layer)) {
      continue;
    }
    bool inside_picked = false;
    for (const Layer *p = layer_parent(doc, layer->id); p; p = layer_parent(doc, p->id)) {
      inside_picked = inside_picked || picked(*p);
    }
    if (!inside_picked) {
      ids.push_back(layer->id);
    }
  }
  return ids;
}

/* Moves layers (top first) above (-1) or below (+1) `target`, into it (0, a group), or to the
 * bottom of the top level (target 0), keeping their order. */
static bool move_layers(Document &doc, const std::vector<uint64_t> &ids, uint64_t target, int where)
{
  for (const uint64_t id : ids) {
    if (id == target) {
      return false;
    }
    for (const Layer *p = target ? layer_parent(doc, target) : nullptr; p; p = layer_parent(doc, p->id)) {
      if (p->id == id) {
        return false; /* A group can't go inside itself. */
      }
    }
  }
  if (where == 0 && (!layer_find(doc, target) || !layer_find(doc, target)->is_group())) {
    return false;
  }
  const Layer *target_parent = target ? layer_parent(doc, target) : nullptr;
  const uint64_t parent = where == 0 ? target : (target_parent ? target_parent->id : 0);
  for (const uint64_t id : ids) {
    const Layer *l = layer_find(doc, id), *into = parent ? layer_find(doc, parent) : nullptr;
    if (l && !action_names_clear_for_move(doc, *l, parent)) {
      return false;
    }
    if (const std::string why = l && into ? frames_group_refuses(doc, *into, *l) : std::string(); !why.empty()) {
      report_banner(ReportType::Warning, why);
      return false;
    }
  }
  const std::map<uint64_t, uint64_t> clipped = layer_clip_bases(doc);
  /* One by one, each under the one before it, as Move to Group moves one: bound to the bones where it lands. */
  uint64_t beside = where == 0 ? 0 : target;
  bool above = where < 0, moved = false;
  for (const uint64_t id : ids) {
    int from = 0, index = 0;
    const std::vector<Layer> *container = layer_container(doc, id, &from);
    if (beside) {
      const std::vector<Layer> *there = layer_container(doc, beside, &index);
      /* Taking it out shifts the ones after it up. */
      index += (above ? 0 : 1) - (there == container && from < index ? 1 : 0);
    }
    else if (where != 0) {
      index = int(doc.layers.size());
    }
    if (document_reparent_layer(doc, id, parent, index)) {
      beside = id;
      above = false;
      moved = true;
    }
  }
  layers_clip_join(doc, ids, clipped);
  return moved;
}

/* Whether `outer` holds `inner` somewhere inside it. */
static bool layer_holds(Document &doc, uint64_t outer, uint64_t inner)
{
  for (const Layer *p = layer_parent(doc, inner); p; p = layer_parent(doc, p->id)) {
    if (p->id == outer) {
      return true;
    }
  }
  return false;
}

LayerDropPlan layer_drop_plan(Document &doc, const std::vector<LayerShownRow> &rows, uint64_t moving, float x, float y,
                              float x0, float h)
{
  LayerDropPlan p;
  const int n = int(rows.size());
  const float indent = h * 0.8f;
  int gap = n;
  if (n > 0 && y < rows.back().y + h) {
    int i = 0;
    while (i + 1 < n && y >= rows[i + 1].y) {
      i++;
    }
    const float f = std::clamp((y - rows[i].y) / h, 0.0f, 1.0f);
    gap = f < 0.5f ? i : i + 1;
    if (rows[i].group) {
      /* A group's middle half drops into it; its top and bottom quarters between rows. */
      gap = f < 0.25f ? i : f > 0.75f ? i + 1 : -1;
      if (gap < 0) {
        p.target = rows[i].id;
        p.where = 0;
        p.box_row = i;
        p.closed_group = rows[i].open || !preferences().layers_drag_open_groups ? 0 : rows[i].id;
      }
    }
  }
  if (gap >= 0) {
    const LayerShownRow *prev = gap > 0 ? &rows[gap - 1] : nullptr, *next = gap < n ? &rows[gap] : nullptr;
    /* The levels this gap can land at: an open group's own rows under it hold it inside; else from the next row's
     * level to the one above's (inside it, if an open group). */
    int lo = next ? next->depth : 0, hi = 0;
    if (prev) {
      hi = prev->group && prev->open ? prev->depth + 1 : prev->depth;
    }
    const int from_x = int(std::floor((x - (x0 + 8.0f) + h * 0.2f) / indent));
    const int depth = std::clamp(from_x, std::min(lo, hi), hi);
    p.line_x = x0 + 8.0f + float(depth) * indent + h * 0.2f;
    p.line_y = next ? next->y : (prev ? prev->y + h : y);
    /* The layer above at that level to go below, or the group above to go into at its top. */
    p.target = 0;
    p.where = 1;
    bool found = false;
    for (int k = gap - 1; k >= 0 && !found; k--) {
      if (rows[k].depth <= depth) {
        p.target = rows[k].id;
        p.where = rows[k].depth == depth ? 1 : 0;
        found = true;
      }
    }
    if (!found && n > 0) {
      p.target = rows[0].id;
      p.where = -1;
    }
  }

  /* What it does, in words. */
  const std::vector<uint64_t> ids = dragged_layers(doc, moving);
  const Layer *target = p.target ? layer_find(doc, p.target) : nullptr;
  const Layer *to = p.where == 0 ? target : (target ? layer_parent(doc, target->id) : nullptr);
  const Layer *from = layer_parent(doc, moving);
  for (const uint64_t id : ids) {
    p.valid = p.valid && !(to && (to->id == id || layer_holds(doc, id, to->id)));
    /* Beside one of the layers dragged: move_layers leaves them all as they are. */
    p.stays = p.stays || (p.where != 0 && id == p.target);
  }
  if (!p.valid) {
    p.stays = false;
    p.words = "can't go inside itself";
    return p;
  }
  int index = 0;
  std::vector<Layer> *list = &doc.layers;
  if (p.where == 0 && target) {
    list = &const_cast<Layer *>(target)->children;
  }
  else if (target) {
    int at = 0;
    list = layer_container(doc, target->id, &at);
    index = at + (p.where > 0 ? 1 : 0);
  }
  else {
    index = int(doc.layers.size());
  }
  const auto dragged = [&](const Layer &l) { return std::find(ids.begin(), ids.end(), l.id) != ids.end(); };
  std::vector<const Layer *> rest;
  int place = 0;
  for (int i = 0; list && i < int(list->size()); i++) {
    if (!dragged((*list)[i])) {
      place += i < index ? 1 : 0;
      rest.push_back(&(*list)[i]);
    }
  }
  if (ids.size() == 1 && from == to && list) {
    const bool before = index > 0 && (*list)[index - 1].id == moving;
    const bool after = index < int(list->size()) && (*list)[index].id == moving;
    p.stays = p.stays || before || after;
  }
  if (p.stays) {
    p.words = "stays where it is";
    return p;
  }
  const std::string where_in = place == 0                ? "at the top" :
                               place >= int(rest.size()) ? "at the bottom" :
                                                           "below " + rest[place - 1]->name;
  if (from == to) {
    p.words = (to ? "within " + to->name + ", " : std::string()) + where_in;
    return p;
  }
  p.leaves = from && !(to && (to == from || layer_holds(doc, from->id, to->id)));
  if (!p.leaves) {
    p.words = "into " + to->name + ", " + where_in;
    return p;
  }
  const bool out_only = !to || layer_holds(doc, to->id, from->id);
  p.words = "out of " + from->name + (out_only ? (to ? ", in " + to->name : ", to the top level") : " into " + to->name) +
            ", " + where_in;
  return p;
}

std::vector<LayerShownRow> layers_shown_rows(Document &doc, float h)
{
  std::vector<Layer *> rows;
  layers_editor_rows(doc, false, {}, rows);
  std::vector<LayerShownRow> out;
  for (Layer *layer : rows) {
    int depth = 0;
    for (const Layer *p = layer_parent(doc, layer->id); p; p = layer_parent(doc, p->id)) {
      depth++;
    }
    out.push_back({layer->id, depth, float(out.size()) * h, layer->is_group(), layer->is_group() && layer->expanded});
  }
  return out;
}

bool layer_drop_apply(Context &C, uint64_t moving, const LayerDropPlan &plan)
{
  Document &doc = *C.document;
  if (!plan.valid || plan.stays) {
    return false;
  }
  if (on_mainline_while(doc, [&] { return move_layers(doc, dragged_layers(doc, moving), plan.target, plan.where); })) {
    doc.active_layer = moving;
    C.undo->push("Move Layer", doc);
    return true;
  }
  return false;
}

/* The list as a whole takes a dragged layer (without Alt, which drops a mask row on a row): where it lands is worked
 * out from the pointer over the rows drawn (layer_drop_plan) and shown by a line at that level or a box round a group.
 * Esc lets go of the drag; a closed group held under it opens. */
static void layers_list_drop(Context &C, float x0)
{
  Document &doc = *C.document;
  const ImGuiIO &io = ImGui::GetIO();
  const ImGuiPayload *carried = ImGui::GetDragDropPayload();
  ImGuiWindow *window = ImGui::GetCurrentWindow();
  /* Each Layers editor open comes by here: one the pointer isn't over leaves the other's wait alone. */
  const auto hold_end = [&] {
    if (g_hover_list == window->ID) {
      g_hover_group = 0;
    }
  };
  const bool carrying = carried && carried->IsDataType(LAYER_PAYLOAD);
  g_drag_cancelled = g_drag_cancelled && ImGui::IsMouseDown(ImGuiMouseButton_Left);
  if (carrying && ui_drag_let_go()) {
    ImGui::ClearDragDrop();
    ImGui::ClearActiveID();
    g_drag_cancelled = true;
    hold_end();
    return;
  }
  if (!carrying || io.KeyAlt) {
    hold_end();
    return;
  }
  const ImRect rect = window->InnerRect;
  if (!ImGui::BeginDragDropTargetCustom(rect, ImGui::GetID("##layers_drop"))) {
    hold_end();
    return;
  }
  uint64_t moving = 0;
  std::memcpy(&moving, carried->Data, sizeof(moving));
  const float h = ImGui::GetFrameHeight();
  const LayerDropPlan plan = layer_drop_plan(doc, g_shown_rows, moving, io.MousePos.x, io.MousePos.y, x0, h);

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 col = ui_col(plan.valid ? UiColor::ListDrop : UiColor::MeaningErrorLine);
  if (plan.box_row >= 0) {
    const float y = g_shown_rows[size_t(plan.box_row)].y;
    dl->AddRect(ImVec2(rect.Min.x + 1.0f, y), ImVec2(rect.Max.x - 1.0f, y + h), col, 3.0f, 0, 2.0f);
  }
  else if (!plan.stays) {
    /* From the level it lands at, a ring at its start (inside a group and out of it look apart). */
    const float r = std::round(h * 0.15f);
    dl->AddLine(ImVec2(plan.line_x + r, plan.line_y), ImVec2(rect.Max.x, plan.line_y), col, 2.0f);
    dl->AddCircleFilled(ImVec2(plan.line_x, plan.line_y), r, COL_LIST_BG);
    dl->AddCircle(ImVec2(plan.line_x, plan.line_y), r, col, 0, 2.0f);
  }

  /* With Open Groups While Dragging, a closed group held under the drag opens (layer_drop_plan names it). */
  if (plan.closed_group != g_hover_group || g_hover_list != window->ID) {
    g_hover_group = plan.closed_group;
    g_hover_list = window->ID;
    g_hover_since = ImGui::GetTime();
  }
  if (g_hover_group) {
    if (ImGui::GetTime() - g_hover_since >= DROP_OPEN_WAIT) {
      if (Layer *group = layer_find(doc, g_hover_group)) {
        group->expanded = true;
      }
      g_hover_group = 0;
    }
  }

  const std::vector<uint64_t> ids = dragged_layers(doc, moving);
  const Layer *dragged = layer_find(doc, moving);
  g_drop_name = dragged ? dragged->name : std::string();
  if (ids.size() > 1) {
    g_drop_name += " and " + std::to_string(ids.size() - 1) + " more";
  }
  g_drop_words = plan.words;
  g_drop_valid = plan.valid;
  g_drop_leaves = plan.leaves;
  g_drop_frame = ImGui::GetFrameCount();
  if (ImGui::AcceptDragDropPayload(LAYER_PAYLOAD, ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
    g_hover_group = 0;
    layer_drop_apply(C, moving, plan);
  }
  ImGui::EndDragDropTarget();
}

static void apply_drop(Context &C, const DropRequest &drop)
{
  Document &doc = *C.document;
  if (!drop.moving || drop.moving == drop.target) {
    return;
  }
  if (drop.mask) {
    operator_call(C, "mask.add", {{"layer", std::to_string(drop.target)}, {"sources", std::to_string(drop.moving)},
                                  {"mode", drop.subtract ? "SUBTRACT" : "ADD"}});
    return;
  }
  if (on_mainline_while(doc, [&] { return move_layers(doc, dragged_layers(doc, drop.moving), drop.target, drop.where); })) {
    doc.active_layer = drop.moving;
    C.undo->push("Move Layer", doc);
  }
}

/* The draw-order view: every drawing layer as drawn on this frame, top first, with its group. Drag
 * one onto another to draw it in front of (upper half) or behind (lower half) it: keyed on frames
 * other than 0, the setup order on frame 0. */
static void draw_order_view(Context &C)
{
  Document &doc = *C.document;
  const float h = ImGui::GetFrameHeight();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const std::vector<const Layer *> order = draw_order_layers(doc, [](const Layer &) { return true; });
  uint64_t moving = 0, target = 0;
  int where = 0;
  for (auto it = order.rbegin(); it != order.rend(); ++it) {
    const Layer &layer = **it;
    const ImVec2 row_min = ImGui::GetCursorScreenPos();
    const float row_w = ImGui::GetContentRegionAvail().x;
    ImGui::PushID(int(layer.id));
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##order_row", ImVec2(row_w, h));
    const bool row_hovered = ImGui::IsItemHovered();
    if (row_hovered && C.wm->draw_order_pick.mode != 0) {
      C.wm->draw_order_pick.hover = layer.id;
    }
    /* Pick Layer (P): the row pointed at is lit up and named at the mouse. */
    if (row_hovered && C.wm->move_pick.started) {
      C.wm->move_pick.hover = layer.id;
      C.wm->move_pick.hover_frame = ImGui::GetFrameCount();
      C.wm->move_pick.hover_name = layer.name;
      C.wm->move_pick.hover_bone = 0;
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
      if (ui_layer_eyedropper_active()) {
        ui_layer_eyedropper_pick(C, layer.id, ImGui::GetIO().KeyShift);
      }
      else {
        layer_pick_apply(doc, layer.id, LayerPickMode::Set);
        C.undo->push("Active Layer", doc);
      }
    }
    if (ImGui::BeginDragDropSource()) {
      ImGui::SetDragDropPayload(ORDER_PAYLOAD, &layer.id, sizeof(layer.id));
      ImGui::Text("%s", layer.name.c_str());
      ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget()) {
      const bool upper = ImGui::GetIO().MousePos.y < row_min.y + h * 0.5f;
      const float line_y = upper ? row_min.y : row_min.y + h;
      dl->AddLine(ImVec2(row_min.x, line_y), ImVec2(row_min.x + row_w, line_y), COL_ORDER, 2.0f);
      if (const ImGuiPayload *payload =
              ImGui::AcceptDragDropPayload(ORDER_PAYLOAD, ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
        std::memcpy(&moving, payload->Data, sizeof(moving));
        target = layer.id;
        where = upper ? 1 : -1;
      }
      ImGui::EndDragDropTarget();
    }
    if (row_hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
      /* As in the list: for every picked layer on one of them; on another, that one is picked first. */
      layer_pick_keep(doc, layer.id);
      ImGui::OpenPopup("##order_menu");
    }
    if (ui_menu_begin("##order_menu")) {
      const auto flat = document_layers_flat(doc);
      const auto picked = std::count_if(flat.begin(), flat.end(), [&](const Layer *l) { return l->selected || l->id == doc.active_layer; });
      ImGui::TextDisabled("Draw Order: %s", picked > 1 ? (std::to_string(picked) + " layers").c_str() : layer.name.c_str());
      ui_draw_order_menu_items(C, 0);
      ui_menu_end();
    }
    if (doc.active_layer == layer.id) {
      dl->AddRectFilled(row_min, row_min + ImVec2(row_w, h), COL_ACTIVE_ROW);
    }
    else if (layer.selected) {
      dl->AddRectFilled(row_min, row_min + ImVec2(row_w, h), COL_SELECTED_ROW);
    }
    else if (row_hovered) {
      dl->AddRectFilled(row_min, row_min + ImVec2(row_w, h), ui_col(UiColor::ListRowGlow, 14));
    }
    const RowOnAccent on_accent(doc.active_layer == layer.id || layer.selected,
                                doc.active_layer == layer.id ? COL_ACTIVE_ROW : COL_SELECTED_ROW);
    const float cy = row_min.y + h * 0.5f;
    float x = row_min.x + 8.0f;
    ui_layer_kind_icon(dl, ImVec2(x + h * 0.4f, cy), row_icon_size(), layer);
    x += h * 0.9f;
    const ImU32 text = layer.shown() ? COL_ROW_TEXT : COL_ROW_TEXT_HIDDEN;
    const float marker_x = row_min.x + row_w - h * 1.2f;
    const float end = layer.draw_order != 0.0f ? marker_x : row_min.x + row_w - 8.0f;
    row_text(dl, x, cy, end, text, layer.name.c_str());
    if (const Layer *parent = layer_parent(doc, layer.id)) {
      const float name_w = ImGui::CalcTextSize(layer.name.c_str()).x;
      const std::string in = "in " + parent->name;
      row_text(dl, x + name_w + 8.0f, cy, end, ui_col(UiColor::TextHidden), in.c_str());
    }
    order_marker(C, layer, marker_x, row_min.y, h);
    ImGui::SetCursorScreenPos(ImVec2(row_min.x, row_min.y + h));
    ImGui::PopID();
  }
  if (order.empty()) {
    ImGui::TextDisabled("No drawing layers.");
  }
  ImGui::Dummy(ImVec2(1, 4));
  ImGui::TextDisabled("Drag a layer onto another to draw it in front of\nor behind it (keyed on frames other than 0).");
  if (moving != 0 && target != 0 && moving != target) {
    operator_call(C, "layer.draw_order_set",
                  {{"layer", std::to_string(moving)}, {"mode", where > 0 ? "FRONT" : "BEHIND"},
                   {"target", std::to_string(target)}});
  }
}

/* Auto Focus: fold down to the selected layers when the selection changes, so a group opened by hand stays open till
 * then. It waits while the mouse is over the list or held, or a row is being renamed: rows moving under the mouse
 * would turn a second click or a drag into another layer's. */
static void auto_focus_update(Area &area, Context &C)
{
  const Document &doc = *C.document;
  std::vector<uint64_t> picked;
  if (doc.active_layer) {
    picked.push_back(doc.active_layer);
  }
  for (const Layer *layer : document_layers_flat(doc)) {
    if (layer->selected && layer->id != doc.active_layer) {
      picked.push_back(layer->id);
    }
  }
  if (picked == area.auto_focus_picked || picked.empty() || area.renaming_layer != 0 ||
      ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) || ImGui::IsAnyItemActive() || ImGui::IsAnyMouseDown() ||
      ImGui::GetDragDropPayload())
  {
    return;
  }
  area.auto_focus_picked = std::move(picked);
  operator_call(C, "layer.auto_focus");
  area.show_active_layer = doc.active_layer;
  area.show_active_frames = 4;
  area.show_active_only_if_hidden = true;
}

/* The settings button at the right of the header, and its popup. */
static bool g_settings_open_request = false;

void layers_settings_open_request()
{
  g_settings_open_request = true;
}

static void layers_settings_button(Area &area)
{
  const float size = ImGui::GetFrameHeight();
  ImGui::SameLine(0, 8);
  header_row_right(size, ImGui::GetStyle().WindowPadding.x);
  Preferences &prefs = preferences();
  if (ui_settings_button("##layers_settings", "Layers editor settings")) {
    /* Each group named in a label column, right-aligned, its settings lined up after it, as the asset shelf's. */
    static const char *const HEADINGS[] = {"Columns", "Show", "Selection", "Dragging"};
    float label_w = 0.0f;
    for (const char *h : HEADINGS) {
      label_w = std::max(label_w, ImGui::CalcTextSize(h).x);
    }
    const float x0 = ImGui::GetCursorPosX();
    const float field_x = x0 + label_w + ImGui::GetStyle().ItemSpacing.x * 2.0f;
    const auto heading = [&](const char *text, bool first) {
      if (!first) {
        ImGui::Dummy(ImVec2(0.0f, ui_space(4.0f)));
      }
      ImGui::AlignTextToFramePadding();
      ImGui::SetCursorPosX(x0 + label_w - ImGui::CalcTextSize(text).x);
      ImGui::TextUnformatted(text);
      ImGui::SameLine(field_x);
    };
    const auto tip = [](const char *text) {
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
        ImGui::SetTooltip("%s", text);
      }
    };

    /* Restriction Toggles: which toggle columns the rows show, as icons joined in a row. */
    heading("Columns", true);
    {
      struct Toggle {
        int bit;
        const char *id, *icon, *tip;
        int corners;
      };
      static const Toggle TOGGLES[] = {
          {LAYERS_RESTRICT_LINE_ART, "##restrict_line_art", "line_art_on",
           "Line Art: the star, where fills stop",
           ImDrawFlags_RoundCornersLeft},
          {LAYERS_RESTRICT_SELECTABLE, "##restrict_selectable", "select_on",
           "Selectable: the arrow, for clicks in the viewport", ImDrawFlags_RoundCornersNone},
          {LAYERS_RESTRICT_EYE, "##restrict_eye", "eye_open", "Show or Hide: the eye, hiding a layer while you work",
           ImDrawFlags_RoundCornersNone},
          {LAYERS_RESTRICT_RENDER, "##restrict_render", "render_on",
           "Render or Guide: the camera, keeping a layer out of renders", ImDrawFlags_RoundCornersNone},
          {LAYERS_RESTRICT_LOCK, "##restrict_lock", "lock_on", "Lock: the lock, keeping a layer's drawing from edits",
           ImDrawFlags_RoundCornersRight}};
      const float bh = ImGui::GetFrameHeight();
      for (const Toggle &t : TOGGLES) {
        if (t.bit != LAYERS_RESTRICT_LINE_ART) {
          ImGui::SameLine(0.0f, 1.0f);
        }
        if (ui_joined_button(t.id, t.icon, ImVec2(bh, bh), t.corners, area.layers_restrict & t.bit)) {
          area.layers_restrict ^= t.bit;
        }
        tip(t.tip);
      }
    }

    /* What the list shows: the draw-order view (this frame's draw order instead of the tree), switches' layers. */
    heading("Show", false);
    ui_checkbox("Draw Order View", &area.layers_draw_order_view);
    tip("Show the layers in this frame's draw order, top first");
    ImGui::SetCursorPosX(field_x);
    ui_checkbox("Only Shown Switch Layers", &area.layers_only_shown_switch);
    tip("List only the layer each switch shows on this frame");

    heading("Selection", false);
    if (ui_checkbox("Auto Focus", &prefs.layers_auto_focus)) {
      preferences_save();
      /* Turned on: at once, whatever is selected already. */
      area.auto_focus_picked.clear();
    }
    tip("Fold all groups but those holding the selected layers");

    heading("Dragging", false);
    if (ui_checkbox("Open Groups on Hold", &prefs.layers_drag_open_groups)) {
      preferences_save();
    }
    tip("Open a group when a dragged layer is held over it");
    ImGui::EndPopup();
  }
  else if (g_settings_open_request) {
    g_settings_open_request = false;
    ui_dropdown_open("##layers_settings_popup");
  }
}

void layers_draw(Area &area, Context &C)
{
  OANIM_PROFILE("layers_draw");
  Document &doc = *C.document;
  ui_draw_order_pick_update(C);
  ui_mask_pick_update(C);
  area_header_begin(area);
  /* M and Shift M over the Layers editor: the picked drawings' bone collections. */
  ui_bone_collection_menus(C, ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows), true);

  /* The header's add button: duplicating and deleting are in the layers' right-click menu and keys, moving is by dragging. */
  ImGui::SameLine();
  if (ui_icon_button("+", "plus")) {
    ui_dropdown_open("##add_layer");
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Add a layer");
  }
  if (ImGui::BeginPopup("##add_layer")) {
    menu_op(C, "Vector Layer", "layer.new");
    menu_op(C, "Raster Layer", "layer.new_raster");
    menu_op(C, "Group", "layer.new_group");
    menu_op(C, "Switch", "layer.new_switch");
    menu_op(C, "Bone Layer", "layer.new_bone");
    menu_op(C, "Text", "layer.new_text");
    menu_op(C, "Gradient", "layer.new_gradient");
    menu_op(C, "Media...", "media.import");
    ImGui::Separator();
    menu_op(C, "Frame by Frame Vector", "layer.new_fbf_vector");
    menu_op(C, "Frame by Frame Raster", "layer.new_fbf_raster");
    menu_op(C, "Frame by Frame Group", "layer.new_fbf_group");
    ImGui::Separator();
    menu_op(C, "Reference of Active Layer", "layer.make_reference");
    ImGui::EndPopup();
  }
  layers_settings_button(area);
  area_header_end();
  ImGui::Separator();

  if (area.layers_draw_order_view) {
    if (ImGui::BeginChild("##layers_order", ImVec2(0, 0))) {
      draw_order_view(C);
    }
    ImGui::EndChild();
    return;
  }

  if (preferences().layers_auto_focus) {
    auto_focus_update(area, C);
  }

  DropRequest drop;
  bool context_open = false;
  if (ImGui::BeginChild("##layers", ImVec2(0, 0))) {
    {
      /* Striped on to the bottom: the camera's row dark, the first layer's lighter. */
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const ImVec2 wmin = ImGui::GetWindowPos(), wmax = wmin + ImGui::GetWindowSize();
      const float h = ImGui::GetFrameHeight(), first = ImGui::GetCursorScreenPos().y + h + 3.0f;
      dl->AddRectFilled(wmin, wmax, COL_LIST_BG);
      const float skip = std::max(0.0f, std::floor((wmin.y - first) / (h * 2.0f)));
      for (float y = first + skip * h * 2.0f; y < wmax.y; y += h * 2.0f) {
        dl->AddRectFilled(ImVec2(wmin.x, y), ImVec2(wmax.x, y + h), COL_LIST_ALT);
      }
    }
    camera_row(C);
    const float rows_x0 = ImGui::GetCursorScreenPos().x;
    g_shown_rows.clear();
    for (Layer &layer : doc.layers) {
      layer_row(C, area, layer, 0, drop, context_open);
    }
    if (doc.layers.empty()) {
      ImGui::TextDisabled("No layers. Click + to add one.");
    }
    /* The space under the rows, a place to drop too. */
    ImGui::Dummy(ImVec2(ImGui::GetContentRegionAvail().x, std::max(ImGui::GetContentRegionAvail().y, 8.0f)));
    /* A click there deselects every layer. */
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::GetDragDropPayload()) {
      operator_call(C, "layer.select_none");
    }
    layers_list_drop(C, rows_x0);
  }
  ImGui::EndChild();
  if (!g_menu_op.first.empty()) {
    const auto [idname, args] = std::exchange(g_menu_op, {});
    operator_call(C, idname, args);
  }
  apply_drop(C, drop);

  if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsKeyPressed(ImGuiKey_F2, false) &&
      doc.active_layer)
  {
    area.renaming_layer = doc.active_layer;
  }
}

}  // namespace oanim
