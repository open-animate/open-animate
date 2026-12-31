#pragma once

/* Draws a document's layers into an offscreen image, with masking.
 *
 * Edges are anti-aliased by multisampling: each pixel holds several samples, each either inside
 * a shape or not, averaged only at the very end. Masks live in the stencil buffer, per sample,
 * so a masked layer ends exactly where its mask's edge falls and two edges that meet leave no
 * seam (no "matte lines"). Each level of nested masking group uses one stencil bit.
 *
 * Colours are premultiplied throughout. A group with less than full opacity is drawn into its
 * own image and faded as a whole. */

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "anim/layer_pick.hh"
#include "core/math.hh"
#include "data/layer.hh"
#include "gpu/brush_dabs.hh"
#include "gpu/gpu_device.hh"
#include "gpu/tessellate.hh"

namespace oanim {

struct LineArtWalls;
struct TracedLineMemo;
struct TracedPaintMemo;

struct Document;
struct Layer;
struct Vertex;
struct BrushDabs;
struct BrushImage;
struct DrawStep;

/* Render statistics, for benchmarks (tools/render_bench, oanim.wm.render_stats): off unless asked for. One a render. */
struct RenderStats {
  int width = 0, height = 0;
  bool final_render = false;
  /* The render's own time on the CPU (not the wait for the GPU's timing), and of it: finding and making drawings
   * before drawing (prepare), and working out bones and modifiers. */
  double cpu_ms = 0.0, prepare_ms = 0.0, evaluate_ms = 0.0;
  /* Making drawings, summed over the threads that made them, and of it: flattening outlines, cutting fills into
   * triangles, stencil-then-cover fans, and strokes. */
  double make_ms = 0.0, outline_ms = 0.0, earcut_ms = 0.0, fan_ms = 0.0, stroke_ms = 0.0;
  /* Of make_ms: masks' shapes (made as they are drawn, one at a time). */
  double mask_make_ms = 0.0;
  int drawings_made = 0;
  /* By kind of draw: the GPU's time, the CPU's in the device's calls, and how many calls (gpu::Timing); and the GPU's
   * time in all (from the render's first draw to its last). */
  std::vector<gpu::Timing> kinds;
  double gpu_ms = 0.0;
  /* A viewport render that drew only part of its image (its box, x0 y0 x1 y1), or why it drew all of it. */
  bool partial = false;
  int partial_box[4] = {0, 0, 0, 0};
  const char *whole_reason = "";
  /* The layers whose steps changed, each with its box then and now, for finding why a box is big. */
  std::string changed;
  /* A viewport render the frame cache had already (set_frame_cache): stopped before making or drawing anything. */
  bool cached = false;
  /* The frame rendered and the image's key (SceneRenderer::last_frame_key). */
  int frame = 0;
  uint64_t key = 0;
};
void render_stats_set(bool on);
bool render_stats_on();
/* The statistics recorded since last taken, oldest first (at most the last 10,000). */
std::vector<RenderStats> render_stats_take();

/* Local View's layers (WindowManager::local_view) with everything inside them and every group holding
 * them: the layers it shows. Empty when none of them is still there (everything shows). */
std::set<uint64_t> local_view_layers(const Document &doc, const std::vector<uint64_t> &ids);

/* Which of a glaze's stamps (in `list`, six corners each) are laid on their own, reading the line so far: those whose
 * cap is under an earlier one's they overlap (none: empty). */
std::vector<uint8_t> glaze_stamps_alone(const std::vector<BrushVertex> &list);
/* Whether a Traced line's glaze is laid in one draw where the GPU can (gpu::Program::BrushOrdered, on unless turned
 * off here), and whether a render has found a GPU that can: for tests holding the one draw to the stamps laid in runs
 * and one at a time, which make the same line. */
void glaze_ordered_set(bool on);
bool glaze_ordered_on();
bool glaze_ordered_found();
/* A line being drawn kept in part from frame to frame (SceneRenderer::LiveKept; on unless turned off here; `whole`:
 * drawn whole each frame into the same images, for tests comparing the two), and what the last frame did: stamps it took from the kept image, stamps it
 * drew (into that image and after it), and how many times the image was begun again since the count was cleared. */
void live_kept_set(bool on, bool whole = false);
struct LiveKeptStats {
  int64_t kept = 0, drawn = 0, begun = 0;
  /* The last frame's line painted in an image of its engine's pixels (draw_dabs's `fine`, zoomed out). */
  bool sized = false;
};
LiveKeptStats live_kept_stats();
void live_kept_stats_clear();

class SceneRenderer {
 public:
  struct MaskRow;
  SceneRenderer();
  ~SceneRenderer();

  /* Renders into a texture of `width` x `height` pixels. `document_to_pixels` maps document
   * space to pixels with the origin at the bottom left. `quality` = pieces drawn per curve
   * segment; `samples` = anti-aliasing samples per pixel (rounded down to 1, 2, 4, 8 or 16
   * and to what the GPU supports). `background`, if given, makes this a final render: it fills
   * the image first and layers hidden from renders are left out. Otherwise the image starts
   * transparent and every visible layer is drawn (the viewport). Returns the OpenGL texture, which stays valid
   * until the next call, or 0 if OpenGL isn't available. */
  unsigned int render(const Document &doc, int width, int height, const Transform2D &document_to_pixels,
                      int quality, int samples, const Color *background = nullptr);

  /* Test hook: the pictures of the Traced lines a layer's drawing paints on the CPU (traced_line_paint), in their
   * order, as a render makes its steps in colour (nothing drawn, so no GPU needed); shapes kept from the last call as
   * a render keeps them. `every`: every brushed line, not only those a render paints on the CPU. */
  std::vector<std::shared_ptr<const RasterImage>> painted_lines(const Document &doc, const Layer &layer,
                                                                const VectorDrawing &drawing, bool every = false);

  /* The GPU's abilities, once a render has started it (null before, or without one): the iPad's page reports them. */
  const gpu::Caps *caps() const { return initialized_ ? &device_->caps() : nullptr; }

  /* The last render's pixels, top row first, RGBA, 8 bits each (premultiplied). */
  bool read_pixels(std::vector<uint8_t> &r_rgba, int *r_width, int *r_height);
  /* The same with the colours taken back from premultiplied, as picture files and the clipboard have them (or a clear
   * render's soft edges would be dark). */
  bool read_pixels_straight(std::vector<uint8_t> &r_rgba, int *r_width, int *r_height);
  /* The last render's pixels without waiting for the GPU: begun after a render, taken (bottom row first, as
   * premultiplied as read_pixels) a frame or so later once ready; false until then. */
  bool read_pixels_begin(int shrink = 1);
  bool read_pixels_take(std::vector<uint8_t> &r_rgba, int *r_width, int *r_height);

