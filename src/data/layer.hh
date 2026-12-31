#pragma once

/* Layers: a tree of vector and group layers, drawn bottom of the list first.
 *
 * Masking works per group: a group's mask setting decides whether masking is on
 * and whether its contents start shown or hidden, and each child's masking mode adds to the
 * mask, subtracts from it, or is clipped by it.
 *
 * A reference layer is a live copy: it shows another layer's drawing (a group reference
 * holds references to the group's children) while keeping its own settings, so the same
 * artwork can be visible in one group and act as an invisible mask in another. */

#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/math.hh"
#include "data/gradient.hh"
#include "data/raster.hh"
#include "data/text.hh"
#include "data/vector.hh"
#include "rna/rna.hh"

namespace oanim {

/* An item's number for drivers to follow it by, 0 until one does: never a difference between two items, as it isn't saved. */
struct FollowUid {
  uint64_t value = 0;
  operator uint64_t() const { return value; }
  FollowUid &operator=(uint64_t to)
  {
    value = to;
    return *this;
  }
  bool operator==(const FollowUid &) const { return true; }
};

/* --- Reference layers ------------------------------------------------------------------------
 * A reference shows its original's drawing as it is now, with its own changes on top, each kept
 * apart so everything else goes on following the original (as overrides on a linked copy keep
 * theirs). They find the original's points and shapes
 * by id, so they stay on the right ones as the original changes. */

/* A point moved on a reference: how far from the original's point, animatable. Its keys add to
 * the original's motion (or, with Follow Original's Animation off, to its setup place). */
struct ReferencePoint {
  float2 offset;
  Channel<float2> offset_keys = Channel<float2>::traced_place();
  bool operator==(const ReferencePoint &) const = default;
};

/* A handle turned on a reference (R or S on its points): which one, by its point and the
 * neighbour it points toward along the curve (0: none, at an open end), and `in` for the handle
 * coming in from the previous point. Its offset is a ReferencePoint's. */
struct ReferenceHandleKey {
  uint64_t point = 0, toward = 0;
  bool in = false;
  auto operator<=>(const ReferenceHandleKey &) const = default;
  bool operator==(const ReferenceHandleKey &) const = default;
};

/* A shape's look changed on a reference: each setting on its own (the rest follow the original). */
struct ReferenceLook {
  bool fill_set = false, line_set = false, width_set = false, brush_set = false;
  bool has_fill_set = false, has_outline_set = false, align_set = false;
  Color fill, line;
  float line_width = 0.0f;
  /* Line Placement: where the line goes (the shape's own setting). */
  LineAlign line_align = LineAlign::Middle;
  BrushSettings brush;
  bool has_fill = true, has_outline = true;
  /* The shape isn't shown on this reference. */
  bool hidden = false;
  bool empty() const
  {
    return !fill_set && !line_set && !width_set && !brush_set && !has_fill_set && !has_outline_set && !align_set &&
           !hidden;
  }
  bool operator==(const ReferenceLook &) const = default;
};

/* A colour swapped on a reference: every shape of the original filled (`fill`) or lined (`line`)
 * with `from` shows `to` instead, the shapes added later too, as recolouring a shared style. */
struct ReferenceSwap {
  Color from, to;
  bool fill = true, line = true;
  bool operator==(const ReferenceSwap &) const = default;
};

/* The layer channels a reference took over in an edit not recorded yet (a number being dragged), with what each showed
 * before: given up, back at that, it follows its original again. Runtime, so no difference between two layers. */
struct ReferenceTaken {
  /* The channels that showed the original's as last built, with what they showed: one keyed since was given that on frame 0
   * too, where the original shows its own frame 0 (references_first_keys). */
  std::map<std::string, float2> following;
  std::map<std::string, float2> channels;
  bool operator==(const ReferenceTaken &) const { return true; }
};

struct ReferenceSettings {
  /* Its points can be moved (as offsets); off, only its shapes' looks can change. */
  bool edit_points = false;
  /* The original's animation comes through; off, only the original's setup shape (and this
   * reference's own keys). */
  bool follow_animation = true;
  /* Shows the original's final shape, posed by the original's bones, where the original is (its
   * own transform moving it from there); off, it binds to its own bone layer's bones. */
  bool match_original = true;
  /* By point id: moved points. By shape id: changed looks. */
  std::map<uint64_t, ReferencePoint> points;
  /* Turned or lengthened handles (as offsets from the original's). */
  std::map<ReferenceHandleKey, ReferencePoint> handles;
  /* The layer channels it has taken over ("position", "rotation", "scale", "opacity"): edited
   * or keyed on the reference. The others follow the original's, animation and all. */
  std::set<std::string> own_channels;
  std::map<uint64_t, ReferenceLook> looks;
  /* Edges shown or hidden on this reference unlike its original (Hide Edge), by the ids of
   * the points at either end, in curve order: true hides it. */
  std::map<std::pair<uint64_t, uint64_t>, bool> edges;
  std::vector<ReferenceSwap> swaps;
  /* With Match Original off: its points' own weights, by point id (for its own bone layer). */
  std::map<uint64_t, std::vector<BoneWeight>> weights;

