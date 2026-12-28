#pragma once

/* Frame-by-frame layers: vector and raster layers holding a row of drawings, each shown for a stretch of frames (a block),
 * and groups of them that time their layers together.
 *
 * The timing is one stepped channel, Layer::frame_keys, whose values are drawings' ids (0: nothing shown): a block runs
 * from its key to the next, so blocks are kept, cut, copied and put in actions as any keys are. It is the layer's own, or
 * its frame-by-frame group's, which has the list of drawings (their names and marks) for every layer in it; each of those
 * keeps its own artwork by the same ids.
 *
 * The drawing shown is Layer::drawing (or raster) itself, so everything that draws, edits and bends a layer works on it as
 * on any other; frame_loaded says which one it is, and the others wait in Layer::frame_drawings. A drawing has no keys:
 * every one rests as frame 0 does, whatever frame it is changed on (animation_record). */

#include <climits>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace oanim {

struct Document;
struct FrameDrawing;
struct Layer;
struct RasterImage;
struct VectorDrawing;
enum class FrameMark : unsigned char;

/* The longest Step, and the last id a drawing can have (they are kept as floats, whole up to there). */
constexpr int FRAME_STEP_MOST = 1000;
constexpr int FRAME_DRAWING_LAST = 16000000;

/* A vector or raster layer, or a group, of frame-by-frame's. */
bool layer_is_frames(const Layer &layer);
/* The layer whose timing `layer` shows: its frame-by-frame group, or itself; null for any other layer. */
Layer *frames_owner(Document &doc, uint64_t layer);
const Layer *frames_owner(const Document &doc, uint64_t layer);

FrameDrawing *frame_drawing_find(Layer &layer, int id);
const FrameDrawing *frame_drawing_find(const Layer &layer, int id);
/* The id its timing shows at `frame` (0: nothing), an ordinary action playing left out, and as shown now. */
int frame_drawing_at(const Layer &owner, int frame);
int frame_drawing_now(const Layer &owner);
/* Each drawing's name by id: its own, else its number in the order drawings are first shown, those never shown after. */
std::map<int, std::string> frame_drawing_names(const Layer &owner);
std::string frame_drawing_name(const Layer &owner, int id);
/* The drawings' ids in that order. */
std::vector<int> frame_drawings_in_order(const Layer &owner);
/* "Drawing 3, frames 5 to 12": the one shown on `frame` and its block, "" for none. */
std::string frame_shown_text(const Layer &owner, int frame);

/* A stretch of frames showing one drawing, from `start` to before `end` (INT_MAX: on). Empty stretches are left out,
 * and `key` is false for the one from frame 0 while nothing is keyed. */
struct FrameBlock {
  int start = 0, end = INT_MAX;
  int drawing = 0;
  bool operator==(const FrameBlock &) const = default;
};
std::vector<FrameBlock> frame_blocks(const Layer &owner);
/* The block at `frame`: null where nothing is shown. */
const FrameBlock *frame_block_at(const std::vector<FrameBlock> &blocks, int frame);
/* How many blocks show drawing `id` (the timeline's; the open action's while one is open). */
int frame_drawing_uses(const Layer &owner, int id);

/* What each layer's timing shows on the frame worked out put in its Layer::drawing (raster), what was there kept: run after
 * the actions have played. */
void frame_drawings_show(Document &doc);
/* The drawing being shown kept in the list, as it is now. */
void frame_drawings_store(Document &doc);
/* Something drawn where nothing is shown makes a drawing there, and goes into Edit for it. */
void frame_drawings_adopt(Document &doc, int frame);
/* Whether the active layer is a frame-by-frame one showing nothing on the frame shown (not frame 0), where drawing makes a
 * drawing, in Pose too. */
bool frames_empty_here(const Document &doc);
/* In Pose: the drawing's points and handles moved are put back, as it has none to key. True if any were. */
bool frames_pose_hold(Layer &layer);
/* Forgets what actions picked, before they play. */
void frame_drawings_clear_action(std::vector<Layer> &layers);

enum class FrameNew { Blank, Duplicate, Empty };
/* The blocks as `blocks` has them (drawings alike side by side stay apart). */
void frame_blocks_set(Document &doc, Layer &owner, std::vector<FrameBlock> blocks);
/* A new drawing after the one at `frame`, `step` frames on where that one starts there, else at `frame` itself, later
 * blocks moved along where there is no room; Duplicate copies the drawing shown. Its frame. With `here`, always at
 * `frame`, the hold split. */