  /* Whether the next viewport renders draw guides, the layers not rendered (off: overlays off, so the
   * viewport shows what renders). */
  void set_show_guides(bool show) { show_guides_ = show; }
  /* A final render's background left out: clear where nothing is drawn (the pixels premultiplied, as ever). */
  void set_clear_background(bool on) { clear_background_ = on; }
  /* Its image is shown over the document's background colour (a viewport's): a layer with a blend mode mixes with that
   * where nothing else is under it, as in a final render, though the image stays clear there. (Not where renders leave
   * the background out, Document::render_transparent.) */
  void set_over_page(bool on) { over_page_ = on; }
  /* Wait for media frames to be decoded, as a final render does (a render to a file of a reference). */
  void set_wait_for_media(bool wait) { wait_for_media_ = wait; }
  /* The viewport's renders, one a frame: a drawing seen at a new zoom may be drawn as made for the
   * nearest zoom there is while the render has used its time, and is made over the next frames. */
  void set_interactive(bool interactive) { interactive_ = interactive; }
  /* A line drawn once (the one still being drawn, new each frame): its stamps streamed to the GPU as they are drawn,
   * not kept in a mesh made for drawing again, which costs a frame's worth for a long line; a Traced one laid on from
   * the stamps it had the frame before (traced_line_memo_new), so only its new end is laid each frame; one painted on the
   * CPU (a dual tip, a water edge, mixing) into the picture it had the frame before (traced_paint_memo_new), so only
   * the tiles its new end reaches are painted again. */
  void set_stream_stamps(bool on);
  /* The live line's renderer's paint memo (set_stream_stamps): a line it painted on the CPU, now finished, is painted
   * from what it laid, only the tiles its changed end reaches painted again (found by its seed, pixel, brush and
   * colours; nothing new kept there). The pen lifting no longer paints a long line whole. */
  void set_paint_memo_from(std::shared_ptr<TracedPaintMemo> memo) { handover_memo_ = std::move(memo); }
  const std::shared_ptr<TracedPaintMemo> &paint_memo() const { return paint_memo_; }
  /* A zoom moving with each step drawn (Zoom Preview off): drawings are drawn as made for the nearest zoom they
   * were made for, nothing made, so each step is quick; the render after it rests makes them all, at once. */
  void set_zooming(bool on) { zooming_ = on; }
  /* The viewport's Solid shading (ViewportShading::rendered off): brushed lines drawn as stamps on the GPU, none painted
   * on the CPU, so a line that has a water edge or a dual tip is drawn plain; with `line_art`, a line that stays
   * inside the line art is still painted, plain, to be kept inside it. Off (the default, and every render to a file):
   * everything as it renders. */
  void set_solid(bool on, bool line_art = true)
  {
    /* (The viewport's shapes are kept by a key with these in it; painted_lines' by none, so let go of.) */
    if (on != solid_ || line_art != solid_line_art_) {
      painted_lines_kept_ = {};
    }
    solid_ = on;
    solid_line_art_ = line_art;
  }
  /* Solid's Traced glaze: every stamp laid by the blend in one pass, none laid alone (glaze_stamps_alone), so a
   * fainter stamp over a stronger one lightens it a little, as where an end fades out or a faint part crosses a strong
   * one. Picking them took a long Watery ink line about 18 ms a frame when it moves. Off (the default, and every render
   * to a file): exact, as Rendered. */
  void set_glaze_plain(bool on) { glaze_plain_ = on; }
  /* Lines painted on the CPU at Auto's detail (BrushDetail) where their brush asks for all of it: the line being drawn
   * in Solid, which keeps its water edge and brush layers, its grain coarser on a large brush, and keeps up with the
   * pen (a wide wash took 3 times as long). Off everywhere else. */
  void set_paint_light(bool on) { paint_light_ = on; }
  /* For the next render: a stamp of everything it draws from but the view (the document's revisions, frame, undo
   * steps, settings; 0: unknown). The same as the render before's, only the view has changed: what it worked out
   * of each drawing but where it is on screen is kept from then. */
  void set_content(uint64_t stamp) { content_stamp_ = stamp; }
  /* Whether the last render drew everything as it is (not some drawings from another zoom, to be made over the next
   * frames): only then can it stand for the next frame when nothing has changed. */
  bool complete() const { return complete_; }
  /* The last render drew everything but brushed lines whose stamps for this zoom are still being made in the
   * background (stamps_ahead), as made for another zoom, and none of those has come in yet: its image is as good as
   * another render's until one does. */
  bool stamps_coming() const;
  /* The last render stood in only for brushed lines whose stamps were being made in the background (come or not). */
  bool stamps_waited() const { return !complete_ && waiting_only_ && !stamps_waiting_.empty(); }
  /* The images of part of the canvas it holds (acquire_placed_target) and the sized ones (acquire_sized_target, a
   * zoomed-out Traced line's): how many, and their stored pixels. A test's and a measurement's count. */
  struct ImagesHeld {
    int placed = 0, sized = 0;
    int64_t placed_pixels = 0, sized_pixels = 0;
  };
  ImagesHeld images_held() const;
  /* images_held of every renderer there is (the views', their stand-ins', tests'). */
  static ImagesHeld images_held_all();
  /* Ahead of a render at another size (a view's canvas at a zoom's rest): whether the images the renders before took
   * (the picture and its scratch images, as many of each kind as were drawn in at once) are there to take at `width`
   * by `height`, as spares (gpu::TargetDesc::loose); if one isn't, it is made now and let go of as a spare, one a
   * call. Made all on the render's frame they were up to 1.8 GB at once in a test rig (a zoom out past the camera),
   * 25 to 35 ms, and the driver took as long again to place them. Before its first render, the kinds `like`'s renders
   * took (a view's stand-in, from the view's own renderer). */
  bool prepare_targets(int width, int height, const SceneRenderer *like = nullptr);
  /* A view's camera canvas (and its stand-in), whose size changes at a zoom's rests: the picture is taken as any image
   * as big or bigger (gpu::TargetDesc::loose, read a pixel at a time: camera_image), and a smaller canvas keeps the
   * layer runs' images and their depth-stencil while it fits in them (no more than 4.5 times its pixels). Each rest at
   * another size made a new set and deleted the last, hundreds of megabytes each way on a test rig zoomed out, and the
   * card, near full, stalled 0.3 to 1.9 s when the zoom went on. Off (the default): the picture exactly its size. */
  void set_roomy(bool on) { roomy_ = on; }
  /* The last render's picture's own size (bigger than image_width by image_height when roomy). */
  void image_stored(int &r_width, int &r_height) const;
  /* Playback's frame cache (kept per frame): a viewport render works out its key, everything its
   * image is drawn from (each step's signature, the view, size and settings), once the drawings are found and before
   * any is made, and asks `has`. If the cache has that image the render stops there: render returns 0, last_cached()
   * is true, and nothing it keeps (the last image, its signatures, the runs) changes. Empty: no cache. */
  void set_frame_cache(std::function<bool(uint64_t key)> has) { frame_cache_ = std::move(has); }
  bool last_cached() const { return cached_; }
  /* The last render's key (0: it had none, as a final render, a mask previewed): an image drawn whole under it is the
   * one to keep. */
  uint64_t last_frame_key() const { return frame_key_; }
  /* Local View: draw only these layers, what's inside them and the groups holding them (empty: all). */
  void set_local_view(const Document &doc, const std::vector<uint64_t> &ids);
  /* A switch's child drawn whether the switch shows it or not (a thumbnail): it, what's inside it as its own
   * switches pick, and the groups holding it, by their eyes alone (0: none). */
  void set_force_shown(const Document &doc, uint64_t layer);

  /* The viewport's renders draw a margin around what was asked for (an eighth of its longer side), so a pan that
   * keeps within it shows the same image moved (shown_uv) with nothing drawn. */
  void set_overscan(bool on) { overscan_ = on; }
  /* Whether the last render, moved by whole pixels, shows `document_to_pixels` (a pan within its margin, the same
   * size and zoom): then the part shown becomes that (shown_uv) and the image can be shown as it is. */
  bool pan_to(int width, int height, const Transform2D &document_to_pixels);
  /* Where everything `doc` shows was drawn, in the document, as of the renders so far (each layer's place kept from the
   * last render that drew it; nothing is left out of a render for being off the image): false while a layer shown has
   * not been drawn yet, or one is a picture placed anywhere (media, raster). An empty document gives lo > hi. */
  bool content_bounds(const Document &doc, float2 *r_lo, float2 *r_hi) const;
  /* The part of the last render's image that shows what was asked for: u0, v0, u1, v1 (v up). */
  void shown_uv(float r_uv[4]) const
  {
    for (int i = 0; i < 4; i++) {
      r_uv[i] = uv_[i];
    }
  }
  /* What the last render's image covers: its pixels to document space, and its size. */
  Transform2D image_to_document() const { return document_to_pixels_.inverted(); }
  int image_width() const { return width_; }
  int image_height() const { return height_; }
  /* Off: every render draws every layer (Viewport Shading > Layer Caching). */
  void set_layer_runs(bool on) { layer_runs_ = on; }
  /* Whether the last render drew only part of its image anew, over the one before (the rest as it was), and which part:
   * x0, y0, x1, y1 of its pixels (y up; empty when nothing had changed). False: it drew all of it. */
  bool last_partial(int r_box[4]) const
  {
    for (int i = 0; i < 4; i++) {
      r_box[i] = partial_box_[i];
    }
    return partial_;
  }
  /* Why the last render (in the viewport) drew all of its image: a few words, or "" if it didn't. */
  const char *last_whole_reason() const { return whole_reason_; }
  /* Where the Line Art layers come from that lines staying inside them are clipped to (null: the document rendered),
   * its layer of the same id standing for the one drawn: a line still being drawn is rendered alone. */
  void set_line_art_document(const Document *doc) { line_art_doc_ = doc; }
  /* A line still being drawn that mixes with the lines under it: its drawing's shapes before `shape` are the layer's
   * as shown, painted only to be under it (the lines it mixes with), drawn not at all; -1, off. */
  void set_drawn_from(int shape) { drawn_from_ = shape; }
  /* A line still being drawn on a layer that a bone moves whole, drawn alone as it shows: from there to where it rests,
   * so its stamps are laid at rest and carried onto it, as the finished line's are. */
  void set_rest_from(const std::optional<Transform2D> &rest_from) { rest_from_ = rest_from; }
  /* A line still being drawn with a blend mode that lays something over what is there (brush_blend_lays_over), drawn
   * alone: what is under it on its layer is `native` (another renderer's native_texture: the layer as shown, rendered
   * apart at this one's size and place), and its layer's image holds only the change the line makes to it, to lay
   * Normally over the canvas, which shows the layer already. 0: off. */
  void set_line_under(unsigned int native) { line_under_ = native; }

  /* Onion skins' faded ghosts (gpu/onion_pictures.hh): a picture `width` by `height`, its pixels taken to the document
   * by `to_document`, laid under the undermost of `layers` (or the group drawn as one that holds it), or over
   * everything where none of them is drawn. `look` stands for all of it (another: drawn anew). No texture: none. */
  struct Ghosts {
    unsigned int texture = 0;
    int width = 0, height = 0;
    Transform2D to_document;
    uint64_t look = 0;
    std::vector<uint64_t> layers;
  };
  void set_ghosts(Ghosts ghosts) { ghosts_ = std::move(ghosts); }

  /* The anti-aliasing samples the last render used. */
  int samples() const { return samples_; }
  /* A mask card's held View: the next viewport renders show `layer`'s card `upto` (its mask alone)
   * over the drawing at 90%, white where it shows the layer's fills (`lines`: its lines) and black
   * where it hides them. 0: off. */
  void set_mask_preview(uint64_t layer, bool lines, int upto, int step = -1)
  {
    mask_preview_step_ = step;
    mask_preview_layer_ = layer;
    mask_preview_lines_ = lines;
    mask_preview_upto_ = upto;
  }

 private:
  /* Pixels x0 <= x < x1, y0 <= y < y1 of the image (y up), or all of it (`whole`). */
  struct PixelRect {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool whole = true;
    bool operator==(const PixelRect &) const = default;
    /* Whether every pixel of `inner` is one of these. */
    bool contains(const PixelRect &inner) const
    {
      return whole || (!inner.whole && (inner.x0 >= inner.x1 || inner.y0 >= inner.y1 ||
                                        (inner.x0 >= x0 && inner.y0 >= y0 && inner.x1 <= x1 && inner.y1 <= y1)));
    }
  };
  /* Mask levels as a target holds them (the stencil's, or GPU Geometry's depth's): each level's cards, and where it
   * was worked out (its masked layer's region: elsewhere what it holds means nothing). */
  struct HeldMasks {
    std::vector<std::vector<std::vector<MaskRow>>> levels;
    std::vector<PixelRect> regions;
    void clear()
    {
      levels.clear();
      regions.clear();
    }
    bool operator==(const HeldMasks &) const = default;
    /* Whether level k holds `cards` all over `region` (a layer beside the last one drawn, inside the region its
     * masks were worked out for, uses them as they are). */
    bool holds(size_t k, const std::vector<std::vector<MaskRow>> &cards, const PixelRect &region) const
    {
      return k < levels.size() && levels[k] == cards && regions[k].contains(region);
    }
  };
  /* Drawn into: multisampled colour and depth-stencil, and the image the samples resolve into. The colour is a
   * multisample texture (with the standard sample places) when there are samples, so layer runs' images line up with
   * it sample for sample. */
  struct Target {
    gpu::Target target;
    bool in_use = false;
    /* Its colour in half floats (TargetDesc::float_color). */
    bool float_color = false;
    /* One sample a pixel, whatever the render's: a Traced line's stamps lay their own edges (acquire_target). */
    bool single = false;
    /* A size of its own (acquire_sized_target; 0: the render's). */
    int width = 0, height = 0;
    /* Only part of the render's canvas, placed on it (acquire_placed_target): its pixels the canvas's, drawn and laid
     * as the canvas's own images are. */
    bool placed = false;
    PixelRect region;
    /* Its images exactly the render's size, so they can be shown whole (the output: acquire_output); others may be
     * bigger (gpu::TargetDesc::loose). */
    bool exact = false;
    /* The stencil bits stencil-then-cover fills count in (draw_stencil_fill) may not be clear everywhere: masks
     * were worked out with them since the target was cleared (each fill then clears them under its cover first). */
    mutable bool fan_dirty = true;
    /* GPU Geometry: the mask levels its depth holds (apply_masks), outermost first: a sample's depth is how many of
     * them, in order, it is inside (or more, from levels since let go of, which still hold all of these). */
    mutable HeldMasks depth_levels;
  };
  /* What the GPU is asked to do, without naming its API (gpu_device.hh): everything below draws through it. */
  std::unique_ptr<gpu::Device> device_;