  /* Runtime: the drawing as last built from the original (before any edit since), to tell what
   * was edited: each point's place, radius, opacity and weights, and each shape's look. */
  bool built = false;
  std::vector<uint64_t> built_ids;
  std::vector<float2> built_pos;
  std::vector<float> built_radius, built_point_opacity;
  std::vector<std::vector<BoneWeight>> built_weights;
  std::vector<Shape> built_shapes;
  std::vector<Curve> built_curves;
  float2 built_position, built_scale, built_shear;
  float built_rotation = 0.0f, built_opacity = 1.0f;
  ReferenceTaken taken;
  bool operator==(const ReferenceSettings &) const = default;
};

/* Bone: a group that owns a skeleton and moves its children with it. Media: an
 * image, image sequence, video or sound (data/media_layer.hh). Text: text kept as typed, its letters'
 * outlines its drawing (data/text.hh). Switch: a group that shows one of its children, or none
 * (anim/switch.hh). Raster: a picture of pixels in tiles, painted with the brushes (data/raster.hh). */
enum class LayerType { Vector, Group, Bone, Media, Text, Switch, Raster };

/* --- Media layers ------------------------------------------------------------------------------
 * A Media layer shows clips along the timeline, as a video editor's track: each clip is a file shown
 * from its Start frame for its Length, starting In seconds into the file (its in point;
 * slipping changes it). Swapping the file part way through the animation makes a new clip there. A
 * new one is a guide (Show in Renders off): shown while you work, hidden with the viewport's overlays,
 * never rendered (a guide layer, a reference image). Anything with sound plays
 * it with the animation. */

/* How a picture sits in the camera's frame (at zoom 1): all of it inside (Fit), covering it (Fill),
 * stretched to it, or one picture pixel per rendered pixel (Original Size). */
enum class MediaFit : uint8_t { Fit, Fill, Stretch, Original };
/* What a clip shows after its file runs out, until its Length ends: the last frame, the file again
 * from its In point, or nothing. */
enum class MediaEnd : uint8_t { Hold, Loop, Hide };
/* How a clip's frames map to the document's: at the file's own speed (a 30 fps video plays in real
 * time in a 24 fps scene), or one file frame per document frame (a reference made at 12 fps stepped
 * through a drawing at a time). Sequences are always frame by frame. */
enum class MediaTiming : uint8_t { RealTime, FrameByFrame };

struct MediaClip {
  uint64_t id = 0;
  /* The file, absolute (saved relative to the .oanim when it can be, and found from either). */
  std::string filepath;
  /* A numbered image sequence starting at `filepath`. */
  bool sequence = false;
  /* Packed into the .oanim: its content's id in the packed store (data/media_layer.hh); "" linked. */
  std::string packed;
  /* The first frame it shows on, and how many frames it covers. */
  int start = 1;
  int length = 1;
  /* Seconds into the file where it starts (its In point). */
  double in = 0.0;
  /* Seconds into the file where a Loop clip goes back to: its In (-1), or, its start cut off since, where that was, so
   * what is left shows what it did. */
  double loop_in = -1.0;
  /* A video's own frames per second as it was last there (0: not known), which a cut goes by while the file is missing. */
  double file_fps = 0.0;
  MediaTiming timing = MediaTiming::RealTime;
  MediaEnd end = MediaEnd::Hold;
  /* Picked in the timeline. Not saved. */
  bool selected = false;
  /* Not where the project's file says it is but beside it (both moved to another folder): a plain copy of that file
   * put anywhere else wouldn't find it. Not saved. */
  bool found_beside = false;
  /* Missing as the project's file was opened: where that said it is relative to the project's folder, and the
   * `filepath` it goes with (another one picked since has a place of its own). */
  std::string relative, relative_of;
  bool operator==(const MediaClip &) const = default;
};

struct MediaSettings {
  /* In time order; they never overlap. */
  std::vector<MediaClip> clips;
  uint64_t next_clip_id = 1;
  MediaFit fit = MediaFit::Fit;
  /* Shown in shades of grey, and/or tinted towards `tint` by `tint_amount` (a light table's look,
   * so drawing over it stands out). */
  bool greyscale = false;
  Color tint = {0.2f, 0.45f, 1.0f, 1.0f};
  float tint_amount = 0.0f;
  /* Drawn over everything (and unmasked), rather than at its place in the layer stack. */
  bool in_front = false;
  /* Don't Auto Key: placing, sizing or fading it never keys it (footage is usually set once for
   * the whole shot); keying by hand still does. */
  bool no_auto_key = true;
  /* Sound: how loud (1: as recorded), and silenced. */
  float volume = 1.0f;
  bool muted = false;
  bool operator==(const MediaSettings &) const = default;
};

/* A layer's masks are cards, each a mask of its own, painted as a layer mask is: it
 * starts white (everything shown) or black (nothing shown), as its Start With says, and its steps,
 * read top to bottom, each paint their shape onto it: Add (+ Shape) paints white, shows inside it;
 * Subtract (- Shape) black, hides inside it; Invert paints the outside instead. The Masking tab calls a
 * card a Mask (the cut) and its steps Masking Areas, stacked on Show All or Hide All (the Start With). A
 * step's shape is all
 * its layers together, as drawn (before any masks of their own; its Shape and Fill Every Shape say
 * which parts), named as track mattes name theirs. Each card says what of the layer it masks
 * (Affects: all, its fills or its lines) and how it cuts lines (sliced, or ended at its shape's
 * edge), and the layer shows only where every card that masks that part shows it (they multiply).
 * A group's masks apply to everything in it, as well as each layer's own. Masks name layers by id,
 * so the order of the layers never matters, and a hidden layer still masks (unless its step's Masks While Hidden is off). Clip to Below
 * (Layer::clip_to_below) is a quick card more: everything but outside the layer below. */
enum class MaskMode : uint8_t { Add, Subtract };
const char *mask_mode_identifier(MaskMode mode);
bool mask_mode_from_identifier(const std::string &identifier, MaskMode *r_mode);
struct MaskStep;
struct LayerMask;
/* Rows saved before cards, with their modes' old names: INTERSECT (keep only inside) is Subtract of
 * the outside, DIFFERENCE is read as Add. `identifier` is the saved mode (or empty: an Inside/Outside
 * mask from before rows, which all had to hold: the first Inside adds, a later one keeps only inside,
 * Outside subtracts). Returns false for a name it doesn't know. */
bool mask_step_from_old_mode(const std::string &identifier, bool outside, bool first, MaskStep *s);
/* Whether a step cuts its shape away (Subtract of the inside). */
bool mask_step_cuts(const MaskStep &step);
/* Whether a card cuts away (its first step does, on a white start), for the outline drawn dashed. */
bool mask_cuts(const LayerMask &card);
/* Whether a card ends the masked layer's lines at its shape's edge (End Lines at Edge, on a card that
 * masks lines), and with which Ends (`r_flat`). */
bool mask_card_ends_lines(const LayerMask &card, bool *r_flat);
/* What a masking area does to what's below it: paints it white (Add; with Invert, its outside), paints it
 * black (Remove), or keeps only what's inside it (KeepOnly, the Masking tab's Intersect: black outside it). Named
 * "INTERSECT"; "KEEP_ONLY" is read too. */
enum class MaskVerb : uint8_t { Add, Remove, KeepOnly };
const char *mask_verb_identifier(MaskVerb verb);
bool mask_verb_from_identifier(const std::string &identifier, MaskVerb *r_verb);
MaskVerb mask_step_verb(const MaskStep &step);
void mask_step_set_verb(MaskStep &step, MaskVerb verb);
/* Whether a step has nothing to paint: no layers, and not a group with something in it. */
bool mask_step_empty(const MaskStep &step);
/* What's wrong with group `index` of `card`, for the Masking tab to say; null when nothing is. */
const char *mask_group_problem(const LayerMask &card, size_t index);
/* `card` with its groups turned into ordinary steps where they can be: what the renderer, picking, End Lines and
 * export read (layer_mask_cards). One that can't (a mix of paints, above the base) stays a group step, and each of
 * those works out its shape on the side and paints it as a layer's. */
LayerMask mask_card_flatten(const LayerMask &card);
/* A card's name as shown: its own, or "Mask 2" by its place (`index`, from 0). */
std::string mask_card_name(const LayerMask &card, int index);
/* Every layer a card's steps name, once each. */
std::vector<uint64_t> mask_card_layers(const LayerMask &card);
/* A mask's Extend: the layers' shapes stretched to the edge of everything in one direction (the mask
 * layer's own up, down, left or right, so it turns with the layer and its bone): "Outside the mouth
 * line, extended up" hides the mouth and everything above it. */
enum class MaskExtend : uint8_t { None, Up, Down, Left, Right };
const char *mask_extend_identifier(MaskExtend extend);
bool mask_extend_from_identifier(const std::string &identifier, MaskExtend *r_extend);
/* What of the masked layer a card masks: all of it, only its fills, or only its lines. */
enum class MaskCuts : uint8_t { All, Fills, Lines };
const char *mask_cuts_identifier(MaskCuts cuts);
bool mask_cuts_from_identifier(const std::string &identifier, MaskCuts *r_cuts);
/* How a step's layers make its shape: all of them together (Union), the first with the others cut
 * out of it (Difference), or only where every one of them is (Intersection), as a Boolean does. */
enum class MaskCombine : uint8_t { Union, Difference, Intersection };
const char *mask_combine_identifier(MaskCombine combine);
const char *mask_combine_name(MaskCombine combine);
bool mask_combine_from_identifier(const std::string &identifier, MaskCombine *r_combine);

/* A card's kind. A Shape Mask masks with its layers' outlines, in the stencil (hard antialiased edges, Grow, Line,
 * Line Ends), and works between vector layers only. An Alpha Mask masks with its layers' alpha as they render, pixel
 * for pixel (gradients, soft brushes, paper, opacity, raster and media layers): Add, Subtract, Intersect and Inverse
 * only. A layer's Shape Masks come first, its Alpha Masks after them, fading what the Shape Masks leave
 * (layer_masks_place); a raster or media layer takes Alpha Masks only (layer_takes_shape_masks). */
enum class MaskKind : uint8_t { Shape, Alpha };
const char *mask_kind_identifier(MaskKind kind);
bool mask_kind_from_identifier(const std::string &identifier, MaskKind *r_kind);

/* One step of a card's chain: its layers' shape painted on the card's mask. */
struct MaskStep {
  MaskMode mode = MaskMode::Add;
  /* The shape inside out: everything but its layers. */
  bool invert = false;
  std::vector<uint64_t> layers;
  /* How `layers` make the shape (in their order: Difference keeps the first). */
  MaskCombine combine = MaskCombine::Union;
  /* How the layers' shapes mask: grown by `grow` pixels (on screen; 1 hides thin seams along the
   * edges) or shrunk by a negative one. Shape: As Drawn (fills and strokes), Fills Only
   * (`fills_only`) or Strokes Only (`strokes_only`); and Fill Every Shape (`filled`): every shape as
   * if it were filled, an outline-only shape too (an open one closed by a straight line), clipping
   * with a shape's path (nothing to do with Strokes Only). */
  float grow = 0.0f;
  bool fills_only = false;
  bool strokes_only = false;
  bool filled = false;
  /* With Fills Only: the fills cut at their lines' inner edge rather than down their middle (so a
   * layer cut by this one shows over the whole line), whatever the zoom, as covering it with a copy
   * of the fills would. */
  bool inside_stroke = false;
  /* Line: Under (with Fills Only, not with `inside_stroke`): the area runs to the line's middle, as Middle, and the
   * masking layer's lines are drawn again over the masked layer inside its own picture (as Clip to Below draws them:
   * only where the layer is), then masked with it, so the layer sits under the line as a fill does. A hidden masking
   * layer's lines aren't drawn: then it is Middle. */
  bool under = false;
  MaskExtend extend = MaskExtend::None;
  /* Masks while its layer is hidden (its eye, or a group's above it, off): its row's open eye in the Masking tab;
   * off, its chain: a hidden layer masks nothing (layer_mask_cards leaves it out). */
  bool hidden_masks = true;
  /* Its row's eye shut: masks nothing, its settings kept (layer_mask_cards leaves it out). Each use of a shared
   * area has its own. */
  bool muted = false;
  /* Shown open (its shape settings) in the Masking tab. */
  bool show_expanded = false;
  /* Not saved: Clip to Below's (layer_mask_cards), which masks with what its base shows. */
  bool clip = false;
  /* Not saved: in an Alpha Mask with Masks While Hidden off, the hidden layers inside its groups, left out of their pictures
   * (layer_mask_cards; only where the group must stay whole, for its Opacity). */
  std::vector<uint64_t> left_out;
  /* A group: `children` build a shape of their own from nothing, as a layer's would be, for this step
   * to paint (mask_card_flatten). */
  bool group = false;
  std::vector<MaskStep> children;
  /* Show All (Add) or Hide All (Subtract): the whole canvas, not a layer's shape. */
  bool whole = false;
  /* A group's or a global area's name. */
  std::string name;
  /* A global masking area, as a shared material: every step with this number (0: none) is kept alike
   * but for its own paint, so nothing that reads steps has to know (mask_area_sync, mask_ops.cc). */
  uint64_t global = 0;
  /* Not saved: a flattened step's place in its card, (step << 8) | (child + 1). */
  int order = 0;
  /* Not saved: a number of its own for drivers to follow it by when areas move (0 until one does). */
  uint64_t uid = 0;
  bool operator==(const MaskStep &o) const
  {
    return mode == o.mode && invert == o.invert && layers == o.layers && combine == o.combine && grow == o.grow &&
           fills_only == o.fills_only &&
           strokes_only == o.strokes_only && filled == o.filled && inside_stroke == o.inside_stroke && under == o.under &&
           extend == o.extend && hidden_masks == o.hidden_masks && muted == o.muted && clip == o.clip && left_out == o.left_out && group == o.group && children == o.children && name == o.name &&
           global == o.global && whole == o.whole;
  }
};

/* A card: one mask, its steps painted on its start, with how it cuts. */
struct LayerMask {
  /* Its name in the Masking tab ("Ear join"); empty, it's "Mask 1", "Mask 2"... by its place. */
  std::string name;
  MaskKind kind = MaskKind::Shape;
  /* Start With: white, everything shown, for the steps to paint on; false, black, nothing shown. */
  bool start_shown = true;
  std::vector<MaskStep> steps;
  /* Masking in the viewport; off, it's kept but doesn't mask there (to see what it cuts). */
  bool enabled = true;
  /* Masking in renders. */
  bool render = true;
  /* Affects: what of the masked layer the card masks. Lines: only its lines (ended or sliced), its
   * fills showing as if the card weren't there, so two layers can cut each other's lines where they
   * join without both fills going (a hole). Fills: only its fills (End Lines at Edge then does
   * nothing), so colour art can be cut apart from line art. */
  MaskCuts cuts = MaskCuts::All;
  /* End Lines at Edge: the masked layer's lines end where they cross the edge of the card's shape
   * (worked out along them, before a brush lays its dabs) instead of being sliced by it; with Ends
   * Brush the new ends stop short of the edge, whole dabs only (the brush's taper and fade on them),
   * and the card doesn't slice the lines by pixels too; with Flat (`end_lines_flat`) the card's pixel
   * clip then cuts them straight. Fills are masked as always. */
  bool end_lines = false;
  bool end_lines_flat = false;
  /* With Ends: Brush, how far the lines reach past the edge (+) or stop short of it (-), in line
   * widths at the end: 0 stops the line's round end just touching the edge, 0.5 puts its middle
   * there. Animatable (keyed by hand, as settings are). */
  float line_reach = 0.0f;
  Channel<float> line_reach_keys = Channel<float>::by_hand();
  /* Clip to Layers: the masked layer isn't drawn in one place but in pieces, one straight after each masking layer
   * and only on it (draw_order_steps), so a piece goes in front or behind with the layer it is on. Only a card that starts
   * from nothing and adds layers can (mask_card_can_follow), and a layer's first such card alone does. Such a card has settings of its own, a list
   * of layers and one Line for them all (mask_card_is_clip). */
  bool follow_order = false;
  /* Shown open in the Masking tab. */
  bool show_expanded = true;
  /* Not saved: the card Clip to Below makes (layer_mask_cards). */
  bool clip = false;
  /* Not saved: a number of its own for drivers to follow it by when cards move (0 until one does). */
  uint64_t uid = 0;
  bool operator==(const LayerMask &o) const
  {
    return name == o.name && kind == o.kind && start_shown == o.start_shown && steps == o.steps && enabled == o.enabled &&
           render == o.render &&
           cuts == o.cuts && end_lines == o.end_lines && end_lines_flat == o.end_lines_flat &&
           line_reach == o.line_reach && follow_order == o.follow_order &&
           /* Its keys (undo and Move Keys see a change by them), not the channel's bookkeeping, which a card just made
            * hasn't (Add Mask finds the same mask by this). */
           line_reach_keys.keys == o.line_reach_keys.keys && line_reach_keys.actions == o.line_reach_keys.actions &&
           line_reach_keys.action_setup == o.line_reach_keys.action_setup;
  }
};

/* A Joint Patch's settings that can be keyed (JointPatch, on its first layer): how long its creases are, 0 to 1 of the most
 * they can be, and which of the front piece's two corners has the longer one: 0 the left (or lower) alone, 1 the other
 * alone, 0.5 both the same. */
struct JointSettings {
  uint64_t patch = 0;
  float length = 1.0f;
  float side = 0.5f;
  Channel<float> length_keys = Channel<float>::by_hand();
  Channel<float> side_keys = Channel<float>::by_hand();
  bool operator==(const JointSettings &) const = default;
};

/* Bone constraints, a stack: run top to bottom on posed frames (never
 * on the setup frame, frame 0), after keys and action bone actions. Dynamics, a simulation, always
 * comes last. */
enum class BoneConstraintType {
  /* Angle constraints: the angle (relative to the parent) stays between min and max. */
  LimitAngle,
  /* Independent angle: keeps its angle in the bone layer when the parent turns. */
  IndependentAngle,
  /* Maintain Volume: the width follows the length however it got there (keys, IK,
   * Stretch To, Copy Scale, dynamics), so the bone keeps its area; it replaces the old squash and
   * stretch scaling. */
  MaintainVolume,
  /* Copy Rotation, Copy Location and Copy Scale: the target's angle, position or scale read in Target
   * Space, put in Owner Space in place of the bone's own or (Mix Add, Offset) on top of it, `delay` frames behind.
   * Local Space for both with Add or Offset makes control bones, which the old Copy Angle, Copy Position (Its
   * Move) and Copy Scale open as. */
  CopyRotation,
  CopyLocation,
  CopyScale,
  /* Point at the target bone's base; also stretch to reach it. */
  TrackTo,
  StretchTo,
  /* Bone dynamics: springs per channel, simulated from frame to frame. */
  Dynamics,
  /* Keeps the bone's head (or the drawings it carries) inside a closed shape of another layer, as
   * that shape is drawn on the frame: a pupil inside its eye white, at any angle of the head. */
  LimitShape,
  /* Child Of: moves (turns, scales) with the target bone's change from its setup pose, as if
   * parented to it, each part switchable; keyed Influence lets it pick up or drop the target. */
  ChildOf,
  /* Eyes: the bone (a pupil) shifts toward the target bone (a look target), which stands in front of
   * the face at its Depth: each eye a ball, turning to look at it, the pupil where that turn puts it. */
  LookAt,
  /* Follow Point: the bone takes the move a Curve, Cage or Mesh Deform gives a point of
   * its own, staying on the bending shape without bending (anim/follow_point.hh). */
  FollowPoint,
  /* IK End, on the end bone of a chain (a foot): its tip (or head) can be dragged by its IK dot, the chain running up to
   * the nearest IK Base, and pinned (keyed Pinned To: the scene or a bone), so between keys it holds or goes straight
   * from where the key before has it to where the key after has it (anim/ik_pin.hh). */
  IKEnd,
  /* IK Base, where IK chains stop: at the bone's tail (or a root's head). Pinned (keyed), it holds the same way. */
  IKBase,
};
inline constexpr int BONE_CONSTRAINT_TYPES = 15;
/* An IK End's or IK Base's Pinned To, as keyed: none, the scene, or else a bone's id. */
inline constexpr float IK_PIN_NONE = 0.0f;
inline constexpr float IK_PIN_SCENE = -1.0f;

/* LimitShape: what has to stay inside the shape, the bone's head or the whole of the drawings it
 * carries. */
enum class ShapeFit { Center, Whole };
const char *bone_constraint_identifier(BoneConstraintType type);
const char *bone_constraint_name(BoneConstraintType type);
bool bone_constraint_from_identifier(const std::string &identifier, BoneConstraintType *r_type);

/* One channel of a bone's dynamics: Angle (the tip swings), Position (the head jiggles) or Scale
 * (Squash & Stretch: the bone's length stretches and squashes; Maintain Volume thins it). Movement throws it off where its keys put it and a spring settles it
 * back; see anim/dynamics.cc. */
struct BoneSpring {
  bool enabled = false;
  /* How quickly the swinging dies down once nothing moves it: at 1 in about half a second, at 2
   * twice as fast. A big swing still takes longer to calm than a small one. */
  float settle_speed = 1.0f;
  /* How far past where its keys put it it swings, as a fraction of the way (0 to 0.9): 0 eases
   * in without passing, more swings further and more times. */
  float bounce = 0.3f;
  /* Angle, Position: how much movement throws it off (what it hangs from moving or turning): 1
   * is natural, 0 moves rigidly with the body. */
  float inertia = 1.0f;
  /* Squash & Stretch: how stretchy it is: the head moving along the bone stretches or squashes
   * it, and swinging fast pulls it longer. */
  float stretch = 0.5f;
  /* Whether it has a furthest it can stray from its keys (`limit`, neared softly). Angle:
   * radians; Position: bone layer units; Scale: a fraction of its size. Kept while off. */
  bool use_limit = false;
  float limit = 0.5f;
  /* Squash & Stretch only: `limit` is Max Stretch, and this the furthest it can squash, as a part of
   * its length (0.3: down to 0.7 of it), neared softly the same way. Kept while off. Squashing never
   * goes below a tenth of its length, limit or not. */
  bool use_squash_limit = false;
  float squash_limit = 0.3f;
  /* Keys for the numbers above: they are animatable (the on/off switches aren't). Settings are
   * keyed by hand: I and auto-keying leave them alone until one is keyed with its key button. */
  Channel<float> settle_speed_keys = Channel<float>::by_hand(), bounce_keys = Channel<float>::by_hand(),
                 inertia_keys = Channel<float>::by_hand(),
                 stretch_keys = Channel<float>::by_hand(), limit_keys = Channel<float>::by_hand(),
                 squash_limit_keys = Channel<float>::by_hand();
  bool operator==(const BoneSpring &) const = default;
};

/* Where Copy Location, Copy Rotation and Copy Scale read the target's value and put the bone's (the spaces).
 * World: the bone layer's space (its bones share it, so its own transform makes no difference). Local With Parent:
 * in the parent's frame, as the bone's Position, Angle and Scale are. Local: the same less the setup pose's, so it is
 * the change since frame 0. */
enum class BoneSpace { World, LocalWithParent, Local };

/* Follow Point's Scale (BoneConstraint::follow_scale_mode). */
enum class FollowScaleMode { Uniform, AlongLine };

struct BoneConstraint {
  BoneConstraintType type = BoneConstraintType::LimitAngle;
  /* Shown in its box's header; the type's name to start with. */
  std::string name;
  bool enabled = true;
  /* Shown open in the Bone Constraints tab. */
  bool expanded = true;
  /* How much of its effect it has, 0-1; animatable. */
  float influence = 1.0f;
  Channel<float> influence_keys;
  /* LimitAngle: radians, how far the bone may turn each way from its setup angle (as the Bone panel's
   * Angle shows its turn), so the limits move with the rest. */
  float min_angle = -1.5707964f;
  float max_angle = 1.5707964f;
  /* MaintainVolume: how much the width follows the length (1: keeps its area, in place of its
   * own X scale). */
  float amount = 1.0f;
  /* Copy*, TrackTo, StretchTo, IK, Dynamics (its Push Bone): the other bone's id. */
  uint64_t target = 0;
  /* Copy Location with Offset, Copy Rotation with Mix Add: how much of the target's value it adds (2 a gear turning
   * twice as far, -1 the other way). */
  float factor = 1.0f;
  /* Copy*: frames behind. */
  int delay = 0;
  /* Copy*: the spaces the target's value is read in and the bone takes it in. */
  BoneSpace target_space = BoneSpace::World;
  BoneSpace owner_space = BoneSpace::World;
  /* Copy Location, Copy Scale: the axes it copies (Copy Scale's Y along the bone, X across it). Copy Location: each
   * copied the other way. */
  bool use_x = true, use_y = true;
  bool invert_x = false, invert_y = false;
  /* Copy Rotation: the turn copied the other way. Mix Add: added to the bone's own angle (Replace when off). */
  bool invert = false;
  bool mix_add = false;
  /* Copy Location, Copy Scale: Offset, combined with the bone's own value instead of replacing it. Copy Scale's
   * Additive: added (less one) rather than multiplied. */
  bool use_offset = false;
  bool use_add = false;
  /* Copy Scale: the target's scale raised to this; Make Uniform, both axes the mean of its two. */
  float power = 1.0f;
  bool make_uniform = false;
  /* Copy Location: where along the target it reads, 0 its head, 1 its tail. */
  float head_tail = 0.0f;
  /* IK End: the chain ends at the bone's head (its parent's tip, for a short end bone such as a foot) rather than its
   * tail. IK Base: the base is at the bone's head rather than its tail. */
  bool ik_head = false;
  /* IK End: the end bone's children keep their angle in the scene as the chain moves (a foot stays flat); it wins over
   * the end bone's own Limit Angle. */
  bool keep_angle = true;
  /* IK End: near full reach the chain eases out straight, stretching a little, rather than snapping. */
  bool soft = true;
  /* IK End: Pinned To; IK Base: Pinned (IK_PIN_SCENE) or not. Keyed like a switch, each key holding until the next. */
  float pin = IK_PIN_NONE;
  Channel<float> pin_keys = [] {
    Channel<float> c;
    c.constant = true;
    return c;
  }();
  /* IK End: its point's motion path (MotionPathTarget::ik): a key on each frame its chain's bones (or Pinned To) are
   * keyed on, valued where that key's pose puts the point in the pin's space then (the bone layer's for Scene and None,
   * the bone's when pinned to one), as armature_ik_paths_sync keeps them; the keys carry the path's shape and timing
   * between them (Use Handles, path handles, control points, interpolation and Custom timing). Pinned, the point runs
   * along it between keys and the chain is solved to it. Never keyed from an edit: it follows the chain's keys. */
  Channel<float2> path_keys = Channel<float2>::traced_place();
  /* LimitShape: the layer and its shape (ids; shape 0: the layer's first closed shape) to stay
   * inside; what stays inside, and with Whole the layer whose drawing it is (0: the layers that
   * follow this bone); how far that may go past the edge (0-1 of its size); and how soft the edge is
   * (bone layer units: it slows over this much before stopping). */
  uint64_t shape_layer = 0;
  uint64_t shape_id = 0;
  ShapeFit shape_fit = ShapeFit::Whole;
  uint64_t fit_layer = 0;
  float overlap = 0.0f;
  float softness = 0.0f;
  /* Affect Transform: moving the bone past the edge stops its own position there too (what
   * its keys get), not only where it shows. */
  bool affect_transform = true;
  /* ChildOf: which of the target's change it takes. */
  bool child_position = true;
  bool child_rotation = true;
  bool child_scale = true;
  /* LookAt, worked out every frame and never saved (anim/shape_limit.hh): half its Eye Shape's width and
   * height at frame 0, the size of the ball the pupil sits on (0 with no Eye Shape: it does nothing). */
  float2 look_reach;
  /* LimitShape, worked out every frame and never saved (anim/shape_limit.hh): the shape's outline
   * and the carried drawing's outline around the head, both in the bone layer's space; empty when
   * there is nothing to stay inside. */
  std::vector<float2> shape_region;
  std::vector<float2> shape_footprint;
  /* LimitShape and LookAt, worked out every frame and never saved: why the shape can't be used (empty when it can). A
   * shape this bone moves (weighted to it or a bone hanging on it, on it by Parent Bone, bent by a deform it moves) is
   * refused: the bone would chase itself, and the pose would depend on the frames shown before. */
  std::string shape_error;
  /* FollowPoint: the deform (modifier `follow_modifier`, its Modifier::id, on layer `follow_layer`) and the point it
   * carries, at rest, in that layer's space and (`follow_rest`, as it was on frame 0) in the bone layer's; and whether
   * that point is shown (light blue, dragged on frame 0). */
  uint64_t follow_layer = 0;
  uint64_t follow_modifier = 0;
  float2 follow_point;
  float2 follow_rest;
  bool follow_show = false;
  /* FollowPoint with a second point (`follow_two`, a place of its own on the shape, as the first): the way from the first
   * to it turns the bone (Rotation) and how far apart they are scales it (Scale). With one point, Rotation turns it as
   * the shape turns there. With a third (`follow_three`), the three set its turn, both
   * its scales and its skew, Rotation and Scale or not. */
  bool follow_two = false;
  bool follow_three = false;
  float2 follow_point2, follow_point3;
  float2 follow_rest2, follow_rest3;
  bool follow_rotation = true;
  bool follow_scale = false;
  /* Scale's way: the whole bone as the two points grow apart, or stretched
   * along the line through them and squashed across it by (1 / stretch - 1) * `follow_volume` + 1: 1 keeps the area,
   * 0 doesn't squash. */
  FollowScaleMode follow_scale_mode = FollowScaleMode::Uniform;
  float follow_volume = 1.0f;
  /* FollowPoint: how far each point has been moved from where it rests on this frame, in that layer's space (keyable:
   * keys hold the change from setup, so moving the point on frame 0 moves it on every frame). */
  float2 follow_shift;
  float2 follow_shift2, follow_shift3;
  Channel<float2> follow_shift_keys, follow_shift2_keys, follow_shift3_keys;
  /* FollowPoint: or a point of the deform's shape (its id; 0: the place above): the bone takes that point's change, so
   * there is nothing to drag or shift. The place above is kept where it rests, for letting go of it. */
  uint64_t follow_point_id = 0, follow_point2_id = 0, follow_point3_id = 0;
  /* FollowPoint, worked out every frame and never saved (anim/follow_point.hh): the move, in the bone layer's space;
   * where the point is now (document space); and why it can't follow (empty when it can). */
  float2 follow_offset;
  float2 follow_now;
  std::string follow_error;
  /* And its turn from frame 0 (radians), how much further apart two points are, and where the others are now. */
  float follow_turn = 0.0f;
  float follow_stretch = 1.0f;
  float2 follow_now2, follow_now3;
  /* The change of shape that a turn and a scale can't hold (Along Line's stretch, three points' skew), in the bone
   * layer's space: only its linear part is used. Identity with none. */
  Transform2D follow_shape;
  /* Where the first point rested, in the bone layer's space: the turn, scale and shape go round it, its first pivot. */
  float2 follow_pivot;

