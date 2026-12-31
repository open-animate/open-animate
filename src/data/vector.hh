#pragma once

/* Vector drawings (meshes of points, curves and shapes):
 *
 * - A drawing owns a pool of points. Curves run through points by index, so two curves can
 *   share a point; that is how lines are welded together.
 * - Curves are cubic Beziers. Every handle is free: stored, moved only
 *   by hand. A new point gets handles once, smooth from a spline (curvature, weight and
 *   offset) or straight toward its neighbours; Align keeps a point's two handles in line.
 * - A shape is a closed or open run of curve segments with a fill and an outline. Curves
 *   without a shape only show in the editor.
 *
 * Positions are in layer space. Document space has the camera frame 2 units tall, y up. */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "anim/channel.hh"
#include "core/math.hh"
#include "data/grid.hh"

namespace oanim {

/* Curvature presets: smooth and peaked. */
inline constexpr float CURVATURE_SMOOTH = 0.3f;
inline constexpr float CURVATURE_PEAKED = 0.0f;


/* How strongly one bone moves a point (its weight for that bone), 0-1. */
struct BoneWeight {
  uint64_t bone = 0;
  float weight = 0.0f;
  bool operator==(const BoneWeight &) const = default;
};

/* The most a point's lean direction (MeshPoint::azimuth, radians) holds either way, as files are read: enough for an
 * old Fitted line's turn with its Follow Pen Amount down to pi / this (drawing_points_from_fitted). */
inline constexpr float MESH_POINT_AZIMUTH_MOST = 10000.0f;

struct MeshPoint {
  float2 pos;
  /* Stroke radius here as a fraction (0-1) of the line width of the shape drawing the stroke,
   * like a Grease Pencil point's radius. The draw tool sets it from pen pressure. */
  float radius = 1.0f;
  bool selected = false;
  /* How the bones of the bone layer it sits in move the point, blended by weight (one
   * weight per bone). Empty: not weighted yet; it gets automatic weights once it is inside a bone layer
   * with bones. Weights that are all 0 (or only for bones that are gone) leave it where it is. */
  std::vector<BoneWeight> weights;
  /* The setup pose (frame 0): where the point rests. Its position keys hold its Transform, the
   * change from this, applied before bones bend the drawing (so a keyed shape follows the bones,
   * and reshaping frame 0 keeps every pose's motion). Set by editing on frame 0. */
  float2 setup_pos;
  /* Transform: pos less setup_pos, the value pos_keys animate (see drawing_changes_from_values). */
  float2 transform;
  /* Keys for the position (as its Transform) and radius (see anim/channel.hh). */
  Channel<float2> pos_keys = Channel<float2>::traced_place();
  Channel<float> radius_keys;
  /* Its own number in the drawing, kept for good (0: not given one yet; see drawing_ensure_ids):
   * what a reference's overrides find it by, whatever happens to the points around it. */
  uint64_t id = 0;
  /* Evaluated drawings only, never saved: a point the Resample modifier made with Preserve Volume, which
   * the bones move by blending their turns and moves as rigid motions (dual complex numbers, as
   * Preserve Volume does) instead of their matrices, so it doesn't pinch or curl when they turn far apart. */
  bool preserve_volume = false;
  /* Evaluated drawings only, never saved: the modifier that made the point (its place in the layer's stack, or in the
   * stack of group `made_by_layer` when one of the groups around it did), -1 for the layer's own points. What Show
   * Points marks. */
  int made_by = -1;
  uint64_t made_by_layer = 0;
  /* How solid the line is here (0-1), multiplying its shape's line colour: the draw tool sets it from pen pressure
   * (Opacity's pressure toggle). Not animated: the same on every frame. */
  float opacity = 1.0f;
  /* How far the brush's stamps turn here (radians, added to the brush's own angle): the draw tool sets it from the
   * way the pen leans (the brush's Follow Pen Direction). Not animated. */
  float stamp_turn = 0.0f;
  /* How firmly the pen pressed here (0-1, through the brush's pressure curve): the draw tool sets it, for the brush's
   * Flow and Bleed by pressure (BrushSettings::draw_flow_pressure, draw_bleed_pressure). 1 for a line drawn without
   * it. Not animated. */
  float pressure = 1.0f;
  /* What the pen did here, for the brush's dynamics as the line is stamped again: how far it leaned (0 upright to 1
   * flat), how fast it went (0-1), which way it leaned (radians), and how far into its start or end taper this is (0
   * at the tip, 1 clear of it). Not animated. */
  float tilt = 0.0f;
  float speed = 0.0f;
  float azimuth = 0.0f;
  float taper = 1.0f;
  /* The size and flow here as multipliers of what the brush makes of the pen (an edit's), or with size_fixed and
   * flow_fixed what they are, the brush's pressure no longer applying. Not animated. */
  float size_scale = 1.0f;
  float flow_scale = 1.0f;
  bool size_fixed = false;
  bool flow_fixed = false;
  /* Added to a drawn line since (a cut, Subdivide, the Resample modifier), so no sample of the pen's: tapers By Speed
   * go by how far apart those were, whatever points were put between them. */
  bool added = false;
  /* A Traced line's stamps where they reach this point: the distance carried on to the next stamp, the random stream's
   * state and how many stamps came before, so stamping part of the line again lays them as the whole line did. */
  float stamp_carry = 0.0f;
  uint32_t stamp_random = 0;
  int stamp_count = 0;
  bool operator==(const MeshPoint &) const = default;
};

struct CurvePoint {
  /* Index into VectorDrawing::points. */
  int point = 0;
  float curvature = CURVATURE_SMOOTH;
  float weight_in = 1.0f;
  float weight_out = 1.0f;
  /* Handle rotation in radians. */
  float offset_in = 0.0f;
  float offset_out = 0.0f;
  /* Hide Edge: the segment from this point to the next draws no outline. Fills still
   * use it as a boundary. */
  bool edge_hidden = false;
  /* Edges mode's pick of the segment from this point to the next: left out although both its points are picked (they
   * were picked with the edges beside it: an edge keeps its own pick). Means nothing unless both points
   * are picked, and is cleared once one isn't (drawing_edge_deselected_mend) or outside Edges mode. */
  bool edge_deselected = false;
  /* Evaluated drawings only, never saved (the shape tree's, anim/shape_tree.hh): the line changes look here, a sub
   * shape's own line going on from a parent's, so a run of line ending here ends flat, meeting the other flush. */
  bool line_joined = false;
  /* The handles, as offsets from the point. They only move when moved (or with their point). */
  float2 handle_in;
  float2 handle_out;
  /* Align (the right-click menu): the two handles stay in a line, so moving one turns the other. */
  bool aligned = false;
  /* False until the point first gets its handles (drawing_init_handles). Until then they are
   * worked out from the neighbours: smooth, or straight toward them where curvature is 0. */
  bool handles_set = false;
  /* Evaluated drawings only, never saved: handles the Resample modifier stored for points whose
   * handles the curve works out (and for its new points). The bones turn and stretch them with the
   * curve around the point, as handles worked out from where the points went would, rather than
   * rigidly with the point. */
  bool handles_follow_curve = false;
  /* Evaluated drawings only, never saved: how far the edit wire's fit (a deform's segments each fitted as one Bezier,
   * VectorDeformWireScope) moved each handle from where the deform bent it. The line follows the fitted handles; the
   * overlays draw and pick each handle less this, as bent at its own point, so it doesn't change length when a
   * neighbour moves. */
  float2 wire_fit_in;
  float2 wire_fit_out;
  /* Handles picked on their own (clicking one). A selected point's handles move with it. */
  bool select_in = false;
  bool select_out = false;
  /* The handles in the setup pose (frame 0), as offsets from the point. Their keys hold Handle
   * Angle and Length, the change from these: (turn in radians, length added), so a handle swings
   * along an arc between keys and reshaping frame 0 keeps every pose's turn. */
  float2 setup_in;
  float2 setup_out;
  /* Handle Angle and Length now: what handle_in_keys and handle_out_keys animate. */
  float2 change_in;
  float2 change_out;
  /* Keys for the curvature and the handles (as Handle Angle and Length). */
  Channel<float> curvature_keys;
  Channel<float2> handle_in_keys;
  Channel<float2> handle_out_keys;
  bool operator==(const CurvePoint &) const = default;
};

struct Curve {
  std::vector<CurvePoint> points;
  bool closed = false;

  int segment_count() const;
  bool operator==(const Curve &) const = default;
};

/* How a line is painted with a brush. Picking a brush
 * copies its defaults here; each shape can then change its own. */
/* How a line's stamps lay down paint where they overlap (its Rendering). Blending lays each stamp straight on,
 * so overlaps darken without end; a glaze builds the line up on its own first and lays it on once, so it never goes
 * past the line's opacity: Light the strongest stamp's alone (Merged Alpha), Uniform building up to the opacity,
 * Intense and Heavy building up faster. Intense Blending lays each stamp on stronger. */
enum class BrushRendering { UniformBlending, LightGlaze, UniformGlaze, IntenseGlaze, HeavyGlaze, IntenseBlending };
inline constexpr int BRUSH_RENDERING_COUNT = 6;

/* Hardness: how each stamp fades from its middle (its deepest point inside, for a library stamp) out to its edge, by
 * one of the falloff shapes; Constant leaves it as drawn. Random is Linear's fade with a speckle in it; Custom follows
 * the brush's own curve (BrushSettings::falloff_curve). */
enum class BrushFalloff { Constant, Smooth, Sphere, Root, InverseSquare, Sharp, Linear, Random, Custom, Sine };
inline constexpr int BRUSH_FALLOFF_COUNT = 10;

/* A brush's saved "engine": 0 (or none) the Fitted engine, which is gone, opened as Traced (brush_from_fitted); 1 Traced
 * from before its taper shapes were its own (it drew quarter sines); 2 Traced, its shapes taken only by tapers in
 * Sizes (Length and Percentage drew quarter sines, Fade a straight fade); 3 Traced, its shapes taken by every way of
 * giving the tapers; 4 as 3, its Anti-aliasing in pixels (below). Every line is the Traced engine's: the line through
 * the pen's samples after a moving average, stamped by length along it. */
inline constexpr int BRUSH_SAVED_FITTED = 0;
inline constexpr int BRUSH_SAVED_TRACED_UNSHAPED = 1;
inline constexpr int BRUSH_SAVED_TRACED_SIZES_SHAPED = 2;
inline constexpr int BRUSH_ENGINE_TRACED_SHAPED = 3;
/* 4: as 3, its Anti-aliasing in pixels ("antiAliasPx", 1 when not saved) where 3 and before kept a level
 * ("antiAlias", 2 when not saved: brush_edge_from_level). */
inline constexpr int BRUSH_ENGINE_EDGE_PX = 4;
/* 5: as 4, Anti-aliasing 1.6 pixels when not saved (BrushSettings::anti_alias's default) where 4 had 1. */
inline constexpr int BRUSH_ENGINE_EDGE_1_6 = 5;
/* 6: as 5, colour mixing and the Watercolor Edge switched each on its own ("wetPaint", "waterEdge"), where the first was a
 * switch over both. Every brush is saved so now. */
inline constexpr int BRUSH_ENGINE_EDGE_APART = 6;
/* The widest a Watercolor Edge's rim or blur is, in pixels (water_edge_of's limit). */
inline constexpr float BRUSH_WATER_EDGE_PX_MOST = 200.0f;
/* Anti-aliasing a brush saved as engine 4 had when it didn't say. */
inline constexpr float BRUSH_EDGE_DEFAULT_4 = 1.0f;

/* What can move a setting as the line is drawn: how hard the pen presses, how far it leans, how fast it goes, a
 * random number for each stamp, how far into its start or end taper the place is, which way the line goes there (0
 * straight up the page, half sideways either way, 1 straight down), one random number for the whole line, and how far along
 * the line it is (BrushSettings::distance_length). */
enum class BrushInput { Pressure, Tilt, Speed, Random, Taper, Direction, Line, Distance };
inline constexpr int BRUSH_INPUT_COUNT = 8;
/* What the Distance input does past its length: stays full, starts again, or goes back down and up. */
enum class BrushDistance { Once, Repeat, BackAndForth };
inline constexpr int BRUSH_DISTANCE_COUNT = 3;
/* The Distance input's length's range, in brush widths. */
inline constexpr float BRUSH_DISTANCE_LEAST = 0.1f, BRUSH_DISTANCE_MOST = 1000.0f;

/* One input's say in a setting: off, none. On, the setting is multiplied by min + (max - min) x curve(input), the input
 * from 0 to 1 and the curve a TimingCurve from (0, 0) to (1, 1) (empty: straight), so an input can thin or thicken,
 * fade or strengthen, and max can pass 1. */
struct BrushInputDynamics {
  bool on = false;
  float min = 0.0f;
  float max = 1.0f;
  TimingCurve curve;
  bool operator==(const BrushInputDynamics &) const = default;
};

/* The settings the inputs can move (each one's BrushDynamics). Rotation's turn is added to the stamp's angle; Hue,
 * Saturation and Value are how far each stamp's colour moves; Scatter and Count are Scattering's push and stamps. A
 * mixing stamp's: PaintAmount its own paint's share, Pickup what it takes up (Color Pickup), PaintDensity what it lays
 * where there is no paint. */
enum class BrushDynamic {
  Size, Opacity, Flow, Spacing, Thickness, Rotation, GrainDepth, SubColor, Hue, Saturation, Value, Scatter, Count,
  PaintAmount, PaintDensity, Blur, ParticleSize, Pickup
};
inline constexpr int BRUSH_DYNAMIC_COUNT = 18;

struct BrushDynamics {
  std::array<BrushInputDynamics, BRUSH_INPUT_COUNT> inputs;
  BrushInputDynamics &operator[](BrushInput input) { return inputs[size_t(input)]; }
  const BrushInputDynamics &operator[](BrushInput input) const { return inputs[size_t(input)]; }
  bool any() const
  {
    for (const BrushInputDynamics &i : inputs) {
      if (i.on) {
        return true;
      }
    }
    return false;
  }
  bool operator==(const BrushDynamics &) const = default;
};

/* Every setting's dynamics (BrushSettings::dynamics). */
struct BrushDynamicsSet {
  std::array<BrushDynamics, BRUSH_DYNAMIC_COUNT> of;
  BrushDynamics &operator[](BrushDynamic which) { return of[size_t(which)]; }
  const BrushDynamics &operator[](BrushDynamic which) const { return of[size_t(which)]; }
  bool operator==(const BrushDynamicsSet &) const = default;
};

/* Color Pickup following the pen's pressure by `amount` (0 to 1; 0 not at all): a light press takes up less, down to 1 less
 * the amount, a full press (and the mouse) as set. What Smudge With Pressure ("rasterPressure") was. */
inline void brush_pickup_pressure_set(BrushDynamicsSet &set, float amount)
{
  BrushInputDynamics d;
  d.min = 1.0f - (amount >= 0.0f ? std::min(amount, 1.0f) : 0.0f);
  d.on = d.min < 1.0f;
  set[BrushDynamic::Pickup] = BrushDynamics();
  set[BrushDynamic::Pickup][BrushInput::Pressure] = d;
}
/* A new brush's: none but Color Pickup's, 40% at the lightest press. */
inline constexpr float BRUSH_PICKUP_PRESSURE = 0.6f;
inline BrushDynamicsSet brush_dynamics_new()
{
  BrushDynamicsSet set;
  brush_pickup_pressure_set(set, BRUSH_PICKUP_PRESSURE);
  return set;
}

/* How a finished line is laid on what is under it (on its own layer's pixels, or the lines before it): brush_put_down,
 * each mode as its tooltip says. Saved by number: keep the order. */
enum class BrushBlend {
  Normal, Darken, Multiply, ColorBurn, LinearBurn, Subtract, DarkerColor, Lighten, Screen, ColorDodge, GlowDodge, Add,
  AddGlow, LighterColor, Overlay, SoftLight, HardLight, VividLight, LinearLight, PinLight, HardMix, Difference,
  Exclusion, Hue, Saturation, Color, Brightness, Divide, Erase, Behind, ReplaceAlpha, DarkBurn, LightBurn,
  CompareDensity, EraseByCompare
};
inline constexpr int BRUSH_BLEND_COUNT = 35;
/* A layer's blend modes (Layer::blend_mode): the first of these, Normal to Divide. */
inline constexpr int LAYER_BLEND_COUNT = 28;

/* The most a tip's Roundness stretches it along (BrushSettings::roundness above 1). */
inline constexpr float BRUSH_ROUNDNESS_MOST = 4.0f;

/* The most an input's lowest and highest scale a setting (BrushInputDynamics::min and max): the reference's brushes go up
 * to 5 times. */
inline constexpr float BRUSH_INPUT_MOST = 10.0f;

/* How the grain combines with each stamp's amount (brush_grain_amount), each mode as its tooltip says. Saved by
 * number: keep the order. */
enum class BrushGrainMode { Normal, Multiply, Subtract, Compare, Outline, Overlay, ColorDodge, ColorBurn, HardMix, Height };
inline constexpr int BRUSH_GRAIN_MODE_COUNT = 10;

/* Which colour the hue, saturation and value changes move: the line's, its sub colour (or Layer Color's), or both. Main
 * moves both with Layer Color on, as the panel's shifts do; MainAlone never moves the second. Saved by number: keep the
 * order. */
enum class BrushColorTarget { Main, Sub, Both, MainAlone };

/* Where two colours are mixed (BrushSettings::mix_space): in RGB, or as the eye's cones see them (brush_mix). */
enum class BrushMixSpace { RGB, Cone };

/* The order a tip of several images uses them in: in turn, back and forth, in turn and holding the last, at random,
 * the list's (BrushSettings::tip_list), or each only once, in turn (EachOnce) or in an order of the line's own
 * (EachOnceRandom), the line laying nothing after them. OnceHoldLast is an older name of HoldLast, read as it. */
enum class BrushTipOrder { InTurn, BackAndForth, HoldLast, Random, OnceHoldLast, List, EachOnce, EachOnceRandom };
/* A colour tip's Tip Colour: its own colours (Own), the line's colour in its shape (Replace), its colours times the
 * line's, its shading kept (Multiply), or its colours screened with the line's (Screen: its black parts in the line's
 * colour, its white parts white, as a grey picture brush paints the main colour in its dark parts and white in its
 * light ones). A grey tip read as Ink always takes the line's colour. */
enum class BrushTipColor { Own, Replace, Multiply, Screen };
inline constexpr int BRUSH_TIP_COLOR_COUNT = 4;
/* How a tip's pictures are read (BrushSettings::tip_image_mode): Auto, a picture with colour in it in its own colours
 * (Tip Color) and a grey one as Ink; Ink, its dark parts cover in the line's colour, its white and see-through parts
 * don't; Color, the picture as it is, its white parts drawn too (and Tip Color applies). */
enum class BrushTipImageMode { Auto, Ink, Color };
inline constexpr int BRUSH_TIP_IMAGE_MODE_COUNT = 3;
/* The most Scattering's push can be (of a stamp's width) and its stamps a place. */
inline constexpr float BRUSH_SCATTER_MOST = 1000.0f;
inline constexpr int BRUSH_COUNT_MOST = 1000;
/* Scattering's two ways of spreading stamps (BrushSettings::scatter_mode): each stamp pushed off the line by a share of
 * its width, or Spray, particles of their own size anywhere in the brush's circle. */
enum class BrushScatterMode { Scatter, Spray };
/* How a vector line's stamps follow it when it is animated (BrushSettings::anim_middle): carried on the setup line's
 * stamps; carried with stamps added where gaps open, fading in (Fade In, once Fill In); laid again along the line as
 * shown each frame; carried with each gap drawn into again at the brush's spacing from its end that moved further
 * (Draw Into Gaps, after Along for older files). Saved by these numbers: 2 was Fill In Without Fade, taken out
 * 2026-12-02, and a brush saved with it opens as Fade In. */
enum class BrushAnimStamps { Carried = 0, FadeIn = 1, Along = 3, DrawIntoGaps = 4 };
/* Where Along the Stroke lays an open line's stamps from, and how a new stamp comes in (New Stamps; a Stretched tip's
 * copy, New Copies, may also Grow: its part on the line shown, revealed as the line grows). */
enum class BrushAnimFrom { Start, End, Middle };
enum class BrushAnimEnds { Pop, Fade, Grow };
/* The grain's Placement (BrushSettings::grain_place): fixed to the canvas, carried by each stamp (a Stretched tip's
 * copy), or run along the line, bending with it. */
enum class BrushGrainPlace { Canvas, Stamp, Stretched };
inline constexpr int BRUSH_GRAIN_PLACE_COUNT = 3;
/* A Stretched tip's Length (BrushSettings::stretch_length): its least and most share of the picture's own length. */
inline constexpr float BRUSH_STRETCH_LENGTH_LEAST = 0.01f, BRUSH_STRETCH_LENGTH_MOST = 10.0f;
/* Boil: when a line's stamps take a new look. */
enum class BrushBoil { Off, EveryFrames, OnKeys, WhileMoving };
inline constexpr int BOIL_EVERY_MOST = 8, BOIL_VARIANTS_MOST = 6;
/* Spray's Particle Size measured in pixels (as Drawing Size, its own whatever the brush's size) or as a share of the
 * brush's Drawing Size as set. */
enum class BrushParticleUnit { Pixels, Percent };
/* Which way Spray's particles face before Direction of Particle's angle: as the tip was made, along the line, at the
 * tip's Angle (the whole spray turned), or toward the circle's middle. */
enum class BrushParticleDirection { None, Line, WholeSpray, TowardCenter };
inline constexpr int BRUSH_PARTICLE_DIRECTION_COUNT = 4;
inline constexpr int BRUSH_TIP_ORDER_COUNT = 8;

/* How finely a Traced brush's stamps are painted (BrushSettings::paint_detail): at the canvas's pixels, or at half or a
 * quarter of them and enlarged. Auto picks one by how much painting the line takes (brush_paint_cells in
 * src/gpu/raster_traced.cc): large, densely stamped lines come out softer, their stamps' grain coarser. */
enum class BrushDetail { Full, Auto, Half, Quarter };
inline constexpr int BRUSH_DETAIL_COUNT = 4;

/* How each stamp is mirrored on one axis: never, always, at random, or every other stamp. */
enum class BrushFlip { Off, Always, Random, Alternate };

/* How a start or end taper's length is set: in line widths (TAPER_WIDTHS of them at most, as ours always were), as a
 * length in document units, or as a share of the line's length. */
/* Fade is no longer a way of giving the tapers: only brushes saved with it read it, as Fade Out
 * (brush_fade_from_kind). */
enum class BrushTaperKind { Widths, Length, Share, Fade };

/* How a brush layer's coverage combines with the layers' below it (brush_dual_combine), each mode as its tooltip
 * says. Saved by number: keep the order. */
enum class BrushDualMode {
  Normal, Multiply, Add, Subtract, Darken, Lighten, Screen, Overlay, ColorDodge, ColorBurn, LinearBurn, HardMix, Height
};
inline constexpr int BRUSH_DUAL_MODE_COUNT = 13;

/* A brush layer's part in the brush (BrushSettings::layer_affects): its coverage combines with the layers below it
 * (Shape, the dual tip's), its colour too (Both), or only its colour, as much as it lays (Colour). */
enum class BrushLayerAffects { Shape, Both, Colour };
inline constexpr int BRUSH_LAYER_AFFECTS_COUNT = 3;
/* Where a brush layer's stamps took their colour (BrushSettings::layer_color_from): the line's, or the sub colour.
 * Older brushes' only: Layer Color took its place (brush_sub_to_layer_colors). */
enum class BrushLayerColorFrom { Line, Sub };
/* How a brush layer's Layer Color is laid on the drawing colour before it is mixed in by its strength (its stamps'
 * colour: Normal the layer colour itself; Hue, Saturation and Color keep the drawing colour's brightness). */
enum class BrushLayerColorBlend { Normal, Multiply, Screen, Overlay, Hue, Saturation, Color };
inline constexpr int BRUSH_LAYER_COLOR_BLEND_COUNT = 7;
/* Brush Layers: the brush itself (the base) and up to three more above it. */
inline constexpr int BRUSH_LAYERS_MOST = 4;
/* A brush layer's size at most, as a share of the brush's (Scale With Brush Size): room for a small brush broken up by a
 * wide second tip. */
inline constexpr float BRUSH_LAYER_SCALE_MOST = 25.0f;

struct BrushSettings;
/* Brush Layers above the brush itself (the base), bottom first: each a tip laid along the same line with settings of
 * its own (its own spacing, size, dynamics, grain and stream), combined with the layers below it by its own
 * dual_mode, layer_affects, layer_color_from, layer_opacity and layer_hidden. Empty: the base alone (a dual tip was the
 * first of these). Their own layers are never used. */
struct BrushDual {
  std::vector<BrushSettings> tip;
  bool operator==(const BrushDual &other) const;
};

struct BrushSettings {
  /* The brush's name in the asset library. Empty: a plain, solid line. */
  std::string name;
  /* Turn each dab to follow the line ("Tangent"); off, dabs stay upright. */
  bool align = false;
  /* Random turn of each dab, radians (2 pi: any angle). */
  float jitter = 0.0f;
  /* Distance between dabs, as a fraction of the line width. */
  float spacing = 0.25f;
  /* A slow, smooth turn of the dabs along the line, radians. */
  float angle_drift = 0.0f;
  /* Multi-brushes: pick the next image at random rather than in turn. */
  bool random_order = true;
  /* Dabs don't build up where they overlap: the line's alpha is the strongest dab's (Light Glaze: what older brushes
   * saved before Rendering; brush_rendering). */
  bool merged_alpha = false;
  /* Rendering (BrushRendering), and each stamp's strength, 0-1 (Flow). */
  int rendering = 0;
  float flow = 1.0f;
  /* The line's width wavers by up to this fraction, in waves about size_variation_scale of
   * the frame height long. */
  float size_variation_amp = 0.0f;
  float size_variation_scale = 0.3f;
  /* Tip Colour (BrushTipColor): how a colour tip's own colours and the line's come together. */
  int tip_color = 0;
  /* Image Mode (BrushTipImageMode): how the tip's pictures are read, as ink or as colour. Saved as "tipImageMode". */
  int tip_image_mode = 0;
  /* Random change of each dab's hue, saturation and value (fractions). */
  float hue_drift = 0.0f;
  float sat_drift = 0.0f;
  float val_drift = 0.0f;