  bool init();
  Target *acquire_target(bool float_color = false, bool single = false);
  /* The render's picture: exactly its size, as it is shown whole and read. */
  Target *acquire_output();
  /* Every image but the picture back to the spares every renderer takes from (gpu::TargetDesc::loose), at the end of
   * a render: between renders a renderer keeps only what it shows and its layer runs. */
  void targets_give_back();
  /* One sample a pixel, at least `width` by `height` (the size it has is in Target::width and height). */
  Target *acquire_sized_target(int width, int height, bool float_color);
  /* An image of the canvas's `region` only (gpu::Device::target_place), as acquire_target's: what a layer drawn into
   * an image of its own shows is often a small part of the canvas (a test rig's pupils, each an Alpha Mask's layer
   * in a gradient, took 6 images of the whole canvas, some 1.4 GB zoomed out, made again at each new canvas size).
   * The canvas's own image where the region is most of it or isn't known. */
  Target *acquire_placed_target(const PixelRect &region, bool float_color = false, bool single = false,
                                bool slots = false);
  /* acquire_placed_target's. */
  std::vector<Target *> placed_targets_;
  /* `draw` with the scissor kept to `region` as well (a placed image laid on: elsewhere it holds nothing). */
  void within(const PixelRect &region, const std::function<void()> &draw);
  void release_target(Target *target);
  void free_targets();
  void bind_target(const Target *target);
  void resolve(const Target *target);
  /* A second image as `line` (one sample a pixel, its size and place), for a stamp to read the line so far from while
   * the line's own is drawn in; and `box` of one's pixels copied to the other. */
  Target *line_copy(const Target *line);
  void copy_line(const Target *from, const Target *to, const int box[4]);
  /* The pixels under every stamp of `list` (`count` corners, six a stamp), a pixel round them: x0, y0, x1, y1. */
  void stamps_box(const Target *target, const BrushVertex *list, size_t count, const Transform2D &to_clip,
                  int r_box[4]) const;
  void clear(const Color &color);

  /* Layer runs (the viewport): the layers drawn, bottom first, each with a signature of all it draws from (its
   * drawing as drawn, where, how opaque, its masks and the layers they take, theirs, and so on); those whose
   * signature changed since the last render are drawn as they are ("live"), and each stretch of others between
   * them comes from an image of that stretch kept from when it was drawn, laid over what is below sample for
   * sample. Editing one layer draws it and what depends on it, not the whole document. */
  struct LayerRun {
    size_t begin = 0, end = 0;
    std::vector<uint64_t> signatures;
    Target *image = nullptr;
  };
  std::vector<LayerRun> runs_;
  /* The steps the runs were made for (their layers) and the view they were drawn in. */
  std::vector<uint64_t> run_layers_;
  uint64_t run_view_ = 0;
  /* The last render's steps and signatures, to see which changed. */
  std::vector<uint64_t> last_layers_, last_signatures_;
  /* The layers inside each step that is a group drawn as one, all the way down. */
  std::vector<std::vector<uint64_t>> last_inside_;
  /* And each step's signature leaving out its drawing (step_rest_signature): the same, and only the drawing changed,
   * so a partial render can redraw only the paint steps that differ (changed_region). */
  std::vector<uint64_t> last_rests_, rests_now_;
  uint64_t last_view_ = 0;
  /* The tessellation each layer was last drawn from (not a mask's coverage) and where, by the render that drew it;
   * `mixed` if one render drew it from two (then where it is shown isn't known step by step). */
  struct LastDrawn {
    uint64_t key = 0;
    Transform2D transform;
    uint64_t serial = 0;
    bool mixed = false;
  };
  std::unordered_map<uint64_t, LastDrawn> last_drawn_;
  void note_drawn(uint64_t layer, uint64_t key, const Transform2D &transform);
  gpu::DepthStencil run_depth_stencil_;
  /* This render's drawings as drawn: each layer's tessellation key with where it is drawn. */
  std::unordered_map<uint64_t, uint64_t> drawn_signature_;
  std::unordered_map<uint64_t, uint64_t> signature_memo_;
  std::vector<uint64_t> signature_busy_;
  /* Loops of masks: the layers worked out while one of their loop isn't yet, each with the place in signature_busy_ of
   * the first its own reaches, and the first reached since the one being worked out began. */
  std::unordered_map<uint64_t, size_t> signature_open_;
  size_t signature_low_ = SIZE_MAX;
  uint64_t layer_signature(const Document &doc, const Layer &layer);
  uint64_t masks_signature(const Document &doc, const Layer &layer);
  /* What a group drawn as one image draws, in the order it does: its own layers' order (Draw Order moves them), and
   * the pieces of layers outside it that lie on a layer in it (LayerMask::follow_order), which layer_signature, going by
   * its children, doesn't see: moved alone, such a layer kept its old picture. */
  uint64_t group_steps_signature(const Document &doc, const Layer &group);
  uint64_t step_signature(const Document &doc, const DrawStep &step);
  /* step_signature without the layer's drawing: what else of it is drawn (shown, opacity, place, masks). */
  uint64_t step_rest_signature(const Document &doc, const DrawStep &step);
  void draw_step(const Document &doc, const DrawStep &step, Target *target);
  /* set_ghosts, and this render's: the layer whose step they are laid under (null: over everything), and the look the
   * last render's were. */
  Ghosts ghosts_;
  const Layer *ghosts_under_ = nullptr;
  /* Which of its steps: a layer drawn in pieces (Follow Draw Order) has several. */
  uint64_t ghosts_step_ = 0;
  bool ghosts_before(const DrawStep &step) const;
  /* What `layers` draw, bottom first (draw_order_steps, by what this render shows). */
  std::vector<DrawStep> steps_of(const Document &doc, const std::vector<Layer> &layers) const;
  uint64_t last_ghosts_ = 0;
  void draw_ghosts(Target *target);
  /* `signatures`: each step's (empty: worked out here). `partial`: only part of the image is drawn (limit_), so no
   * run's image is made (it would hold that part alone). */
  void draw_layers_in_runs(const Document &doc, const std::vector<DrawStep> &steps, const std::vector<char> &clean,
                           std::vector<uint64_t> signatures, bool partial);
  /* Which steps are clean this render (pushed, as dirty tags set by whatever changes rather
   * than worked out): their signature is last render's without looking, and they aren't prepared. Clean: in a kept
   * run, a plain drawing (no masks on it or its groups, no modifiers but the bones', not a reference) none of whose
   * groups or own self has a new revision, while only a few layers have one. Every so often none is, so anything
   * changed without a new revision is caught. */
  std::vector<char> clean_steps(const Document &doc, const std::vector<DrawStep> &steps, uint64_t view);
  uint64_t runs_view() const;
  std::unordered_map<uint64_t, uint64_t> seen_revisions_;
  /* The frame cache (set_frame_cache), whether the last render was in it, and its key. */
  std::function<bool(uint64_t)> frame_cache_;
  bool cached_ = false;
  uint64_t frame_key_ = 0;
  int clean_renders_ = 0;
  /* The steps that changed in the last render that drew everything: runs are made only once the same ones change
   * again (as Flutter caches a picture only once it has been drawn unchanged for some frames), so a one-off change
   * doesn't pay for images. */
  std::vector<size_t> last_live_;
  std::set<uint64_t> skip_prepare_;
  Target *make_run_image();
  void free_run_image(Target *target);
  void free_runs();
  /* The runs let go of (a view moved, a smaller canvas, stamps still being made): their images kept for
   * make_run_image to take again, as each rest at a new view deleted them and made them anew on the next frame. */
  void runs_let_go();
  /* set_roomy: the runs let go of at a smaller size, their images kept for make_run_image to take again; and the size
   * they and their depth-stencil were made at. */
  bool roomy_ = false;
  std::vector<Target *> idle_run_images_;
  int run_stored_width_ = 0, run_stored_height_ = 0;
  /* Lays a run's image over the bound target, each sample over its own. */
  void composite_run(const Target *run);
  bool overscan_ = false;
  bool layer_runs_ = true;
  float uv_[4] = {0.0f, 0.0f, 1.0f, 1.0f};
  /* The size and mapping asked for by the last render (before its margin). */
  int asked_width_ = 0, asked_height_ = 0;
  int margin_ = 0;