  /* How many points it goes by (1-3), and point `i`'s settings (0: the first). */
  int follow_count() const { return follow_two ? (follow_three ? 3 : 2) : 1; }
  float2 &follow_point_at(int i) { return i == 2 ? follow_point3 : i == 1 ? follow_point2 : follow_point; }
  const float2 &follow_point_at(int i) const { return i == 2 ? follow_point3 : i == 1 ? follow_point2 : follow_point; }
  float2 &follow_rest_at(int i) { return i == 2 ? follow_rest3 : i == 1 ? follow_rest2 : follow_rest; }
  const float2 &follow_rest_at(int i) const { return i == 2 ? follow_rest3 : i == 1 ? follow_rest2 : follow_rest; }
  float2 &follow_shift_at(int i) { return i == 2 ? follow_shift3 : i == 1 ? follow_shift2 : follow_shift; }
  const float2 &follow_shift_at(int i) const { return i == 2 ? follow_shift3 : i == 1 ? follow_shift2 : follow_shift; }
  Channel<float2> &follow_shift_keys_at(int i)
  {
    return i == 2 ? follow_shift3_keys : i == 1 ? follow_shift2_keys : follow_shift_keys;
  }
  uint64_t &follow_id_at(int i) { return i == 2 ? follow_point3_id : i == 1 ? follow_point2_id : follow_point_id; }
  uint64_t follow_id_at(int i) const { return i == 2 ? follow_point3_id : i == 1 ? follow_point2_id : follow_point_id; }
  float2 &follow_now_at(int i) { return i == 2 ? follow_now3 : i == 1 ? follow_now2 : follow_now; }
  const float2 &follow_now_at(int i) const { return i == 2 ? follow_now3 : i == 1 ? follow_now2 : follow_now; }
  /* Dynamics, per channel. */
  BoneSpring angle_spring{.limit = 0.7853982f}, position_spring{.limit = 0.1f},
      scale_spring{.limit = 0.5f};
  /* Dynamics, for the whole bone: how heavy it is (how hard gravity pulls it, in every channel:
   * down for Angle and Position, along the bone for Squash & Stretch), and how much the wind
   * catches it (1 all of it, 0 none; a ribbon catches more than a braid). The wind doesn't follow
   * Weight: it pushes on a bone's surface, not its mass. */
  float weight = 1.0f;
  float wind_catch = 1.0f;
  /* Dynamics: `target` is its Push Bone, whose own movement (against what it hangs from; a controller's knob's) the
   * bone feels as though its own base had moved so, `push_position` times, and turned so, `push_rotation` times. */
  float push_position = 1.0f;
  float push_rotation = 1.0f;
  /* Dynamics: this bone's own gravity, and its own wind, each in place of the document's (radians
   * for the wind's direction). */
  bool own_gravity = false;
  bool own_wind = false;
  /* Whether it has had its own (they start as the document's the first time, and are kept while
   * unticked, so ticking it again brings them back). */
  bool own_gravity_set = false;
  bool own_wind_set = false;
  float gravity = 0.0f;
  float wind = 0.0f;
  float wind_direction = 0.0f;
  /* As Document's. */
  float wind_gusts = 0.0f;
  float wind_gust_speed = 1.0f;
  float wind_turbulence = 0.0f;
  /* Not saved: a number of its own for drivers to follow it by when the stack changes (0 until one
   * does). */
  FollowUid uid;
  /* Keys for Weight, Wind Catch, the push and the six above, as the document's are keyed (by hand, as
   * settings are). */
  Channel<float> weight_keys = Channel<float>::by_hand(), wind_catch_keys = Channel<float>::by_hand();
  Channel<float> push_position_keys = Channel<float>::by_hand(), push_rotation_keys = Channel<float>::by_hand();
  Channel<float> gravity_keys = Channel<float>::by_hand(), wind_keys = Channel<float>::by_hand(),
                 wind_direction_keys = Channel<float>::by_hand(), wind_gusts_keys = Channel<float>::by_hand(),
                 wind_gust_speed_keys = Channel<float>::by_hand(), wind_turbulence_keys = Channel<float>::by_hand();
  bool operator==(const BoneConstraint &) const = default;
};

/* Python's names for the spaces (WORLD, LOCAL_WITH_PARENT, LOCAL) and the panel's. */
const char *bone_space_identifier(BoneSpace space);
const char *bone_space_name(BoneSpace space);
bool bone_space_from_identifier(const std::string &identifier, BoneSpace *r_space);
/* Copy Rotation, Copy Location or Copy Scale set up as the old Copy Angle, Copy Position and Copy Scale worked: Local
 * Space for both, added on top of the bone's own (Mix Add, Offset), the old Factor kept (Copy Scale's as its Power,
 * Copy Angle's sign as Invert). Copy Position with `its_move` off went to its target instead: World Space for both,
 * replacing, its Factor taken into Influence. */
void bone_constraint_copy_as_old(BoneConstraint &c, bool its_move);
/* Copy Location with Offset or Copy Rotation with Mix Add, both in Local Space: what the old Copy Position (Its Move)
 * and Copy Angle did, adding the target's change from its setup (what keeps poses through a setup's change, and the
 * Python `follow_move`). */
bool bone_constraint_adds_change(const BoneConstraint &c);

/* Where dynamics put a bone right now, in the bone layer's space (runtime). */
struct BoneDynamicsState {
  float angle = 0.0f;
  float2 head;
  /* The length scale (Y). */
  float scale = 1.0f;
  bool angle_on = false, position_on = false, scale_on = false;
  bool operator==(const BoneDynamicsState &) const = default;
};

/* One bone of a bone layer's skeleton. Its frame is the parent bone's
 * (or, for a root, the bone layer's) space moved by `position`, turned by `angle` and scaled by
 * `scale`; the bone runs `length` from head to tail. The bone's own Y axis runs
 * along it (scale.y: its length) and X across (scale.x: its thickness); inside, the frame lays
 * the bone along x, so the solver swaps them. The values at frame 0 are the setup
 * pose; the difference from it is what moves bound artwork. */
/* A collection: a named tag, shared by the whole document, that any bone or layer can carry (several
 * each). Its name is the document's alone, so renaming it renames it everywhere. */
struct Collection {
  uint64_t id = 0;
  std::string name;
  bool operator==(const Collection &) const = default;
};

/* A collection on a bone layer's Collections panel (bone collections), with its eye and star
 * there. Every bone layer also has All, a fixed entry holding every bone and every drawing Editable in
 * Bone Group (whose points are then edited along with the bones). A bone shows while
 * any collection holding it shows, so while All shows, everything does. Hiding hides bones, and
 * drawings' points and wires; their artwork still renders. */
struct BoneCollection {
  /* The document's collection. */
  uint64_t id = 0;
  bool visible = true;
  /* The star: while any collection is soloed, only soloed ones show. */
  bool solo = false;
  bool operator==(const BoneCollection &) const = default;
};

/* What a bone is drawn as while the viewport shows custom bone shapes: a bone, a pin (a pin
 * bones, which have no length) or another layer's drawing (Custom). */
/* How a bone is drawn: as a bone, or as a layer's drawing (a pin is a bone type, BoneType::Pin, not a shape). */
enum class BoneShape { None, Custom };
/* When a 2 Axis Controller's box shows in the viewport (Viewport Display > Show Box); its knob always shows. */
enum class ControllerBoxShow { Always, Selected, Never };
/* The bone colour sets: 0 its Default Colors, 1 to BONE_COLOR_THEME_SETS its theme sets,
 * BONE_COLOR_CUSTOM the bone's own three shades. */
inline constexpr int BONE_COLOR_THEME_SETS = 15;
inline constexpr int BONE_COLOR_CUSTOM = BONE_COLOR_THEME_SETS + 1;

/* Inherit Scale, cut to what a 2D rig needs: the parent's change in size, its width's scale evenly (Full: a stretch stays
 * with its bone); its squash and stretch too, along and across as the parent has them, place and shape (Stretch: a face's
 * features on a head); only its overall size (Uniform), or none of it. */
enum class InheritScale { Full, Stretch, Uniform, None };

/* A named place for a 2 Axis Controller's knob (its frames, right and up positive): a pose to go back to, part of the
 * rig, never keyed. */
struct ControllerSpot {
  std::string name;
  float2 at;
  bool operator==(const ControllerSpot &) const = default;
};

/* What a bone is. A 2 Axis Controller is a joystick, not a bone (anim/controller.hh). */
/* A Pin is a pin bone: one point, drawn as a pin at its head. Its length is kept (hidden), so converting it back
 * gives the bone it was; nothing connects to it (children hang with an offset), an IK chain stops at it, and it traces
 * one path, at the pin. */
enum class BoneType : uint8_t { Regular, Controller2D, Pin };
/* What of its Parent Bone a layer follows (Layer::parent_bone_attach), and how it turns at an end. */
enum class BoneAttach : uint8_t { Body, Head, Tail };
enum class BoneAttachTurn : uint8_t { Bone, Half, None };
/* A 2 Axis Controller's sides, each with an action of its own. */
enum ControllerSide { CONTROLLER_RIGHT, CONTROLLER_LEFT, CONTROLLER_UP, CONTROLLER_DOWN, CONTROLLER_SIDES };
/* How a regular or pin bone plays an action of its own (the Bone Actions tab's Actions rows): turning it (its Angle), sliding it
 * along its rest axes (its Transform: Slide X down the bone, Slide Y across it) or sizing it (its Scale). */
enum class BoneDrive : uint8_t { Turn, SlideX, SlideY, Size };
constexpr int BONE_DRIVES = 4;

/* Where a bone hung from a bone of a bone layer around it has that bone (Bone::outer_keyed). */
struct BoneOuterAt {
  Transform2D pose, carry, flip;
  float stretch = 1.0f;
  Transform2D kept;
  bool operator==(const BoneOuterAt &) const = default;
};

/* That on a frame of its keys, as they hold it; `shown`: where they play again from there, as it shows on that frame. */
struct BoneOuterKeyed : BoneOuterAt {
  std::optional<BoneOuterAt> shown;
  bool operator==(const BoneOuterKeyed &) const = default;
};

/* A turn noted along the way (Bone::ik_turned): no part of what a bone is, so never a difference between two. */
struct BoneTurnNoted {
  float by = 0.0f;
  bool operator==(const BoneTurnNoted &) const { return true; }
};

struct Bone {
  uint64_t id = 0;
  std::string name;
  /* The parent bone's id, or 0 for a root. */
  uint64_t parent = 0;
  /* A parent in a bone layer around this one: bone `outer_bone` of `outer_layer` (0: none). Inside its own bone layer
   * the bone is a root, so nothing there can loop, and it hangs from that bone as from any parent: its position is in
   * that bone's frame, which `outer_setup` and `outer_pose` hold in this bone layer's space, at rest and now (worked out
   * every frame, never saved; bone_outer_parents_update). */
  uint64_t outer_layer = 0;
  uint64_t outer_bone = 0;
  Transform2D outer_setup, outer_pose;
  /* That bone's frame now without its stretch (BonePose::carry), which this bone's axes hang from, how far it is
   * stretched along its length (1 for a controller) and its length, for Keep End Distance; worked out with the rest. */
  Transform2D outer_carry;
  /* What that bone's Keep Angle has turned it back by there (BonePose::kept): this bone's own constraints work on it turned back so,
   * not on axes that were. */
  Transform2D outer_kept;
  /* The flip in it (BonePose::flip), in this bone layer's space. */
  Transform2D outer_flip;
  float outer_stretch = 1.0f;
  float outer_length = 0.0f;
  /* That bone's frame as its keys alone put it on the frames this bone layer's IK works keyed poses out on (its pins'
   * and its bones' keys), so a keyed pose has it as it was then, not as it is on the frame shown; worked out with the
   * rest, only in a bone layer with IK. */
  std::map<int, BoneOuterKeyed> outer_keyed;
  /* That bone's frame now as it would be with no springs, where any sway it; worked out with the rest. */
  std::optional<BoneOuterAt> outer_still;
  /* Set as a move starts (bones_mark_carried), never saved: it comes along with a bone moving in a bone layer around
   * this one, so picked or not it isn't moved itself. */
  bool outer_carried = false;
  /* How far IK reaching for its end has turned this bone back, all in all, where that keeps the angle of what hangs from it
   * (Keep Angle): so as to turn what hangs from it in bone layers inside too, never saved. */
  BoneTurnNoted ik_turned;
  /* A bone swap (anim/bone_family.hh): this bone stands in for bone `swap_bone` of bone layer
   * `swap_layer`, its counterpart in another child of a switch (a bent leg's shin for the straight
   * leg's). 0: none. Swaps don't share poses; they say which bone is which across children. */
  uint64_t swap_layer = 0;
  uint64_t swap_bone = 0;
  float2 position;
  /* Radians, counter-clockwise. */
  float angle = 0.0f;
  float length = 0.5f;
  /* Posing only (frame 0 changes sizes, not scale): x across the bone, y along it. */
  float2 scale = {1.0f, 1.0f};
  /* How far automatic weights reach, as a multiple of the length (the bone's strength). */
  float strength = 1.0f;
  /* Its colour set (see BONE_COLOR_CUSTOM) and, for Custom, its regular, selected and active shades
   * (display colours): what it is drawn in, whatever its shape. */
  int color_set = 0;
  std::array<Color, 3> custom_colors = {Color{0.6f, 0.6f, 0.6f, 1.0f}, Color{1.0f, 0.55f, 0.0f, 1.0f},
                                        Color{1.0f, 0.75f, 0.31f, 1.0f}};
  /* Connected: the head sits on the parent's tail and moves with it. */
  bool connected = false;
  /* With a 2 Axis Controller for its parent: it hangs from the knob, moving and turning with it, as from a pin; off,
   * it rides the box, which stays where it rests (files from before the knob could carry anything). Nothing connects to
   * a knob. */
  bool follow_knob = true;
  /* Relations. Posing (the setup pose always hangs from the parent as it rests): whether
   * the bone turns as its parent has turned from its setup pose, and how much of its parent's change in
   * size it takes. Its head goes where the parent takes it either way. Local Location: its Transform
   * reads along the bone as it rests (X down it), else along its parent; the keys are the same. */
  bool inherit_rotation = true;
  InheritScale inherit_scale = InheritScale::Full;
  bool local_location = true;
  /* Edit-bone selection: the body, and the round joints at either end. A selected body
   * has both ends selected; a connected bone's head is its parent's tail, one joint. */
  bool selected = false;
  bool select_head = false;
  bool select_tail = false;
  /* The setup pose (frame 0): where the bone rests in its parent's space. Set by editing on frame 0
   * (taken when frame 0's edits are recorded); posing never moves it. Its size at rest with them: a size posed and
   * not keyed is measured from it, as a turn is, so what the bone carries stays as it was posed. */
  float2 setup_position;
  float setup_angle = 0.0f;
  float2 setup_scale = {1.0f, 1.0f};
  /* Transform and Angle, as the Bone panel shows them away from frame 0: position and angle less
   * the setup's, the Transform measured along the bone's rest axes (x along the bone as it rests,
   * y across it). These are what the position and angle keys hold (so moving the setup on frame 0
   * moves every pose with it); worked out from position and angle whenever the keys
   * are read or written (bone_changes_from_values). */
  float2 transform;
  float turn = 0.0f;
  Channel<float2> position_keys = Channel<float2>::traced_place();
  Channel<float> angle_keys;
  Channel<float2> scale_keys;
  /* A look target's Depth: how far in front of the face it stands (bone layer units), for the Look At
   * constraints aiming at it: close, the eyes cross; far, they look the same way. Keyable. */
  float depth = 1.0f;
  Channel<float> depth_keys;
  /* Bendy Bones (the Bone tab's toggle): the bone bends along its curve (below); off, it is straight, its curve channels
   * kept for when it is turned on again. Off for bones made now; on in files from before for a bone bent or keyed, or
   * carrying a drawing with Deform: Curve, so they look as they did. Not keyed. */
  bool bendy = false;
  /* Bendy bones (anim/bone_curve.hh): the bone bends along a curve from head to tail, shaped by a handle at each end.
   * Where it is connected to its parent, the joint's two handles (its head's and the parent's tail's) are kept here:
   * lined up (`curve_lined` 1), both turned `curve_turn` from halfway between the two bones, so they stay lined up as
   * the bones turn; or broken (0), each at its own angle to its own bone (`curve_head_angle`, and the parent's
   * `curve_parent_angle`), so a sharp corner stays sharp; between keys of each kind they blend. A free head keeps the
   * same, `curve_turn` from the mirror of its tail's handle (the bone an arc). Reach: how far each handle leans along,
   * 1 an arc's. A tail with no one connected child keeps its own (`curve_tail_*`). All keyable; frame 0 is the rest. */
  float curve_turn = 0.0f;
  float curve_lined = 1.0f;
  float curve_head_angle = 0.0f;
  float curve_parent_angle = 0.0f;
  float curve_head_reach = 1.0f;
  float curve_parent_reach = 1.0f;
  float curve_tail_turn = 0.0f;
  float curve_tail_lined = 1.0f;
  float curve_tail_angle = 0.0f;
  float curve_tail_reach = 1.0f;
  Channel<float> curve_turn_keys;
  Channel<float> curve_lined_keys;
  Channel<float> curve_head_angle_keys;
  Channel<float> curve_parent_angle_keys;
  Channel<float> curve_head_reach_keys;
  Channel<float> curve_parent_reach_keys;
  Channel<float> curve_tail_turn_keys;
  Channel<float> curve_tail_lined_keys;
  Channel<float> curve_tail_angle_keys;
  Channel<float> curve_tail_reach_keys;
  /* Top to bottom (see BoneConstraintType). */
  std::vector<BoneConstraint> constraints;
  /* Posed on a parent stretched along its length, it keeps its distance from the parent's nearer end (a hand on a
   * stretched arm stays at the wrist) rather than spreading with the stretch. On for bones made now; bones from files
   * made before it are off, so they pose as they always did. */
  bool keep_end_distance = true;
  BoneShape shape = BoneShape::None;
  /* A pin's size against the standard pin (it stays that size on screen, whatever the zoom). */
  float pin_size = 1.0f;
  /* Custom: the layer whose drawing it is drawn as (its id; 0 for none). */
  uint64_t shape_layer = 0;
  /* The collections it is in (the document's ids). */
  std::vector<uint64_t> collections;
  BoneType type = BoneType::Regular;
  /* A regular or pin bone's Turns, Full Turn: its one action bone action is a whole turn, played round and round (the
   * Bone Actions tab's Actions; bone_turn_slots). Off: an action each way. */
  bool full_turn = false;
  /* A regular or pin bone's actions played by sliding or sizing it: [BoneDrive - 1][side], side 0 Forward (Slide X), Left
   * (Slide Y) or Grow (Size), 1 Back, Right or Shrink; "" for none. Kept by name, as a knob's sides are (a turn's are
   * found by the bone's own name instead: bone_turn_slots). How far each plays is the bone's last key in it. */
  std::array<std::array<std::string, 2>, BONE_DRIVES - 1> drive_actions;
  /* Slide X's Looping: its one action plays once every `slide_repeat` (bone layer units) the bone slides along, again and
   * again either way (a walk cycle stepping as its root slides); the bone isn't keyed in it. */
  bool slide_loop = false;
  float slide_repeat = 1.0f;
  /* The rows the Bone Actions tab's Actions shows though they have no action yet (a bit each, 1 << BoneDrive): + Add puts one
   * in, its x takes it out. A row with an action shows anyway. */
  uint8_t drive_rows = 1;
  /* A 2 Axis Controller: each side's action by ControllerSide, "" for none (a side with none isn't there). */
  std::array<std::string, CONTROLLER_SIDES> controller_actions;
  /* How far the knob's units are (bone layer units), the same either way: the box is where the knob is keyed in its
   * sides' actions (their lengths, while none is keyed) times this. No setting of its own: fitted to the actions'
   * lengths while no side is keyed and the box's corners haven't been dragged on the setup frame, which zooms it. */
  float controller_frame_size = 0.02f;
  /* Which way the box lies in the setup pose (bone layer space; 0 upright): turned with the bone on the setup frame, so
   * a slider can lie on a slant, its knob running along it. */
  float controller_box_angle = 0.0f;
  /* Knob Is Independent (Relations): posed, the box moves with its parent (the Box Parent) and the knob doesn't: it
   * keeps its place in the picture, or rides its Knob Parent, so where it sits in the box (what it plays) changes: eyes
   * keep looking at one spot as the head moves, or follow a target. Its keys place it against its Knob Parent as that
   * rests (the bone layer, with none). */
  bool controller_knob_independent = false;
  /* Its Knob Parent (a bone's id in the same bone layer; 0 for none). */
  uint64_t controller_knob_parent = 0;
  /* Contain Knob in Box (on by default): the knob is held at the box's edge, dragging included. Off, it goes where its
   * keys and parents put it, past the box too, what hangs from it with it; its actions play the nearest point inside. */
  bool controller_contain_knob = true;
  /* Show Box: when the box (its spots and where its actions really are) shows; only how it looks. */
  ControllerBoxShow controller_box_show = ControllerBoxShow::Always;
  bool controller_size_auto = true;
  /* Its spots, in the Spots panel's order. */
  std::vector<ControllerSpot> controller_spots;
  /* The frames each side's action has keys on, sorted, its last one its length (worked out, never saved). */
  std::array<std::vector<int>, CONTROLLER_SIDES> controller_keys;
  /* While one of its actions (a side's, or a fix it drives) is edited, the knob sits at that action's frame, as
   * an action bone is posed in its action, so what hangs from it moves there as it will on the mainline: where, in frames
   * (worked out, never saved). */
  bool controller_knob_editing = false;
  float2 controller_knob_edit_at;
  /* The side whose own action is being edited (-1: none): there the knob moves along that side's axis, keying how far it
   * goes on each frame (worked out, never saved). */
  int controller_knob_edit_side = -1;
  /* Auto keying in that action, the frame a move keys on (0: none; worked out, never saved). */
  int controller_knob_edit_frame = 0;
  /* From a place in the box as seen (less what its constraints pull) to its keys: an independent knob's keys are a
   * place against its Knob Parent at rest; else none. And how far its constraints pull it now (worked out, never
   * saved). */
  Transform2D controller_frames_to_keys;
  float2 controller_knob_pull_now;
  /* Pulled by constraints, how far the knob is seen to go for a move of its keys' place (a part Copy Location gives way by its
   * share), from the place its keys had it then. */
  Transform2D controller_knob_gives;
  float2 controller_knob_gives_from;
  /* Each side's timing: the knob's keys in its action as (frame, how far along the side), past frame 0, never going
   * back; empty, frame N is N out (worked out, never saved). */
  std::array<std::vector<float2>, CONTROLLER_SIDES> controller_timing;
  bool operator==(const Bone &) const = default;
};

/* Modifiers, run on a layer's drawing in stack order. Armature is the bones
 * moving the drawing: every layer inside a bone layer has exactly one, added and removed with
 * that bone layer, never deleted by hand; where it sits in the stack decides what the bones
 * move (Mirror above it mirrors the setup drawing, so each half follows its own side's bones). */
/* (Mirror was one, taken out 2026-12-07: older files drop it as they open.) */
enum class ModifierType {
  Armature,
  Boolean,
  Bevel,
  Resample,
  CurveDeform,
  CageDeform,
  MeshDeform,
  FollowDeform
};

/* The deform modifiers (anim/vector_deform.hh): a shape on another layer bends this one. Curve Deform follows an
 * open line, Cage Deform one closed shape, and Mesh Deform a grid or a mesh of cells drawn by hand; Curve and Cage
 * Deform's Envelope method carries each point by its nearest place on
 * the line or loop. Envelope Deform was a modifier of its own until 2026-11-03: files and Python saying
 * ENVELOPE_DEFORM get Curve or Cage Deform, by the shape, with Envelope picked. They share their settings (the deform_* fields). Follow Deform reads any of those shapes at a point
 * of its own and carries the whole drawing by that, without bending it. */
inline bool modifier_is_deform(ModifierType type)
{
  return type == ModifierType::CurveDeform || type == ModifierType::CageDeform || type == ModifierType::MeshDeform ||
         type == ModifierType::FollowDeform;
}
/* The deforms that bend a drawing point by point, by weights. */
inline bool modifier_bends(ModifierType type)
{
  return modifier_is_deform(type) && type != ModifierType::FollowDeform;
}
/* "Curve Deform", "Cage Deform", "Mesh Deform"; and as files and Python name them, "CURVE_DEFORM"... */
inline const char *deform_type_name(ModifierType type)
{
  return type == ModifierType::FollowDeform     ? "Follow Deform"
         : type == ModifierType::CurveDeform ? "Curve Deform"
         : type == ModifierType::CageDeform  ? "Cage Deform"
                                             : "Mesh Deform";
}
inline const char *deform_type_id(ModifierType type)
{
  return type == ModifierType::FollowDeform     ? "FOLLOW_DEFORM"
         : type == ModifierType::CurveDeform ? "CURVE_DEFORM"
         : type == ModifierType::CageDeform  ? "CAGE_DEFORM"
                                             : "MESH_DEFORM";
}

/* Bevel: which corners it cuts (Limit Method): every one, those the outline turns sharply
 * at, or a point group's; and what its Amount measures (Width Type): how far along each side the cut
 * starts (Offset), how long the cut is (Width), how far it is from the corner (Depth), or how much of
 * each side it takes (Percent). */
enum class BevelLimit { None, Angle, Group };
enum class FollowLimit { None, Shape, Group };
enum class BevelWidth { Offset, Width, Depth, Percent };

/* A layer whose shapes a Boolean modifier takes in, and which of them (their ids; empty: every
 * shape that goes all the way round), as a sub shape of the layer's own (anim/shape_tree.hh): its
 * Operation acts on what the layer's shape is so far, the first target first; its Smoothing (keyable)
 * rounds the corners where their outlines cross; with its eye closed it does nothing and its shapes
 * draw on their own layer. */
struct MergeTarget {
  uint64_t layer = 0;
  std::vector<uint64_t> shapes;
  ShapeOp op = ShapeOp::Union;
  float smoothing = 0.0f;
  Channel<float> smoothing_keys = Channel<float>::by_hand();
  bool show = true;
  /* As a sub shape's: its stretches of the result drawn with the layer's shape's line (on), or with its shapes' own
   * Outline, line colour, width and brush (off). */
  bool use_parent_line = true;
  /* Not saved: a number of its own for drivers to follow it by when the targets change (0 until one does). */
  FollowUid uid;
  bool operator==(const MergeTarget &) const = default;
};

struct Modifier;
/* Whether Apply can make it part of the drawing (all but Armature, which comes with the bone layer). */
bool modifier_can_apply(const Modifier &m);
/* Whether it can add points to the drawing (Bevel, Resample, Boolean, and the deforms' Precision): the
 * ones with a Show Points button. */
bool modifier_makes_points(const Modifier &m);

/* How Cage Deform bends what is in its cage: Mean Value (mean value coordinates: smooth, the outline exact, but the
 * inside squashes where a side bulges or stretches), Rigid (as rigid as possible: the inside keeps its shape as far as
 * it can, the outline still exact) or Outline (each side of
 * the cage carries what lies near it, at its distance from it, so lines along the outline keep their width; the sides
 * blended by nearness, as much as Blend says) or Envelope (each point carried by its nearest
 * place on the loop, with the Envelope settings Curve Deform's Envelope has). */
enum class CageMethod { MeanValue, Rigid, Outline, Envelope };

/* A Cage Method's name in files and Python ("MEAN_VALUE", "RIGID", "OUTLINE", "ENVELOPE"), and back (false for none:
 * a file's "GREEN", a method since removed, opens as Mean Value). Outline was called Envelope until Envelope Deform
 * came: in files before format 5, "ENVELOPE" is Outline (oanim_file.cc). */
const char *cage_method_id(CageMethod method);
bool cage_method_from_id(const std::string &id, CageMethod &r_method);

/* How Mesh Deform bends what is in its mesh: Cells (each cell's patch), Outline (the outer cells keep what lies near
 * the outline at its distance from it) or Points (each line of the mesh carries what lies near it, as a bone, by
 * weights fixed at rest that fade by Falloff). */
enum class MeshMethod { Cells, Outline, Points };

/* A Mesh Method's name in files and Python ("CELLS", "OUTLINE", "POINTS"), and back. Outline was called Envelope:
 * "ENVELOPE" still reads as Outline. */
const char *mesh_method_id(MeshMethod method);
bool mesh_method_from_id(const std::string &id, MeshMethod &r_method);

/* How Envelope Deform carries what is around its shape: Standard (each point by
 * its single nearest place, turning with the shape there), Blended (each point goes as the
 * shape does as a whole, plus a smooth blend of how places all along the shape move besides, never turned by a bend) or Seamless (Open Animate's own, added
 * 2026-11-03: Standard, but where two places are about as near a point it goes as both do, blended, so it never
 * tears). Blended was called Weighted until 2026-11-03, too like the Weights setting below it. Only Cage Deform's
 * Envelope has a Method: Curve Deform's is always Standard (its Blended and Seamless taken out 2026-12-03), the field
 * kept on it as the deforms' other shared settings are. */
enum class EnvelopeMethod { Standard, Blended, Seamless };

/* An Envelope Method's name in files and Python ("STANDARD", "BLENDED", "SEAMLESS"), and back. Blended's old name,
 * "WEIGHTED", is read only from files (oanim_file.cc); Python doesn't take it. */
const char *envelope_method_id(EnvelopeMethod method);
bool envelope_method_from_id(const std::string &id, EnvelopeMethod &r_method);

/* How Curve Deform carries what is around its line: Smooth (the nearest places blended, far points following the line
 * smoothed, so nothing tears) or Envelope (Envelope Deform's Standard on the line, with its Influence: each
 * point by its single nearest place, so the drawing creases where two places are about equally near). */
enum class CurveMethod { Smooth, Envelope };

/* A Curve Method's name in files and Python ("SMOOTH", "ENVELOPE"), and back. */
const char *curve_method_id(CurveMethod method);
bool curve_method_from_id(const std::string &id, CurveMethod &r_method);

struct Modifier {
  ModifierType type = ModifierType::Armature;
  std::string name = "Armature";
  /* Its eye: on, it works in the viewport and in renders alike; off, it is kept but does nothing (files and Python
   * from before also say show_viewport and show_render, which both set this). */
  bool show = true;
  /* Show Points: the points it adds marked in the viewport (hollow teal dots, where they end up; never picked). */
  bool show_points = false;
  /* Show Mesh, on the deforms that bend (Curve, Cage and Mesh Deform): an even grid over what it reaches, bent as it
   * bends it now, so its tears and stretches show in the space between the lines (vector_deform_grid_view). */
  bool show_mesh = false;
  /* Shown open in the Modifiers tab. */
  bool show_expanded = true;
  /* Boolean: the layer's own shapes (ids; empty: every one that goes all the way round) and the
   * other layers' shapes made one outline with them, as posed, each target with its own Operation and
   * Smoothing (as sub shapes: MergeTarget); the result takes the first own shape's place and look,
   * and the target shapes it took in stop drawing on their own layers. Until 2026-12-08 one Operation
   * and one Smoothing went for every target: files from then give each target those. */
  std::vector<uint64_t> merge_shapes;
  std::vector<MergeTarget> merge_targets;
  /* Bevel (anim/bevel.hh): the corners turning more than `bevel_angle` (radians), or the points of
   * point group `bevel_group` (by name; their weights scale the amount); cut `bevel_amount` from the
   * corner each way (keyable), the cut's Profile 0.25 straight, 0.5 round, 1 square, below 0.25
   * inward; Clamp Overlap keeps two cuts on one segment from crossing. */
  BevelLimit bevel_limit = BevelLimit::Angle;
  BevelWidth bevel_width = BevelWidth::Offset;
  float bevel_angle = 0.5235988f;
  std::string bevel_group;
  float bevel_amount = 0.02f;
  Channel<float> bevel_amount_keys = Channel<float>::by_hand();
  float bevel_profile = 0.5f;
  bool bevel_clamp = true;
  /* Resample (anim/subdivide.hh; it was called Subdivide): By Length (a point at least every `subdiv_spacing` along each
   * segment, in the setup pose; `subdiv_render_spacing` for renders, 0: the same) or By Count
   * (`subdiv_pieces` per segment), never more than `subdiv_max_pieces`; the new points' weights Blend
   * their end points' or come From Bones; only the segments touching point group `subdiv_group` when
   * it names one. */
  bool subdiv_by_length = true;
  float subdiv_spacing = 0.05f;
  float subdiv_render_spacing = 0.0f;
  int subdiv_pieces = 4;
  int subdiv_max_pieces = 64;
  bool subdiv_from_bones = false;
  /* The new points blend the bones' turns as rigid motions, so they don't curl when bones turn far apart
   * (Preserve Volume); off, they blend the bones' matrices as other points do. */
  bool subdiv_preserve_volume = true;
  std::string subdiv_group;
  /* Curve, Cage and Mesh Deform (anim/vector_deform.hh): shape `deform_shape` (its id) of layer `deform_layer` bends this
   * layer as it moves from where it is on the setup frame: a grid by its cells, a closed shape as a cage
   * round what is in it, an open line by what lies along it. Every point of the layer follows it fully, past the
   * shape too (Custom weights, a point group of the modifier's, were taken out 2026-12-08); `deform_strength`
   * (keyable) scales that. `deform_precision` > 0 first adds points where
   * the deform would bend a segment further than that from what its points and handles can follow
   * (Fidelity), so straight lines bend too. A line: what lies along it keeps its distance along
   * it, spread as the line grows when `deform_stretch`, and a Curve Deform follows only the stretch of its shape from
   * point `deform_part_from` to `deform_part_to` (their ids, 0: all of it; a closed shape needs one); */
  uint64_t deform_layer = 0;
  uint64_t deform_shape = 0;
  float deform_strength = 1.0f;
  Channel<float> deform_strength_keys = Channel<float>::by_hand();
  float deform_precision = 0.002f;
  /* Resample Self: each segment of the bent drawing is sampled evenly along it, the samples are bent, and the
   * drawing's own points go where theirs went, each segment's handles fitted to its bent samples (as a sculpt
   * stroke fits a line back): the drawing bends truer with only its own points (Precision adds none). */
  bool deform_resample_self = false;
  /* Not saved: read from a file of the single Vector Deform modifier, its type still to be told by its shape. */
  bool deform_legacy = false;
  bool deform_stretch = true;
  uint64_t deform_part_from = 0;
  uint64_t deform_part_to = 0;
  /* Cage Deform's Method: how what is in the cage follows it. */
  CageMethod deform_cage_method = CageMethod::MeanValue;
  /* Mesh Deform's Method: each cell bending what is in it, or with Envelope the outline's sides also keeping what lies
   * near them at its distance from them, in the outer cells; or with Points every line of the mesh carrying what lies
   * near it, as a bone does, by weights fixed at rest. */
  MeshMethod deform_mesh_method = MeshMethod::Cells;
  /* Points' Falloff: how quickly a line's say fades past the nearest line's, measured through the mesh, as a share of
   * the mesh's size (0, only the nearest; 1, as far as the mesh is big). */
  float deform_falloff = 0.25f;
  /* Mesh Deform on a drawn grid: its rows and columns as smooth lines through their nodes (GridSurface::smooth). */
  bool deform_smooth = false;
  /* Envelope's Blend: how evenly the sides near a place share it: 0, the nearest leads sharply (as the cube of how
   * near it is); 1, gently (as how near it is). */
  float deform_blend = 0.5f;
  /* Envelope's Range: how far through the cage a side that has moved bends what lies around it, as a share: 1, the
   * whole cage; half way, as far as the cage is big; less, less. Past it, what lies inside goes as the cage does as a
   * whole. */
  float deform_range = 1.0f;
  /* Envelope Deform's Method, and Blended's Pre-Blend and Post-Blend: Pre-Blend, 0 or
   * more, evens out how the places share a point, the most near the shape; Post-Blend sharpens that sharing (above
   * 0) or softens it (below 0). */
  EnvelopeMethod deform_envelope_method = EnvelopeMethod::Standard;
  float deform_pre_blend = 0.0f;
  float deform_post_blend = 0.0f;
  /* Curve Deform's Method. */
  CurveMethod deform_curve_method = CurveMethod::Smooth;
  /* Its Envelope's Even Spacing: between two of the curve's points, what follows it is spread by distance along the
   * curve, at rest and now, so how long a handle is moves it only as far as the curve's shape changes. Off, by the
   * handles' own timing (a Bezier's t): what lies along it slides toward or away from a point as its handle grows. */
  bool deform_even_spacing = false;
  /* Follow Deform: the place on the shape that carries the drawing, in this layer's space at rest, shown light blue when
   * `deform_show_point`; with `deform_two` a second one, whose way from the first turns the drawing (`deform_rotation`)
   * and whose distance from it scales it (`deform_scale`). Each can be keyed along the shape (`deform_shift`, the change
   * from setup), so what follows can slide. */
  float2 deform_point;
  float2 deform_point2;
  bool deform_show_point = false;
  bool deform_two = false;
  bool deform_rotation = true;
  bool deform_scale = false;
  float2 deform_shift;
  float2 deform_shift2;
  Channel<float2> deform_shift_keys, deform_shift2_keys;
  /* Or a point of the shape itself (its id; 0: the place above): the drawing goes exactly as that point does, so there
   * is nothing to drag or shift. The place above is kept where it rests, for letting go of it. */
  uint64_t deform_point_id = 0, deform_point2_id = 0;
  /* What it moves (Limit Method): the whole drawing, or only shape `follow_limit_shape` (its id) of this layer or the
   * points of point group `follow_limit_group` (by name), each by its weight; `follow_limit_invert`: all but those. */
  FollowLimit follow_limit = FollowLimit::None;
  uint64_t follow_limit_shape = 0;
  std::string follow_limit_group;
  bool follow_limit_invert = false;
  /* Not saved: a number of its own for drivers to follow it by when the stack changes (0 until one
   * does). */
  FollowUid uid;
  /* Its id, for a Follow Point constraint to name it by (0 until one does): never used twice. */
  uint64_t id = 0;
  /* Not saved, set on the copy a group's deform runs as on a drawing inside it (anim/deform.cc): the group, measured
   * from as it stood at setup, so what moves the group itself moves what is in it on top of the deform. */
  uint64_t deform_from_group = 0;
  /* With it: the drawing is moved by the bones that move the shape, so the shape's rest is posed by them too and only
   * its change of shape bends the drawing (their movement would count twice). */
  bool deform_rest_posed = false;
  bool operator==(const Modifier &) const = default;
};

/* Whether `m` is a Curve or Cage Deform with the Envelope method. */
bool deform_is_envelope(const Modifier &m);
/* Change Type: `m` becomes deform `to`, keeping its settings and weights, its default name with it ("Curve
 * Deform.001" becomes "Cage Deform.001"); a Curve or Cage Deform with Envelope stays Envelope as the other. */
void deform_type_set(Modifier &m, ModifierType to);

/* An animatable number known by its path, for things that aren't a layer's own (the document's
 * Simulation settings, on Document::simulation). */
struct CustomChannel {
  std::string path;
  float value = 0.0f;
  /* For a value mirrored elsewhere (a Document field): what both last agreed on, so whichever
   * changes since wins (an edit there, or keys here). */
  float synced = 0.0f;
  /* Settings are keyed by hand (see Channel::keyed_by_hand). */
  Channel<float> keys = Channel<float>::by_hand();
  bool operator==(const CustomChannel &) const = default;
};

/* A fix action that follows bones (the Bone Actions tab's Fix Actions): an action of a bone layer whose own keys on the bones
 * it follows (a bone's angle, a 2 Axis Controller's knob) trace a line of poses, from where they are on frame 1 to
 * where they are on the last frame they are keyed on; its other keys are the fix along that line. On the mainline it
 * plays by itself: the frame whose pose the bones are nearest along what changes on the line, as much as what stays
 * put on it is there (anim/animation.hh, bone_fix_play). */
/* How a fix fades out as its bones leave its line: in proportion, or easing in and out (smoothstep). */
enum class BoneFixFade : uint8_t { Linear, Smooth };
/* What a fix does with what the main actions play along its line. Add: its keys go on top of them everywhere. Replace:
 * what it has keys on goes straight from one keyed pose to the next, theirs in between left out. The keys are the same in
 * both (what each pose adds to the main actions there), so the poses keyed are too. */
enum class BoneFixBlend : uint8_t { Add, Replace };
struct BoneFix {
  std::string name;
  /* The bones it follows, by id. */
  std::vector<uint64_t> follows;
  /* Named after the actions playing where it ends, renamed as that changes until renamed by hand. */
  bool auto_name = true;
  BoneFixFade fade = BoneFixFade::Linear;
  /* (A new one is Replace, document_bone_fix_new; one from a file that doesn't say, Add.) */
  BoneFixBlend blend = BoneFixBlend::Add;
  bool operator==(const BoneFix &) const = default;
};

/* How an action of a bone layer plays (the Armature tab's Actions panel, as shape keys play). An action with no
 * bone or knob of its own plays at its Frame, keyable here (0: not playing, as an action bone at rest); one with a
 * bone or a knob shows theirs, the keys theirs. Made the first time any of it is set. */
enum class ActionLoop : uint8_t { Auto, On, Off };
struct ActionPlay {
  std::string name;
  float frame = 0.0f;
  Channel<float> frame_keys;
  /* Muted: it doesn't play, whatever its frame or bone says, its keys kept. */
  bool mute = false;
  /* Past its last frame it starts over (a bone turned on past its action's end plays it again). Auto: on for an action
   * bone action that turns its bone a whole turn (a 360 dial, also played from its end turned back past the
   * setup), off for the rest. */
  ActionLoop loop = ActionLoop::Auto;
  bool operator==(const ActionPlay &) const = default;
};

/* A number that changes whenever what it is on may have changed (see document_touch_all): caches of what
 * is drawn of a layer (the renderer's, the overlays') keep it while the number stays. Not saved, and never
 * part of comparing (two layers alike are alike whatever their numbers). */
struct Revision {
  uint64_t value = 0;
  bool operator==(const Revision &) const { return true; }
};

/* Layer::switch_held: found out again as edits are recorded, so no difference between two layers. */
struct SwitchHeld {
  std::map<uint64_t, uint64_t> by;
  bool operator==(const SwitchHeld &) const { return true; }
};

/* A drawing's place in the animator's order of work, marked on the timeline. */
enum class FrameMark : unsigned char { None, Key, Breakdown, InBetween };

/* One drawing of a frame-by-frame layer (anim/frame_by_frame.hh): its artwork, null where it has none (a group's list, whose
 * layers each keep their own). Copies of the document share it: it never changes, a new one takes its place. */
struct FrameDrawing {
  int id = 0;
  /* Empty: named by its number (frame_drawing_names). */
  std::string name;
  FrameMark mark = FrameMark::None;
  std::shared_ptr<const VectorDrawing> vector;
  std::shared_ptr<const RasterImage> raster;
  bool operator==(const FrameDrawing &) const = default;
};

struct FrameTiming;

struct Layer {
  uint64_t id = 0;
  Revision revision;
  std::string name;
  /* Extra animatable numbers (see CustomChannel). */
  std::vector<CustomChannel> custom_channels;
  LayerType type = LayerType::Vector;
  bool visible = true;
  /* Drawn in renders (the camera toggle). Off, the layer is a guide: shown in the viewport while
   * its overlays are (and Overlays > Guides is on), never rendered, so overlays off shows the render. */
  bool render_visible = true;
  /* The shape of a Joint Patch (JointPatch::shape): edited as any layer is, never part of the drawing. */
  bool patch_shape = false;
  bool locked = false;
  /* Picked by clicks in the viewport (Alt-click, the Select Layer tool, a bone of it Alt-clicked). Off, clicks go
   * through it to the layers below; the Layers editor still picks it. A group's passes to what is inside it
   * (layer_selectable in anim/layer_pick.hh). */
  bool selectable = true;
  /* Shown open in the Layers editor (groups). */
  bool expanded = true;
  /* Picked in the Layers editor along with the active layer (Ctrl or Shift click), for
   * Group With Selection. Not saved. */
  bool selected = false;