  /* The preset these settings were loaded from or saved as ("" for none): the one the UI names first
   * when several match, and the card it brings into view after saving. Not part of what a preset
   * holds. */
  std::string preset;

  /* Brush Tip Shape: each stamp turned by tip_angle (radians), squashed across to `roundness` (1: as drawn;
   * above 1, up to BRUSH_ROUNDNESS_MOST, stretched along instead), mirrored. `falloff` (BrushFalloff) is the tip's
   * Hardness, any tip's: how each stamp fades out to its edge. */
  float tip_angle = 0.0f;
  float roundness = 1.0f;
  bool flip_x = false;
  bool flip_y = false;
  int falloff = 0;
  /* The Custom falloff: how strong a stamp is (y, 0-1) against how far from its middle (x: 0 there, 1 at its edge),
   * Bezier points from x 0 to x 1 as the Path Timing graph's, the stamp shown with it mirrored. Each brush keeps its
   * own; empty draws as Smooth. */
  TimingCurve falloff_curve;

  /* The settings' sections, each on or off; one switched off keeps its values but doesn't apply.
   * Shape Dynamics holds align, jitter, angle drift and the size variation too (brush_aligned, brush_jitter); Color
   * Dynamics the hue, saturation and value drift and the opacity jitter. */
  bool shape_dynamics = true;
  bool scattering = true;
  bool color_dynamics = true;

  /* Shape Dynamics: each stamp's size random, down to 1 - size_jitter (never under size_min, a
   * fraction); the size growing over the first size_fade_in stamps and shrinking over the last
   * size_fade_out (0: no fade); each stamp's roundness random down to 1 - roundness_jitter. */
  float size_jitter = 0.0f;
  float size_min = 0.0f;
  int size_fade_in = 0;
  int size_fade_out = 0;
  float roundness_jitter = 0.0f;

  /* Scattering (brush_scatters): `count` stamps at each place, randomly fewer by count_jitter, each pushed off the line
   * by up to `scatter` of its own width (across the line, or anywhere in a disc with scatter_both), placed out from the
   * middle by `spray_bias` (-1: at the edge, 0 evenly, 1 toward the middle) or at the brush's Fixed Places. Each is a
   * stamp of the brush's size: the Size's dynamics but its random input change the push with it, its random input each
   * stamp's own. Scatter's and Count's own dynamics change those alone. */
  float scatter = 0.0f;
  bool scatter_both = false;
  int count = 1;
  float count_jitter = 0.0f;

  /* Each stamp's opacity random, down to 1 - opacity_jitter (Color Dynamics' Opacity Jitter); fading in over the first
   * opacity_fade_in stamps and out over the last opacity_fade_out (the Fitted engine's, kept only for old files). */
  float opacity_jitter = 0.0f;
  int opacity_fade_in = 0;
  int opacity_fade_out = 0;

  /* Drawing: how the Draw tool makes a line with this brush (what InkSettings, data/ink_stroke.hh, takes from
   * it: ink_settings_from_brush). The line keeps what they made of it (its points' widths, opacity and stamp
   * turns), so a shape's copy of them is only what it was drawn with.
   *
   * Stabilization (0-1, InkSettings::stabilization), and whether pressure sets the width, the curve's two handles,
   * the thinnest it gets (a fraction of the width, also for speed and tilt); whether it sets opacity too and the
   * faintest it gets. */
  float draw_stabilization = 0.25f;
  bool draw_pressure = true;
  float draw_curve_ax = 1.0f / 3.0f;
  float draw_curve_ay = 1.0f / 3.0f;
  float draw_curve_bx = 2.0f / 3.0f;
  float draw_curve_by = 2.0f / 3.0f;
  float draw_min_size = 0.15f;
  bool draw_opacity_pressure = false;
  float draw_min_opacity = 0.1f;
  /* How much a lighter touch lowers each stamp's flow (0-1: the line builds up softer, as with less paint), and how
   * much it lets the grain and the tip's soft edges bleed into the line (its fainter parts left out), each by the
   * points' MeshPoint::pressure when the line is drawn. */
  float draw_flow_pressure = 0.0f;
  float draw_bleed_pressure = 0.0f;
  /* How much pen speed thins and fades the line, and how much leaning the pen widens and fades it (0-1). */
  /* Speed (-1 to 1): above 0 drawing fast thins or fades the line, below 0 drawing slowly does. */
  float draw_speed_size = 0.0f;
  float draw_speed_opacity = 0.0f;
  float draw_tilt_size = 0.0f;
  float draw_tilt_opacity = 0.0f;
  /* Follow Pen Direction: the stamps turn the way the pen leans, by `draw_pen_amount` (0-1) of it, plus
   * `draw_pen_offset` degrees. */
  bool draw_follow_pen = false;
  float draw_pen_amount = 1.0f;
  float draw_pen_offset = 0.0f;
  /* A flat nib at this many degrees, a line along its edge losing `draw_nib_direction` of its width. */
  float draw_nib_angle = 30.0f;
  float draw_nib_direction = 0.0f;
  /* Start and End Taper (InkSettings::taper_start and taper_end), 0-1 of TAPER_WIDTHS of the brush's size, and the
   * opacity's own (InkSettings::opacity_taper_start and opacity_taper_end); Same Start and End (taper_same). */
  float draw_start_taper = 0.0f;
  float draw_end_taper = 0.0f;
  float draw_start_opacity_taper = 0.0f;
  float draw_end_opacity_taper = 0.0f;
  bool draw_taper_same = false;
  /* Tapers by time, 0-1 of TAPER_SECONDS (InkSettings::taper_time). */
  bool draw_taper_time = false;
  /* Each size taper's shape and its Custom curve (InkSettings::taper_start_shape and the rest). */
  int draw_start_taper_shape = 4;
  int draw_end_taper_shape = 4;
  TimingCurve draw_start_taper_curve;
  TimingCurve draw_end_taper_curve;
  /* The brush's own line width, in document units, and opacity: picking the brush puts them on the Draw tool, and
   * changing the tool's width or opacity changes them (0: a brush saved before it had a width of its own, which
   * takes the tool's as it is). */
  float draw_size = 0.0f;
  float draw_opacity = 1.0f;

  /* Grain: a picture (assets/grains.hh, by name) the stamps are printed through, as paper's tooth: Fixed to the
   * drawing, or Rolling along the line with them. Its tile is `grain_scale` of the frame's height across (with
   * `grain_follow_size`, of the line's width as its Size sets it, before pressure or tapers thin it), turned
   * `grain_rotation` radians; `grain_depth` how much it shows (0-1; its dynamics' Pressure is what fills it in with the
   * pen, `grain_pressure` only read from older brushes into it, brush_from_fitted); `grain_contrast` (-1 to 1) and `grain_invert` change the
   * picture; with `grain_offset` each line starts at its own place in it. */
  bool grain = false;
  std::string grain_name;
  bool grain_rolling = false;
  float grain_scale = 0.1f;
  bool grain_follow_size = false;
  float grain_rotation = 0.0f;
  float grain_depth = 1.0f;
  float grain_pressure = 0.0f;
  float grain_contrast = 0.0f;
  bool grain_invert = false;
  bool grain_offset = true;

  /* Raster Layers: how the brush paints where there is paint to work on: Paint (0), just its own colour; Smudge (1),
   * each stamp taking up the colour under it (the layer's, seen through the line's own paint so far) and mixing it
   * with its own; Blend (2), each stamp blurring what is under it and mixing that with its own; or Carry (3), as Smudge,
   * but laying what it carries over what is there whole and opaque. `raster_strength`
   * is how much of what it takes up it lays down (1 less its own paint's share), `raster_pull` how far what it took
   * up is carried along the line, `raster_wetness` how much it needs paint under it to lay any down (1 less its
   * paint's density). Blend's blur is `raster_blur` of the line's radius (with `raster_blur_follows`, a share
   * of each stamp's own size, as its tooltip says), and `raster_blur_smooth` soft rather than even. How much less it
   * takes up where the pen pressed lightly is the Pickup dynamics' Pressure. `raster_all_layers`: on a raster layer it takes colours up from what every shown layer shows (raster_stroke_sample), not just its own. */
  int raster_mode = 0;
  float raster_strength = 0.6f;
  float raster_pull = 0.4f;
  float raster_wetness = 0.25f;
  bool raster_all_layers = false;
  float raster_blur = 0.5f;
  bool raster_blur_follows = false;
  bool raster_blur_smooth = false;
  /* Water Edge (raster layers): paint gathering at the line's edges as it dries, darker there (water_edge_of and
   * water_edge_tile in raster_traced.cc). `water_edge_size` is how far in from the edge it gathers, a share of the
   * line's radius; `water_edge_opacity` how much is added there, most at the edge and evenly less inward, whatever the
   * line's own opacity; `water_edge_darkness` how much brightness it loses; `water_edge_blur` how softly it blurs (a
   * share of the radius); with `water_edge_on_lift` only once the pen lifts. Smooth (`water_edge_smooth`, Soft Pool)
   * instead pools the paint wherever the line is more opaque than round it, by `water_edge_strength`, brighter by
   * `water_edge_vividness`. With `water_edge_pixels` the size and blur are `water_edge_size_px` and
   * `water_edge_blur_px`, in the painted picture's pixels whatever the brush's size. With `water_edge_vector` off only
   * raster layers get it: a vector line is laid without. */
  bool water_edge = false;
  bool water_edge_pixels = false;
  float water_edge_size_px = 4.0f;
  float water_edge_blur_px = 0.0f;
  float water_edge_size = 0.25f;
  float water_edge_opacity = 0.1f;
  float water_edge_darkness = 0.0f;
  float water_edge_blur = 0.0f;
  bool water_edge_on_lift = false;
  bool water_edge_vector = true;
  bool water_edge_smooth = false;
  float water_edge_strength = 1.0f;
  float water_edge_vividness = 0.0f;
  /* Stay Inside Line Art: the line paints only inside the area the Line Art layers' lines close around where it starts
   * (Layer::line_art; gpu/line_art.hh). */
  bool stay_inside_line_art = false;

  /* Animation: how a vector line's stamps follow it as it moves. Its Method (BrushAnimStamps): Carried stays on the
   * setup line's stamps, Follow Points (0-1) of each where its point takes it and the rest where spreading them evenly
   * over the length shown puts it; Along the Stroke lays them again each frame from the line's Start, End or Middle
   * (`anim_from`); Draw Into Gaps draws into each gap again from its end that moved further. The whole line, tips
   * and all, goes one way. A new stamp, Along's or Draw Into Gaps', pops or fades in over one spacing (`anim_ends`,
   * New Stamps: BrushAnimEnds). */
  int anim_middle = 1;
  float anim_follow = 1.0f;
  int anim_from = 0;
  int anim_ends = 0;
  /* Boil (BrushBoil): on each step a share (`boil_amount`, 0-1) of the stamps take a new look and move by up to
   * `boil_shift` of their spacing, a step every `boil_every` frames, at each key, or every `boil_every` frames only while
   * the line moves; `boil_variants` steps over and over (0: never the same), `boil_seed` another set of them. */
  int boil_mode = 0;
  int boil_every = 2;
  int boil_variants = 0;
  float boil_amount = 1.0f;
  float boil_shift = 0.15f;
  int boil_seed = 0;