int frame_drawing_new(Document &doc, Layer &owner, FrameNew kind, int frame, int step, bool here, int *r_id);
/* A drawing added to the list alone; its id. */
int frame_drawing_add(Layer &owner, const std::string &name = "");
/* As frame_hold_set, on `blocks` alone. */
bool frame_blocks_hold(std::vector<FrameBlock> &blocks, int frame, int length, bool push);
/* A copy of drawing `id`, in every layer, added to the list alone; its id, 0 where there is no such drawing. */
int frame_drawing_copy(Layer &owner, int id);
/* The block at `frame` held for `length` frames (those from frame 1 on, for one from frame 0). `push` moves the later ones
 * along; else the block after gives up or takes the frames between. False where there is no block. */
bool frame_hold_set(Document &doc, Layer &owner, int frame, int length, bool push);
/* Every block from `first` to `last` held `step` frames, those after moved along. */
bool frame_step_set(Document &doc, Layer &owner, int step, int first, int last);
/* Shows drawing `id` in the block at `frame`, or, where nothing is shown, in a new block there. */
bool frame_drawing_place(Document &doc, Layer &owner, int frame, int id);
/* Takes the drawing out, in every layer, its blocks left empty. */
bool frame_drawing_delete(Document &doc, Layer &owner, int id);

/* Every drawing `layer` holds but the one shown (Layer::drawing), changed in place; and a raster layer's pictures. */
void frame_drawings_each(Layer &layer, const std::function<void(VectorDrawing &)> &change);
/* `change` run on each drawing in turn, the one shown too, as if it were the one shown (in Layer::drawing): for work that
 * goes by the layer. Once on any other layer. */
void frame_drawings_each_shown(Layer &layer, const std::function<void()> &change);
void frame_pictures_each(Layer &layer, const std::function<void(RasterImage &)> &change);
/* Every drawing changed, the one shown too, each as it is in the list: kept there as well, so the one shown doesn't read as
 * edited since. */
void frame_drawings_change(Layer &layer, const std::function<void(int id, VectorDrawing &)> &change);

/* A frame a drawing is shown on, in a timeline: the main one (""), or an action's. */
struct FrameShown {
  std::string timeline;
  int frame = 0;
};
/* For a change to `layer`'s drawings that goes by the frame, as a drawing holds still: one that would have two shapes gets a
 * copy for the frames of each, its blocks parted there. `at` says what a drawing gets on a frame (told apart by those
 * numbers), and `last` the frame from which that stays the same in a timeline. Its timing is its group's where it is in one,
 * whose other layers get the copies too. Returns the drawings shown, each with a frame it is; `r_added`: how many were added. */
std::map<int, FrameShown> frame_drawings_part(Document &doc, Layer &layer,
                                              const std::function<std::vector<float>(int id, const FrameShown &on)> &at,
                                              const std::function<int(const std::string &timeline)> &last, int *r_added);
/* A layer's copy out of the frame-by-frame group its original is in: the timing it followed is its own, the drawing shown still
 * shown. */
void frame_timing_own(const Document &doc, Layer &layer);
/* The artwork of drawing `id`, the one shown as it is now; null where it has none. */
const VectorDrawing *frame_artwork(const Layer &layer, int id);
const RasterImage *frame_picture(const Layer &layer, int id);

/* Why the layer can't be made frame-by-frame ("" when it can). */
std::string layer_to_frames_refuses(const Document &doc, const Layer &layer);
/* A plain vector or raster layer made frame-by-frame, its artwork at rest the one drawing, on every frame; how many of its
 * drawing's channels had keys, which go. */
int layer_to_frames(Document &doc, Layer &layer);
/* Why `layer` can't go into frame-by-frame group `group` ("" when it can). */
std::string frames_group_refuses(const Document &doc, const Layer &group, const Layer &layer);
/* Frame-by-frame groups and the layers in them put right after anything moved, copied, pasted or grouped layers: one new in
 * a group follows its timing (one drawing copied to each of the group's), one out of its group keeps a copy of that timing,
 * and what a frame-by-frame group can't hold goes above it. Run as edits are recorded. */
void frames_groups_mend(Document &doc);
/* Keys that show a drawing the layer doesn't have (pasted from another layer, or from before it was deleted) show
 * nothing. True if there were any. */
bool frame_keys_mend(Layer &owner);
/* The group's timing given to the layers in it as theirs already (a file just read); and every group's (another timeline
 * brought out). */
void frames_group_link(Layer &group);
void frames_groups_link(Document &doc);

}  // namespace oanim