  float2 position;
  /* Degrees, counter-clockwise. */
  float rotation = 0.0f;
  float2 scale = {1.0f, 1.0f};
  /* Shear, degrees (a skew): how far its X axis (x) and its
   * Y axis (y) tilt from square, counter-clockwise, between turning and scaling (see local_transform). */
  float2 shear;
  float opacity = 1.0f;
  /* How the layer is laid over what is under it (the usual layer blend modes): a BrushBlend
   * value from Normal to Divide (LAYER_BLEND_COUNT of them; the brushes' paint-only modes past those aren't a
   * layer's). Not animated, and a reference's own. */
  int blend_mode = 0;
  /* Keys for the transform and opacity (see anim/channel.hh). */
  Channel<float2> position_keys = Channel<float2>::traced_place();
  Channel<float> rotation_keys;
  Channel<float2> scale_keys;
  Channel<float2> shear_keys;
  Channel<float> opacity_keys;
  /* Visibility as an animated channel (stepped): 1 shown, 0 hidden, mirrored into `visible`. */
  Channel<float> visible_keys = [] {
    Channel<float> c;
    c.keyed_by_hand = true;
    c.constant = true;
    return c;
  }();
  float visible_value = 1.0f;
  /* Draw Order (anim/draw_order.hh): 0 Normal, a layer's id for In Front Of it, minus it for
   * Behind it. Keyed like visibility: each key holds until the next. */
  float draw_order = 0.0f;
  Channel<float> draw_order_keys = [] {
    Channel<float> c;
    c.keyed_by_hand = true;
    c.constant = true;
    return c;
  }();
  /* Switch layers (anim/switch.hh): the child shown, as keyed: its id, 0 for none, SWITCH_RIG to hand
   * it back to the rig. Keyed like visibility: each key holds until the next; frame 0 is the default. */
  float switch_value = 0.0f;
  Channel<float> switch_keys = [] {
    Channel<float> c;
    c.constant = true;
    return c;
  }();
  /* Runtime, worked out every frame (switches_resolve): the child a switch shows (0: none), what its
   * action bone actions pick (switch_rig, when switch_rig_set), and for every layer whether a switch above
   * it shows another child, which hides it without touching its own visibility. */
  /* Switch layers linked by name (Document::switch_links): the group, 0 for none; `switch_link_off`:
   * unlinked by hand, so same-named switches don't link it again. `link_same_named`: on a switch, the
   * same-named switches at the same place inside its different children link (a Mouth in each view of
   * Heads). A switch's child: the other names it answers to (an alias: the profile "Oh" for O). */
  uint64_t switch_link = 0;
  /* A linked switch's own child, shown on frame 0 before it was linked: what it shows where it has none of the names picked.
   * (Its keys and value are the group's names.) 0: its first. */
  uint64_t switch_own = 0;
  bool switch_link_off = false;
  bool link_same_named = true;
  std::vector<std::string> switch_aliases;
  /* Runtime: a child's name when links last looked (a rename shows as a change); a linked switch's name
   * the keys want that it has no child for, now (it keeps its last match). */
  std::string link_name_seen;
  std::string switch_missing;
  /* Runtime: the drawings a switch's keys name that were grouped or wrapped since, inside it, each with its layer that holds
   * it now (switch_links_update): what they show once one is deleted or moved out. */
  SwitchHeld switch_held;
  uint64_t switch_shown = 0;
  float switch_rig = 0.0f;
  bool switch_rig_set = false;
  bool switched_out = false;
  /* Runtime: switched out as the viewport shows it, where the child being edited is shown in place of
   * the pick (see switches_resolve). */
  bool edit_out = false;