  /* Anti-aliasing: how many pixels a Traced line's stamp edge fades over (0 to BRUSH_EDGE_MOST), centred on the
   * stamp's edge so the line is as wide as it is set whatever the fade; 0 hard (each pixel in or out by its middle).
   * An image tip may be read from a smaller copy of its picture (brush_edge_tip_read). Saved as "antiAliasPx";
   * brushes saved before it kept a level, "antiAlias" (brush_edge_from_level); engine 4 had 1 as its default. */
  float anti_alias = 1.6f;
  /* Minimum Width: how thin a Traced line's stamps under a pixel may get, in pixels across (0 to
   * BRUSH_MIN_WIDTH_MOST). With soft edges or a soft tip such a stamp is drawn a pixel's radius round, the opacity it
   * builds up to cut to its own width but no further than this one's; a hard one is drawn no narrower than this. 0: thin lines and taper tips
   * fade (or break up) as they are. Saved as "minWidthPx"; a brush saved with At Least 1 Pixel ("atLeastOnePixel")
   * opens at BRUSH_MIN_WIDTH_ONE_PIXEL. */
  float min_width = 0.0f;
  /* Edge Inside: a Round tip with Anti-aliasing draws its fading edge inside its size rather than centred on it (a soft
   * one without it lies half a pixel right and down, stamp_place), its stamps a pixel or more apart and each laid over the last (brush_edge_inside; a spray's particles too). Off: the
   * edge centred on its size, and stamps as close as a quarter of a pixel.
   * Saved as "edgeInside". */
  bool edge_inside = false;
  /* Thickness (Roundness times its dynamics) past 1 stretches the same side of the tip it squashes under 1, its height,
   * so a tip moved through 1 by the pen's lean grows on one side all the way. Off: past 1 it stretches the tip's width.
   * Saved as "thicknessOneSide". */
  bool thick_one_side = false;
  /* The size a Traced brush was given, as a share of the size it draws (`given_size`: a soft round tip is drawn grown
   * past it): its spacing and a spray's disc are measured from it. The spacing is narrowed by each stamp's own
   * thickness where squashed (`spacing_thin`), and its flow follows the spacing (`flow_by_spacing`: stamps laid
   * close together each lay less), each stamp's own. */
  float given_size = 1.0f;
  bool spacing_thin = false;
  bool flow_by_spacing = false;
  /* How finely its stamps are painted (BrushDetail). Saved as "paintDetail". */
  int paint_detail = 0;
  /* Stretched (saved as "ribbon"; Stamped when off): a Traced line with a picture tip lays it along the line as one
   * unbroken strip, a slice every 4 pixels, each slice's far edge where the next starts so the picture bends round a
   * curve; a copy of the whole picture once every `stretch_length` of its own length (its size times its thickness and
   * shape) and then the next in the tip's order; the tip's turn, to the nearest right angle, says which way up the
   * picture runs along the line. With `stretch_fit` (Fit to Line) the copies are made a little longer or shorter so the
   * line holds a whole number of them. With `stretch_along` (Thickness Along the Line) the Thickness and its inputs
   * make the copies shorter or longer instead of the strip narrower or wider. Stretched wins over Scattering. */
  bool ribbon = false;
  float stretch_length = 1.0f;
  bool stretch_fit = false;
  bool stretch_along = false;
  /* Post Correction (0 off, 2-100): once the pen lifts, a Traced line's wobble is taken out, more for a higher amount
   * (raster_traced.cc's post_correct); By View measures it in screen pixels, so it looks the same at any zoom; By
   * Speed corrects slow parts of the line less. */
  int post_correction = 0;
  bool post_correction_by_view = true;
  bool post_correction_by_speed = false;
  /* A Traced line's stabilizer (data/traced_stabilizer.hh): Stabilization, the most pen samples averaged (0-100; 0
   * or 1 none); Settle (0-100), how long the average starts and how slowly a pen's pressure may fall; By Speed
   * (StabilizeBySpeed); and Sharpen Corners, a sharp turn of the pen kept as a corner rather than rounded. A Fitted
   * line has draw_stabilization instead. */
  int stabilize_window = 0;
  int stabilize_settle = 0;
  /* The Wobble Filter (0-100, 0 off) and its Expression: how much of the hand's larger movement it keeps
   * (data/wobble_filter.hh). It goes before the stabilizer. */
  int wobble_filter = 0;
  int wobble_expression = 50;
  int stabilize_by_speed = 0;
  bool sharpen_corners = false;
  /* Dynamics: what moves each setting as the line is drawn. A Fitted brush's Size, Opacity and Flow by pressure, speed,
   * tilt, random and taper are its Drawing and Shape Dynamics settings above, shown here (brush_dynamics_from_drawing
   * keeps them so); everything else here is the brush's own. */
  BrushDynamicsSet dynamics = brush_dynamics_new();
  /* Blend Mode (BrushBlend): how the finished line is laid on what is under it. */
  int blend = 0;
  /* Sub Colour: how far each stamp's colour goes from the line's colour toward its sub colour (Style::sub), 0-1, before
   * its dynamics. A grey tip mixes the two by its own grey too. */
  float sub_color = 0.0f;
  /* Where the Sub Colour and Raster Layers' Smudge and Blend mix their colours (BrushMixSpace), and in cone space how
   * far toward light the colours are taken first (0-1, Pigment Light: brush_mix). */
  int mix_space = 0;
  float mix_light = 0.0f;
  /* The grain's mode (BrushGrainMode), its Brightness (-1 to 1, with grain_contrast), Emphasize (Boost Contrast),
   * and whether it is printed through each stamp rather than the whole line once. */
  int grain_mode = 0;
  float grain_brightness = 0.0f;
  bool grain_emphasize = false;
  bool grain_each_stamp = false;
  /* The grain's Placement (BrushGrainPlace): Canvas, or carried by each stamp or along the line (both printed through
   * each stamp, whatever Apply Per says: the canvas no longer knows where along the line a pixel was laid); a Stretched
   * grain on a Stretched tip with `grain_match` (Match Picture) repeats a whole number of times in each copy. */
  int grain_place = 0;
  bool grain_match = false;
  /* The colour changes (hue_drift, sat_drift and val_drift, moved by their dynamics) act on this colour
   * (BrushColorTarget), once for the whole line with color_per_line. */
  int color_target = 0;
  bool color_per_line = false;
  /* Every Line's colour changes, on top of the stamps' own: the line's hue (1 half a turn, up to 2), saturation and
   * brightness changed by up to this much either way, and up to this share of the second colour mixed in, one number
   * each for the whole line (line_colors_of in raster_traced.cc). Nothing with color_per_line. */
  float line_hue_drift = 0.0f;
  float line_sat_drift = 0.0f;
  float line_val_drift = 0.0f;
  float line_layer_color = 0.0f;
  /* Continuous Spraying, on raster layers: every report from the pen lays a stamp at least, whatever the spacing, so a
   * pen held still keeps painting (traced_stamps_on). */
  bool continuous_spray = false;
  /* The order a tip's images are used in (BrushTipOrder; random_order is Random's), and for List the images' numbers
   * (from 1) in turn, separated by spaces. Each axis's flip (BrushFlip; flip_x and flip_y are Always). */
  int tip_order = int(BrushTipOrder::Random);
  std::string tip_list;
  int flip_x_mode = 0;
  int flip_y_mode = 0;
  /* Scattering's Bias (see scatter above). */
  float spray_bias = 0.0f;
  /* Fixed Places: the scattered stamps laid at these places instead of at random, "x,y;x,y" in the scatter's reach from
   * the middle, turned with the stamp (brush_spray_places in gpu/brush_dynamics.hh); a list from an imported brush. */
  bool spray_fixed = false;
  std::string spray_places;
  /* Scattering's Mode (BrushScatterMode). In Spray, `count` particles (Particle Density) land in the brush's circle,
   * its width the brush's size there (the Size's dynamics and tapers narrowing only the circle), out from its middle by
   * spray_bias (Spray Deviation); each `particle_size` wide (particle_unit Pixels: in the units of draw_size; Percent:
   * a share of the brush's size as set), moved by the Particle Size's own dynamics alone, facing by particle_direction
   * and turned `particle_angle` more (with particle_angle_random each a random share of it, from particle_angle_min).
   * Its places come `spacing` of a particle's width apart (never under a pixel), each with at least one particle. */
  int scatter_mode = 0;
  float particle_size = 0.01f;
  int particle_unit = 0;
  int particle_direction = 0;
  float particle_angle = 0.0f;
  bool particle_angle_random = false;
  float particle_angle_min = 0.0f;
  /* Brush Layers above this one (see BrushDual). As a layer above the base: how it combines with the layers below
   * (BrushDualMode), what it changes (BrushLayerAffects), where its colour comes from (BrushLayerColorFrom), its
   * strength, and whether it is hidden. Its size: with layer_size_scales a share of the brush's line (layer_scale, so
   * it grows and shrinks with the brush), else draw_size in document units whatever the brush's size. layer_scale
   * below 0 is unset (a layer saved without it): the clamp makes it draw_size's share of the brush's. The base's own
   * are unused. */
  BrushDual dual;
  int dual_mode = int(BrushDualMode::Multiply);
  int layer_affects = int(BrushLayerAffects::Shape);
  int layer_color_from = int(BrushLayerColorFrom::Line);
  /* Layer Color, each brush layer's own (the base's too): with it on, its stamps take this colour, laid on the drawing
   * colour by layer_color_blend and mixed in by layer_color_strength (0 the drawing colour, 1 all the blend; times its
   * dynamics, the SubColor one) in Mix Colors In's space. A line keeps its own in its brush (the Draw tool's header
   * Options sets the new lines'); a saved brush's are its defaults. The colour changes move both colours first. */
  bool layer_color_on = false;
  float layer_color_r = 1.0f, layer_color_g = 1.0f, layer_color_b = 1.0f;
  float layer_color_strength = 1.0f;
  int layer_color_blend = int(BrushLayerColorBlend::Normal);
  float layer_opacity = 1.0f;
  bool layer_hidden = false;
  float layer_scale = -1.0f;
  bool layer_size_scales = true;
  /* How the start and end tapers' lengths are set (BrushTaperKind): Widths is draw_start_taper and draw_end_taper;
   * Length these, in document units; Share these, 0-1 of the line's length. With taper_by_speed each taper is no
   * longer than the pen went over the line's first (or last) few samples (raster_traced.cc's TAPER_SPEED_START), so
   * a quick line, its samples far apart, tapers longer than a slow one (the Traced engine). Tapers longer than the line
   * together are shortened to fit it. Starting and Ending switch each end's taper without losing its length, and
   * taper_on both. What the tapers change is each setting's dynamics' Taper input, its min how thin or faint the ends
   * go. */
  int taper_kind = 0;
  float taper_start_length = 0.0f;
  float taper_end_length = 0.0f;
  float taper_start_share = 0.0f;
  float taper_end_share = 0.0f;
  bool taper_by_speed = false;
  bool taper_start_on = true;
  bool taper_end_on = true;
  bool taper_on = true;
  /* Fade Out, apart from the tapers and with them or alone: from the line's start what the tapers
   * change goes from full to its minimum over fade_length (document units), in fade_shape (a taper shape, Custom its
   * fade_curve), and stays at its minimum to the end. */
  bool fade_on = false;
  float fade_length = 0.0f;
  int fade_shape = int(BrushFalloff::Linear);
  TimingCurve fade_curve;
  /* The Distance input: how much of the line it runs over, in widths of the brush, and what it does past that
   * (BrushDistance). The whole brush's: its brush layers go by the base's. */
  float distance_length = 20.0f;
  int distance_mode = 0;
  /* Color Mixing's switch: off, the line is laid as plain paint, its raster_mode (Smudge, Blend, Carry) kept but not used
   * (brush_wet_mode). The Watercolor Edge goes by water_edge alone. */
  bool wet_paint = false;