  /* Draws a list of layers (top first) into the bound target, bottom first. */
  void draw_layers(const Document &doc, const std::vector<Layer> &layers, const Transform2D &parent,
                   Target *target, float opacity);
  void draw_layer(const Document &doc, const Layer &layer, const Transform2D &transform, Target *target,
                  float opacity);
  /* The mask preview (set_mask_preview), over the drawing at 90%: black, and white where the mask
   * shows the layer. */
  void draw_mask_preview(const Document &doc, const Layer &layer);
  /* Sets the stencil to the masks of `masked` (the layers whose masks apply to what is drawn next)
   * and returns the stencil bits a sample needs (and in applied_depth_, the depth levels). */
  unsigned apply_masks(const Document &doc, const std::vector<const Layer *> &masked);
  /* GPU Geometry: the cards that cut fills and lines alike (most) go into the depth buffer as levels, each layer's
   * one level, the rest into the stencil as with Classic. A level is worked out in stencil bit `bit` (its cards, as
   * Classic works one out), then kept where the levels before it hold, written as level `level` into the depth. */
  void push_depth_level(unsigned level, unsigned bit);
  /* Lets go of the depth levels past `level`: their samples back to it. */
  void pop_depth_levels(unsigned level);
  /* Depth levels a colour sample must be inside (all of the bound target's first this many). */
  unsigned depth_required_ = 0;
  unsigned applied_depth_ = 0;
  /* One card's steps, in order, painted on its start into stencil bit `result` (using `scratch` for
   * each step's shape). `nested`: inside a clip base's masks, whose own Clip to Below isn't looked at.
   * `free`: stencil bits nothing holds yet, which a Clip to Below step works out its base's masks in. */
  void evaluate_mask_rows(const Document &doc, const std::vector<MaskRow> &rows, unsigned result, unsigned scratch,
                          bool nested, unsigned free = 0);
  /* Cards that must all show, into `result`: the first there, each other one in the spare bit and
   * kept only where both hold (`free` must hold the spare for more than one). */
  void evaluate_mask_cards(const Document &doc, const std::vector<std::vector<MaskRow>> &cards, unsigned result,
                           unsigned scratch, unsigned free);
  /* A row's layer (grown or shrunk as the row says, in mask_pass_) into stencil bit `bit`: its
   * shapes as drawn, before any masks of its own. */
  void draw_mask_source(const Document &doc, const Layer &source, unsigned bit, bool nested);
  /* Clip to Below's base into stencil bit `bit` as it shows: only its shown layers, each where its
   * own masks (and its groups' inside the base) show it, worked out in `free` bits (in the nested
   * ones, one level deep, without two of them). `nested`: without their masks. */
  void draw_clip_base(const Document &doc, const Layer &layer, unsigned bit, bool nested, unsigned free,
                      std::vector<const Layer *> &chain);
  /* Wherever the stencil's `test` bits equal `value`, sets the `write` bits to `ref`'s. */
  void stencil_where(unsigned test, unsigned value, unsigned write, unsigned ref);
  /* Writes a layer's coverage (and its children's) into one stencil bit, set or cleared. */
  void draw_coverage(const Document &doc, const Layer &layer, const Transform2D &parent, unsigned bit, bool set);
  /* Sets or clears one stencil bit everywhere. */
  void stencil_fill(unsigned bit, bool set);
  /* Stencil test for colour drawing: every bit in required_stencil_ must be set (for a layer's
   * lines, all but line_free_stencil_'s; for its fills, all but fill_free_stencil_'s; for lines drawn by
   * their edges, all but edge_free_stencil_'s; a group faded as a whole goes by its fills). */
  enum class Paint { Fill, Line, Edges };
  unsigned paint_required(Paint paint) const;
  void use_color_stencil(Paint paint = Paint::Fill);
  /* What a layer's shapes, stamps, pictures and faded groups draw with (their program aside): colour under the masks
   * use_color_stencil set, or a mask's coverage into the stencil (draw_coverage). Each draw is given it whole. */
  gpu::DrawState paint_;
  /* Whose masks use_color_stencil last set paint_ to: a stamped line drawn into an image of its own is laid on
   * under the same ones (draw_dabs), its line's (a Lines-only mask slices it) or its fill's. */
  Paint paint_as_ = Paint::Fill;
  /* Draws a vector layer's shapes into the bound target. */
  void draw_drawing(const Document &doc, const Layer &layer, const Transform2D &transform, float opacity);
  void draw_vertices(const std::vector<Vertex> &vertices, const Transform2D &transform);
  /* Draws brush dabs. `own_colors`: a colour brush shown in its own colours. Merged alpha
   * draws them into an image of their own first, keeping the strongest dab where they overlap. */
  /* `meshes` (optional): a kept step's stamps, one mesh per image, so they stay on the GPU (uploaded the first
   * time). */
  /* How opaque a dab's pixel must be to count in a mask (see PaintStep::coverage_alpha). */
  float coverage_alpha_ = 0.5f;
  /* The step being drawn is a Traced line stamped finer than the document's pixels (PaintStep::tip_full). */
  bool tip_full_ = false;
  float tip_finer_ = 1.0f;
  /* Drawing a layer into an image of its own so its lines' blend modes act on its own pixels (draw_faded_drawing),
   * and the opacity of the line being drawn. */
  bool blend_image_ = false;
  float line_cap_ = 1.0f;
  /* `settings` (optional): the brush's, for its grain. */
  void draw_dabs(const BrushDabs &dabs, const std::vector<BrushImage> &images, int own_colors, bool merged,
                 const Transform2D &transform, float opacity, std::vector<gpu::Mesh> *meshes = nullptr,
                 const BrushSettings *settings = nullptr, bool traced = false);
  /* draw_dabs's part for a line being drawn (LiveKept): its stamps up to those settled from the kept image (newly
   * settled ones drawn into it first), the rest by `draw_range` (into an image, from, to: those stamps of its list)
   * after them in the work image, which then stands in for `own` (let go of), zoomed out from `fine_from`, `draw`
   * set for it. False (nothing drawn): draw it whole into `own`. */
  bool live_kept_draw(const BrushDabs &dabs, const BrushSettings *settings, Target *&own, gpu::Draw &draw,
                      bool resized, float fine, float2 &fine_from, const PixelRect &box, bool merged, bool glaze,
                      bool grain_once, int own_colors, bool traced, const Transform2D &transform,
                      const std::function<void(Target *, size_t, size_t)> &draw_range);
  gpu::Texture brush_texture(const BrushImage &image);
  /* A grain's picture as a repeating texture; `sharp`, read nearest where drawn smaller than its pixels (a Traced
   * line's, as its engine reads it), else mipmapped (a Fitted line's, as raster_paint.cc reads it). */
  gpu::Texture grain_texture(const BrushImage &image, int level);
  /* The mean of its alpha, what Emphasize pushes the grain away from. */
  float grain_mean(const BrushImage &image);
  /* Layer space -> pixels -> clip space. */
  Transform2D to_clip(const Transform2D &transform) const;
  /* Blends `source`'s resolved image onto the bound target. */
  void composite(const Target *source, float opacity, bool whole_levels = false);
  /* Lays `line`'s resolved image (faded by `opacity`) onto the bound target `under` by blend mode `mode`
   * (BrushBlend), within the scissor box: what is under it read from its resolved image. */
  void lay_blended(const Target *line, const Target *under, int mode, float opacity);
  /* Whether a layer is drawn into an image of its own for its lines' blend modes. */
  bool blends_whole(const Document &doc, const Layer &layer, float opacity) const;
  /* A layer with a blend mode (Layer::blend_mode) is drawn into an image of its own and laid on what is under it by
   * the mode (lay_layer_blended); `blending_layer_` is the one being drawn into its image (drawn plainly there). */
  bool layer_blended(const Layer &layer) const;
  /* Whether a step lays something on what is under it by a blend mode: its layer, or one in its group where the group is
   * drawn straight on the target. */
  bool step_blended(const Document &doc, const DrawStep &step) const;
  void lay_layer_blended(const Target *layer, Target *under, int mode);
  uint64_t blending_layer_ = 0;
  /* Alpha Masks (LayerMask::kind Alpha) and Line: Under: a layer with either is drawn into an image of its own
   * (`picturing_layer_` the one being drawn there, plainly), Under's lines drawn again inside it (`lines_only_`: only
   * lines are drawn), then laid on through its mask image (alpha_mask_image) under its Shape Masks' stencil. */
  bool draw_layer_pictured(const Document &doc, const Layer &layer, Target *target, float opacity);
  /* Line: Under with no image (GPU Geometry, a solid layer, no Alpha Masks pictured): the layer drawn as any other,
   * where it shows marked in a free stencil bit, and the masking layers' lines drawn only there. */
  bool under_marked(const Document &doc, const Layer &layer, float opacity, const std::vector<uint64_t> &under) const;
  /* Whether `other`'s line, drawn again over `layer`, would be seen twice beside `layer`'s fill: a see-through one with
   * nothing between the two. */
  bool lines_twice_show(const Document &doc, const Layer &layer, const Layer &other);
  void draw_under_marked(const Document &doc, const Layer &layer, Target *target, float opacity,
                         const std::vector<uint64_t> &under);
  /* An image (one sample a pixel) holding in its red where `cards` show the layer, 0 to 1: each card worked out from
   * its start and multiplied in. */
  /* A mask, in whichever image already holds it: a masking layer's own picture (its alpha) or an image worked out for it
   * (its red), or one less either. */
  struct AlphaMaskImage {
    Target *target = nullptr;
    bool red = true, invert = false;
    /* Where it is in the image: a slot of picture_slots_ (from the first one). */
    int shift[2] = {0, 0};
  };
  /* Side by side in one image, a small pictured layer's own picture (slot 0) and each of its masks' layers', in the
   * order alpha_mask_image comes to them: their samples are averaged all at once. An image each cost the graphics card
   * as much for 30 pixels square as for the whole canvas, twice what drawing them did (a test rig: 99 a render). */
  struct PictureSlots {
    Target *target = nullptr;
    PixelRect region;
    int columns = 1;
    /* The next slot to be read. */
    int next = 1;
    void place(int slot, int r_shift[2]) const
    {
      r_shift[0] = slot % columns * (region.x1 - region.x0);
      r_shift[1] = slot / columns * (region.y1 - region.y0);
    }
  };
  /* While a layer's masks are put together from pictures already drawn (null: each is drawn as it is needed). */
  PictureSlots *picture_slots_ = nullptr;
  /* The slot about to be drawn into is clear already (draw_alpha_source, draw_clip_source). */
  bool slot_clear_ = false;
  /* An image for `count` slots of `region`, cleared; no target where they are too big for it, or it is off. */
  PictureSlots picture_slots_make(const PixelRect &region, int count);
  /* Draws one slot, kept within it. */
  void picture_slot_draw(const PictureSlots &slots, int slot, const std::function<void()> &draw);
  void release_mask(const AlphaMaskImage &image);
  AlphaMaskImage alpha_mask_image(const Document &doc, const std::vector<LayerMask> &cards, const PixelRect &region);
  /* The steps of a card or a group of steps, one after another from nothing or everything shown. */
  AlphaMaskImage alpha_mask_steps(const Document &doc, const std::vector<MaskStep> &steps, bool start_shown,
                                  const PixelRect &region);
  /* One area (a group's worked out first, from nothing) painted onto the mask image `into` by its verb. */
  AlphaMaskImage alpha_mask_area(const Document &doc, const MaskStep &step, const PixelRect &region);
  /* A layer drawn as it is, shown or hidden, without its own masks, into `into` (cleared first). */
  void draw_alpha_source(const Document &doc, uint64_t id, const MaskStep &area, Target *into);
  /* Clip to Below's base drawn as it shows (hidden, nothing), its own masks on it, into `into` (cleared first);
   * `fills_only`: its lines left out (`fills_only_`). */
  void draw_clip_source(const Document &doc, uint64_t id, bool fills_only, Target *into);
  /* Draws with the masks being worked out set aside (the stencil and what it holds belong to the target drawn into
   * before), as a layer's own image is drawn. */
  void draw_unmasked(const std::function<void()> &draw);
  /* Whether some of the masks held cut only lines or only fills (Cuts): an image laid on as one can't be cut so. */
  bool masks_apart() const;
  /* draw, on an image of its own, under `masks` worked out again there: the image is then laid on under none. */
  void draw_masked_within(const Document &doc, const std::vector<const Layer *> &masks,
                          const std::function<void()> &draw);
  /* `source`'s resolved image laid on the bound target by Program::AlphaMask's `mode` (gpu::ALPHA_MASK_*). */
  void lay_alpha(const AlphaMaskImage &source, int mode, gpu::Blend blend, const AlphaMaskImage &mask);
  void lay_alpha(const AlphaMaskImage &source, int mode, gpu::Blend blend)
  {
    lay_alpha(source, mode, blend, AlphaMaskImage());
  }
  uint64_t picturing_layer_ = 0;
  bool alpha_source_pass_ = false;
  /* The masking layers being drawn, each for the one before it. */
  std::vector<uint64_t> alpha_sources_;
  /* The layers left out of the masking group being drawn (MaskStep::left_out). */
  const std::vector<uint64_t> *alpha_left_out_ = nullptr;
  bool lines_only_ = false;
  /* The layer a patched piece's lines are drawn again over, only inside their patch's shape; 0 for all of them. */
  uint64_t lines_over_ = 0;
  bool fills_only_ = false;
  /* The layers whose pictures are being made. */
  std::vector<uint64_t> clip_busy_;