  /* Its masks, as cards (see LayerMask). */
  std::vector<LayerMask> masks;
  /* The Joint Patches it is the first layer of. */
  std::vector<JointSettings> joint_settings;
  /* Clipping: shown only where the layer below it (in its group, as the
   * Layers editor lists them; the first one down that isn't clipped itself, so several can clip to
   * one) has its shapes, as drawn. Alt-click between two rows in the Layers editor. */
  bool clip_to_below = false;
  /* Clip to Below's Exclude Strokes: clipped only to the base's fills, not its lines (so a
   * shading layer stops inside the outline instead of covering it). */
  bool clip_exclude_strokes = false;
  /* Its eye in the Masking tab: shut, it is kept but clips nothing. */
  bool clip_show = true;

  /* Id of the layer this one shows, or 0. */
  uint64_t reference_source = 0;
  /* A reference's own changes on top of its original (see anim/reference.hh). */
  ReferenceSettings reference;

  VectorDrawing drawing;
  /* Frame by frame (anim/frame_by_frame.hh; a vector or raster layer, or a group of them): its drawings, the channel saying
   * which is shown (their ids, 0 nothing), and which one `drawing` (`raster`) is now. In a frame-by-frame group the
   * group's channel is the one followed. */
  bool frame_by_frame = false;
  std::vector<FrameDrawing> frame_drawings;
  int frame_next_id = 1;
  /* How many frames a new drawing is held (Step). */
  int frame_step = 2;
  float frame_value = 0.0f;
  Channel<float> frame_keys = [] {
    Channel<float> c;
    c.constant = true;
    c.keyed_by_hand = true;
    return c;
  }();
  int frame_loaded = 0;
  /* In a frame-by-frame group: the group's timing as this layer follows it, kept beside it, so taken out of the group,
   * copied elsewhere or its group gone, it goes on showing what it did (frames_groups_mend). */
  std::shared_ptr<const FrameTiming> frame_group;
  /* Runtime: the drawing an ordinary action playing shows (`frame_action_set`). */
  float frame_action = 0.0f;
  bool frame_action_set = false;
  /* Media layers: their clips and how they show. */
  MediaSettings media;
  /* Text layers: the text; and what it was when `drawing` was last made from it (runtime: a text no
   * longer matching has its letters made again, see text/text_layer.hh). */
  TextSettings text;
  TextSettings text_built;
  /* Gradient layers (a vector layer with gradient.on): the colour stops along its one curve (data/gradient.hh). */
  GradientSettings gradient;
  /* Raster layers: the picture's tiles and resolution. */
  RasterImage raster;
  /* Group children, top of the stack first, as the Layers editor lists them. */
  std::vector<Layer> children;