  bool operator==(const BrushSettings &) const = default;
};

inline bool BrushDual::operator==(const BrushDual &other) const
{
  return tip == other.tip;
}

/* Shape Dynamics' turns, which apply only while its section is on: each stamp turned with the line, and its random
 * turn (radians). */
inline bool brush_aligned(const BrushSettings &b)
{
  return b.shape_dynamics && b.align;
}
/* How a line's stamps follow it when it is animated (Method), the whole line; Without Fade's old number as Fade In. */
inline BrushAnimStamps brush_anim_stamps(const BrushSettings &b)
{
  const int method = std::clamp(b.anim_middle, 0, int(BrushAnimStamps::DrawIntoGaps));
  return method == 2 ? BrushAnimStamps::FadeIn : BrushAnimStamps(method);
}
inline float brush_jitter(const BrushSettings &b)
{
  return b.shape_dynamics ? b.jitter : 0.0f;
}
/* Whether Scattering sprays (its Mode Spray, the section on). */
inline bool brush_sprays(const BrushSettings &b)
{
  return b.scattering && b.scatter_mode == int(BrushScatterMode::Spray);
}
/* Whether the brush scatters its stamps (Scattering on, with a push, more than one stamp a place or Fixed Places; or
 * spraying). */
inline bool brush_scatters(const BrushSettings &b)
{
  return b.scattering && (brush_sprays(b) || b.scatter > 0.0f || b.count > 1 ||
                          (b.spray_fixed && !b.spray_places.empty()));
}
/* How a tip of `is_color` pictures is coloured with `b` (GPU and CPU alike): 0 the line's colour in its shape, 1 its own
 * colours, 2 its colours times the line's, 3 its colours screened with the line's. */
inline int brush_tip_colors(const BrushSettings &b, bool is_color)
{
  if (!is_color) {
    return 0;
  }
  switch (BrushTipColor(b.tip_color)) {
    case BrushTipColor::Replace: return 0;
    case BrushTipColor::Multiply: return 2;
    case BrushTipColor::Screen: return 3;
    default: return 1;
  }
}

/* Tapers saved before were fractions of this many line widths. */
inline constexpr float TAPER_WIDTHS_MAX = 40.0f;

/* Every brush setting: X(type, field, "pythonAndFileKey"). */
#define OANIM_BRUSH_SETTINGS(X) \
  X(std::string, name, "name") \
  X(bool, align, "align") \
  X(float, jitter, "jitter") \
  X(float, spacing, "spacing") \
  X(float, angle_drift, "angleDrift") \
  X(bool, random_order, "randomOrder") \
  X(bool, merged_alpha, "mergedAlpha") \
  X(float, size_variation_amp, "sizeVariationAmp") \
  X(float, size_variation_scale, "sizeVariationScale") \
  X(float, hue_drift, "hueDrift") \
  X(float, sat_drift, "satDrift") \
  X(float, val_drift, "valDrift") \
  X(std::string, preset, "preset") \
  X(float, tip_angle, "tipAngle") \
  X(float, roundness, "roundness") \
  X(bool, flip_x, "flipX") \
  X(bool, flip_y, "flipY") \
\
  X(bool, shape_dynamics, "shapeDynamics") \
  X(bool, scattering, "scattering") \
  X(bool, color_dynamics, "colorDynamics") \
  X(float, size_jitter, "sizeJitter") \
  X(float, size_min, "sizeMin") \
  X(int, size_fade_in, "sizeFadeIn") \
  X(int, size_fade_out, "sizeFadeOut") \
  X(float, roundness_jitter, "roundnessJitter") \
  X(float, scatter, "scatter") \
  X(bool, scatter_both, "scatterBoth") \
  X(int, count, "count") \
  X(float, count_jitter, "countJitter") \
  X(float, opacity_jitter, "opacityJitter") \
  X(int, opacity_fade_in, "opacityFadeIn") \
  X(int, opacity_fade_out, "opacityFadeOut") \
  OANIM_BRUSH_SETTINGS_DRAWING(X)

/* The settings added with the Drawing, Grain and Raster Layers sections and the falloff: files keep only those not at
 * their default. */
#define OANIM_BRUSH_SETTINGS_DRAWING(X) \
  X(int, falloff, "falloff") \
  X(TimingCurve, falloff_curve, "falloffCurve") \
  X(int, rendering, "rendering") \
  X(float, flow, "flow") \
  X(float, draw_stabilization, "drawStabilizationAmount") \
  X(bool, draw_pressure, "drawPressure") \
  X(float, draw_curve_ax, "drawCurveAX") \
  X(float, draw_curve_ay, "drawCurveAY") \
  X(float, draw_curve_bx, "drawCurveBX") \
  X(float, draw_curve_by, "drawCurveBY") \
  X(float, draw_min_size, "drawMinSize") \
  X(bool, draw_opacity_pressure, "drawOpacityPressure") \
  X(float, draw_min_opacity, "drawMinOpacity") \
  X(float, draw_flow_pressure, "drawFlowPressure") \
  X(float, draw_bleed_pressure, "drawBleedPressure") \
  X(float, draw_speed_size, "drawSpeedSize") \
  X(float, draw_speed_opacity, "drawSpeedOpacity") \
  X(float, draw_tilt_size, "drawTiltSize") \
  X(float, draw_tilt_opacity, "drawTiltOpacity") \
  X(bool, draw_follow_pen, "drawFollowPen") \
  X(float, draw_pen_amount, "drawPenAmount") \
  X(float, draw_pen_offset, "drawPenOffset") \
  X(float, draw_nib_angle, "drawNibAngle") \
  X(float, draw_nib_direction, "drawNibDirection") \
  X(float, draw_start_taper, "drawStartTaper") \
  X(float, draw_end_taper, "drawEndTaper") \
  X(float, draw_start_opacity_taper, "drawStartOpacityTaper") \
  X(float, draw_end_opacity_taper, "drawEndOpacityTaper") \
  X(bool, draw_taper_same, "drawTaperSame") \
  X(bool, draw_taper_time, "drawTaperTime") \
  X(int, draw_start_taper_shape, "drawStartTaperShape") \
  X(int, draw_end_taper_shape, "drawEndTaperShape") \
  X(TimingCurve, draw_start_taper_curve, "drawStartTaperCurve") \
  X(TimingCurve, draw_end_taper_curve, "drawEndTaperCurve") \
  X(float, draw_size, "drawSize") \
  X(float, draw_opacity, "drawOpacity") \
  X(bool, grain, "grain") \
  X(std::string, grain_name, "grainName") \
  X(bool, grain_rolling, "grainRolling") \
  X(float, grain_scale, "grainScale") \
  X(bool, grain_follow_size, "grainFollowSize") \
  X(float, grain_rotation, "grainRotation") \
  X(float, grain_depth, "grainDepth") \
  X(float, grain_pressure, "grainPressure") \
  X(float, grain_contrast, "grainContrast") \
  X(bool, grain_invert, "grainInvert") \
  X(bool, grain_offset, "grainOffset") \
  X(float, anti_alias, "antiAliasPx") \
  X(float, min_width, "minWidthPx") \
  X(bool, edge_inside, "edgeInside") \
  X(bool, thick_one_side, "thicknessOneSide") \
  X(float, given_size, "givenSize") \
  X(bool, spacing_thin, "spacingThin") \
  X(bool, flow_by_spacing, "flowBySpacing") \
  X(int, paint_detail, "paintDetail") \
  X(bool, ribbon, "ribbon")   X(float, stretch_length, "stretchLength")   X(bool, stretch_fit, "stretchFit") \
  X(bool, stretch_along, "stretchAlong") \
  X(int, post_correction, "postCorrection") \
  X(bool, post_correction_by_view, "postCorrectionByView") \
  X(bool, post_correction_by_speed, "postCorrectionBySpeed") \
  X(int, stabilize_window, "stabilizeWindow") \
  X(int, stabilize_settle, "stabilizeSettle") \
  X(int, wobble_filter, "wobbleFilter") \
  X(int, wobble_expression, "wobbleExpression") \
  X(int, stabilize_by_speed, "stabilizeBySpeed") \
  X(bool, sharpen_corners, "sharpenCorners") \
  X(BrushDynamicsSet, dynamics, "dynamics") \
  X(int, blend, "blend") \
  X(float, sub_color, "subColor") \
  X(int, mix_space, "mixSpace") \
  X(float, mix_light, "mixLight") \
  X(int, grain_mode, "grainMode") \
  X(float, grain_brightness, "grainBrightness") \
  X(bool, grain_emphasize, "grainEmphasize") \
  X(bool, grain_each_stamp, "grainEachStamp")   X(int, grain_place, "grainPlace")   X(bool, grain_match, "grainMatchPicture") \
  X(int, color_target, "colorTarget") \
  X(bool, color_per_line, "colorPerLine") \
  X(float, line_hue_drift, "lineHueDrift") \
  X(float, line_sat_drift, "lineSatDrift") \
  X(float, line_val_drift, "lineValDrift") \
  X(float, line_layer_color, "lineLayerColor") \
  X(bool, continuous_spray, "continuousSpray") \
  X(int, tip_order, "tipOrder") \
  X(std::string, tip_list, "tipList") \
  X(int, flip_x_mode, "flipXMode") \
  X(int, flip_y_mode, "flipYMode") \
  X(int, tip_color, "tipColor") \
  X(int, tip_image_mode, "tipImageMode") \
  X(float, spray_bias, "sprayBias") \
  X(bool, spray_fixed, "sprayFixed") \
  X(std::string, spray_places, "sprayPlaces")   X(int, scatter_mode, "scatterMode")   X(float, particle_size, "particleSize")   X(int, particle_unit, "particleUnit")   X(int, particle_direction, "particleDirection")   X(float, particle_angle, "particleAngle")   X(bool, particle_angle_random, "particleAngleRandom")   X(float, particle_angle_min, "particleAngleMin") \
  X(BrushDual, dual, "dual") \
  X(int, dual_mode, "dualMode") \
  X(int, layer_affects, "layerAffects") \
  X(int, layer_color_from, "layerColorFrom") \
  X(bool, layer_color_on, "layerColorOn") \
  X(float, layer_color_r, "layerColorR") \
  X(float, layer_color_g, "layerColorG") \
  X(float, layer_color_b, "layerColorB") \
  X(float, layer_color_strength, "layerColorStrength") \
  X(int, layer_color_blend, "layerColorBlend") \
  X(float, layer_opacity, "layerOpacity") \
  X(bool, layer_hidden, "layerHidden") \
  X(float, layer_scale, "layerScale") \
  X(bool, layer_size_scales, "layerSizeScales") \
  X(int, taper_kind, "taperKind") \
  X(float, taper_start_length, "taperStartLength") \
  X(float, taper_end_length, "taperEndLength") \
  X(float, taper_start_share, "taperStartShare") \
  X(float, taper_end_share, "taperEndShare") \
  X(bool, taper_by_speed, "taperBySpeed") \
  X(bool, taper_start_on, "taperStartOn") \
  X(bool, taper_end_on, "taperEndOn") \
  X(bool, taper_on, "taperOn") \
  X(bool, fade_on, "fadeOn") \
  X(float, fade_length, "fadeLength") \
  X(int, fade_shape, "fadeShape") \
  X(TimingCurve, fade_curve, "fadeCurve") \
  X(float, distance_length, "distanceLength") \
  X(int, distance_mode, "distanceMode") \
  X(bool, wet_paint, "wetPaint") \
  X(int, raster_mode, "rasterMode") \
  X(float, raster_strength, "rasterStrength") \
  X(float, raster_pull, "rasterPull") \
  X(float, raster_wetness, "rasterWetness") \
  X(bool, raster_all_layers, "rasterAllLayers") \
  X(float, raster_blur, "rasterBlur") \
  X(bool, raster_blur_follows, "rasterBlurFollows") \
  X(bool, raster_blur_smooth, "rasterBlurSmooth") \
  X(bool, water_edge, "waterEdge") \
  X(float, water_edge_size, "waterEdgeSize") \
  X(bool, water_edge_pixels, "waterEdgePixels") \
  X(float, water_edge_size_px, "waterEdgeSizePx") \
  X(float, water_edge_blur_px, "waterEdgeBlurPx") \
  X(float, water_edge_opacity, "waterEdgeOpacity") \
  X(float, water_edge_darkness, "waterEdgeDarkness") \
  X(float, water_edge_blur, "waterEdgeBlur") \
  X(bool, water_edge_on_lift, "waterEdgeOnLift") \
  X(bool, water_edge_vector, "waterEdgeVector") \
  X(bool, water_edge_smooth, "waterEdgeSmooth") \
  X(float, water_edge_strength, "waterEdgeStrength") \
  X(float, water_edge_vividness, "waterEdgeVividness") \
  X(bool, stay_inside_line_art, "stayInsideLineArt") \
  X(int, anim_middle, "animMiddle") \
  X(float, anim_follow, "animFollow") \
  X(int, anim_from, "animFrom") \
  X(int, anim_ends, "animEnds") \
  X(int, boil_mode, "boilMode") \
  X(int, boil_every, "boilEvery") \
  X(int, boil_variants, "boilVariants") \
  X(float, boil_amount, "boilAmount") \
  X(float, boil_shift, "boilShift") \
  X(int, boil_seed, "boilSeed")

/* A Custom falloff curve as a file or a script may give it, kept usable: two points or more, all finite, going left to
 * right from x 0 to x 1, every point's strength within 0-1. One that isn't goes (empty, drawn as Smooth). */
inline void brush_falloff_curve_clamp(TimingCurve &curve)
{
  bool ok = curve.points.size() >= 2;
  for (size_t i = 0; ok && i < curve.points.size(); i++) {
    TimingPoint &p = curve.points[i];
    for (const float v : {p.co.x, p.co.y, p.in.x, p.in.y, p.out.x, p.out.y}) {
      ok = ok && std::isfinite(v);
    }
    ok = ok && (i == 0 || p.co.x > curve.points[i - 1].co.x);
    p.co.y = std::clamp(p.co.y, 0.0f, 1.0f);
  }
  ok = ok && std::abs(curve.points.front().co.x) < 1e-4f && std::abs(curve.points.back().co.x - 1.0f) < 1e-4f;
  if (!ok) {
    curve.points.clear();
    return;
  }
  curve.points.front().co.x = 0.0f;
  curve.points.back().co.x = 1.0f;
}

/* A taper's shape kept to those a taper takes (BrushFalloff Smooth to Linear, Custom or Sine): any other the eased one,
 * Inverse Square. */
inline int taper_shape_clamp(int shape)
{
  return shape >= int(BrushFalloff::Smooth) && shape <= int(BrushFalloff::Linear) ? shape :
         shape == int(BrushFalloff::Custom) || shape == int(BrushFalloff::Sine) ? shape :
                                                                                 int(BrushFalloff::InverseSquare);
}

/* A taper's width (0-1) at `f` of its way from its tip (0) to the line's width (1): Hardness's shape `shape` read from
 * the stamp's edge in, or Custom's own `curve` (tip at x 0, full at x 1; empty: Inverse Square). */
float taper_shape_at(int shape, const TimingCurve &curve, float f);

/* A brush saved with a Hardness amount (1 hard, 0 soft) before it was a falloff: 1 Constant, 0 Smooth, between them a
 * Custom curve solid out to `hardness` of the way and easing out from there to the edge, as it drew. */
inline void brush_falloff_from_hardness(BrushSettings &b, float hardness)
{
  hardness = std::isfinite(hardness) ? std::clamp(hardness, 0.0f, 1.0f) : 1.0f;
  b.falloff_curve.points.clear();
  if (hardness >= 0.999f) {
    b.falloff = int(BrushFalloff::Constant);
    return;
  }
  if (hardness <= 0.001f) {
    b.falloff = int(BrushFalloff::Smooth);
    return;
  }
  /* Smoothstep from `hardness` to the edge: exactly a Bezier with level handles a third of the way. */
  b.falloff = int(BrushFalloff::Custom);
  TimingPoint middle, solid, edge;
  middle.co = {0.0f, 1.0f};
  middle.out = {hardness / 3.0f, 0.0f};
  solid.co = {hardness, 1.0f};
  solid.in = {-hardness / 3.0f, 0.0f};
  solid.out = {(1.0f - hardness) / 3.0f, 0.0f};
  edge.co = {1.0f, 0.0f};
  edge.in = {-(1.0f - hardness) / 3.0f, 0.0f};
  b.falloff_curve.points = {middle, solid, edge};
}

/* An older brush's Sub Colour as Layer Color: Sub Color Mix the base's strength (and any layer's own), a layer whose
 * Color From was Sub all of it, toward `sub` (the line's sub colour; white, its default, for a saved brush). True when
 * anything was taken over. */
inline bool brush_sub_to_layer_colors(BrushSettings &b, const Color &sub)
{
  bool taken = false;
  const auto take = [&](BrushSettings &layer, float strength) {
    layer.layer_color_on = true;
    layer.layer_color_r = sub.r;
    layer.layer_color_g = sub.g;
    layer.layer_color_b = sub.b;
    layer.layer_color_strength = strength;
    layer.layer_color_blend = int(BrushLayerColorBlend::Normal);
    layer.sub_color = 0.0f;
    layer.layer_color_from = int(BrushLayerColorFrom::Line);
    taken = true;
  };
  if (!b.layer_color_on && b.sub_color > 0.0f) {
    take(b, b.sub_color);
  }
  for (BrushSettings &tip : b.dual.tip) {
    if (tip.layer_color_on) {
      continue;
    }
    if (tip.layer_color_from == int(BrushLayerColorFrom::Sub)) {
      /* Its stamps were the sub colour, and its own mix went from it toward it. */
      take(tip, 1.0f);
    }
    else if (tip.sub_color > 0.0f) {
      take(tip, tip.sub_color);
    }
  }
  return taken;
}

/* Layer Color's settings (on, colour, strength, blend) of one brush layer, copied. */
inline void brush_layer_color_copy(const BrushSettings &from, BrushSettings &to)
{
  to.layer_color_on = from.layer_color_on;
  to.layer_color_r = from.layer_color_r;
  to.layer_color_g = from.layer_color_g;
  to.layer_color_b = from.layer_color_b;
  to.layer_color_strength = from.layer_color_strength;
  to.layer_color_blend = from.layer_color_blend;
}
/* Every brush layer's Layer Color from `from` (the base's and each layer's above it by place; a layer `from` hasn't
 * takes the defaults): Options' and Properties' Reset, back to a brush's own. */
inline void brush_layer_colors_copy(const BrushSettings &from, BrushSettings &to)
{
  static const BrushSettings plain;
  brush_layer_color_copy(from, to);
  for (size_t i = 0; i < to.dual.tip.size(); i++) {
    brush_layer_color_copy(i < from.dual.tip.size() ? from.dual.tip[i] : plain, to.dual.tip[i]);
  }
}
/* Only the colours of the layers with Layer Color on, from `from`'s same layers (Brush Options' Reset: the switches,
 * strengths and blends are the brush's own, set in Brush Settings). */
inline void brush_layer_color_rgbs_copy(const BrushSettings &from, BrushSettings &to)
{
  const auto one = [](const BrushSettings &f, BrushSettings &t) {
    if (t.layer_color_on) {
      t.layer_color_r = f.layer_color_r;
      t.layer_color_g = f.layer_color_g;
      t.layer_color_b = f.layer_color_b;
    }
  };
  static const BrushSettings plain;
  one(from, to);
  for (size_t i = 0; i < to.dual.tip.size(); i++) {
    one(i < from.dual.tip.size() ? from.dual.tip[i] : plain, to.dual.tip[i]);
  }
}
inline bool brush_layer_color_rgbs_same(const BrushSettings &from, const BrushSettings &b)
{
  BrushSettings c = b;
  brush_layer_color_rgbs_copy(from, c);
  const auto same = [](const BrushSettings &x, const BrushSettings &y) {
    return x.layer_color_r == y.layer_color_r && x.layer_color_g == y.layer_color_g &&
           x.layer_color_b == y.layer_color_b;
  };
  if (!same(c, b)) {
    return false;
  }
  for (size_t i = 0; i < b.dual.tip.size(); i++) {
    if (!same(c.dual.tip[i], b.dual.tip[i])) {
      return false;
    }
  }
  return true;
}

/* Whether any of a brush's layers has Layer Color on. */
inline bool brush_layer_colors_any(const BrushSettings &b)
{
  if (b.layer_color_on) {
    return true;
  }
  for (const BrushSettings &tip : b.dual.tip) {
    if (tip.layer_color_on) {
      return true;
    }
  }
  return false;
}
/* Whether two brushes' layers have the same Layer Colors. */
inline bool brush_layer_colors_same(const BrushSettings &a, const BrushSettings &b)
{
  BrushSettings c = b;
  brush_layer_colors_copy(a, c);
  const auto same = [](const BrushSettings &x, const BrushSettings &y) {
    return x.layer_color_on == y.layer_color_on && x.layer_color_r == y.layer_color_r &&
           x.layer_color_g == y.layer_color_g && x.layer_color_b == y.layer_color_b &&
           x.layer_color_strength == y.layer_color_strength && x.layer_color_blend == y.layer_color_blend;
  };
  if (!same(c, b)) {
    return false;
  }
  for (size_t i = 0; i < b.dual.tip.size(); i++) {
    if (!same(c.dual.tip[i], b.dual.tip[i])) {
      return false;
    }
  }
  return true;
}

/* What changed from `before` to `after`, copied into `target` (the rest of it stays): editing one
 * setting of several shapes changes only that setting, keeping their other differences. */
void brush_settings_apply_changes(const BrushSettings &before, const BrushSettings &after, BrushSettings &target);
template<typename T> void brush_setting_apply_change(const T &before, const T &after, T &target)
{
  if (!(before == after)) {
    target = after;
  }
}
/* The dynamics: an input of a setting switched on, or its curve or an end of its range. */
inline void brush_setting_apply_change(const BrushDynamicsSet &before, const BrushDynamicsSet &after, BrushDynamicsSet &target)
{
  for (size_t i = 0; i < before.of.size(); i++) {
    for (size_t k = 0; k < before.of[i].inputs.size(); k++) {
      const BrushInputDynamics &b = before.of[i].inputs[k], &a = after.of[i].inputs[k];
      BrushInputDynamics &t = target.of[i].inputs[k];
      brush_setting_apply_change(b.on, a.on, t.on);
      brush_setting_apply_change(b.min, a.min, t.min);
      brush_setting_apply_change(b.max, a.max, t.max);
      brush_setting_apply_change(b.curve, a.curve, t.curve);
    }
  }
}
/* The Brush Layers: a layer's setting on the same layer of `target`, if it has one; a layer added is added there too, where
 * there is room, and one deleted goes there where it was the same. */
inline void brush_setting_apply_change(const BrushDual &before, const BrushDual &after, BrushDual &target)
{
  if (before == after || target == before) {
    target = before == after ? target : after;
    return;
  }
  const std::vector<BrushSettings> &b = before.tip, &a = after.tip;
  std::vector<BrushSettings> &t = target.tip;
  const size_t first = size_t(std::mismatch(b.begin(), b.end(), a.begin(), a.end()).first - b.begin());
  if (a.size() == b.size()) {
    for (size_t i = 0; i < b.size() && i < t.size(); i++) {
      brush_settings_apply_changes(b[i], a[i], t[i]);
    }
  }
  else if (a.size() > b.size()) {
    if (t.size() + 1 < size_t(BRUSH_LAYERS_MOST)) {
      t.insert(t.begin() + std::ptrdiff_t(std::min(first, t.size())), a[first]);
    }
  }
  else if (first < t.size() && t[first] == b[first]) {
    t.erase(t.begin() + std::ptrdiff_t(first));
  }
}
inline void brush_settings_apply_changes(const BrushSettings &before, const BrushSettings &after, BrushSettings &target)
{
#define OANIM_BRUSH_APPLY(type, field, key) brush_setting_apply_change(before.field, after.field, target.field);
  OANIM_BRUSH_SETTINGS(OANIM_BRUSH_APPLY)
#undef OANIM_BRUSH_APPLY
}

/* The most a grain's tile can be, with Follow Size, of the line's width. */
constexpr float GRAIN_FOLLOW_SCALE_MAX = 40.0f;

/* A brush saved for the Fitted engine, which is gone, as a Traced one: what its Drawing settings made its dynamics, its
 * stabilizer about as steady, its tapers kept (their shapes too). By Time tapers become By Speed, Grain Pressure the grain
 * depth's by pressure, Follow Size a grain as big; a nib, Bleed, Rolling grain and opacity tapers of other lengths than
 * the size's have nothing to become. */
void brush_from_fitted(BrushSettings &b);
/* The points of the Fitted lines (`fitted`, by shape) as a Traced line's: what the Fitted engine made of the pen there
 * (the width and its tapers in its radius, its opacity and its flow) kept as each point's own fixed size and flow and
 * its opacity, so the line draws as it did, and the way its stamps turned as the pen's lean. Points a Traced line
 * shares stay its. */
void drawing_points_from_fitted(VectorDrawing &drawing, const std::vector<char> &fitted);
/* The brush's settings kept in their ranges, and the older ones that say the same kept in step: random_order is
 * tip_order's Random, flip_x and flip_y are their modes' Always. */
void brush_settings_clamp_shared(BrushSettings &b);

/* Sets the tip's order, and random_order with it (it says In Turn or Random). */
inline void brush_tip_order_set(BrushSettings &b, int order)
{
  b.tip_order = order;
  b.random_order = order == int(BrushTipOrder::Random);
}
/* Sets an axis's flip mode (0 across, 1 up and down), and flip_x or flip_y with it (they say Always). */
inline void brush_flip_set(BrushSettings &b, int axis, int mode)
{
  (axis == 0 ? b.flip_x_mode : b.flip_y_mode) = mode;
  (axis == 0 ? b.flip_x : b.flip_y) = mode == int(BrushFlip::Always);
}

/* The shape a taper starts with when its lengths are given this way: a quarter sine by Length and
 * Percentage, Inverse Square in Sizes. */
inline int brush_taper_kind_shape(int kind)
{
  return kind == int(BrushTaperKind::Length) || kind == int(BrushTaperKind::Share) ? int(BrushFalloff::Sine) :
                                                                                     int(BrushFalloff::InverseSquare);
}
/* Sets how the tapers' lengths are given; each end still in the shape the old way starts with takes the one the new
 * way starts with, and a shape picked stays. */
inline void brush_taper_kind_set(BrushSettings &b, int kind, int was)
{
  const int from = brush_taper_kind_shape(was), to = brush_taper_kind_shape(kind);
  for (int *shape : {&b.draw_start_taper_shape, &b.draw_end_taper_shape}) {
    if (*shape == from) {
      *shape = to;
    }
  }
  b.taper_kind = kind;
}

/* A brush saved when Fade was a way of giving the tapers (it had no start or end taper then, its fade's length in
 * taper_start_length, its shape the End Shape, switched by Ending): Fade Out, the tapers in Sizes and switched off, so
 * it draws as it did. */
inline void brush_fade_from_kind(BrushSettings &b)
{
  if (b.taper_kind != int(BrushTaperKind::Fade)) {
    return;
  }
  b.fade_on = b.taper_end_on;
  b.fade_length = b.taper_start_length;
  b.fade_shape = b.draw_end_taper_shape;
  b.fade_curve = b.draw_end_taper_curve;
  b.taper_kind = int(BrushTaperKind::Widths);
  b.taper_start_on = b.taper_end_on = false;
  b.draw_start_taper_shape = b.draw_end_taper_shape = brush_taper_kind_shape(b.taper_kind);
}

/* How the brush mixes with the paint under it: Smudge, Blend or Carry (raster_mode), only with Color Mixing on. A Smudge or
 * a Blend with Brush Layers showing mixes as Carry does, as the reference's dual brushes do: a stamp's whole colour is laid
 * with none of what is under it averaged in, and the finished line goes down by its blend mode (brush_raster_blend). */
inline int brush_wet_mode(const BrushSettings &b)
{
  if (!b.wet_paint) {
    return 0;
  }
  if (b.raster_mode == 1 || b.raster_mode == 2) {
    for (const BrushSettings &layer : b.dual.tip) {
      if (!layer.layer_hidden) {
        return 3;
      }
    }
  }
  return b.raster_mode;
}
/* Whether a vector line gets the Watercolor Edge (water_edge) too. */
inline bool brush_water_edge_on_vector(const BrushSettings &b)
{
  return b.water_edge && b.water_edge_vector;
}
/* The blend mode a raster line is put down by. A line that mixes by Smudge or Blend is laid Normal, its own mode left
 * out but Erase, as the reference's mixing brushes lay (stamps one by one across bands of colour come out the same at
 * Normal, Multiply, Add and Screen). Carry's finished line is laid by its mode: a stamp that picked up 220, 30, 30 there
 * multiplies it to 190, 3, 3. */
inline int brush_raster_blend(const BrushSettings &b)
{
  const int wet = brush_wet_mode(b);
  return (wet == 1 || wet == 2) && b.blend != int(BrushBlend::Erase) ? int(BrushBlend::Normal) : b.blend;
}

/* The Drawing, Grain and Raster Layers settings kept in their ranges (read from a file or a script). */
inline void brush_settings_clamp(BrushSettings &b)
{
  const auto unit = [](float &v) { v = std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; };
  brush_fade_from_kind(b);
  b.rendering = std::clamp(b.rendering, 0, BRUSH_RENDERING_COUNT - 1);
  b.flow = std::isfinite(b.flow) ? std::clamp(b.flow, 0.0f, 1.0f) : 1.0f;
  b.draw_nib_angle = std::isfinite(b.draw_nib_angle) ? b.draw_nib_angle : 30.0f;
  b.draw_pen_offset = std::isfinite(b.draw_pen_offset) ? b.draw_pen_offset : 0.0f;
  b.draw_size = std::isfinite(b.draw_size) ? std::clamp(b.draw_size, 0.0f, 10.0f) : 0.0f;
  for (float *v : {&b.draw_stabilization, &b.draw_curve_ax, &b.draw_curve_ay, &b.draw_curve_bx, &b.draw_curve_by,
                   &b.draw_min_size, &b.draw_min_opacity, &b.draw_flow_pressure, &b.draw_bleed_pressure, &b.draw_tilt_size, &b.draw_tilt_opacity,
                   &b.draw_pen_amount, &b.draw_nib_direction, &b.draw_start_taper, &b.draw_end_taper,
                   &b.draw_start_opacity_taper, &b.draw_end_opacity_taper, &b.draw_opacity,
                   &b.grain_depth, &b.grain_pressure, &b.raster_strength, &b.raster_pull, &b.raster_wetness,
                   &b.mix_light}) {
    unit(*v);
  }
  for (float *v : {&b.draw_speed_size, &b.draw_speed_opacity}) {
    *v = std::isfinite(*v) ? std::clamp(*v, -1.0f, 1.0f) : 0.0f;
  }
  b.grain_scale = std::isfinite(b.grain_scale) ?
                      std::clamp(b.grain_scale, 0.005f, b.grain_follow_size ? GRAIN_FOLLOW_SCALE_MAX : 4.0f) :
                      0.1f;
  b.grain_rotation = std::isfinite(b.grain_rotation) ? b.grain_rotation : 0.0f;
  b.scatter_mode = std::clamp(b.scatter_mode, 0, 1);
  b.paint_detail = std::clamp(b.paint_detail, 0, BRUSH_DETAIL_COUNT - 1);
  b.particle_unit = std::clamp(b.particle_unit, 0, 1);
  b.particle_direction = std::clamp(b.particle_direction, 0, BRUSH_PARTICLE_DIRECTION_COUNT - 1);
  b.particle_size = std::isfinite(b.particle_size) ? std::clamp(b.particle_size, 0.000001f, 10.0f) : 0.01f;
  b.particle_angle = std::isfinite(b.particle_angle) ? b.particle_angle : 0.0f;
  unit(b.particle_angle_min);
  b.grain_contrast = std::isfinite(b.grain_contrast) ? std::clamp(b.grain_contrast, -1.0f, 1.0f) : 0.0f;
  b.raster_mode = std::clamp(b.raster_mode, 0, 3);
  b.distance_mode = std::clamp(b.distance_mode, 0, BRUSH_DISTANCE_COUNT - 1);
  b.distance_length = std::isfinite(b.distance_length) ?
                          std::clamp(b.distance_length, BRUSH_DISTANCE_LEAST, BRUSH_DISTANCE_MOST) :
                          20.0f;
  b.mix_space = std::clamp(b.mix_space, 0, 1);
  b.raster_blur = std::isfinite(b.raster_blur) ? std::clamp(b.raster_blur, 0.0f, 20.0f) : 0.5f;
  b.water_edge_size = std::isfinite(b.water_edge_size) ? std::clamp(b.water_edge_size, 0.0f, 20.0f) : 0.25f;
  b.water_edge_opacity = std::isfinite(b.water_edge_opacity) ? std::clamp(b.water_edge_opacity, 0.01f, 1.0f) : 0.1f;
  b.water_edge_darkness = std::isfinite(b.water_edge_darkness) ? std::clamp(b.water_edge_darkness, 0.0f, 1.0f) : 0.0f;
  b.water_edge_blur = std::isfinite(b.water_edge_blur) ? std::clamp(b.water_edge_blur, 0.0f, 20.0f) : 0.0f;
  b.water_edge_size_px = std::isfinite(b.water_edge_size_px) ? std::clamp(b.water_edge_size_px, 0.0f, BRUSH_WATER_EDGE_PX_MOST) : 4.0f;
  b.water_edge_blur_px = std::isfinite(b.water_edge_blur_px) ? std::clamp(b.water_edge_blur_px, 0.0f, BRUSH_WATER_EDGE_PX_MOST) : 0.0f;
  b.water_edge_strength = std::isfinite(b.water_edge_strength) ? std::clamp(b.water_edge_strength, 0.0f, 1.0f) : 1.0f;
  b.water_edge_vividness = std::isfinite(b.water_edge_vividness) ? std::clamp(b.water_edge_vividness, 0.0f, 1.0f) :
                                                                   0.0f;
  b.falloff = std::clamp(b.falloff, 0, BRUSH_FALLOFF_COUNT - 1);
  brush_falloff_curve_clamp(b.falloff_curve);
  b.draw_start_taper_shape = taper_shape_clamp(b.draw_start_taper_shape);
  b.draw_end_taper_shape = taper_shape_clamp(b.draw_end_taper_shape);
  b.fade_shape = taper_shape_clamp(b.fade_shape);
  brush_falloff_curve_clamp(b.draw_start_taper_curve);
  brush_falloff_curve_clamp(b.draw_end_taper_curve);
  brush_falloff_curve_clamp(b.fade_curve);
  b.fade_length = std::isfinite(b.fade_length) ? std::clamp(b.fade_length, 0.0f, 100.0f) : 0.0f;
  brush_settings_clamp_shared(b);
}

/* How the brush's stamps lay down paint: its Rendering, Merged Alpha a Light Glaze. */
inline BrushRendering brush_rendering(const BrushSettings &b)
{
  return b.rendering == 0 && b.merged_alpha ? BrushRendering::LightGlaze : BrushRendering(b.rendering);
}
/* Whether each stamp lays less as the spacing is shorter (Flow by Spacing). A Light Glaze keeps only the strongest
 * stamp, so its stamps have nothing to build up to and lay their whole flow; but where they mix (`mixing`: a wet brush on
 * a raster layer), Smudge's and Blend's build up whatever the Rendering (raster_traced.cc's traced_paint). */
inline bool brush_flow_by_spacing(const BrushSettings &b, bool mixing)
{
  if (!b.flow_by_spacing) {
    return false;
  }
  const int wet = mixing ? brush_wet_mode(b) : 0;
  return wet == 1 || wet == 2 || brush_rendering(b) != BrushRendering::LightGlaze;
}

/* Whether a line's stamps come in different colours: changed at random each, or Layer Color's strength moved along the
 * line (or, an older brush's, Sub Colour's). */
inline bool brush_stamp_colors_vary(const BrushSettings &b)
{
  const bool changed = b.color_dynamics && !b.color_per_line &&
                       (b.hue_drift != 0.0f || b.sat_drift != 0.0f || b.val_drift != 0.0f);
  const float share = b.layer_color_on ? b.layer_color_strength : b.sub_color;
  return changed || (share > 0.0f && b.dynamics.of[size_t(BrushDynamic::SubColor)].any());
}

/* Whether each line is drawn in a colour changed for the whole of it (line_hue_drift and the others). */
inline bool brush_line_changes_color(const BrushSettings &b)
{
  return b.color_dynamics && !b.color_per_line &&
         (b.line_hue_drift != 0.0f || b.line_sat_drift != 0.0f || b.line_val_drift != 0.0f ||
          b.line_layer_color != 0.0f);
}

/* The built-in Round tip's name (assets/brushes.hh draws it). */
inline constexpr const char *BRUSH_ROUND_TIP = "Round (built-in)";
/* A Round tip whose stamps make exactly the line's own outline: hard, round, tight, one of each, nothing random, laid
 * down no stronger than the line (a glaze at full flow) and no grain, sized only by what the pen did at each place
 * (its pressure, tilt, speed and the tapers: the stamps' widths, traced_outline_widths in gpu/traced_line.hh). It is
 * drawn with its circle stamps, but where a line must be a vector (an SVG, Envelope Deform bending its edges) its
 * solid outline stands in, looking the same. */
inline bool brush_round_plain(const BrushSettings &b)
{
  if (b.name != BRUSH_ROUND_TIP || !(b.spacing <= 0.1f) || b.flow < 1.0f || b.falloff != int(BrushFalloff::Constant) ||
      b.grain || brush_scatters(b) || !b.dual.tip.empty() || b.blend != int(BrushBlend::Normal) || b.sub_color != 0.0f ||
      b.layer_color_on || b.angle_drift != 0.0f ||
      brush_wet_mode(b) != 0 || brush_water_edge_on_vector(b) || b.stay_inside_line_art || b.ribbon || brush_jitter(b) != 0.0f ||
      b.fade_on || b.edge_inside)
  {
    return false;
  }
  const BrushRendering rendering = brush_rendering(b);
  if (rendering == BrushRendering::UniformBlending || rendering == BrushRendering::IntenseBlending) {
    return false;
  }
  const bool shape = !b.shape_dynamics || (b.roundness == 1.0f && b.size_fade_in == 0 &&
                                           b.size_fade_out == 0 && b.roundness_jitter == 0.0f &&
                                           b.size_variation_amp == 0.0f);
  const bool colour = !b.color_dynamics ||
                      (b.hue_drift == 0.0f && b.sat_drift == 0.0f && b.val_drift == 0.0f && b.opacity_jitter == 0.0f &&
                       !brush_line_changes_color(b));
  /* No dynamics but the size's, and none of those at random: the outline's width is the stamps'. */
  bool own_dynamics = false;
  for (int k = 0; k < BRUSH_DYNAMIC_COUNT; k++) {
    const BrushDynamics &d = b.dynamics.of[size_t(k)];
    /* (Color Pickup's are only of a brush that mixes.) */
    own_dynamics = own_dynamics || (k == int(BrushDynamic::Size) ? d[BrushInput::Random].on :
                                    k != int(BrushDynamic::Pickup) && d.any());
  }
  return shape && colour && !own_dynamics && b.roundness == 1.0f;
}
/* The most Minimum Width (BrushSettings::min_width) takes: a stamp under a pixel's radius drawn at full strength. */
inline constexpr float BRUSH_MIN_WIDTH_MOST = 2.0f;
/* Minimum Width for a brush saved with At Least 1 Pixel on: one pixel across, so its thinnest lines keep the ink of a
 * line one pixel wide (half the strength of a stamp drawn at full strength, BRUSH_MIN_WIDTH_MOST). */
inline constexpr float BRUSH_MIN_WIDTH_ONE_PIXEL = 1.0f;
/* The most pixels Anti-aliasing (BrushSettings::anti_alias) fades a stamp's edge over. */
inline constexpr float BRUSH_EDGE_MOST = 5.0f;
/* Whether a brush's stamps draw their edge inside their size (`edge_inside`): only a Round tip (`image_tip` false), a
 * soft one's falloff on top of it; a picture keeps its edge where it is. */
inline bool brush_edge_inside(const BrushSettings &b, bool image_tip)
{
  return b.edge_inside && !image_tip;
}
/* Anti-aliasing in pixels (0 to BRUSH_EDGE_MOST) for a brush saved before engine 4 with a level ("antiAlias", 0 none,
 * 1 weak, 2 middle, 3 strong, and 4, which old files may hold); brush_from_json in src/io/oanim_file.cc calls it.
 * None is hard; each level from weak on is BRUSH_EDGE_LEVEL_FROM pixels and a pixel more for each level after it, fitted
 * to the reference's library brushes saved with levels: weak loaded and drew as 1.5 px, middle (and a level not saved)
 * as 2.5 px and strong as 3.5 px, both on their own and next to the same brushes given those pixels outright; 4 (no
 * brush saved it) goes on the same way, 4.5 px, still inside the setting's range. */
inline constexpr float BRUSH_EDGE_LEVEL_FROM = 1.5f;
inline float brush_edge_from_level(int level)
{
  if (level <= 0) {
    return 0.0f;
  }
  return std::min(BRUSH_EDGE_LEVEL_FROM + float(std::min(level, 4) - 1), BRUSH_EDGE_MOST);
}
/* Where Anti-aliasing begins to soften a picture tip too: under BRUSH_EDGE_TIP_SOFT_FROM pixels its picture is read
 * itself; from there its half where a pixel spans two texels and its quarter where it spans four, sooner by a halving
 * for each pixel of Anti-aliasing over 2.5 (later for one under). The reference's levels: 1.5 px, the picture itself at
 * every size; 2.5 px, two texels; 3.5 px, one. */
inline constexpr float BRUSH_EDGE_TIP_SOFT_FROM = 2.0f;
/* How many halvings further than its size asks (a mip level bias, added before the level is cut to a whole one) a
 * picture tip's stamp is read with Anti-aliasing `px` (pixels): raster_traced.cc's tip_level and the brush shader's
 * traced_tip both take it. */
inline float brush_edge_tip_read(float px)
{
  return px < BRUSH_EDGE_TIP_SOFT_FROM ? 0.0f : px - 2.5f;
}
/* A line that can be a vector, its outline: no tip, or a plain Round. */
inline bool brush_draws_solid(const BrushSettings &b)
{
  return b.name.empty() || brush_round_plain(b);
}

/* The settings without the preset they came from, for comparing with presets. */
inline BrushSettings brush_settings_unnamed(BrushSettings b)
{
  b.preset.clear();
  return b;
}

/* A brush preset (assets/brush_presets.hh): a name and the settings it loads, `settings.name` being
 * its brush shape. A file preset also keeps a copy of the shape's images (file names and PNG
 * bytes), so the file carries them. */
struct BrushPreset {
  std::string name;
  /* A library preset's group: the subfolder of Brush Presets it's in ("" at the top), a
   * folder of brushes. A file preset's: one of the project's groups (Document::brush_groups). */
  std::string group;
  /* Built into the app (Basic's Hard Round and Soft Round): in no folder, and can't be deleted. */
  bool builtin = false;
  BrushSettings settings;
  std::vector<std::string> shape_files;
  std::vector<std::string> shape_data;
  /* A brush read from another program's file (assets/brush_import.hh): that file's settings as its importer wrote
   * them (JSON), kept in the preset's file so a later version can draw more of them without importing again. Empty
   * for brushes made here. */
  std::string imported;
  /* Who made it and what others may do with it ("free", "by", "own"; assets/brush_pack.hh), kept through copies and
   * changes. Both empty for the person's own brushes. */
  std::string author;
  std::string licence;
  bool operator==(const BrushPreset &) const = default;
};

/* How wide a line can be at a point, as a multiple of its shape's line width (1: the width itself). */
inline constexpr float POINT_RADIUS_MAX = 10.0f;

/* Where a closed shape's line is drawn against its wireframe: over it (Middle), or moved half its width into the fill
 * (Inside) or out of it (Outside). The fill always reaches the line's middle, so no gap shows between them. An open run
 * has no inside, so it stays Middle; a shape with its outline off stays where it is (src/anim/line_align.hh). Where a
 * line can't fit beside its wireframe (a spike, a sharp corner, a neck thinner than the line) it narrows to the room
 * there, as wide as drawn wherever that fits, so it tapers into a sharp corner's tip (a blunt one, such as a box's,
 * keeps its miter). The shape's own setting (Shape::line_align), not its material's. */
enum class LineAlign : uint8_t { Middle, Inside, Outside };
/* Its name in files and Python, and back (anything else is Middle). */
inline const char *line_align_name(LineAlign a)
{
  return a == LineAlign::Inside ? "INSIDE" : a == LineAlign::Outside ? "OUTSIDE" : "MIDDLE";
}
inline LineAlign line_align_from_name(std::string_view name)
{
  return name == "INSIDE" ? LineAlign::Inside : name == "OUTSIDE" ? LineAlign::Outside : LineAlign::Middle;
}
struct Style {
  Color fill = {1.0f, 1.0f, 1.0f, 1.0f};
  Color line = {0.0f, 0.0f, 0.0f, 1.0f};
  /* Line width in document units (the frame is 2 units tall). */
  float line_width = 0.008f;
  /* The sub colour the brush's Sub Colour and colour changes can take stamps toward. */
  Color sub = {1.0f, 1.0f, 1.0f, 1.0f};
  BrushSettings brush;
  bool operator==(const Style &) const = default;
};
/* A line's width, and what else of its brush is a length of its own, `by` times as big. */
void style_lengths_scale(Style &style, float by);

/* How a shape of several loops fills (holes, SVG's fill-rule). Loops: each loop filled on its own,
 * as shapes were before holes (and what files from then keep). Even-Odd: a loop inside another is a hole
 * (and one inside that filled again), whichever way it was drawn. Nonzero: each loop's direction counts,
 * so one drawn the other way round cuts a hole and one the same way adds to the fill (how fonts are made,
 * their overlapping strokes staying filled). */
enum class FillRule { Loops, EvenOdd, NonZero };

/* What a sub shape does to the shape it is under (the shape tree, anim/shape_tree.hh): adds itself, cuts itself out,
 * keeps only where they overlap, or keeps where just one of them is. */
enum class ShapeOp { Union, Subtract, Intersect, Exclude };
/* Its name in files and Python (UNION, SUBTRACT, INTERSECT, EXCLUDE), and back (false: no such name). */
inline const char *shape_op_id(ShapeOp op)
{
  static const char *const IDS[] = {"UNION", "SUBTRACT", "INTERSECT", "EXCLUDE"};
  return IDS[int(op)];
}
inline bool shape_op_from_id(const std::string &id, ShapeOp *r_op)
{
  for (int i = 0; i < 4; i++) {
    if (id == shape_op_id(ShapeOp(i))) {
      *r_op = ShapeOp(i);
      return true;
    }
  }
  return false;
}
/* The most Smoothing rounds by, in drawing units (the frame is 2 tall). */
inline constexpr float SHAPE_SMOOTHING_MAX = 2.0f;

/* One curve segment: from curve point `segment` to the next one. */
struct ShapeEdge {
  int curve = 0;
  int segment = 0;
  bool operator==(const ShapeEdge &) const = default;
};

/* One number of a colour: 0 red, 1 green, 2 blue, 3 alpha. */
inline float &color_part(Color &color, size_t part)
{
  return part == 0 ? color.r : part == 1 ? color.g : part == 2 ? color.b : color.a;
}
inline constexpr size_t COLOR_PARTS = 4;
inline constexpr std::array<char, COLOR_PARTS> COLOR_PART_NAMES = {'r', 'g', 'b', 'a'};
/* `color` with each number in 0 to 1, as it can be shown and kept. */
inline Color color_in_range(Color color)
{
  for (size_t i = 0; i < COLOR_PARTS; i++) {
    color_part(color, i) = std::clamp(color_part(color, i), 0.0f, 1.0f);
  }
  return color;
}

/* A colour's keys: a channel for each of its numbers, keyed, unkeyed, moved and shown together. Made once the colour is
 * first keyed, as most shapes' never are: until then it is one empty pointer. Copied and compared by what it holds. */
class ColorKeys {
 public:
  struct Parts : std::array<Channel<float>, COLOR_PARTS> {
    /* What the actions add to each now that doesn't show, as a colour stops at 0 and 1: left out of
     * Channel::from_action_bones, so that taken off what shows leaves the colour's own. An edit is from the whole of what
     * they add. Never saved, never compared. */
    std::array<float, COLOR_PARTS> stopped{};
    bool operator==(const Parts &other) const
    {
      return static_cast<const std::array<Channel<float>, COLOR_PARTS> &>(*this) == other;
    }
  };

