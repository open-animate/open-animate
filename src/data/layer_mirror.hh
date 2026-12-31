#pragma once

/* X mirror editing, each layer's own (Layer::mirror_x, the viewport header's X). Between sided layers: a layer with it on named for a side
 * (Ear_L, Ear.R, L_Ear, LeftEar...: the names bones pair by, bone_mirror_name) mirrors its point
 * edits into its partner (Ear_R) instead of across its own axis. The two are mirrored across the
 * document's vertical axis (a bone layer's, inside one), as Symmetrize Layers makes them; points pair
 * by where they are in the setup pose, so the pairs hold on every frame. */

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "data/document.hh"

namespace oanim {

/* The name of a layer's other side, the same for one with no side. A patch shape's is by the layer it is named after
 * ("Lower_L Patch Shape"). */
std::string layer_other_side_name(const Layer &layer);
/* Whether two layers' names are the same but for the numbers added to names taken ("Eye_R 1", "Eye_R 1 1" beside another of
 * that): `numbers` 0 the very same, 1 one of them with one number more, 2 whatever their numbers. */
constexpr int LAYER_NAMES_NUMBERS = 3;
std::string layer_name_unnumbered(const std::string &name);
bool layer_names_match(const std::string &a, const std::string &b, int numbers);
/* Where a layer's other side is, or belongs, by the groups it is in: Face_L / Brow_L goes with Face_R / Brow_R. Symmetrize
 * Layers and Mirror X both go by it. */
struct LayerOtherSide {
  /* The layer on the other side (itself, for one with no side in no sided group), or 0: none is there. */
  uint64_t partner = 0;
  /* The group it is in, or a new one goes in (0: in none). */
  uint64_t parent = 0;
  /* `partner` is beside the layer though its group's other side is there: `parent`, where it goes when made anew. */
  bool moves = false;
  /* With no partner: the group whose other side isn't there, a new one going beside the layer. */
  std::string missing;
};
/* (`avoid`: layers that aren't taken for it.) */
LayerOtherSide layer_other_side(const Document &doc, uint64_t id, const std::set<uint64_t> &avoid = {});
/* Where among the layers in `group` layer `id`'s other side goes: next to its neighbours' as it is next to them. */
int layer_other_side_index(const Document &doc, uint64_t id, uint64_t group);
/* Whether what is made for the other side can go in `group` (0: in none, it can): not in a live copy, nor among a
 * frame-by-frame group's drawings. */
bool layer_other_side_fits(const Document &doc, uint64_t group);
/* What Symmetrize will do with layer `id`, for its menu item: "Replaces Brow_R in Face_R". */
std::string layer_symmetrize_tells(const Document &doc, uint64_t id);

/* The layer `id` mirrors into: the drawing layer on its other side (layer_other_side); null for a layer without a side or
 * without a partner. */
Layer *layer_mirror_partner(Document &doc, uint64_t id);
/* Turns Mirror X on or off for layer `id`, and for its other side's layer or group: which of the two is edited then
 * doesn't matter. Returns whether anything changed. */
bool layer_mirror_x_set(Document &doc, uint64_t id, bool on);
void layers_mirror_x_set_all(Document &doc, bool on);
/* Adds a layer of `type` above the active one, as document_add_layer does. With X mirror editing on (the active layer's
 * or the group's), inside a group named for a side (Arm_L) whose partner group (Arm_R) is there, the partner gets one
 * too, at the same place, both with it on: the two named for their sides in the groups' way (Layer 3_L, Layer 3_R), so
 * they pair as every sided layer does. The first stays active. */
Layer &document_add_layer_mirrored(Document &doc, LayerType type);

/* X mirror editing for names: a layer renamed since `previous` (Ear_L to Lobe_L) renames its partner
 * (Ear_R to Lobe_R), when that kept its name, the new name has a side and the other side's is free. */
void document_mirror_layer_names(Document &doc, const Document &previous);

/* X mirror editing for layer order: a sided group (Arm_L) whose layers changed order since `previous`
 * reorders its partner group's (Arm_R) layers to match, each going where its counterpart (its
 * other side, layer_other_side) went; layers without one keep their places. Not when both changed. */
void document_mirror_layer_order(Document &doc, const Document &previous);

/* Whether edits in layer `id` mirror across its own vertical axis with X on: only while it has no
 * partner to mirror into. */
bool layer_mirror_x_self(Document &doc, uint64_t id);

/* Layer `id`'s space -> its partner's, reflected across the pair's axis (setup pose). */
Transform2D layer_mirror_to_partner(Document &doc, uint64_t id, uint64_t partner);
/* Each of `points`' image in the partner: its point nearest the reflection in the setup pose (within
 * 2% of the partner's size), or -1. */
std::vector<int> layer_mirror_images(Document &doc, const Layer &layer, const Layer &partner,
                                     const std::vector<int> &points);

/* The edited layers' drawings before an edit, for layer_mirror_partners_end. */
struct PartnerMirror {
  std::vector<std::pair<uint64_t, VectorDrawing>> before;
  /* Every layer being edited: a partner's selected points move by themselves only in one of these. */
  std::vector<uint64_t> editing;
};
/* Takes the drawings of the layers `ids` that have a partner and X on (`force`: 1 all of them, 0 none). */
PartnerMirror layer_mirror_partners_begin(Document &doc, const std::vector<uint64_t> &ids, int force = -1);
/* Each point (or handle) the edit changed in those layers moves its partner's image to match,
 * reflected; selected points of a partner that is being edited too move by themselves and are left
 * alone. A locked partner stays as it is, the edit its layer's alone (never mirrored inside that layer instead: so it is for
 * looks, new geometry and a line being drawn below). Returns how many partner points changed. */
int layer_mirror_partners_end(Document &doc, const PartnerMirror &mirror);

/* A brush as it is on a line's mirror image: its tip turned over and the other way round, so its stamps are the line's
 * reflected (what the pen's lean gives them too, once the points' own is: mesh_point_mirror). */
BrushSettings brush_mirrored(const BrushSettings &brush);
/* `d`'s shape `s` again, reflected by `to` (a reflection), on points and curves of its own at the end of the drawing: a
 * line being drawn, as document_mirror_new_geometry will make its image once the pen lifts. */
void drawing_shape_mirror_add(VectorDrawing &d, int s, const Transform2D &to);
/* That image alone, in a drawing of its own after `shapes_before` empty shapes (the line's place in the drawing it goes to,
 * as draw_live_line's). */
VectorDrawing drawing_shape_mirrored(VectorDrawing d, int s, const Transform2D &to, int shapes_before);

/* Mirror X on: how a line drawn on `layer` is reflected into its image, in the layer's own space (its other side's drawing
 * taken as it shows from here). False with it off, or for a partner that takes no drawing (a locked one). */
bool layer_mirror_line_to(const Document &doc, const Layer &layer, Transform2D &r_to);

/* The shape of `layer` whose points are the mirror images of shape `shape`'s: in the partner of a
 * sided layer, else in the same layer across its axis (not the shape itself). False when none. */
bool layer_mirror_shape(Document &doc, Layer &layer, int shape, Layer **r_layer, int *r_shape);
/* X mirror editing for looks: every shape whose look (fill, outline, colours, width, brush, material)
 * differs from `previous` gives it to its mirror shape, unless that one changed too. */
void document_mirror_looks(Document &doc, const Document &previous);

/* X mirror editing for new geometry, compared with `previous`: a new curve (Draw, Pen, Shape tool,
 * paste) gets a reflected copy with its shapes; a point the knife cut into a curve cuts the image
 * segment at the reflected spot; points grown from an open end (Extrude, the pen going on) grow the
 * image curve's end; a new shape over existing curves (Fill) is made over the image segments. In the
 * partner of a sided layer, else in the same layer across its axis; never twice (an image already
 * there, as Duplicate makes, is left). */
/* (`into_setup`: edits on this frame go into the setup, edits_go_into_setup.) */
void document_mirror_new_geometry(Document &doc, const Document &previous, bool into_setup);
/* The same for one layer (Mirror X on), compared with `previous`, the layer as it was: what a line drawn gets as the pen
 * lifts. `partner_points`: how many points its other side had then (-1: as many as now). False with nothing to mirror it
 * onto. */
bool layer_mirror_new_geometry(Document &doc, uint64_t layer, const Layer &previous, bool into_setup,
                               int partner_points = -1);
/* What was just drawn or cut on `layer` of `doc` is on both its sides already: the next document_mirror_new_geometry leaves
 * it be. */
void document_mirror_new_done(const Document &doc, uint64_t layer);

/* What Symmetrize copies: the layer (or bone) it is run on, or the side of the axis named. */
enum class SymmetrizeFrom { Layer, Right, Left };

/* Symmetrize (right-click on points) for a sided layer: its selected points and the partner's points
 * nearest their reflections (one each) are made mirror images across the pair's axis, as drawing_symmetrize
 * does inside one layer: `layer` copied onto the partner wherever its points are, or the side `from` names.
 * Returns that result; on `done` false nothing changed and `r_unmatched` holds the layer's selected
 * points left without a partner. With `match` and `partner_match` (each layer's skins) it goes by the
 * shape as it shows now, as drawing_symmetrize does; their `middle` is the middle of both layers. */
SymmetrizeResult layer_symmetrize_with_partner(Document &doc, Layer &layer, Layer &partner, SymmetrizeFrom from,
                                               float threshold, bool setup_frame,
                                               const std::map<uint64_t, uint64_t> *weight_flip,
                                               std::vector<int> *r_unmatched, const SymmetrizeMatch *match = nullptr,
                                               const SymmetrizeMatch *partner_match = nullptr);
/* Whether a sided layer's selected points sit right of the axis its pair mirrors across (their middle, in the setup). */
bool layer_selection_on_right(Document &doc, const Layer &layer);

/* The layer Symmetrize Layers copies: the active one, or the picked group it goes with, when named for a side (its
 * other side is then made or remade from it). Null when it has no side, which leaves Left to Right or Right to Left. */
const Layer *layer_symmetrize_source(Document &doc);

}  // namespace oanim
