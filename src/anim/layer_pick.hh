#pragma once

/* Picking layers by where they show, for the Select Layer tool and Alt-click (layer.select_at): the
 * drawing layers drawn at a point, top first (Draw Order included), counting only where a layer
 * really shows: its fills and lines, and only where its masks (and its groups') let it show.
 * Media layers are never picked (references are traced over, not edited); hidden layers, guides
 * while guides are hidden, and layers outside Local View aren't either. */

#include <cstdint>
#include <functional>
#include <set>
#include <vector>

#include "core/math.hh"
#include "data/line_end_clear.hh"
#include "data/layer.hh"

namespace oanim {

struct Document;
struct Layer;

struct LayerPickOptions {
  /* How near a line counts as on it, in document units (a few pixels at the view's zoom). */
  float tolerance = 0.0f;
  /* Guides (layers not rendered) show: the viewport's overlays and their Guides are on. */
  bool show_guides = true;
  /* Local View's layers, or empty for every layer. */
  std::vector<uint64_t> local_view;
  /* Leave out layers that aren't Selectable (layer_selectable): clicks go through them. */
  bool selectable_only = true;
};

/* Whether clicks in the viewport pick `id`: it and every group around it Selectable. */
bool layer_selectable(const Document &doc, uint64_t id);

/* The drawing layers shown at `at` (document space), top first. */
std::vector<uint64_t> layers_at(const Document &doc, float2 at, const LayerPickOptions &options);

/* Whether `layer`'s masks (its own rows, its Clip to Below, and its groups') let it show at `at`.
 * Grow and Extend aren't counted. */
bool layer_masks_show_at(const Document &doc, const Layer &layer, float2 at);

/* End Lines at Edge (LayerMask::end_lines): where a layer's lines show, as its rows with it on say
 * (its own and its groups'), worked out once per frame with every mask shape in document space,
 * then asked point by point along the lines. Grow and Extend aren't counted. */
struct LineCutter {
  struct Piece {
    /* A shape run's outline in document space; whether it is an area (filled and closed, or Fill
     * Every Shape) and has a line, and the line's half width (document units). */
    std::vector<float2> outline;
    bool closed = false;
    bool area = false;
    bool line = false;
    float half = 0.0f;
    /* Joint Patches': whether the line is drawn from each place of the outline to the next (hidden edges); none: `line` says. */
    std::vector<bool> lined;
    /* A shape whose loops fill together: all its closed loops (document space) and its fill rule, which
     * then say what is inside rather than the outline alone. */
    std::vector<std::vector<float2>> fill_loops;
    FillRule fill_rule = FillRule::Loops;
    /* Which of the row's layers it is of (their order in the step). */
    int source = 0;
  };
  struct Row {
    int mode = 0;
    bool invert = false;
    bool fills_only = false;
    bool strokes_only = false;
    bool inside_stroke = false;
    MaskCombine combine = MaskCombine::Union;
    /* How many layers the pieces are of. */
    int sources = 0;
    std::vector<Piece> pieces;
    /* On a level's first row: its card's Start With (the level starts with everything shown). */
    bool start_shown = false;
    /* A group: its shape is what `kids` paint on nothing. */
    bool group = false;
    std::vector<Row> kids;
    /* Show All or Hide All. */
    bool whole = false;
  };
  /* What Joint Patches do (anim/joint_patch.hh): the line shows where its middle is outside the other pieces' fills, and
   * along the creases it keeps. */
  struct Joint {
    /* One other piece, and where the two are joined (`zoned`: inside its patch's shape alone). */
    struct Cover {
      std::vector<Piece> pieces;
      std::vector<Piece> zone;
      bool zoned = false;
    };
    /* A stretch of the line, from a corner (its place `from`: before it, as far back as its end's taper starts) to where
     * it ends: `widths` how much of the line's width it has at each point, on places `within` that of it. */
    struct Crease {
      std::vector<float2> points;
      std::vector<float> widths;
      float within = 0.0f;
      /* The line stops at the last point, rather than going on under something. */
      bool ends = false;
      size_t from = 0;
      uint64_t patch = 0;
      /* Half the line's width (document units). */
      float half = 0.0f;
    };
    /* A corner where this line ends at one in front that is narrower than itself there: no wider than reaches that one's
     * far side, or its end would stick out of it. `widths`: half that one's width along `points`, `half` half this one's. */
    struct Corner {
      std::vector<float2> points;
      std::vector<float> widths;
      float2 at;
      float half = 0.0f;
    };
    bool on = false;
    /* It is the front one of a patch. */
    bool front = false;
    std::vector<Cover> covers;
    std::vector<Crease> creases;
    std::vector<Corner> corners;
    std::vector<LineTip> tips;
  };
  Joint joint;
  /* Drawn again over a piece it is joined to: only in the patch's shape, where it has one. */
  std::vector<Piece> only_in;
  /* The steps of each card that ends lines, the layer's, then its groups' (each level must show). */
  std::vector<std::vector<Row>> levels;
  /* Ends: Flat (cut straight) rather than Brush (the brush's own taper and fade). */
  bool flat = false;
  /* Brush ends' Reach (LayerMask::line_reach, the first card with Brush ends): line widths past
   * the edge. */
  float reach = 0.0f;
  bool empty() const { return levels.empty() && !joint.on && only_in.empty(); }
};
/* The cutter for `layer` (empty when no card of it or its groups has End Lines at Edge). `render`:
 * cards on in renders rather than in the viewport. `over`: its lines drawn again over that layer. `only`: the layers
 * drawn (Local View's), null for all that show. */
LineCutter line_cutter(const Document &doc, const Layer &layer, bool render, uint64_t over = 0,
                       const std::set<uint64_t> *only = nullptr);
/* Whether a line shows at `at` (document space) by those rows. */
bool line_cutter_shows(const LineCutter &cutter, float2 at);
/* How much of its width a line has at `at` by Joint Patches, 0 to 1. */
float line_cutter_width(const LineCutter &cutter, float2 at);
float line_joint_width(const LineCutter::Joint &joint, float2 at);
/* Whether one of a patch's pieces covers `at`. */
bool line_joint_covers(const LineCutter::Joint::Cover &cover, float2 at);
/* A line's samples (as line_runs takes them) with more where a crease narrows, and their half widths as the creases have
 * them. `opacity`: one a sample, or none. */
void line_joint_widths(const LineCutter &cutter, const Transform2D &to_document, std::vector<float2> &outline,
                       std::vector<float> &radii, std::vector<bool> &visible, std::vector<StrokeJoin> &joins, bool closed,
                       std::vector<float> *opacity = nullptr);
/* The same by the masks' cards alone, without Joint Patches. */
bool line_cutter_levels_show(const LineCutter &cutter, float2 at);
/* Whether a piece's fill has `at` in it. */
bool line_piece_fills(const LineCutter::Piece &piece, float2 at);

/* A line's samples (shape_outline's: layer space, each point's half width, whether the outline runs on from it,
 * its join) as the runs that draw, each handed to `stroke` (points, half widths, closed, joins): the whole line,
 * or open runs where hidden edges break it and, with a `cutter` (`to_document` taking the line to its space),
 * where it crosses its shapes' edges, a round end stopped short of the edge as its Reach says or a flat one
 * there. `opacity` (optional, one per sample: the points' opacity) is cut into runs with them, handed to `stroke`
 * as its last argument (empty without it). */
using LineRunStroke = std::function<void(const std::vector<float2> &points, const std::vector<float> &half_widths,
                                         bool closed, const std::vector<StrokeJoin> &joins,
                                         const std::vector<float> &opacity)>;
void line_runs(const std::vector<float2> &outline, const std::vector<float> &radii, const std::vector<bool> &visible,
               const std::vector<StrokeJoin> &joins, bool closed, const LineCutter *cutter,
               const Transform2D &to_document, const LineRunStroke &stroke,
               const std::vector<float> *opacity = nullptr);

/* The group a pick with Pick: Group takes instead of `id`: its outermost group (the layer itself at
 * the top level). */
uint64_t layer_pick_group(const Document &doc, uint64_t id);

/* How a pick changes the layer selection: the picked layer alone, added to it or taken out if
 * picked already (Shift), or taken out (Ctrl). */
enum class LayerPickMode { Set, Toggle, Remove };
/* `id` made active as a press on it does: one of the picked layers, they all stay picked; another, it is picked alone. */
void layer_pick_keep(Document &doc, uint64_t id);
/* Applies a pick; returns whether the selection changed. */
bool layer_pick_apply(Document &doc, uint64_t id, LayerPickMode mode);

}  // namespace oanim