  ColorKeys() = default;
  ColorKeys(const ColorKeys &other) : parts_(other.blank() ? nullptr : std::make_unique<Parts>(*other.parts_)) {}
  ColorKeys(ColorKeys &&) noexcept = default;
  ColorKeys &operator=(const ColorKeys &other)
  {
    if (this != &other) {
      parts_ = other.blank() ? nullptr : std::make_unique<Parts>(*other.parts_);
    }
    return *this;
  }
  ColorKeys &operator=(ColorKeys &&) noexcept = default;

  bool made() const { return parts_ != nullptr; }
  /* The channels, made if they aren't yet: `was` is the colour from before an edit not yet keyed, which the setup key
   * takes. */
  Parts &make(Color was)
  {
    if (blank()) {
      if (!parts_) {
        /* (Else in place: a channel already asked for stays where it is.) */
        parts_ = std::make_unique<Parts>();
      }
      parts_->stopped = {};
      for (size_t i = 0; i < COLOR_PARTS; i++) {
        Channel<float> &ch = (*parts_)[i];
        ch = Channel<float>::by_hand();
        ch.last = color_part(was, i);
        ch.has_last = true;
      }
    }
    return *parts_;
  }
  /* Only while made(). */
  Parts &parts() { return *parts_; }
  Channel<float> &operator[](size_t part) { return (*parts_)[part]; }
  const Channel<float> &operator[](size_t part) const { return (*parts_)[part]; }
  Channel<float> *begin() { return parts_ ? parts_->data() : nullptr; }
  Channel<float> *end() { return parts_ ? parts_->data() + COLOR_PARTS : nullptr; }
  const Channel<float> *begin() const { return parts_ ? parts_->data() : nullptr; }
  const Channel<float> *end() const { return parts_ ? parts_->data() + COLOR_PARTS : nullptr; }
  bool animated() const
  {
    return parts_ && std::any_of(parts_->begin(), parts_->end(), [](const Channel<float> &ch) { return ch.animated(); });
  }
  void clear() { parts_.reset(); }
  /* Nothing in it to keep: no keys on any timeline, not pinned, nothing of an action's in the colour now. */
  bool blank() const
  {
    return !parts_ || std::all_of(parts_->begin(), parts_->end(), [](const Channel<float> &ch) {
      return ch.keys.empty() && ch.actions.empty() && ch.action_setup.empty() && !ch.pinned &&
             ch.from_action_bones == 0.0f && ch.fix_between == 0.0f;
    });
  }
  bool operator==(const ColorKeys &other) const
  {
    return blank() || other.blank() ? blank() == other.blank() : *parts_ == *other.parts_;
  }