  /* A layer this render draws: visible, and shown in renders when this is a final render (a Media
   * layer's Guide never is). */
  bool shown(const Layer &layer) const;
  /* Each drawn layer's place in the document (content_bounds), by id: lo > hi for nothing, `anywhere` for a picture
   * that can be placed anywhere. Noted by draw_steps while `bounds_layer_` is being drawn. */
  struct LayerBounds {
    float2 lo{1e30f, 1e30f}, hi{-1e30f, -1e30f};
    bool anywhere = false;
  };
  std::unordered_map<uint64_t, LayerBounds> layer_bounds_;
  /* Those noted from nothing in this render: drawn again in it (for a mask's area, with parts of it left out), a layer adds
   * to its place. */
  std::unordered_set<uint64_t> bounds_begun_;
  uint64_t bounds_layer_ = 0;
  bool layer_shown_through_parents(const Document &doc, const Layer &layer) const;
  float layer_opacity_through_parents(const Document &doc, const Layer &layer) const;
  /* A Media layer's picture on this frame (the nearest decoded one in the viewport until the exact
   * one comes; a final render waits for it). */
  void draw_media(const Document &doc, const Layer &layer, const Transform2D &transform, float opacity);
  struct MediaTexture {
    gpu::Texture texture;
    uint64_t serial = 0;
  };
  /* One texture per Media layer, refilled when its frame changes. */
  std::map<uint64_t, MediaTexture> media_textures_;
  /* A raster layer's tiles (data/raster.hh), each its own texture. */
  void draw_raster(const Document &doc, const Layer &layer, const Transform2D &transform, float opacity);
  /* A picture's tiles (a raster layer's, a painted Traced line's), premultiplied, in its place by `transform`. */
  /* The canvas pixels a raster picture's tiles cover (with a pixel more all round), within the canvas. */
  PixelRect raster_tiles_box(const RasterImage &image, const Transform2D &transform) const;
  void draw_raster_tiles(const RasterImage &image, const Transform2D &transform, float opacity);
  struct RasterTexture {
    gpu::Texture texture;
    uint64_t used = 0;
  };
  /* By tile (RasterTile::serial: a tile never changes, so its texture is made once); let go a while after no render
   * has drawn it. */
  std::map<uint64_t, RasterTexture> raster_textures_;
  /* A gradient layer's paint (anim/gradient_shown.hh): drawn over the camera frame by the GPU, each pixel's colour
   * worked out there (Program::Paint), no picture made. Its ramp (the colours along) and its path's pieces uploaded
   * when what it shows changes; a Linear one's lattice (data/gradient.hh's GradientLattice) worked out over what the
   * view shows of the frame, again when that or the lattice's spacing changes. Places are taken from the path's middle
   * (`centre`) and divided by its length (`scale`), so the GPU's single floats keep their precision. */
  struct GradientPaint {
    gpu::Texture ramp, pieces, field;
    uint64_t content = 0, field_key = 0;
    double centre_x = 0.0, centre_y = 0.0, scale = 1.0;
  };
  std::map<uint64_t, GradientPaint> gradient_paints_;
  void draw_gradient(const Document &doc, const Layer &layer, float opacity);