  /* Bone layers: the skeleton, roots before their children. */
  std::vector<Bone> bones;
  uint64_t next_bone_id = 1;
  uint64_t active_bone = 0;
  /* Layer binding: a layer inside a bone layer can follow one bone as a whole. */
  uint64_t parent_bone = 0;
  /* What Parent Bone moves (Deform): false, the layer as a whole (Layer: a bone's squash and
   * stretch squashes its lines and brush stamps too); true, its points (Curve: lines keep their width and stamps
   * their shape), bending along the bone's curve where it is bendy (anim/bone_curve.hh). Curve for new drawings,
   * Layer for a group given a Parent Bone. On a group, every drawing inside: Curve bends each one's points, the group
   * itself left where it is. */
  bool parent_bone_points = true;
  /* Deform: Curve: the chain runs on from the Parent Bone through its connected children to this bone (0: the Parent
   * Bone alone), the points bending along all of it. */
  uint64_t parent_bone_chain_end = 0;
  /* Deform: Curve: how much of the bone's (or chain's) length, from its head and from its tail, keeps the drawing's
   * size as the bone stretches (0..1); what is between takes all the stretch (BoneCurveFit). 0 and 0: the bone
   * stretches all of it; one of them 1: nothing stretches, the drawing staying at that end. */
  float parent_bone_head = 0.0f, parent_bone_tail = 0.0f;
  /* Attached To (a regular Parent Bone, Deform: Layer): Body, the bone's whole move (its squash and stretch too);
   * Head or Tail, only where that end goes, the layer moving as a whole there and never squashed or skewed (a joint's
   * round cap), whatever parent_bone_points says; `parent_bone_turn` how it turns there: with the bone, halfway with
   * the bone that meets it at that end (connected), or not at all. */
  BoneAttach parent_bone_attach = BoneAttach::Body;
  BoneAttachTurn parent_bone_turn = BoneAttachTurn::Bone;
  /* Its Armature modifier was taken off with weights on its points: they are kept, and the modifier isn't put back for
   * them (document_sync_armature_modifiers) until bones are given it again. */
  bool armature_removed = false;
  /* Taken out of a bone group: that group's id, whose bones its Parent Bone and weights still name, for when it goes
   * back into it (0: they name the bones of the group it is in). */
  uint64_t bones_left = 0;
  /* Bone layers: their bone collections, in list order, and the active one (its id; 0: All). */
  std::vector<BoneCollection> bone_collections;
  uint64_t active_collection = 0;
  /* Bone layers: the All collection's eye and star. */
  bool all_bones_visible = true;
  bool all_bones_solo = false;
  /* Bone layers inside a bone layer: a sub bone group, whose bones show and can be picked with the bone
   * layer around it while either is worked in (a leg's own bones in a switch of legs, hung from the
   * hip with Parent Bone); only while it is shown. */
  bool sub_bone_group = true;
  /* Inside a bone layer: its points can be picked and moved along with the bones while the bone
   * layer, or a bone layer it is a sub bone group of, is the active one (it is in All, and can be put
   * in other collections too). */
  bool edit_with_bones = false;
  /* Edited with its bones: the colour set its wires and points are drawn in, as a bone's (0 Default Colors: the
   * overlays' own; see BONE_COLOR_CUSTOM), and for Custom its regular and selected shades (the active one kept beside
   * them, as a bone's, unused): so a drawing reads as one with the bones it moves with. */
  int color_set = 0;
  std::array<Color, 3> custom_colors = {Color{0.6f, 0.6f, 0.6f, 1.0f}, Color{1.0f, 0.55f, 0.0f, 1.0f},
                                        Color{1.0f, 0.75f, 0.31f, 1.0f}};
  /* The deform modifiers of the groups around this drawing leave it alone. */
  bool ignore_group_deforms = false;
  /* Line Art (a vector or raster layer): its lines are the ones a brush with Stay Inside Line Art paints inside (the
   * area they close around where its stroke starts; gpu/line_art.hh). */
  bool line_art = false;
  /* Mirror X (the viewport header's butterfly, each layer's own): edits here mirror across the layer's vertical axis, or
   * into the layer or bones of the other side (_L / _R); what is drawn too (data/layer_mirror.hh). A group's: new layers
   * in it, its layers' order and its name, into its other side's group. */
  bool mirror_x = false;
  /* Key Whole Drawing (a vector layer; on for new ones, off for those opened from files made before it): the
   * drawing's shape is keyed as a whole, every point's position, width, curvature and handles keyed on the same
   * frames with the same timing, so an edit on a frame keys every point there (drawing_key_whole). */
  bool key_whole_drawing = true;
  /* Not saved: its keys have been made to agree since it was turned on (their timing too, once); and how many of its
   * shape's channels were keyed on each frame then (one fewer since: a key deleted, deleted from them all). */
  bool key_whole_settled = false;
  /* Not saved, for Key Whole Drawing on a drawing: the frames keyed when its keys were last made to agree, and in which
   * action (its owner's id and name). */
  std::set<int> key_whole_frames;
  std::string key_whole_action;
  /* A group (or bone group) picked or active: every drawing inside it, however deep, is edited along
   * with it, as if each were picked too. On for groups, off for bone groups (whose drawings come
   * with their bone collections instead). */
  bool edit_descendants = true;
  /* The collections it is in (the document's ids; any layer can be in them, besides All). */
  std::vector<uint64_t> collections;
  /* Run on the drawing in order (see ModifierType). */
  std::vector<Modifier> modifiers;
  /* Bone layers: the names of their actions, alternative timelines for the layer and everything
   * inside it (see anim/animation.hh). */
  std::vector<std::string> actions;
  /* Bone layers: which of those actions are fixes (see BoneFix). */
  std::vector<BoneFix> bone_fixes;
  /* Bone layers: how its actions play, those whose Frame, Mute or Loop has been set (see ActionPlay). */
  std::vector<ActionPlay> action_plays;
  /* Bone layers, runtime: the frame the bones show (for constraints' delays) and where dynamics put
   * them on it, by bone id. */
  int pose_frame = 0;
  std::map<uint64_t, BoneDynamicsState> dynamics_now;