 private:
  std::unique_ptr<Parts> parts_;
};

struct Shape {
  std::string name;
  /* Segments in order around the shape. */
  std::vector<ShapeEdge> edges;
  bool has_fill = true;
  bool has_outline = true;
  /* Where its line goes against its wireframe (Line Placement), its own and not its material's: only with its outline
   * on. */
  LineAlign line_align = LineAlign::Middle;
  /* How its loops fill together (a shape of one loop fills the same whatever it is). */
  FillRule fill_rule = FillRule::Loops;
  Style style;
  /* Not drawn (a reference hiding one of its original's shapes). */
  bool hidden = false;
  /* Its fill, or its line, not drawn here because another layer's Boolean modifier draws it as part
   * of its outline (a Boolean takes what its own shape draws: fill, line or both); still picked as
   * this layer's. Set on evaluated drawings only, never saved. */
  bool merged_fill = false;
  bool merged_line = false;
  /* Made by a Boolean modifier (evaluated drawings only, never saved): a brushed line lays its stamps
   * along it as it is, having no setup shape of its own to lay them out on. */
  bool merge_made = false;
  /* Its line as Envelope Deform bent it by its edges (evaluated drawings only, never saved): the line's two edges
   * and round ends at rest, cut fine and each place moved on its own, as rings filled where they wind round (Nonzero)
   * in the line's colour instead of stroking its curves. Where a line crosses a tear its edges jump apart, and the
   * fill between them shows as a band, or cancels to a gap where they twist. */
  std::vector<std::vector<float2>> line_edges;
  /* The material it takes its whole look from (data/material.hh), or 0 for its own look; and the
   * last one it was linked to, for naming a variant made from it ("Skin.001"). */
  uint64_t material = 0;
  std::string material_last;
  /* Its own number in the drawing, kept for good (as MeshPoint::id). */
  uint64_t id = 0;
  /* The shape tree (anim/shape_tree.hh): the shape it is a sub shape of (its id), 0 for one of the drawing's own. A sub
   * shape's Operation acts on what its parent is so far, the lowest first, and the parent's fill covers the result.
   * Smoothing (keyable) rounds the corners where their outlines cross. */
  uint64_t parent = 0;
  ShapeOp op = ShapeOp::Union;
  float smoothing = 0.0f;
  /* A sub shape's: its edges in the result (and the roundings beside them) drawn with its parent's line (on, as every
   * sub shape was before) or with its own Outline, line colour, width, brush and material (off). Its look's fill is
   * never used. */
  bool use_parent_line = true;
  Channel<float> smoothing_keys;
  /* Its Fill Color and Line Color (style.fill, style.line): keyed by hand first, and only while its look is its own (a
   * material's look is the material's). */
  ColorKeys fill_color_keys;
  ColorKeys line_color_keys;
  /* The two colours as last evaluated, for a colour first keyed after an edit: its setup key takes the one from before
   * (Channel::last, which there is none of until then). Never saved, never compared. */
  struct ColorsSeen {
    Color fill, line;
    bool known = false;
    bool operator==(const ColorsSeen &) const { return true; }
  } colors_seen;
  /* Its eye in the Shapes list: closed, it isn't drawn, picked, or (a sub shape) acting on its parent. */
  bool shown = true;
  /* Its line's random stream starts here (for a drawn line, a hash of its stroke's first sample, traced_seed; 0 for
   * none), so it stamps the same at every redraw. */
  uint64_t seed = 0;
  /* Evaluated drawings only, never saved: a shape whose sub shapes left nothing of it (an Intersect no longer
   * overlapping), its outline drawn dashed so it can still be found and picked. */
  bool tree_empty = false;
  /* No selection flag of its own: a shape counts as selected when all its points are (see
   * drawing_selected_shapes), so the viewport and the Properties shape list always agree. */
  bool operator==(const Shape &) const = default;
};

/* Calls f(keys, colour, is_fill) for a shape's two colours. */
template<typename S, typename F> void shape_each_color(S &shape, F &&f)
{
  f(shape.fill_color_keys, shape.style.fill, true);
  f(shape.line_color_keys, shape.style.line, false);
}
/* Whether either colour has keys, on any timeline (or is pinned). */
inline bool shape_colors_keyed(const Shape &shape)
{
  return !shape.fill_color_keys.blank() || !shape.line_color_keys.blank();
}
/* Gives `to` the keys `from` has for its colours, with its look: a shape taking another's look whole. */
inline void shape_color_keys_copy(Shape &to, const Shape &from)
{
  to.fill_color_keys = from.fill_color_keys;
  to.line_color_keys = from.line_color_keys;
}
/* Its colours stay as they are now, with no keys. */
void shape_color_keys_drop(Shape &shape);
/* A colour of `shape` at the setup: frame 0's, where it has keys. */
Color shape_setup_color(const Shape &shape, bool fill);

/* A named set of points with a weight each, 0-1 (a point group): selection sets, and what
 * modifiers can be limited to. Points are kept by id, so it holds through edits. */
struct PointGroup {
  std::string name;
  std::map<uint64_t, float> weights;
  /* Locked: Assign and Remove leave it as it is (its lock in the list). */
  bool locked = false;
  bool operator==(const PointGroup &) const = default;
};

/* Shapes that became part of another, by id: what the document names them for (a Boolean's picked shape, a deform's, a
 * driver's) goes on with the one they are in (document_shape_trees_mend, which empties this at the end of the edit).
 * `fill`, `line`: that one's fill or line look is theirs now. With `split`, the other way round: `into` is a new shape made
 * of a part of `from`, and goes on as it did. Runtime, so no difference between two drawings. */
struct ShapesJoined {
  struct Join {
    uint64_t from = 0, into = 0;
    bool fill = false, line = false, split = false;
  };
  std::vector<Join> made;
  /* Points made as copies of others with a shape split, by those others' ids: what a live copy has of its own for one of
   * those (where it is, its handles, weights), it has for each. */
  std::map<uint64_t, std::set<uint64_t>> points;
  bool operator==(const ShapesJoined &) const { return true; }
};

struct VectorDrawing {
  std::vector<MeshPoint> points;
  std::vector<Curve> curves;
  std::vector<Shape> shapes;
  /* Its point groups, and the active one (its index; what Assign and Select work on). */
  std::vector<PointGroup> groups;
  int active_group = 0;
  /* Its points laid out as grids (the Shape tool's Grid; see data/grid.hh). */
  std::vector<DrawingGrid> grids;
  /* The next point or shape id to give out. */
  uint64_t next_id = 1;
  /* The active point's id: the last point clicked, drawn white, whose shape joins take their look from. It counts
   * only while that point is there and selected (drawing_active_point), so a deselect or delete lets it go. */
  uint64_t active_point = 0;
  ShapesJoined joined;