  bool final_render_ = false;
  bool clear_background_ = false;
  bool over_page_ = false;
  /* That colour in this render (clear: none, or nothing is blended). */
  Color page_{0.0f, 0.0f, 0.0f, 0.0f};
  bool solid_ = false, solid_line_art_ = true;
  bool glaze_plain_ = false;
  bool paint_light_ = false;
  /* The viewport shows guides (layers not rendered): its overlays are on, Guides among them. */
  bool show_guides_ = true;
  bool wait_for_media_ = false;
  /* Local View's layers with everything inside them and every group holding them; empty: all. */
  std::set<uint64_t> local_view_;
  /* Those, or null where every layer that shows is drawn. */
  const std::set<uint64_t> *layers_drawn() const;
  std::set<uint64_t> force_shown_;
  /* Drawing a mask's coverage into the stencil (no colour): brush dabs count where they're
   * at least half covered. */
  bool coverage_pass_ = false;
  const Target *bound_ = nullptr;
  /* One texture per brush image, by BrushImage::id. */
  std::map<uint64_t, gpu::Texture> brush_textures_;
  /* How many of the stamps brush_tip_images has let go this has freed the textures of. */
  uint64_t dropped_cursor_ = 0;
  std::map<std::pair<uint64_t, int>, gpu::Texture> grain_textures_;
  std::map<uint64_t, float> grain_means_;
  /* Pieces per curve segment for the render in progress. */
  int quality_ = 12;
  /* Within one render: each layer's evaluated drawing (bones, modifiers), worked out once though
   * masks draw a layer again for each of their passes. */
  struct Evaluated {
    VectorDrawing drawing;
    /* Where the bones carry it as one piece (see layer_evaluated_drawing). */
    Transform2D rigid;
    /* The drawing's geometry_hash, once asked for. */
    uint64_t hash = 0;
    bool hashed = false;
  };
  std::unordered_map<uint64_t, Evaluated> evaluated_;
  const Evaluated &evaluated(const Document &doc, const Layer &layer);
  /* Whether a layer, or one in a group, has a line drawn by its edges (Shape::line_edges). */
  bool lines_by_edges(const Document &doc, const Layer &layer);
  /* A Traced line's dabs and their meshes, kept by what they are made from (line_dabs_): a drawing made again with
   * one line changed (a line just drawn) makes only that one, and uploads only its stamps. */
  struct SharedDabs {
    BrushDabs dabs;
    std::vector<gpu::Mesh> meshes;
    uint64_t used = 0;
  };
  /* A line being drawn: its stamps go into memory a frame before it is done with, not into new memory each frame (made,
   * cleared and copied over, a long line's took half its frame). Any of these nothing else holds is free. */
  std::vector<std::shared_ptr<SharedDabs>> live_dabs_;
  std::shared_ptr<SharedDabs> live_dabs_take();
  /* The stamps draw_dabs is drawing, for live_kept_draw to hold. */
  std::shared_ptr<const SharedDabs> live_shared_;
  /* Across renders: a drawing as drawn, by a hash of everything that makes it (its points, curves
   * and shapes, their brushes, the setup shape brushed lines lay their stamps on, the pixel size,
   * quality and mask pass; see draw_drawing), so a drawing that didn't change isn't tessellated or
   * stamped again. In layer space, so moving the layer keeps it. Its steps, in order: batches of
   * triangles, and brushed lines' stamps. */
  struct PaintStep {
    std::vector<Vertex> vertices;
    bool is_dabs = false;
    BrushDabs dabs;
    /* Or the dabs of a line kept whole (dabs then empty): a Traced line's from line_dabs_, its meshes there too; a
     * finished Fitted line's its own, shared with the copies the drawing keeps of its steps, each with its meshes. */
    std::shared_ptr<SharedDabs> shared;
    const BrushDabs &dabs_drawn() const { return shared ? shared->dabs : dabs; }
    std::string brush;
    BrushSettings settings;
    int own_colors = 0;
    bool merged_alpha = false;
    /* A Traced line's stamps (traced_line.hh): built up on their own, their flow in their strength. */
    bool traced = false;
    /* Stamped finer than the document's pixels (zoomed in, traced_line_pixel): drawn from its pictures at their own
     * size (brush_tip_images' `full`), read smoothly (gpu::Draw::tip_smooth). */
    bool tip_full = false;
    /* How many of the pixels it is stamped in one of the document's is (1 at its size; gpu::Draw::tip_finer). */
    float tip_finer = 1.0f;
    /* Or a Traced line painted on the CPU (traced_line_paint), drawn as its picture (with is_dabs). */
    std::shared_ptr<const RasterImage> picture;
    /* The line's opacity (its colour's alpha), for its blend mode. */
    float line_cap = 1.0f;
    /* A picture clipped to the line art: what the line art was made of (line_art_hash), kept only while it is so. */
    uint64_t line_art = 0;
    /* In a mask, how opaque a dab's pixel must be to count: half, or (a line cleared for Inside the
     * Stroke) any that shows, so no soft edge of it is left. */
    float coverage_alpha = 0.5f;
    /* Lines (solid or brushed), drawn without the masks whose rows end them instead (End Lines at
     * Edge with Ends: Brush; see line_free_stencil_). */
    bool is_line = false;
    /* Such a line drawn by its edges (Shape::line_edges): there is no line to end, so those masks cut it. */
    bool by_edges = false;
    Paint paints() const { return !is_line ? Paint::Fill : by_edges ? Paint::Edges : Paint::Line; }
    /* A stencil-then-cover fill (tessellate_stencil_fan): its triangles count its winding into the stencil, then its
     * last 6 vertices cover it, drawn where that isn't 0 (`even_odd`: where it is odd). */
    bool stencil_fan = false;
    bool even_odd = false;
    std::vector<uint32_t> fan_indices;
    /* What it covers (layer space), worked out when first needed (note_bounds). */
    bool bounded = false;
    float2 lo, hi;
    /* What it draws (paint_step_hash), worked out when first needed: two steps with the same draw the same. */
    bool hashed = false;
    uint64_t hash = 0;
    /* On the GPU once drawn (uploaded once, kept with it): the triangles, or the stamps per image. */
    gpu::Mesh mesh;
    std::vector<gpu::Mesh> dab_meshes;
  };
  struct Tessellated {
    std::vector<PaintStep> steps;
    uint64_t used = 0;
  };
  /* `key`: the drawing's tessellation key, so its plain colour steps can be batched (0: drawn at once). */
  void draw_steps(std::vector<PaintStep> &steps, const Transform2D &transform, float opacity, uint64_t key = 0);
  /* Batching: plain colour steps (not a mask's coverage, not brushed stamps) wait in batch_ and go out
   * together, in their order, before anything else draws or changes what they draw with (every other
   * drawing call, a mask, a target, a clear, the end of the render flushes them first). Runs of up to 32
   * steps under the same stencil test are drawn as one: their triangles copied once into a chunk's buffer
   * (kept by which steps it holds, so only a changed drawing remakes its chunk), each vertex knowing its
   * step's slot, and the steps' places and opacities given per draw, so moving layers remakes nothing. A big
   * rig's hundreds of drawings go out in a few dozen draws instead of thousands. */
  struct Batched {
    const PaintStep *step = nullptr;
    uint64_t id = 0;
    Transform2D to_clip;
    float opacity = 1.0f;
    unsigned required = 0;
    unsigned depth = 0;
  };
  struct Chunk {
    gpu::Mesh mesh;
    int vertices = 0;
    uint64_t used = 0;
  };
  std::vector<Batched> batch_;
  /* A plain drawing's geometry hash, kept while its layer's revision stays (see Revision). */
  struct KeptHash {
    uint64_t revision = 0;
    uint64_t hash = 0;
  };
  std::unordered_map<uint64_t, KeptHash> geometry_hashes_;
  uint64_t geometry_hash(const Layer &layer, const VectorDrawing &drawing, bool modified);
  std::unordered_map<uint64_t, Chunk> chunks_;
  void flush_batch();
  /* GPU Geometry: a drawing layer less than fully opaque drawn as a whole, as a group is: at full strength into an
   * image of its own, then laid over `target` sample for sample (where the layer drew), faded, under its masks; so
   * its lines don't show its fills through them, nor its shapes each other. With a single sample, as a group. */
  bool fade_whole(const Layer &layer, float opacity) const;
  void draw_faded_drawing(const Document &doc, const Layer &layer, const Transform2D &transform, Target *target,
                          float opacity);
  /* Where each layer is drawn this render, found by prepare_drawings: its kept steps (by key) and its transform. */
  /* What a drawing's key holds but the view, kept while only the view changes (set_content), by layer and pass. */
  struct KeyMemo {
    bool made = false;
    bool modified = false, brushed = false;
    uint64_t settings = 0, any_zoom = 0;
    LineCutter cutter;
    /* Its moved-whole key and the pixel size it is for. */
    uint64_t anywhere = 0;
    float anywhere_pixel = 0.0f;
    /* `settings` but the shapes' own brushes and setup: what its shapes are kept by (shapes_kept_). */
    uint64_t kept = 0;
  };
  std::unordered_map<uint64_t, KeyMemo> key_memo_;
  uint64_t content_stamp_ = 0, memo_stamp_ = 0;
  struct Drawn {
    uint64_t key = 0;
    Transform2D transform;
    /* Its drawing at any zoom (tessellated_any_zoom_), where what stands in for it, made for another zoom, is found
     * while its own isn't made yet (a zoom moving, or resting with more to make than a frame has time for). */
    uint64_t any_zoom = 0;
  };
  std::unordered_map<uint64_t, Drawn> drawn_;
  /* The layers whose drawing, as it is now, has no shapes. */
  std::set<uint64_t> drew_nothing_;
  /* A layer's region: the pixels it and everything inside it draw, a few more all round, or the whole image where any
   * of it isn't known before it is drawn (brushed lines, lines ended at masks' edges, media, a drawing made later).
   * A mask level matters only there, so its passes are kept to it (scissor). */
  PixelRect layer_region(const Document &doc, const Layer &layer);
  /* (As drawn, and [1] as an Alpha Mask's masking layer, which counts hidden layers too: shown().) */
  std::unordered_map<uint64_t, PixelRect> regions_[2];
  /* The same while drawn for an Alpha Mask's area of only some of what they draw, or of it grown. */
  std::unordered_map<uint64_t, PixelRect> area_regions_;
  /* While it lives, what shows goes by the eyes alone, not by Local View's layers: a layer looked at by itself (its ghost, its
   * tile) is still clipped to the one below it. */
  class LocalViewAway {
   public:
    explicit LocalViewAway(SceneRenderer &renderer);
    ~LocalViewAway();
    LocalViewAway(const LocalViewAway &) = delete;
    LocalViewAway &operator=(const LocalViewAway &) = delete;