  bool is_group() const { return type == LayerType::Group || type == LayerType::Bone || type == LayerType::Switch; }
  bool is_switch() const { return type == LayerType::Switch; }
  /* Visible, and not a child a switch above it isn't showing now: what the viewport draws, picks and
   * edits (a hidden child being edited shows there). */
  bool shown() const { return visible && !edit_out; }
  /* As renders and exports show it: the switches' own picks. */
  bool shown_in_render() const { return visible && !switched_out; }
  bool is_bone_layer() const { return type == LayerType::Bone; }
  bool is_media() const { return type == LayerType::Media; }
  bool is_text() const { return type == LayerType::Text; }
  bool is_raster() const { return type == LayerType::Raster; }
  /* A vector layer whose one curve is a path of colour stops, filling the camera frame (data/gradient.hh). */
  bool is_gradient() const { return type == LayerType::Vector && gradient.on; }
  /* Field by field, children too (undo steps compare a layer with its last copy). */
  bool operator==(const Layer &) const = default;
  /* Has a drawing of its own to show and edit (vector layers and references of them). */
  bool has_drawing() const { return type == LayerType::Vector; }
  /* Has shapes to draw, pick and mask with: a drawing of its own, or a text's letters (which only
   * change with its text). */
  bool has_shapes() const { return type == LayerType::Vector || type == LayerType::Text; }
  bool is_reference() const { return reference_source != 0; }
  /* Its Armature modifier (one at most), which lets bones move it: null when it has none. */
  const Modifier *armature_modifier() const
  {
    for (const Modifier &m : modifiers) {
      if (m.type == ModifierType::Armature) {
        return &m;
      }
    }
    return nullptr;
  }
  /* The eye of its Armature modifier is off: its Parent Bone and weights do nothing. */
  bool armature_hidden() const
  {
    const Modifier *m = armature_modifier();
    return m && !m->show;
  }
  /* Its Parent Bone, while its Armature modifier works (0 for none). */
  uint64_t bound_bone() const { return parent_bone != 0 && !armature_hidden() ? parent_bone : 0; }
  /* The bone it follows as a whole (0 for none): a copy posed Same as Original moves with its
   * original's bones, so its own Parent Bone waits until it is given Own Bones. */
  uint64_t followed_bone() const
  {
    return (is_reference() && reference.match_original) || points_follow_bone() ? 0 : bound_bone();
  }
  /* Attached to the Parent Bone's head or tail, moving as a whole there. */
  bool attached_to_end() const { return parent_bone != 0 && parent_bone_attach != BoneAttach::Body; }
  /* The end it stays at, moved as a whole instead of bent (Deform: Curve made Layer): the one keeping most of it. */
  BoneAttach attach_as_whole(float most = 0.5f) const
  {
    return parent_bone_head >= most   ? BoneAttach::Head
           : parent_bone_tail >= most ? BoneAttach::Tail
                                      : parent_bone_attach;
  }
  /* The end it is at where it moves something whole: as set, or on a group bending what is inside the end that keeps its
   * size (what has no points to bend there, a picture or a text, rides the bone whole). */
  BoneAttach attach_moving() const { return points_follow_bone() ? attach_as_whole() : parent_bone_attach; }
  /* Parent Bone moving its points rather than the layer (parent_bone_points; on a group, the points of every drawing
   * inside). What has no points to bend (a picture, a video, a text) rides the bone whole, whatever it says. */
  bool points_follow_bone() const
  {
    return bound_bone() != 0 && parent_bone_points && (has_drawing() || is_group()) &&
           !attached_to_end() &&
           !(is_reference() && reference.match_original);
  }
  /* Translate * Rotate * Shear * Scale: the X axis turned by its rotation plus shear.x, the Y axis by its
   * rotation plus shear.y, each then scaled. */
  Transform2D local_transform() const;
  /* Sets position, rotation, shear and scale to make `t` exactly (shear.x 0: the X axis by the rotation
   * alone), its scale's x negative when `negative_x` (a flip kept as one). */
  void set_local_transform(const Transform2D &t, bool negative_x = false);

  static const rna::StructRNA &rna();
};

/* A frame-by-frame group's timing: what its layers follow (Layer::frame_keys, frame_value and the drawings, their artwork
 * left out). */
struct FrameTiming {
  /* The group's id; 0: read from a file or pasted. */
  uint64_t group = 0;
  Channel<float> keys;
  /* Unkeyed, the drawing shown all through. */
  float value = 0.0f;
  std::vector<FrameDrawing> drawings;
  int next_id = 1, step = 2;
  bool operator==(const FrameTiming &) const = default;
};

/* A layer's transform from these values (Layer::local_transform's). */
Transform2D layer_local_transform(float2 position, float rotation, float2 shear, float2 scale);
const char *layer_type_name(LayerType type);
/* Start With from a card's first step: Add starts from nothing, Subtract from everything. */
void mask_card_start_from_steps(LayerMask &card);

}  // namespace oanim