  bool empty() const { return points.empty(); }
  bool operator==(const VectorDrawing &) const = default;
};

/* ---------------------------------------------------------------------------------
 * Curve geometry
 */

/* Curve point i's handle (`pre`: the incoming one), in drawing space. */
float2 curve_handle(const VectorDrawing &drawing, const Curve &curve, int i, bool pre);
/* Gives every point that has none yet its handles, as worked out from its neighbours, so from
 * now on they stay where they are. Runs before edits are recorded (anim/animation.hh). */
void drawing_init_handles(VectorDrawing &drawing);
/* Gives a new point these handles (offsets from it) as its setup shape, not as an edit. */
void curve_point_set_handles(CurvePoint &cp, float2 in, float2 out);
/* What the pen did at a new point `t` of the way (by length) from `a` to `b`, as the line shows it there: opacity,
 * pressure, tilt, speed, the taper and the edit multipliers run evenly between them, the stamp turn and the pen's
 * direction the shorter way round; the baked flags are `a`'s. */
void point_pen_data_blend(MeshPoint &into, const MeshPoint &a, const MeshPoint &b, float t);
/* For each of the drawing's points, whether a Traced line (its brush's engine Traced) runs through it. */
std::vector<char> drawing_traced_points(const VectorDrawing &drawing);
/* A handle `t` of the way from `from` to `to`: turned that share of the angle between them, its length between theirs,
 * so a point's two handles in line, each turned by the same angle, stay in line (x and y blended apart bend them). From
 * or to nothing, straight. */
float2 handle_blend(float2 from, float2 to, float t);
/* Moves one handle to `pos` (drawing space). An aligned point turns its other handle to stay in
 * line, keeping that one's length (unless `keep_other`). */
void curve_point_move_handle(VectorDrawing &drawing, Curve &curve, int i, bool pre, float2 pos,
                             bool keep_other = false);
/* Align: turns one handle (keeping its length) to face away from the other and keeps them in
 * line from now on. `turn_out`: the out handle turns; else the in handle. */
void curve_point_align(VectorDrawing &drawing, Curve &curve, int i, bool turn_out);
/* Lines up point `i`'s handles with both turning the same angle, each half the gap, onto the line halfway between
 * them, keeping their lengths; folded back on each other (no halfway), along the way from the point before to the
 * one after. A handle with no length leaves the other where it is. Marks the point aligned. */
void curve_point_align_both(VectorDrawing &drawing, Curve &curve, int i);
/* Which handle Align turned into line: the in, the out, or both halfway (a point picked). */
enum class AlignFollow { In, Out, Both };
/* Align's keys, so the two stay in line as they play: the handle turned into line takes the other's turn on every
 * frame either is keyed, in the timeline being edited and in every action (each keeps its own length), and their setup
 * directions are lined up the same way. Keys that turned them apart (an action keying one handle, or the two by
 * different amounts) would otherwise still turn one by itself. Returns whether anything changed. */
bool curve_point_align_keys(CurvePoint &cp, AlignFollow follow);
/* The same for action `name`'s keys only, the point's setup handles already in line (an aligned point's): what puts
 * new keys into one action (Mirror Controller Side) keeps them in line there. */
bool curve_point_align_action_keys(CurvePoint &cp, const std::string &name, AlignFollow follow);
/* The four Bezier control points of a segment. */
void curve_segment_bezier(const VectorDrawing &drawing, const Curve &curve, int segment, float2 r_ctrl[4]);
/* Which of a drawing's points (by index) are nodes of its grids; empty when it has none. */
std::vector<bool> drawing_grid_nodes(const VectorDrawing &drawing);
/* A grid's line as deforms read it. A grid node's handles have no length, which a Bezier read by t paces unevenly
 * (slow at its ends), so a node's handle shorter than a third of the segment reads as reaching a third along it, less
 * as it grows (`from_node`, `to_node`: whether each end is a node): a line with no handles reads as evenly paced, a
 * handle pulled out along the line moves nothing, and one pulled further reads as drawn. */
void bezier_grid_side(float2 ctrl[4], bool from_node, bool to_node);
float2 bezier_eval(const float2 ctrl[4], float t);
/* Sample `i` of `steps` evenly in t along a segment, the very same point (to the last bit) as sample `steps - i` of the
 * segment run the other way: the first half worked out from its start, the second from its end, the middle by a sum
 * whose order doesn't matter. Two curves running opposite ways along one edge (abutting shapes' outlines) sample it
 * alike, so their fills meet without a sample showing through between them. */
float2 bezier_sample(const float2 ctrl[4], int i, int steps);
/* The fit of one cubic from `p0` to `p3`, its handles along `t1` (out of p0) and `t2` (out of p3, back along the
 * curve), to the samples `d` in order from p0 to p3 (the first and last at p0 and p3, which the fit keeps at its ends):
 * the two handle lengths. Schneider's least squares by the samples' distances along them (Graphics Gems 1990) to
 * start, then Gauss-Newton steps on the samples' misses across the curve at their nearest points (tangent distance
 * minimisation), which reach the best fit in a few. A handle that comes out turned back or vanishing gives thirds of
 * the chord; `steady` instead holds each between a thousandth of the chord and the chord (longer, the segment loops)
 * and refines on, so the lengths change smoothly as the samples move (for what is fitted again every frame, as a
 * deform). */
void bezier_fit_handle_lengths(float2 p0, float2 p3, float2 t1, float2 t2, const std::vector<float2> &d,
                               float *r_a1, float *r_a2, bool steady = false);
/* The handles (offsets: `r_h1` from p0, `r_h2` from p3) of the cubic from p0 to p3 nearest the samples `pts` taken
 * at the segment's own parameters `params` (least squares). A handle given (`fix1`, `fix2`) stays as it is; `was`
 * is the longest the segment's handles were (a fit reaching far past it falls back to a third of the chord). */
void bezier_fit_handles(const std::vector<float2> &pts, const std::vector<float> &params, float2 p0, float2 p3,
                        const float2 *fix1, const float2 *fix2, float was, float2 *r_h1, float2 *r_h2);
/* How many pieces a Bezier segment needs: at least `min_steps`, and with `tolerance` > 0 enough
 * that the pieces stray no further than that from the curve, however long its handles are. */
int bezier_steps(const float2 ctrl[4], int min_steps, float tolerance);
/* Appends points along a segment (excluding its last point): at least `steps` pieces, more
 * where its handles bend it more than `tolerance` (0: exactly `steps`). */
void curve_segment_sample(const VectorDrawing &drawing, const Curve &curve, int segment, int steps,
                          std::vector<float2> &r_points, float tolerance = 0.0f);
/* The point indices at either end of a segment. */
void curve_segment_points(const Curve &curve, int segment, int *r_from, int *r_to);
/* A line's width (its points' radii) between two of its points: a monotone cubic by distance along the segment, each
 * point's slope taken from the segments either side of it on its curve (level where the width turns back or meets a
 * stretch of one width, a curve's own ends straight on), so widths eased through several points (a drawn taper) show
 * no corner at them, a width running straight through them stays straight, and none goes past either end's width. */
struct SegmentWidths {
  float r0 = 1.0f, r1 = 1.0f;
  /* Each end's slope, in width per the whole segment. */
  float m0 = 0.0f, m1 = 0.0f;
  /* The same run the other way. */
  SegmentWidths reversed() const { return {r1, r0, -m1, -m0}; }
  /* At `blend` (0-1) of the way along the segment by distance. */
  float at(float blend) const;
};
SegmentWidths curve_segment_widths(const VectorDrawing &drawing, const Curve &curve, int segment);
/* The same from numbers: a run from radius `r0` to `r1` `length` long, and the change and length of the run before
 * and after it where there is one (`before_length` or `after_length` 0: none). What the Stroke Pen's fit checks a
 * line's widths by, as they will be drawn. */
SegmentWidths segment_widths(float r0, float r1, float length, float before_change, float before_length,
                             float after_change, float after_length);
/* How far along a Bezier segment parameter `t` is, as a share of its length: what widths blend by. */
float bezier_length_share(const float2 ctrl[4], float t);
/* Slide (G G): moves `points` along their curve, `factor` of the way to the next point (negative:
 * toward the one before), refitting the segments beside them to the line as it was so the curve
 * keeps its shape. A point on two curves slides along the first. Returns how many moved. */
int drawing_slide_points(VectorDrawing &drawing, const std::vector<int> &points, float factor);
/* The same with mirror editing on: their images across the vertical axis, and the handles refitted beside them, as the
 * points' own are, reflected. */
int drawing_slide_points_mirrored(VectorDrawing &drawing, const std::vector<int> &points, float factor);
/* Smooth Points (right-click on points): the selected points go
 * half of `factor` of the way to their neighbours' middle along their curves, `repeat` times, their handles
 * as far toward smooth ones (in line, a third of each side long). Unselected points hold the ends;
 * an open curve's ends stay unless `ends`. `keep_shape` adds Taubin's inflating step so shapes don't
 * shrink; `position`, `handles` and `radius` say what is smoothed. Works in the drawing's own space
 * (a posed copy, for what shows). Returns how many points it smoothed. */
struct SmoothPointsSettings {
  float factor = 0.5f;
  int repeat = 1;
  bool position = true;
  bool handles = true;
  bool radius = false;
  bool keep_shape = false;
  bool ends = false;
  bool operator==(const SmoothPointsSettings &) const = default;
};
int drawing_smooth_points(VectorDrawing &drawing, const SmoothPointsSettings &settings);

/* A shape's edges in the order its outline runs, each with the way it is run (`reversed`: from
 * its segment's end to its start). Returns false if they don't all join into one run;
 * `r_closed` says whether the run returns to its start. */
struct OrientedEdge {
  ShapeEdge edge;
  bool reversed = false;
  bool operator==(const OrientedEdge &) const = default;
};
bool shape_chain(const VectorDrawing &drawing, const Shape &shape, std::vector<OrientedEdge> &r_chain,
                 bool *r_closed);

/* Gives every point and shape without an id (or with one already taken, as a copy has) a new
 * one. Returns true if any changed. */
bool drawing_ensure_ids(VectorDrawing &drawing);
/* Point groups: a name not taken yet ("Group", "Group.001"); and dropping members whose points are
 * gone. */
std::string drawing_group_unique_name(const VectorDrawing &drawing, const std::string &base);
void drawing_groups_prune(VectorDrawing &drawing);

/* The index of the point or shape with `id`, or -1. */
int drawing_point_index(const VectorDrawing &drawing, uint64_t id);
/* The active point's index, or -1 when there is none (not set, gone, or not selected). */
int drawing_active_point(const VectorDrawing &drawing);
int drawing_shape_index(const VectorDrawing &drawing, uint64_t id);

/* The drawing as it is on the setup frame (0): every animated point, radius, curvature and
 * handle at its frame-0 value (what was drawn, before any animation). */
VectorDrawing drawing_setup_pose(const VectorDrawing &drawing);
/* Its points and handles as they are, without their keys: for a copy only bent and measured, where the keys are most of
 * what there is to copy and compare. */
void drawing_keys_drop(VectorDrawing &drawing);

/* The outline of a shape as a polyline in drawing space, edges joined end to end.
 * `r_radii` (optional) gets the point radius (0-1) at each sample, blended between points.
 * `r_visible` (optional) says for each sample whether the outline runs on from it to the next
 * sample: false along hidden edges. `r_joins` (optional) gives each sample's join: Round at the curve's points
 * (round corners and ends), Smooth between them. Returns false if the edges don't
 * form a connected run. `r_closed` reports whether the run returns to its start. `tolerance`
 * (drawing units, 0 = off) adds samples where long handles bend a segment hard. */
bool shape_outline(const VectorDrawing &drawing, const Shape &shape, int steps_per_segment,
                   std::vector<float2> &r_points, std::vector<float> *r_radii, bool *r_closed,
                   std::vector<bool> *r_visible = nullptr, std::vector<StrokeJoin> *r_joins = nullptr,
                   float tolerance = 0.0f, std::vector<float> *r_opacity = nullptr);

/* A shape split into its connected runs of edges, each as a shape of its own (the same look): just
 * the shape when its edges join up. A stroke shape can be loose edges across many curves (a
 * row of stitches), each run drawn as a line of its own. */
std::vector<Shape> shape_runs(const VectorDrawing &drawing, const Shape &shape);

/* ---------------------------------------------------------------------------------
 * The shape tree (worked out by anim/shape_tree.hh)
 */

/* Whether every run of a shape goes all the way round: what can be a sub shape or have them. */
bool shape_closed_all(const VectorDrawing &drawing, const Shape &shape);
/* Whether any shape is a sub shape or has its eye closed: the drawing shows otherwise than its shapes as they are. */
bool drawing_has_shape_tree(const VectorDrawing &drawing);
/* The sub shapes of the shape with `id` (their indices), lowest first: the order they act in. */
std::vector<int> shape_children(const VectorDrawing &drawing, uint64_t id);
/* The shape at the top of the tree shape `s` is in (itself when it is no sub shape). */
int shape_tree_root(const VectorDrawing &drawing, int s);
/* Whether shape `s` is somewhere under the shape with id `ancestor`. */
bool shape_is_under(const VectorDrawing &drawing, int s, uint64_t ancestor);
/* Every shape of the tree under shape `s`, `s` first, then its sub shapes', depth first. */
std::vector<int> shape_tree_members(const VectorDrawing &drawing, int s);
/* The shapes of `picked` (indices) that aren't under another of them, lowest first: what moves when all of them are
 * moved, each taking its own sub shapes along. */
std::vector<int> shapes_topmost(const VectorDrawing &drawing, std::vector<int> picked);
/* Sub shapes whose parent is gone, or isn't closed, or that aren't closed themselves (or would be under themselves)
 * go back into the list with their own look. Returns true if any did. */
bool drawing_shape_tree_mend(VectorDrawing &drawing);
/* The shapes from index `from` on were just copied in, the one at `from + k` from the shape whose id was
 * `source_ids[k]`: each gets an id of its own, and a sub shape whose parent was copied with it goes under that copy.
 * One whose parent wasn't stays under it when `keep_outside` (a copy in the same drawing) and is let go otherwise. */
void drawing_shapes_copied(VectorDrawing &drawing, size_t from, const std::vector<uint64_t> &source_ids,
                           bool keep_outside);

/* ---------------------------------------------------------------------------------
 * Editing helpers
 */

int drawing_add_point(VectorDrawing &drawing, float2 pos);
/* Removes points and everything that depended on them (curve points, emptied curves, shapes
 * with no edge left; one with some left stays on those, its Fill still on). */
void drawing_remove_points(VectorDrawing &drawing, const std::vector<bool> &remove);
/* Before a line goes on from `point`: where the point ends one a pen lifted from, which runs down to no pressure there, it
 * takes the pressure of the point next to it (kept at none, the line pinched to nothing in its middle). */
void drawing_pen_end_press(VectorDrawing &drawing, int point);

/* Merge (M): each group of points becomes one, at their middle (the first of them is kept, the others go). Curves
 * through them run through it; the ends of two open curves (and nothing else) merged join them into one curve, both
 * ends of one close it; a segment between two of them goes (shapes along it carry on across). Shapes that
 * met only at some of them become one shape, a line with a line and a fill with a fill, in the first one's look.
 * Returns how many points went. `r_closed`, when given, is set to which curves (as they are now) it closed. */
int drawing_merge_points(VectorDrawing &drawing, const std::vector<std::vector<int>> &groups,
                         std::vector<bool> *r_closed = nullptr);
/* The selected points in groups of those within `distance` of one another (by way of each other): what Merge by
 * Distance merges. Groups of one are left out. */
std::vector<std::vector<int>> drawing_points_within(const VectorDrawing &drawing, float distance);
/* Removes curves and the shapes that use them. Points stay. */
void drawing_remove_curves(VectorDrawing &drawing, const std::vector<bool> &remove);
/* Curves that end (not just pass through) at a point: their index and which end (true = last). */
struct CurveEnd {
  int curve = -1;
  bool at_end = false;
  bool operator==(const CurveEnd &) const = default;
};
CurveEnd drawing_curve_end_at(const VectorDrawing &drawing, int point);
/* Extrude from a point that isn't an open end: a new open curve from it (welded: it is that curve's first
 * point) to a new point at the same place, returned for the move to take. The new segment shows as part of an
 * outline-only shape through the point (a grid's), else as a new outline shape in the look of a shape through
 * the point (`style` when none goes through it). */
int drawing_extrude_branch(VectorDrawing &drawing, int point, const Style &style);
/* Extrude (E) on the selected points: an open end's curve grows a new point past it (shapes covering the whole
 * curve growing with it); any other point branches (drawing_extrude_branch). The new points, at their points'
 * places, become the selection; returned. */
std::vector<int> drawing_extrude_selected(VectorDrawing &drawing, const Style &style);
/* Aims the handles of the segment an extrude grew to `point` where that point is now: the end it grew from keeps
 * going the way the curve came in, in line with its handle in, and the new end arrives in one even bend. From a corner
 * they run straight toward each other; a segment that is a branch's or a lone point's first is left as it is. */
void drawing_extrude_align(VectorDrawing &drawing, int point);
/* Every curve and segment that touches a point. */
std::vector<ShapeEdge> drawing_segments_at_point(const VectorDrawing &drawing, int point);
/* Closest point within `radius`, or -1. */
int drawing_pick_point(const VectorDrawing &drawing, float2 pos, float radius);
/* Closest segment within `radius`; `r_t` gets the parameter along it. */
bool drawing_pick_segment(const VectorDrawing &drawing, float2 pos, float radius, ShapeEdge *r_edge, float *r_t);
/* A segment near a place: where along it is nearest (`t`), how far that is (`distance`, from its middle) and how far
 * outside its painted line (`outside`). */
struct SegmentNear {
  ShapeEdge edge;
  float t = 0.0f;
  float distance = 0.0f;
  float outside = 0.0f;
};
/* Every segment passing within `radius` of `pos` outside its painted line (`half_width` of it: half how wide it is
 * painted; 0 for a bare wire), each where it is nearest. A place on the painted line is at distance 0. */
std::vector<SegmentNear> drawing_segments_near(const VectorDrawing &drawing, float2 pos, float radius,
                                               const std::function<float(ShapeEdge)> &half_width);
/* Top-most shape whose fill contains pos, or whose outline is within radius. -1 if none. */
int drawing_pick_shape(const VectorDrawing &drawing, float2 pos, float radius);
/* Inserts a point into a segment at parameter t, keeping the curve's shape as closely as the
 * curvature model allows. Shapes using that segment are updated. Returns the new point. */
int drawing_split_segment(VectorDrawing &drawing, ShapeEdge edge, float t);
/* Where to split one segment: its parameters, increasing, each between 0 and 1. */
struct SegmentSplits {
  int segment = 0;
  std::vector<float> t;
};
/* Splits segments of curve `curve` at once, as drawing_split_segment does one point at a time (each piece exact, so the
 * line doesn't move; widths, point groups and shapes as there), in one pass over the curve and its shapes however many
 * points go in: `splits` in increasing segment order, each segment once. Returns the new points in order along the
 * curve. */
std::vector<int> drawing_split_segments(VectorDrawing &drawing, int curve, const std::vector<SegmentSplits> &splits);
/* Removes a point from every curve through it, joining its neighbours, so shapes keep their
 * other edges. Then removes the point itself. */
void drawing_dissolve_point(VectorDrawing &drawing, int point);
/* Dissolves `points` (indices) keeping the curves' shape: each span of removed points becomes one
 * segment whose two handles keep their directions and take the lengths that fit it closest to the
 * curve as it was (Schneider's least-squares fit, Graphics Gems 1990). A run of neighbouring points is fitted at once. */
void drawing_dissolve_points(VectorDrawing &drawing, const std::vector<int> &points);
/* Reverses a curve's direction, keeping shapes that use it intact. */
void drawing_reverse_curve(VectorDrawing &drawing, int curve);
/* Make Segment (F): a segment from point `a` to point `b`, each the end of
 * an open curve. Ends of two curves join them into one; the two ends of one curve close it. A shape
 * whose outline stops at a joined end runs on along the new segment (two such shapes, one each
 * side, become one, the first's look kept), and one that now goes all the way round is filled.
 * Returns false (nothing changed) if they aren't two such ends. */
bool drawing_make_segment(VectorDrawing &drawing, int a, int b, int frame);
/* Removes points no curve uses. */
void drawing_remove_unused_points(VectorDrawing &drawing);
/* Deletes curve segments (Edges mode delete): curves split where a segment goes, the points they leave on
 * no curve go too (no loose points left), and shapes keep the outline of what is left, losing their
 * fill when it no longer closes. Returns how many went. */
int drawing_delete_edges(VectorDrawing &drawing, const std::vector<ShapeEdge> &edges);
/* No handle past an open end: an open curve's first point has no in handle and its last no out handle (no segment
 * there for them to shape). Clears any such handle an edit left (a curve cut or opened at that point): its offset,
 * setup, change and keys (to nothing), and its pick. Run after every operator and undo step and on opening a file.
 * Returns how many it cleared. */
int drawing_open_end_handles_clear(VectorDrawing &drawing);
/* Bounding box of selected points; false if none. */
bool drawing_selection_bounds(const VectorDrawing &drawing, float2 *r_min, float2 *r_max);
/* Copies the selected points with the curve pieces between them (runs of two or more selected
 * points; a fully selected closed curve stays closed) and the shapes those pieces fully cover (a shape
 * they cover part of gives its line to the copy, as a line-only shape), then selects the copy instead. Points welded in the original stay welded in the copy.
 * A selected point on no copied piece is copied on its own, on no curve. Returns false if nothing was selected.
 * `r_shapes`: each copied shape's id by that of the one it is from. */
bool drawing_duplicate_selected(VectorDrawing &drawing, std::map<uint64_t, uint64_t> *r_shapes = nullptr);
/* What Separate and Move to Layer take from the drawing the selection leaves (drawing_duplicate_selected having copied
 * it): the selected segments, and the selected points then on no curve or picked on their own (their lines split
 * there), with any point that leaves on no curve; points other shapes still use stay, and so do points that were on
 * no curve already and weren't picked. Nothing is selected after. */
void drawing_remove_separated(VectorDrawing &drawing);

/* What the Shape tool draws, dragged out corner to corner. */
enum class PrimitiveKind { Box, Circle, Grid };
inline constexpr PrimitiveKind PRIMITIVE_KINDS[] = {PrimitiveKind::Box, PrimitiveKind::Circle, PrimitiveKind::Grid};
/* "Box", and the Python name "BOX". */
const char *primitive_name(PrimitiveKind kind);
const char *primitive_identifier(PrimitiveKind kind);
bool primitive_from_identifier(const std::string &identifier, PrimitiveKind *r_kind);

/* A drawing holding a box or circle and its shape (filled when `fill`), or an empty drawing
 * if the drag is too small. `points`: the drag's two corners, opposite corners of the bounds.
 * Circles are four points with circle curvature. */
VectorDrawing primitive_drawing(PrimitiveKind kind, const std::vector<float2> &points, const Style &style,
                                bool fill, int columns = 3, int rows = 3);
/* Adds `src` to `dst` (its points, curves, shapes and grids) and selects only the added points. */
void drawing_append_selected(VectorDrawing &dst, const VectorDrawing &src);

/* Edges (curve segments) picked: both their points selected, and not left out by Edges mode (edge_deselected). */
std::vector<ShapeEdge> drawing_selected_edges(const VectorDrawing &drawing);
/* Whether segment `s` of `curve` is picked, as drawing_selected_edges. */
bool drawing_edge_selected(const VectorDrawing &drawing, const Curve &curve, int s);
/* Edges mode's pick: exactly `edges` picked, with their points; every other point unpicked, and any other segment
 * whose two points that picks left out (edge_deselected). Handles' picks stay. */
void drawing_edges_select(VectorDrawing &drawing, const std::vector<ShapeEdge> &edges);
/* Clears edge_deselected where a segment's two points aren't both picked (`all`: everywhere, as leaving Edges mode
 * does), so a later pick of both points picks the edge. Returns how many it cleared. */
int drawing_edge_deselected_mend(VectorDrawing &drawing, bool all = false);
/* Hide Edge: hides or shows the outline along these segments. */
void drawing_set_edges_hidden(VectorDrawing &drawing, const std::vector<ShapeEdge> &edges, bool hidden);

/* Sets the corner type of the selected points. */

/* Mean radius of the selected points, or -1 if none are selected. */
float drawing_selected_mean_radius(const VectorDrawing &drawing);
/* Mean opacity of the selected points, or -1 if none are selected; setting it moves each by the same amount
 * (clamped to 0-1), as Mean Radius does. */
float drawing_selected_mean_opacity(const VectorDrawing &drawing);
void drawing_set_selected_mean_opacity(VectorDrawing &drawing, float mean);
/* Sets the mean radius of the selected points, as the Mean Radius field does: each point
 * moves by the same amount (clamped to 0-1), so their differences are kept. */
void drawing_set_selected_mean_radius(VectorDrawing &drawing, float mean);

/* Shapes with any selected point: the ones arranging and the Properties shape list act on. */
std::vector<bool> drawing_selected_shapes(const VectorDrawing &drawing);

/* Join Fills (F with whole loops selected, as Grease Pencil's Join Fills): the shapes
 * all of whose points are selected and that go round become one shape, its loops filling together (a loop
 * inside another a hole, Even-Odd unless it had a rule already), with the look and place of the first of
 * them, the sub shapes of them all under it. A sub shape picked with the shape it is under goes along with that one, unless
 * those are all that is picked. One with an Intersect under it stays apart (`r_intersects`: one did): that would cut the
 * others down to it too. Returns how many shapes went into it (0 with fewer than two). */
int drawing_join_fills(VectorDrawing &drawing, bool *r_intersects = nullptr);
/* F on a whole loop (every point of a closed curve selected) with no fill round it, as F makes a face of it, and
 * Create Shape: a line all the way round it (and on nothing else) is filled, else a new shape in `style`
 * fills and outlines it. A loop all of whose segments a filled shape takes in (with holes or other loops too) is filled
 * already. A curve whose last point is its first again (its ends merged) is closed as it is filled. Returns how
 * many loops it filled. */
int drawing_fill_loops(VectorDrawing &drawing, const Style &style);
/* After a curve is closed (F on its two ends, Merge): each curve `closed` names (by index) that is a loop with no shape
 * on it at all, which would show nothing, gets a new shape in `style` filling and outlining it, as an auto-fill
 * does. Loops it didn't close are left as they are, and so is a line along it, which already runs on round it.
 * Returns how many loops it filled. */
int drawing_fill_bare_loops(VectorDrawing &drawing, const Style &style, const std::vector<bool> &closed);
/* Separate Fills: each shape all of whose points are selected and that has several runs of edges becomes
 * a shape per run, each with its look and the sub shapes that act on it, the first keeping its place and number.
 * Returns how many shapes were made. `bent`: as for drawing_shapes_split. */
int drawing_separate_fills(VectorDrawing &drawing, bool bent = false);

/* A shape is a set of connected points (joined by curves). Each point's connected part, by its id: points joined by
 * curves share a number. */
std::map<uint64_t, int> drawing_point_parts(const VectorDrawing &drawing);
/* Joining (Merge, F): shapes on connected points, under the same parent, become one. Its fill (colour, rule, material)
 * comes from shape `look` (an id: the one the active point is on) where that is one of them and has a fill, else from
 * the lowest of them that has one; its line likewise; it keeps the place, name and number of `look`, or else the
 * lowest. Their sub shapes go under it. `at_selected`: only those of them on a selected point (the points just joined),
 * so shapes that share points otherwise (a Stroke Pen line welded to another) stay apart. Returns how many shapes went
 * into others. */
int drawing_shapes_join(VectorDrawing &drawing, uint64_t look = 0, bool at_selected = false);
/* After a delete: a shape whose points were connected (`before`, from drawing_point_parts) and are now apart keeps its
 * biggest part, each other part becoming a copy with its look named .001 on, just above it. Parts it had apart before
 * (a hole) stay with it. Its sub shapes go with the parts they act on, copied where that is several; parts one is added over
 * stay one shape, and so does an Intersect sub shape. A Subtract acts on every part it can come over, one that moves against
 * it, or that it moves against, by keys of any timeline or by bones; parts an Exclude can come over so stay one shape.
 * `bent`: other things move the drawing's points apart (a deform, a live copy's own points). Returns how many shapes were
 * made. */
int drawing_shapes_split(VectorDrawing &drawing, const std::map<uint64_t, int> &before, bool bent = false);
/* A shape is its connected points: a segment no shape draws becomes the shape that runs along its curve up to it (one
 * there at both its ends first, else the lowest at either end), again until none is left, so a line grown or closed by
 * an edit that forgot its shape (Extrude on a shape with a fill, then F) is drawn and filled with it. It never spreads
 * through a point onto another curve: a bare curve stays bare, welded to a shape or not. Returns how many segments it
 * gave a shape. */
int drawing_shapes_cover(VectorDrawing &drawing);
/* Connecting a line's ends: each shape with no fill that now goes all the way round a curve `closed` names (just closed)
 * is filled in its line's colour. Returns how many. */
int drawing_fill_closed_lines(VectorDrawing &drawing, const std::vector<bool> &closed);
/* The shape the active point is on (its id), whose look joins take: `active_shape` (an id) when it is on it, else the
 * top one it is on; 0 with no active point. */
uint64_t drawing_active_point_shape(const VectorDrawing &drawing, uint64_t active_shape);

/* The selected points, and the points a shape runs through (each once). */
std::vector<int> drawing_selected_points(const VectorDrawing &drawing);
std::vector<int> shape_points(const VectorDrawing &drawing, const Shape &shape);
/* The average position of some points (false when there are none), and moving them all by the
 * same amount; their stored handles come along. */
bool drawing_points_mean(const VectorDrawing &drawing, const std::vector<int> &points, float2 *r_mean);
void drawing_points_move(VectorDrawing &drawing, const std::vector<int> &points, float2 delta);

/* Proportional editing (O): moving selected points drags the points around them too,
 * the less the further they are, out to the proportional size, by one of these falloffs. */
enum class ProportionalFalloff { Smooth, Sphere, Root, InverseSquare, Sharp, Linear, Constant, Random };
constexpr int PROPORTIONAL_FALLOFF_COUNT = 8;
/* Its name in the menu ("Inverse Square"), and its identifier for scripts ("INVERSE_SQUARE"). */
const char *proportional_falloff_name(ProportionalFalloff falloff);
const char *proportional_falloff_identifier(ProportionalFalloff falloff);
bool proportional_falloff_from_identifier(const std::string &id, ProportionalFalloff *r_falloff);
/* How far each point is from the selected points (0 for those; infinity where it can't reach):
 * straight across, or along the curves (`connected`, Connected Only: only points on a
 * curve that has selected points move). `positions`: where the points are, one per point. */
std::vector<float> drawing_proportional_distances(const VectorDrawing &drawing, const std::vector<float2> &positions,
                                                  bool connected);
/* How much of the move a point `distance` from the selection gets, from 1 (selected) to 0 at
 * `size` and beyond. `point`: its index (Random gives each point its own amount). */
float proportional_weight(ProportionalFalloff falloff, float distance, float size, int point);

/* Where a point is in the setup pose (frame 0): its frame-0 key, or, not keyed, its value as last
 * recorded. Mirror editing pairs points by it, so the pairs hold on every frame. */
float2 point_setup_pos(const MeshPoint &point);
/* A handle's offset from its point in the setup pose (frame 0). */
float2 handle_setup(const CurvePoint &cp, bool in);
/* Handle Angle and Length: how a handle (an offset from its point) has turned from its setup one
 * (radians, the turn nearest `near_turn`, so whole turns carry on) and how much longer it is; and
 * the handle they make. A setup handle with no length turns from pointing back along the curve: an in
 * handle (`in`) from pointing back (half a turn), an out handle from pointing on, so an aligned pair pulled
 * out of it turns together between keys. */
float2 handle_change(float2 setup, float2 handle, float near_turn, bool in);
float2 handle_from_change(float2 setup, float2 change, bool in);
/* `ch`, a point's position keys (changes from its setup), of a drawing carried by `by`: on every timeline, their paths'
 * handles too. */
void place_keys_carry(Channel<float2> &ch, const Transform2D &by);
/* The setup of the handle at `cp`'s `in` side, of a drawing carried by `by`, and how it is turned and lengthened from that,
 * now and by its keys on every timeline (the handle itself not carried yet). A reflection turns it the other way round. */
void handle_keys_carry(CurvePoint &cp, bool in, const Transform2D &by);
/* Gives `cp`'s In or Out handle what moves `from`'s (`from_in` or its Out one: a curve can run the other way round), its keys
 * and its actions', `share` of its length on every frame, as the cut that leaves a piece of its segment makes it. Nothing
 * where nothing moves it. */
void curve_point_handle_take(CurvePoint &cp, bool in, const CurvePoint &from, bool from_in, float share);
/* The points' Transforms and the handles' Angle and Length from the points and handles as they
 * are (only what moved since: a round trip isn't exact to the last bit, and a value differing from
 * its last recorded one is an edit), and the points and handles back from them. A point or handle
 * new since the keys last saw it (nothing recorded, no keys) is in its setup pose. */
void drawing_changes_from_values(VectorDrawing &drawing);
void drawing_values_from_changes(VectorDrawing &drawing);
/* Frame 0's edits become the setup pose. */
void drawing_take_setup(VectorDrawing &drawing);
/* Away from frame 0, as Clear Location and Clear Rotation: `positions` (Alt G) puts the
 * selected points back where they are in the setup pose (their Transform 0); `handles` (Alt R)
 * gives their handles, or a handle picked on its own, back their setup shape (Angle and Length 0).
 * Returns how many points and handles changed. */
int drawing_clear_selected_pose(VectorDrawing &drawing, bool positions, bool handles);
/* Points new since the keys were last recorded, on a curve whose points are animated: each takes
 * the motion of its nearest recorded neighbours along the curve (in between, blended by distance;
 * past an end, the end's), keyed where they are, so adding a point doesn't break the animation.
 * `frame` is the frame it was added on: it stays where it was put there. */
void drawing_new_points_follow(VectorDrawing &drawing, int frame);
/* A point of a drawing and how much of a place's motion is its (a place's shares add up to 1), and is its turned a quarter
 * (which add up to 0). */
struct MotionShare {
  int point = 0;
  float share = 0.0f;
  float turn = 0.0f;
};
/* Whether any point has keys (its place, width or handles, an action's too) or bone weights: what one a cut puts in takes
 * along. */
bool drawing_points_move(const VectorDrawing &drawing);
/* Gives new point `p` the motion of a place that moves as `shares` of `from`'s points do (their keys, blended; it stays
 * where it is on `frame`) and, with none of its own, their bone weights. */
void point_follow_shares(MeshPoint &p, const VectorDrawing &from, const std::vector<MotionShare> &shares, int frame);
/* The same for the In or Out handle of `cp`, on new point `p`, which has its own motion already: `shares` are of the place the
 * handle ends at. Turned and lengthened as that place moves round `p`, on the frames it does. */
void handle_follow_shares(CurvePoint &cp, bool in, const MeshPoint &p, const VectorDrawing &from,
                          const std::vector<MotionShare> &shares, int frame);
/* Gives new point `p`, put in at `t` along segment `edge` of `drawing` by a cut on `frame`, what moves the line there: the
 * place it has on each keyed frame, of the timeline and of every action, the width, and the bone weights. */
void drawing_place_follow(const VectorDrawing &drawing, ShapeEdge edge, float t, MeshPoint &p, int frame);
/* The same for the In or Out handle of `cp`, whose segment is the piece from `t` to `to` along `edge`. */
void drawing_place_handle_follow(const VectorDrawing &drawing, ShapeEdge edge, float t, float to, CurvePoint &cp, bool in,
                                 int frame);
/* `p`, on `drawing`'s segment `edge` at `t` as drawing_place_follow or its own keys have it, was moved off it by `offset` (its
 * place has it already): it is off it the same way on every frame it is keyed on, turned as the line is there. */
void drawing_place_offset_follow(const VectorDrawing &drawing, ShapeEdge edge, float t, float2 offset, MeshPoint &p);
/* The points drawing_split_segment put into segment `edge` of the drawing as it `was`, at `ts` along it (increasing), and
 * their handles: they go on as the line does there on every keyed frame and in every action, so it keeps its shape. They are
 * as wide as they are to be on `frame`, the one shown. Nothing where no key or action moves the segment. Between keys the line
 * is a little off, but on `frame`, where that is an edit to key; `into_setup`: edits there go into frame 0 (Edit Frame 0),
 * which this one must not, so they show where their keys have them. */
void drawing_splits_follow(VectorDrawing &drawing, const VectorDrawing &was, ShapeEdge edge, const std::vector<float> &ts,
                           int frame, bool into_setup);
/* A point's mirror image across the layer's vertical (`x`) and/or horizontal (`y`) axis (mirror editing uses the
 * vertical one alone). The point at `point`'s mirror image in the setup pose, or -1 (a point on the axis has
 * none). */
int drawing_find_mirror_point(const VectorDrawing &drawing, int point, bool x, bool y);
/* Points of `drawing` in exactly the same place as `point` (two lines' ends, two boxes' corners) each have an image of
 * their own where `other` (which may be the same drawing) has as many: `nearest` is the point found nearest `point`'s place
 * in `other` (its place through `to`), and this is the one of those at that place that is `point`'s: the one whose
 * neighbours are its neighbours' images (as near as `tolerance`), else in the order they come. */
int drawing_image_among(const VectorDrawing &drawing, int point, const VectorDrawing &other, const Transform2D &to, int nearest,
                        float tolerance);
/* Gives `dst`'s curve points the alignment, curvature and (reflected) handles of the matching
 * curve points of `src`, its mirror image. */
void drawing_mirror_handles(VectorDrawing &drawing, int src, int dst, bool x, bool y);

/* A moving point (`src`) and its mirror image (`dst`, not moving itself), reflected across x, y
 * or both. */
struct MirrorPair {
  int src = -1, dst = -1;
  bool x = false, y = false;
  bool operator==(const MirrorPair &) const = default;
};
/* The mirror images of the `moving` points across the layer's vertical axis (mirror editing's X), paired in the setup
 * pose; selected points move by themselves, so they are no one's image. */
std::vector<MirrorPair> drawing_mirror_pairs(const VectorDrawing &drawing, const std::vector<int> &moving, bool mirror_x);
/* After the moving points moved, snaps their images to the reflected spot, handles too, on any
 * frame. */
void drawing_apply_mirror(VectorDrawing &drawing, const std::vector<MirrorPair> &pairs);
/* After changing the selected points' (or handles') handles: the same on their mirror images across the vertical
 * axis, with mirror editing on. */
void drawing_mirror_selected_handles(VectorDrawing &drawing, bool mirror_x);

/* Symmetrize (the right-click menu): makes the selected points mirror images across the layer's
 * vertical axis, copying one side onto the other (`right_to_left`: the right side's onto the left).
 * Points within `threshold` of the axis are its own: they snap onto it and their two handles mirror
 * each other (made flat when nearly flat). The others pair up by where each one's reflection lands
 * nearest, in the setup pose: each side needs as many as the other, or nothing changes. A copy takes
 * its partner's place, handles (reflected), width and corner, and with `weight_flip` its weights
 * (bone ids through the map: _L to _R). On the setup frame it reshapes the drawing; posed
 * (`setup_frame` false) it mirrors the pose: each copy's change from its setup becomes its
 * partner's, reflected. With `match` it goes by the shape as it shows now instead: sides and pairs
 * from where the points show, each copy put on the exact mirror image of its partner, the points on
 * the axis onto it, and no shape's look copied (looks hold on every frame). A curve's two sides pair from
 * opposite ends when they are even, so the line mirrors as well as its points; the rest by the nearest. */
struct SymmetrizeMatch {
  /* Per point, what takes it from where it is stored to where it shows (empty: where it is stored). */
  std::vector<Transform2D> skins;
  /* The vertical line mirrored across: x = `axis`, or with `middle` the middle of the selected points. */
  float axis = 0.0f;
  bool middle = false;
};
struct SymmetrizeResult {
  bool done = false;
  int right = 0, left = 0, centre = 0;
  /* Uneven: the points left without a partner. */
  std::vector<int> unmatched;
  /* Done: each point copied (source) onto its partner (destination), and the points on the axis. */
  std::vector<std::pair<int, int>> copied;
  std::vector<int> centre_points;
  bool operator==(const SymmetrizeResult &) const = default;
};
/* Symmetrize's looks: each shape of `from` whose points all have an image in `image` (point -> point
 * of `to`) gives its look (Fill and Outline, colours, width, brush, material) to the shape of `to` made
 * of those images (not itself). Returns how many shapes changed. */
int drawing_copy_shape_looks(const VectorDrawing &from, VectorDrawing &to, const std::map<int, int> &image);
SymmetrizeResult drawing_symmetrize(VectorDrawing &drawing, bool right_to_left, float threshold, bool setup_frame,
                                    const std::map<uint64_t, uint64_t> *weight_flip,
                                    const SymmetrizeMatch *match = nullptr,
                                    const std::vector<bool> *gives = nullptr);
/* (`gives`: the points that are copied whichever side they are on, where just one of a pair is; `right_to_left` says
 * for the rest.) */
/* Whether points at `a` and `b` are partners though the threshold counts one or both as on the axis at x = `axis`:
 * across it from each other, one within the threshold of the other's mirror image, and mirroring moves them less
 * than the axis would. So raising it can't break a pair. */
bool symmetrize_near_pair(float2 a, float2 b, float axis, float threshold);

/* Layer Symmetrize's copy: the drawing flipped left to right across its own vertical axis, as its
 * setup pose, with its point, handle and curvature keys gone (so it rests there on every frame).
 * Detail points flip across their segments. */
void drawing_mirror_setup_x(VectorDrawing &drawing);

/* Deselects every handle. */
void drawing_deselect_handles(VectorDrawing &drawing);
/* Whether curve point `cp` counts as selected for handle editing: its point or a handle is. */
bool curve_point_selected(const VectorDrawing &drawing, const CurvePoint &cp);
/* Align (or, `align` false, Unalign) the selected points' handles. With only one handle of a
 * point picked, that handle is the one that turns into line. Returns how many points changed. */
int drawing_align_selected_handles(VectorDrawing &drawing, bool align,
                                   std::vector<std::tuple<int, int, AlignFollow>> *r_aligned = nullptr);
/* The selected points' alignment: -1 none selected, 0 free, 1 aligned, -2 some of each. */
int drawing_selected_alignment(const VectorDrawing &drawing);
/* Peak (`peak`) or Smooth the selected points' handles, once: Peak points them a third of the
 * way to the neighbours (straight lines, a corner) and unaligns them; Smooth gives them
 * smooth handles and aligns them. Returns how many points changed. */
int drawing_set_selected_handles_shape(VectorDrawing &drawing, bool peak);
/* Older files could key zero-length handles on frame 0 for points whose handles were first
 * stored on a later frame; gives those keys the handles the points had in the setup pose. */
void drawing_repair_stale_handle_keys(VectorDrawing &drawing);

/* Where shapes go in the stacking order. Shapes later in the list draw on top. */
enum class ShapeArrange { Forward, Backward, ToFront, ToBack };
/* Moves the selected shapes, keeping their order among themselves. Returns false if nothing
 * moved (none selected, or already at the top or bottom). */
bool drawing_arrange_shapes(VectorDrawing &drawing, ShapeArrange arrange);

}  // namespace oanim