   private:
    SceneRenderer &renderer_;
    bool away_;
    std::set<uint64_t> ids_;
    std::unordered_map<uint64_t, PixelRect> regions_;
  };
  /* Where a layer can show: its region, within its masks' layers' where a mask starts with nothing shown and only
   * adds their shapes (a gradient masked to an eye: the eye, not the camera frame the gradient fills). For what a
   * change redraws only (changed_region); the mask passes keep layer_region, which holds all the layer draws. */
  PixelRect layer_shown_region(const Document &doc, const Layer &layer);
  /* Where a masking layer's shape can be: it lends it before any masks of its own (or of the layers in it), a Shape
   * Mask's (`every`) every drawing in a group, hidden or faded away ones too, as draw_coverage draws them. */
  PixelRect mask_source_region(const Document &doc, const Layer &layer, bool every);
  /* The masks' bound (layer_shown_region); false when they don't bound it. */
  bool masks_bound(const Document &doc, const Layer &layer, PixelRect *r_bound);
  /* A layer's drawings (a group's inside it) made as drawing them would, nothing drawn, so layer_region knows where
   * its brushed lines go. */
  void make_drawn(const Document &doc, const Layer &layer);
  /* `a` within `b` (either whole: the other). */
  static PixelRect rect_met(const PixelRect &a, const PixelRect &b);
  std::vector<uint64_t> shown_region_busy_;
  void scissor(const PixelRect &rect);
  /* What `scissor` last limited drawing to (within limit_ on the render's own images), and what it was asked for. */
  PixelRect scissor_now_, scissor_asked_;
  /* Whether nothing drawn now reaches a pixel (a masked layer away from what a partial render draws again): its masks
   * needn't be worked out, their passes would write nothing. */
  bool scissor_empty() const
  {
    return !scissor_now_.whole && (scissor_now_.x0 >= scissor_now_.x1 || scissor_now_.y0 >= scissor_now_.y1);
  }
  /* A partial render (only the stale tiles): only what changed since the last
   * render is drawn again, over its image. Every scissor on an image of the render's size keeps within `limit_` then
   * (whole: no limit), but on a line's picture kept from render to render, which stays whole. */
  PixelRect limit_;
  bool limited(const Target *target) const;
  /* The last render's image, and what it was drawn as: a partial render draws into it again. */
  Target *last_output_ = nullptr;
  bool last_complete_ = false;
  Transform2D last_to_pixels_;
  uint64_t last_settings_ = 0;
  bool partial_ = false;
  int partial_box_[4] = {0, 0, 0, 0};
  const char *whole_reason_ = "";
  std::string changed_list_;
  /* Where the steps whose signatures changed since the last render drew then and draw now, in pixels: false if any
   * can't be known (a picture placed anywhere, a drawing not made yet), or it is most of the image. */
  static uint64_t paint_step_hash(PaintStep &step);
  /* A partial render: whether `step` lands wholly outside what the bound image is drawn within (stamps laid one by one
   * cost their work on the CPU and the GPU even where the scissor throws their pixels away). */
  bool outside_limit(PaintStep &step, const Transform2D &transform);
  bool changed_steps_region(const Document &doc, const Layer &layer, const std::function<void()> &make_now,
                            const std::function<void(float2)> &add);
  bool changed_region(const Document &doc, const std::vector<DrawStep> &steps, const std::vector<uint64_t> &signatures,
                      PixelRect *r_rect);
  /* While working out a changed step's region: brushed lines made now (not as they are drawn), nothing drawn. */
  bool make_only_ = false;
  /* The bound target cleared (clear) within `rect`: what is drawn in it stays within, and only that is read back. */
  void clear_within(const PixelRect &rect, const Color &color);
  /* What a step covers in its layer's space (PaintStep::lo, hi), worked out once and kept with it. */
  static void step_bounds(PaintStep &step);
  /* Lays `source`'s samples over the bound target, faded, under paint_, over `lo` to `hi` (clip space). */
  void lay_samples(const Target *source, float opacity, float2 lo, float2 hi);
  /* While a faded layer draws into its image: what its steps cover (clip space), to lay only that over. */
  bool track_bounds_ = false;
  float2 bounds_lo_, bounds_hi_;
  void note_bounds(PaintStep &step, const Transform2D &transform);
  void note_layer_bounds(std::vector<PaintStep> &steps, const Transform2D &transform);
  /* The same for a picture's corners (`n` of them, in the layer, placed by `transform`): a media clip, raster tiles. */
  void note_layer_corners(uint64_t layer, const float2 *corners, int n, const Transform2D &transform);
  /* A stencil-then-cover fill (PaintStep::stencil_fan) under the masks `required` (and depth_required_), drawn at
   * once. */
  void draw_stencil_fill(PaintStep &step, const Transform2D &step_to_clip, float opacity, unsigned required);
  /* This render's document asks for GPU Geometry (ViewportShading::gpu_geometry). */
  bool gpu_geometry_ = false;
  /* A step of brushed stamps, drawn at once. */
  void draw_dabs_step(PaintStep &step, const Transform2D &transform, float opacity);
  void free_step(PaintStep &step);
  std::unordered_map<uint64_t, Tessellated> tessellated_;
  /* By traced_line_dabs_key and the brush: made side by side (prepare_drawings), so locked. */
  std::unordered_map<uint64_t, std::shared_ptr<SharedDabs>> line_dabs_;
  std::mutex line_dabs_mutex_;
  /* A zoom's new stamps made on parallel_background's threads, from copies, so a rest isn't one long frame of them
   * (a test rig: 7-16 ms of traced_line_dabs and the frame 26-42 ms): those being made (by their line_dabs_ key) and those
   * made, taken into line_dabs_ by the next render. Shared with the tasks, which may outlive the renderer. A task asked
   * for before the zoom moved again (`moved`, counted by renders while zooming) is let go of unmade. */
  struct StampsAhead {
    std::mutex mutex;
    std::set<uint64_t> making;
    std::vector<std::pair<uint64_t, std::shared_ptr<SharedDabs>>> made;
    std::atomic<uint64_t> moved{0};
  };
  std::shared_ptr<StampsAhead> ahead_ = std::make_shared<StampsAhead>();
  /* For make_steps: a Traced line's stamps asked of the background (made from copies of what they are laid from);
   * true when they are being made (asked now or before), false when they came in meanwhile (then in line_dabs_). */
  bool stamps_ask(uint64_t key, const VectorDrawing &shown, const Shape &shape, const VectorDrawing *rest,
                  const Shape *rest_shape, const BrushSettings &brush, Color main, Color sub, float pixel,
                  uint32_t seed, int boil, std::shared_ptr<const VectorDrawing> &shown_copy,
                  std::shared_ptr<const VectorDrawing> &rest_copy);
  /* This render's jobs left unmade for stamps coming (stamps_coming), and whether everything else was drawn. */
  std::set<uint64_t> stamps_waiting_;
  bool waiting_only_ = true;
  /* Brushed stamps' bytes this render has put on the GPU (dab meshes made): past 32 MB (stamps_upload_most), a drawing whose
   * stamps aren't there yet stands in as made for another zoom, and is drawn by a later render (a rest's lines all
   * stamped anew, uploaded in one frame: 13.6 ms of make_mesh in a test rig's). */
  size_t uploaded_ = 0;
  size_t steps_upload_bytes(const std::vector<PaintStep> &steps) const;
  /* Boil's step for a layer's lines this render (brush_boil_step), by the layer and the brush's Boil settings. */
  int boil_step(const Document &doc, const Layer &layer, const BrushSettings &brush);
  /* `h` with the step of each of `drawing`'s lines that boil: they look another way at each, though nothing in it changes. */
  uint64_t boil_hash(uint64_t h, const Document &doc, const Layer &layer, const VectorDrawing &drawing);
  std::map<std::array<uint64_t, 4>, int> boil_steps_;
  uint64_t boil_serial_ = 0;
  std::mutex boil_mutex_;
  /* Each shape's steps as last made for a drawing (by everything but its geometry and with the zoom), and what they
   * were made from: the shape, the curves it runs along and their points. A drawing changed in a few shapes (a point
   * dragged) makes only those again, the rest taken as they were. */
  struct ShapeKept {
    Shape shape;
    std::vector<std::pair<int, Curve>> curves;
    std::vector<std::pair<int, MeshPoint>> points;
    std::vector<PaintStep> steps;
  };
  struct ShapesKept {
    std::vector<ShapeKept> shapes;
    uint64_t used = 0;
  };
  std::unordered_map<uint64_t, ShapesKept> shapes_kept_;
  ShapesKept painted_lines_kept_;
  /* The Line Art walls last made, kept while what the line art is made of (line_art_hash) and the pixels are. */
  const Document *line_art_doc_ = nullptr;
  int drawn_from_ = -1;
  std::optional<Transform2D> rest_from_;
  VectorDrawing setup_drawing_of(const Document &doc, const Layer &layer) const;
  unsigned int line_under_ = 0;
  struct LineArtKept {
    uint64_t hash = 0;
    float ps = 0.0f;
    std::shared_ptr<const LineArtWalls> walls;
  } line_art_kept_;
  /* A mask's options for drawing a layer's part of it (grown, shrunk, its fills or lines only, ...). */
  struct MaskPass {
    /* Grow (or, negative, shrink) by this many pixels. */
    float grow = 0.0f;
    /* What this pass draws: everything, only areas, only the bands around areas that shrinking
     * clears, or only lines (see draw_mask_source). */
    enum Stage { All, Areas, Bands, Lines } stage = All;
    bool exclude_strokes = false;
    /* Every shape fills, filled or not (a mask's Fill Every Shape). */
    bool filled = false;
    /* A mask's Extend (MaskExtend): the shapes swept to far off that way. */
    int extend = 0;
    /* Only the strokes (a mask's Strokes Only): no fills. */
    bool exclude_fills = false;
    /* Fills cut at their lines' inner edge (a mask's Inside the Stroke, with Fills Only). */
    bool inside_stroke = false;
    /* An Alpha Mask's (MaskRow::as_drawn): with `inside_stroke`, a Grow outwards takes that much of the line in. */
    bool as_drawn = false;
    /* In colour, for an Alpha Mask's picture: only the parts its area takes, `filled` and `grow` as in a coverage. */
    bool area = false;
    /* Lines placed Inside over their own fill (line_covered) as plain solid lines, not their stamps (Line Under's
     * mark, draw_under_marked). */
    bool covered_lines_plain = false;
    /* The line where Joint Patches leave it, not all of it (draw_under_marked). */
    bool joint_cut = false;
  };
  /* What a drawing's steps are made from (make_steps). */
  struct MakeArgs {
    const Document *doc = nullptr;
    const Layer *layer = nullptr;
    const VectorDrawing *drawing = nullptr;
    Transform2D transform;
    float pixel = 1.0f;
    LineCutter cutter;
    ShapesKept *kept = nullptr;
    /* Made for a mask's coverage (in the stencil, no colour), and that mask's options: what coverage_pass_ and
     * mask_pass_ were when it was asked for, so masks' shapes can be made on other threads with the rest. */
    bool coverage = false;
    MaskPass mask_pass;
    /* Made for a band of zooms (ZOOM_BAND_OCTAVES wide, `pixel` its middle): curves cut finely enough for the band's
     * nearest zoom, a stencil fill's cover reaching for its farthest. */
    bool banded = false;
    /* Every brushed line painted on the CPU as a picture (tests: background runs have no GL to draw stamps with). */
    bool paint_all = false;
    /* A drawing that could be drawn as made for another zoom (Job::optional): a Traced line's stamps not made yet for
     * this pixel are asked of the background threads (stamps_ask) and the drawing left unmade (Job::waiting), standing
     * in until they come. */
    bool ahead = false;
  };
  /* A drawing's steps: its shapes' triangles and stamps (those of shapes as they were taken from `kept`). Safe on
   * several threads at once for different drawings, unless brushed or ended at masks' edges. */
  std::vector<PaintStep> make_steps(const MakeArgs &args);
  /* Before a render draws: every drawing it will draw whose steps aren't made yet (and that isn't brushed or ended at
   * masks' edges) is found, and all of them made at once on the CPU's cores; the render then finds them made. */
  struct Job {
    MakeArgs args;
    uint64_t key = 0, any_zoom = 0, anywhere = 0;
    bool movable = false;
    /* Could be drawn as made for another zoom instead, this render. */
    bool optional = false;
    /* Made without a line whose stamps are being made in the background (MakeArgs::ahead): not kept, stood in for. */
    bool waiting = false;
    float2 origin;
    std::vector<PaintStep> steps;
  };
  /* Drawings left to be made by later renders (prepare_drawings): drawn as made for another zoom in this one. */
  std::set<uint64_t> deferred_;
  bool preparing_ = false;
  /* The keys of this render's jobs so far. */
  std::set<uint64_t> queued_;
  std::vector<Job> jobs_;
  /* `before_making`, if given, is asked once the drawings are found and before any is made: true stops there (the
   * frame cache has the image). */
  void prepare_drawings(const Document &doc, const std::function<bool()> &before_making = {});
  /* For prepare_drawings: every mask the steps of `layers` will work out (and those inside faded groups), worked out
   * with nothing drawn (dry_masks_), so the shapes they need are made with the rest, over the cores, rather than one at
   * a time as the masks are drawn. Each masked layer's once. */
  void prepare_masks(const Document &doc, const std::vector<Layer> &layers);
  bool dry_masks_ = false;
  std::set<uint64_t> prepared_masks_;
  /* By everything but the zoom: the key of the last one made or drawn (see set_interactive). */
  std::unordered_map<uint64_t, uint64_t> tessellated_any_zoom_;
  bool stream_stamps_ = false;
  /* The line being drawn's settled stamps (those the same frame after frame), built up in an image kept from frame to
   * frame (draw_dabs): each frame lays that image down and draws only the stamps after it, so a long line costs the
   * GPU no more than a short one. The stamps the frame before (`last`) tell which have settled; the image is made again
   * from the start once one in it changes (a taper by Percentage moving them all, another line). */
  struct LiveKept {
    /* The settled stamps' image, and one made and placed alike that the line is drawn in each frame (the kept one laid
     * in it, the rest after). */
    Target *image = nullptr, *work = nullptr;
    /* In an image of its own size, `fine` of its pixels a screen pixel from screen place `from` (a Traced line seen
     * smaller than its engine's pixels), or placed on the canvas (`box`: canvas pixels). */
    bool sized = false;
    float fine = 1.0f;
    float2 from{0.0f, 0.0f};
    PixelRect box;
    int canvas_w = 0, canvas_h = 0;
    /* What its stamps were drawn with. */
    Transform2D to_pixels;
    BrushSettings settings;
    int own_colors = 0;
    bool merged = false, glaze = false, traced = false, float_color = false, tip_full = false, glaze_plain = false;
    float tip_finer = 1.0f;
    /* Stamps drawn in it (the first of the line's), and the line's stamps the frame before. */
    size_t count = 0;
    /* Stamps are in it, counted or not (begun again on a frame that drew the line whole leaves them there). */
    bool soiled = false;
    std::shared_ptr<const SharedDabs> last;
    /* How many at the end have been changing as it grows (kept out of the image twice over). */
    size_t tail = 0;
    /* The render it was last used in: one line a render (a second drawn whole, not taking turns with the first). */
    uint64_t serial = 0;
  };
  LiveKept live_kept_;
  void live_kept_free();
  std::shared_ptr<TracedLineMemo> traced_memo_;
  /* A line painted on the CPU while it is drawn (traced_line_paint): only the tiles its new end reaches painted again. */
  std::shared_ptr<TracedPaintMemo> paint_memo_;
  std::shared_ptr<TracedPaintMemo> handover_memo_;
  /* By everything but where the drawing is (its points relative to its first): the key of one made with
   * the same shape and where its first point was, so a drawing moved whole is drawn from it, moved. */
  struct Placed {
    uint64_t key = 0;
    float2 origin;
  };
  std::unordered_map<uint64_t, Placed> tessellated_anywhere_;
  bool interactive_ = false;
  bool zooming_ = false;
  bool complete_ = true;
  std::chrono::steady_clock::time_point render_start_;
  /* Time this render has spent making drawings one at a time (the zoom's budget, see draw_drawing). */
  double made_ms_ = 0.0;
  uint64_t render_serial_ = 0;
  /* brushes_generation() at the last render's end: when it changes, kept work made with the old brushes goes. */
  uint64_t pruned_generation_ = 0;
  int samples_ = 1;
  /* Set while a layer draws its part of a group's mask: its masking options apply then. */
  MaskPass mask_pass_;
  /* Stencil bits a colour sample must have set (the masks it's inside). */
  unsigned required_stencil_ = 0;
  /* Of those, the mask levels whose rows all end lines (End Lines at Edge, Ends: Brush): the lines
   * end where those rows cut them, worked out along them, so they aren't sliced there too. */
  unsigned line_free_stencil_ = 0;
  /* What apply_masks found for line_free_stencil_. */
  unsigned applied_line_free_ = 0;
  /* And those a line drawn by its edges leaves out: the ones cutting only fills (what would end a line cuts it). */
  unsigned edge_free_stencil_ = 0;
  unsigned applied_edge_free_ = 0;
  /* Of required_stencil_, the levels a layer's fills leave out: a masked layer with rows that cut only
   * lines or only fills gets a level for its lines and one for its fills, each left out by the other. */
  unsigned fill_free_stencil_ = 0;
  unsigned applied_fill_free_ = 0;
  /* Stencil bits a mask shape is only written where they are set (its own masks), or 0. */
  unsigned coverage_test_ = 0;

 public:
  /* One step of a mask card as the stencil uses it (only the layers still there). */
  struct MaskRow {
    MaskMode mode = MaskMode::Add;
    bool invert = false;
    std::vector<uint64_t> layers;
    MaskCombine combine = MaskCombine::Union;
    float grow = 0.0f;
    bool fills_only = false;
    bool strokes_only = false;
    bool filled = false;
    bool inside_stroke = false;
    int extend = 0;
    bool clip = false;
    /* Its card's Start With (everything shown). */
    bool start_shown = false;
    /* Its place among its card's steps. */
    int step = 0;
    /* A group: its shape is what `kids` paint on nothing. */
    bool group = false;
    std::vector<MaskRow> kids;
    /* Show All or Hide All. */
    bool whole = false;
    /* An Alpha Mask's row (through the stencil, alpha_card_hard): its layers as its picture draws them, a switch only
     * the drawing it shows (a Shape Mask's draws them all). */
    bool as_drawn = false;
    bool operator==(const MaskRow &) const = default;
  };
  /* Each stencil level's cards (each its steps), which must all show: a masked layer's cards that
   * mask its fills and slice its lines, those that leave its lines (or end them with a brush), and
   * those that slice only its lines (outermost layer first). */
  using MaskLevels = std::vector<std::vector<std::vector<MaskRow>>>;

 private:
  /* The masks the stencil holds now (bit k: level k), so neighbours with the same masks reuse it. */
  HeldMasks mask_clauses_;
  /* The coverage drawn for an Alpha Mask's row (MaskRow::as_drawn): a layer drawn only where its picture would be (a
   * switch's drawing it doesn't show left out). */
  bool coverage_as_drawn_ = false;
  /* The layers whose masks cut what is drawn now, outermost first: those of the step being drawn (`step_masks_`), and,
   * inside a group drawn whole on the same target (its Alpha Masks gone through the stencil), the group's
   * (`masks_outer_`), which its layers' own masks are worked out after rather than in place of (they would let the
   * group's cut go). Empty in an image of its own. */
  std::vector<const Layer *> step_masks_, masks_outer_;
  uint64_t mask_preview_layer_ = 0;
  bool mask_preview_lines_ = false;
  int mask_preview_upto_ = -1;
  int mask_preview_step_ = -1;
  bool initialized_ = false;
  bool failed_ = false;
  int width_ = 0;
  int height_ = 0;
  int target_samples_ = 0;
  Transform2D document_to_pixels_;
  std::vector<Target *> targets_;
  /* Of each kind of target the renders so far took (samples a pixel, half floats, the picture's own size), the most
   * drawn in at once (prepare_targets). */
  struct TargetKind {
    int samples = 0;
    bool float_color = false, exact = false;
    int count = 0;
  };
  std::vector<TargetKind> target_kinds_;
  /* acquire_sized_target's. */
  std::vector<Target *> sized_targets_;
  Target *output_ = nullptr;
};

/* Test counts: drawings whose Inside and Outside lines were placed (not found placed for another renderer), and
 * gradient pictures made, so far (none since gradients are painted by the GPU, Program::Paint: tests hold it at 0). */
int aligned_lines_made();
int gradient_images_made();
/* Brushed lines (no masks' edges, not a mask's shape) made one at a time, as they were drawn or where a partial render
 * worked out its region, rather than with the other drawings over the cores before a render (prepare_drawings), so
 * far. */
int brushed_lines_made_alone();
/* Test hooks: images of part of the canvas (acquire_placed_target) on or off (off: the canvas's own, as before them),
 * and how many a render has made or taken again so far for layers; and for lines (a brushed line's stamps, a painted
 * line's picture). */
void placed_images_set(bool on);
int placed_images_taken();
int placed_line_images_taken();
/* Test hook: a zoomed-out Traced line's images (SceneRenderer::acquire_sized_target) loose, taking any spare as big
 * (`loose` 1), or exact as before (0; -1 leaves it); returns how many taken and how many made new so far. */
std::pair<int, int> sized_line_images(int loose);
/* Test hook: a renderer's layer runs let go of at the same size (a view moved, stamps still being made) keep their
 * images for its next runs (`on` 1), or free them as before (0; -1 leaves it); returns whether they do. */
bool run_images_kept(int on);
/* Test hook: Alpha Masks of hard layers through the stencil, as Shape Masks (scene_renderer.cc's alpha_card_hard), on
 * or off (`on` 1 or 0; -1 leaves it), and how many cards have gone that way so far. */
uint64_t alpha_masks_stencil(int on);
/* Whether an Alpha Mask is read from the image that holds it already where one does (1 or 0 sets it): for tests holding
 * it to the masks worked out in images of their own. */
bool mask_images_taken(int on = -1);
/* Small pictured layers' pictures side by side in one image in the viewports (PictureSlots); off for
 * comparing. */
bool picture_slots(int on = -1);
/* Test hook: Line: Under through a depth mark (SceneRenderer::draw_under_marked) on or off (`on` 1 or 0; -1 leaves
 * it), and how many layers have been drawn that way so far. */
uint64_t under_lines_marked(int on);

/* Test hooks: a zoom's new stamps made in the background (SceneRenderer::stamps_ask) on or off (`on` -1 leaves it), and
 * how many lines' stamps have been asked for so far. */
uint64_t stamps_ahead(int on);
/* Test hook: the stamps' bytes a render puts on the GPU before later drawings stand in (SceneRenderer::uploaded_; -1
 * leaves it), returned. */
size_t stamps_upload_most(int64_t bytes);

}  // namespace oanim
