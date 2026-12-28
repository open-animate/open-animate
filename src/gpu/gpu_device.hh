#pragma once

/* The render-command layer: what the scene renderer asks of the GPU, without naming a graphics API.
 *
 * Every draw carries its whole state (program, blending, colour writes, the stencil test and what it
 * writes), so nothing one draw leaves behind changes the next; the backend works out what to change
 * from what it last set. Resources are handles the backend owns: meshes (vertices kept on the GPU),
 * textures and targets (images drawn into). The renderer's shaders are a fixed list, written in each
 * backend's own language.
 *
 * Commands run at once, in the order given. The OpenGL backend (gpu_device_gl.cc) is the only one so
 * far; another (WebGPU) would go behind the same calls. */

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/math.hh"

namespace oanim::gpu {

/* The renderer's shaders. */
enum class Program : uint8_t {
  /* Triangles in a colour each (Vertex), placed by `to_clip`, faded by `opacity`. */
  Color,
  /* Batched steps (BatchVertex): each vertex's slot picks its step's place and opacity in `slots`. */
  Batch,
  /* Brush dabs (BrushVertex): `texture` tinted by each dab's colour, or in its own colours. */
  Brush,
  /* A Media layer's picture (BrushVertex): greyscale and tint. */
  Media,
  /* A full-screen triangle: `texture` (a target's resolved image) faded by `opacity`. */
  Composite,
  /* A full-screen triangle writing no colour (stencil passes). */
  Stencil,
  /* A full-screen triangle laying a target's samples (`texture`, a sample texture) over the same samples.
   * Only where Caps::sample_shading. */
  Run,
  /* The same over triangles (Vertex, placed by `to_clip`), faded by `opacity`. Only where Caps::sample_shading. */
  FadeSamples,
  /* A full-screen triangle laying a line (`texture`, its own image's resolved picture, faded by `opacity`) onto what
   * is under it (`base`, the target's own resolved picture) by blend mode `line_blend` (BrushBlend), writing the
   * outcome (with Blend::Replace). With LINE_BLEND_CHANGE in `line_blend`, only what the line adds to what is under it
   * (the outcome less what of `base` shows through it), for laying Normally over a picture that already shows `base`;
   * a mode whose outcome isn't something laid over what was there (Erase, Behind, Replace Alpha, Compare Density,
   * Erase by Compare: brush_blend_lays_over) writes nothing so. */
  LineBlend,
  /* A full-screen triangle printing a grain once through a line, each sample by the stamp that marked it first: the
   * settled stamps' marks (`texture`, a sample texture, Brush's `grain_marks`) or the moving end's (`ends`), whichever
   * comes first; the paper's place at each pixel by `grain_place`. With `multiply`, what the grain lets through (for
   * Blend::Multiply onto the line); otherwise `line` (the line's resolved image) laid down again through it. Samples
   * no stamp marked are left be. Only where Caps::grain_through. */
  GrainThrough,
  /* A full-screen triangle laying a layer (`texture`, its own image's resolved picture, faded by `opacity`) onto what
   * is under it (`base`, the target's resolved picture) by its blend mode (`line_blend`, Layer::blend_mode), writing
   * the outcome (with Blend::Replace). */
  LayerBlend,
  /* A Traced line's glaze in one draw (BrushVertex, as Brush's): `line`, the bound target's resolved image (half
   * floats), read and written in place pixel by pixel in the stamps' order (OpenGL's fragment shader interlock), no
   * colour written to the target. Each stamp as Brush's glaze lays it with Blend::Glaze, or one marked by its strength's
   * sign as `glaze_exact` lays it alone: so the whole line comes out as those draws one after another would make it.
   * Only where Caps::glaze_ordered. */
  BrushOrdered,
  /* A full-screen triangle for Alpha Masks, each pixel its own (`texture` and `base` the target's size), by
   * `line_blend`'s bits: ALPHA_MASK_RED reads `texture`'s red (a mask image) rather than its alpha, ALPHA_MASK_INVERT
   * takes one less it, ALPHA_MASK_BLACK writes it as black's alpha (laid Over, it takes the mask down by it) rather than
   * in every channel (laid Over, it takes it up). ALPHA_MASK_LAY: `texture` (a layer's picture) times `base`'s red (its
   * mask image), faded by `opacity`. */
  AlphaMask,
  /* A paint over triangles (BrushVertex: x, y placed by `to_clip`, u, v the paint's own place), each pixel's colour
   * worked out there by the paint `paint` (PaintKind) from `paint_numbers`, its colour ramp `paint_ramp` and its field
   * `paint_field`, faded by `opacity`. A fill is the shape's coverage times its paint: each paint is a piece of shader
   * of its own with the inputs every paint gets (its place, how that changes a pixel across and up, the pixel), so
   * later paints (node fills) are added beside the gradients without touching the rest. */
  Paint,
};
inline constexpr int ALPHA_MASK_RED = 1, ALPHA_MASK_INVERT = 2, ALPHA_MASK_BLACK = 4, ALPHA_MASK_LAY = 8;
/* With ALPHA_MASK_LAY: the mask is `base`'s alpha (a masking layer's own picture) rather than its red, and one less it
 * (as a mask image would hold it: a whole level of 255). */
inline constexpr int ALPHA_MASK_BASE_ALPHA = 16, ALPHA_MASK_BASE_INVERT = 32;
/* LineBlend's `line_blend` bit for the change a line makes alone. */
inline constexpr int LINE_BLEND_CHANGE = 64;

/* The paints (Program::Paint). Their numbers (Draw::paint_numbers, PaintField::numbers), 16 a paint:
 * Gradients: [0] Ends (0 Extend, 1 Repeat, 2 Reflect), [1] the path's length, [2] the softening (squared), [3] how many
 * pieces; their ramp `paint_ramp` (GRADIENT_LUT_SIZE + 1 premultiplied colours, a float texture one row high), read
 * whole and mixed between, then dithered to bytes by the pixel's place (data/gradient.hh's gradient_dither).
 * GradientLattice: along read between the nodes of `paint_field` (one channel, made by Device::paint_field), node (0,
 * 0) at [4], [5], [6] apart. GradientRadial: worked out at each pixel from the start [4], [5] and its way [6], [7],
 * squashed across by [8]. */
enum class PaintKind : uint8_t { GradientLattice, GradientRadial };
inline constexpr int PAINT_KINDS = 2;
inline constexpr int PAINT_NUMBERS = 16;

enum class Blend : uint8_t {
  /* Premultiplied "over". */
  Over,
  /* The larger of what is there and what is drawn, per channel (merged brush dabs). */
  Max,
  /* What is there times what is drawn, per channel (a line's grain printed through it once). */
  Multiply,
  /* What is drawn plus what is there times one less the shader's second output (a glaze's stamps, each taking the line
   * part of the way to its colour). */
  Glaze,
  /* What is drawn, in place of what is there (a line laid on by its blend mode, worked out in the shader). */
  Replace,
  /* Premultiplied "atop": what is drawn only where there is something, over it, what is there keeping its alpha (a
   * masking layer's line drawn again inside a layer's picture, Line: Under). */
  Atop,
};

/* For the stencil: (held & read_mask) against (ref & read_mask). For depth: the draw's depth against what is held
 * (Less: drawn where its depth is less). */
enum class Compare : uint8_t { Always, Equal, NotEqual, Less, LessEqual, Greater };
/* Replace writes `ref`'s bits, Zero clears them (both under `write_mask`). */
enum class StencilOp : uint8_t { Keep, Replace, Zero };

struct StencilState {
  bool test = true;
  /* Passes where (stencil & read_mask) compares so with (ref & read_mask). */
  Compare compare = Compare::Always;
  unsigned ref = 0, read_mask = 0;
  /* What happens to the `write_mask` bits where the test fails, and where it passes. */
  StencilOp fail = StencilOp::Keep, pass = StencilOp::Keep;
  unsigned write_mask = 0;
  /* Counting winding instead of `pass`: where the test passes, a triangle facing one way adds one and one facing the
   * other way takes one (wrapping round), so a fan of a path's triangles leaves its winding number there. */
  bool winding = false;
  /* Where the stencil test passes but the depth test doesn't. */
  StencilOp depth_fail = StencilOp::Keep;
  bool operator==(const StencilState &) const = default;
};

struct DrawState {
  Program program = Program::Color;
  bool write_color = true;
  Blend blend = Blend::Over;
  StencilState stencil;
  /* Every vertex's depth, 0 to 1: what the depth test compares with what is held, and what a depth write leaves. */
  float depth = 0.5f;
  Compare depth_test = Compare::Always;
  bool depth_write = false;
  bool operator==(const DrawState &) const = default;
};

/* A batched step's vertex: its colour and the slot that places it (Program::Batch). */
struct BatchVertex {
  float x, y;
  /* As Vertex's: premultiplied colour a byte a channel; a colour stroke's offset from its line and widest half width
   * (16-bit floats, 0: not a stroke). */
  uint32_t rgba;
  uint16_t ox, oy, w;
  /* Its step's place among the batch's. */
  uint16_t slot;
};

/* How a mesh's vertices are laid out. */
enum class Layout : uint8_t {
  None,
  /* Vertex: x, y, the colour (bytes), and a stroke's offset and widest half width (16-bit floats). */
  Color,
  /* BatchVertex: x, y, r, g, b, a, slot. */
  Batch,
  /* BrushVertex: x, y, u, v, r, g, b, a, the grain's place and depth. */
  Brush,
};

/* Handles: 0 is none. */
struct Mesh {
  uint32_t id = 0;
  explicit operator bool() const { return id != 0; }
};
struct Texture {
  uint32_t id = 0;
  explicit operator bool() const { return id != 0; }
};
struct Target {
  uint32_t id = 0;
  explicit operator bool() const { return id != 0; }
};
/* A depth-stencil buffer several targets can share (layer runs' images). */
struct DepthStencil {
  uint32_t id = 0;
  explicit operator bool() const { return id != 0; }
};

/* A paint's field, worked out ahead of its draws (Device::paint_field): `out` (a float texture) made `width` by
 * `height` texels, each the field at its node. GradientLattice: how far along the path each node is, from the pieces
 * in `pieces` (a float texture, Device::upload_texture_float: two texels a piece, (x, y, way x, way y) then (length or
 * -1 for a carry-on past an end, along at its start, 1 or -1 more each unit on, 0), PAINT_PIECES_ROW a row, each row
 * of pieces two rows of texels) and `numbers` as the draw's. */
inline constexpr int PAINT_PIECES_ROW = 4096;
struct PaintField {
  PaintKind kind = PaintKind::GradientLattice;
  Texture pieces;
  float numbers[PAINT_NUMBERS] = {};
  Texture out;
  int width = 0, height = 0;
};

struct Draw {
  DrawState state;
  /* The vertices: a kept mesh, or `stream` (uploaded for this draw alone, laid out as `stream_layout`). Neither: the
   * full-screen triangle. */
  Mesh mesh;
  const void *stream = nullptr;
  size_t stream_bytes = 0;
  Layout stream_layout = Layout::None;
  int first = 0, count = 0;
  /* The mesh's triangles by its indices: `count` of them from index `first`. */
  bool indexed = false;
  /* Sampled by Brush, Media, Composite and Run. */
  Texture texture;
  /* Layer space to clip space (Color, Brush, Media). */
  Transform2D to_clip;
  float opacity = 1.0f;
  /* Brush: a colour brush in its own colours; dabs less opaque than this left out (a mask's coverage). */
  /* How a tip's colours come in (brush_tip_colors): 0 the line's, 1 its own, 2 its own times the line's, 3 its own
   * screened with the line's. */
  int own_colors = 0;
  float alpha_test = 0.0f; /* Under 0: of a stamp's coverage, its opacity left out. */
  /* Brush: the grain each dab is printed through (a repeating texture; none: no grain), sampled at each vertex's
   * grain place by its depth, its contrast (-1 to 1) and whether it is inverted. */
  Texture grain;
  float grain_contrast = 0.0f;
  bool grain_invert = false;
  /* And how it combines (brush_dynamics.hh: brush_grain_taken, brush_grain_amount): its mode (BrushGrainMode), its
   * Brightness, Contrast (`grain_levels`: the Traced engine's curve), Emphasize and the grain's mean. */
  int grain_mode = 1;
  float grain_brightness = 0.0f;
  bool grain_levels = false;
  /* A Traced line's paper read by the document's pixels (BrushDabs::grain_snap and grain_cell). */
  int grain_snap = 0;
  float grain_cell[4] = {1.0f, 0.0f, 0.0f, 1.0f};
  bool grain_emphasize = false;
  float grain_mean = 0.0f;
  /* Brush, a grain printed once in a mode other than Multiply: the line drawn so far, read where each pixel is (the
   * same size as the target drawn into), and laid down again through the grain, each pixel once. */
  Texture line;
  /* LineBlend: what is under the line, its blend mode and the line's opacity (its colour's alpha). */
  Texture base;
  int line_blend = 0;
  /* LayerBlend: the page (solid) the finished image is shown over, taken as lying under it; clear for none. */
  float page[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  /* AlphaMask: how much further on in `texture` and `base` a pixel lies than their place on the canvas says (a picture
   * that is one of several side by side in an image). */
  int texture_shift[2] = {0, 0}, base_shift[2] = {0, 0};
  float line_cap = 1.0f;
  /* Brush: each stamp's strength (Flow), and how many times over it is laid (1: as it is; more builds up faster, for
   * a more intense, heavier rendering). */
  float flow = 1.0f;
  float build = 1.0f;
  /* Brush, a glaze: the stamps build up without the line's opacity (their colour's alpha), which multiply then lays
   * on. */
  bool glaze = false;
  /* Brush, a glaze's stamp laid on its own (with Blend::Replace): `line` holds the line so far, and the stamp takes a
   * pixel toward its cap only where the line is fainter than that there, never down (a Traced line's rule). */
  bool glaze_exact = false;
  /* Brush, a Traced line's stamps: each samples its tip as the Traced engine does (raster_traced.cc's stamp_cover):
   * a library tip from its picture or a copy of it; the Round tip (`tip_round`) as a circle whose edge fades over its
   * Anti-aliasing's pixels (`tip_aa`, 0 hard) centred on its edge, or wholly inside it (`tip_inside`), its falloff read
   * from the picture. */
  bool traced_tip = false;
  bool tip_round = false;
  bool tip_inside = false;
  /* A library tip stamped finer than the document's pixels (zoomed in): read smoothly between the picture's texels, so
   * a picture shown larger than its own pixels is smooth, not squares of them. */
  bool tip_smooth = false;
  /* How many times its picture may be halved to be read (BRUSH_PICTURE_HALVINGS less those it was loaded with). */
  int tip_halvings = 0;
  float tip_aa = 1.0f;
  /* Over 0: a soft Round tip printed through an emphasised paper (brush_emphasised_tip), how strong its middle is. */
  float tip_emphasised = 0.0f;
  /* The screen's pixels to one of the engine's (the stamps' sizes and edges are worked out in the engine's). */
  float tip_pixel = 1.0f;
  /* The engine's pixels to one of the document's: above 1 where the stamps are laid finer than the document's pixels
   * (zoomed in, traced_line_pixel): the Round tip's edge is to keep the line as wide as it is at the document's
   * pixels at any zoom. */
  float tip_finer = 1.0f;
  /* Brush: draws only what is laid on a line already drawn, the same in every channel, for Blend::Multiply: how much
   * the grain lets through at each pixel (1 where it all shows), times the line's opacity there with `glaze`. */
  bool multiply = false;
  /* Brush, a grain printed once through a line being drawn: each stamp writes what prints the grain where it is
   * instead of its colour (its tip image's place among the line's, `grain_rank`; its grain depth, its colour's alpha
   * and its Bleed), for GrainThrough. */
  bool grain_marks = false;
  float grain_rank = 0.0f;
  /* GrainThrough: the moving end's marks (a sample texture), and the paper's place at a pixel of the target (gx = [0]
   * x + [1] y + [2], gy = [3] x + [4] y + [5]). */
  Texture ends;
  float grain_place[6] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
  /* Media. */
  float grey = 0.0f;
  /* Media: the picture lies pixel for pixel on the target (its texels the target's pixels, on them): each read whole. */
  bool pixel_exact = false;
  /* Composite: the image's coverage in whole 255ths, cut down (brush_whole_level). */
  bool whole_levels = false;
  /* Media: each pixel the average of the picture's texels under it, `shrink` of them a pixel across (x, y; 0: read as
   * usual): a picture drawn finer than the screen, shown smaller without losing what is thin in it. */
  float shrink[2] = {0.0f, 0.0f};
  float tint[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  /* Paint. */
  PaintKind paint = PaintKind::GradientLattice;
  float paint_numbers[PAINT_NUMBERS] = {};
  Texture paint_ramp;
  Texture paint_field;
  /* Batch: two vec4s a slot (its 2x2 matrix, then its offset and opacity). */
  const float *slots = nullptr;
  int slot_count = 0;
};

struct TargetDesc {
  int width = 0, height = 0;
  /* Samples a pixel; 0 or 1: a plain image. */
  int samples = 0;
  /* Keep the samples as a texture Run can read (where Caps::sample_textures), not only a buffer. */
  bool sample_texture = true;
  /* With an image the samples resolve into (resolve, texture_of, read_pixels). */
  bool resolved = true;
  /* One sample a pixel, drawn straight into the image that is read (resolved_texture): nothing copied by resolve, and
   * half the memory. Not read while it is drawn in: a draw reading its own target's picture so far reads a copy_part
   * of it. */
  bool direct = false;
  /* Colour kept as half floats rather than bytes: for a line built up by many faint stamps, whose steps a byte would
   * round away. */
  bool float_color = false;
  /* Drawn with this depth-stencil instead of one of its own. */
  DepthStencil depth_stencil;
  /* Its images may be bigger than width by height (one let go of by another renderer, or a new one rounded up to
   * TARGET_STEP so the next can take it): drawn, resolved and read only within width by height, and read by others
   * only a pixel at a time (texelFetch), never as a whole picture. A target with a depth-stencil of its own goes, when
   * freed, to spares shared by every device on the context (a view's renderer keeps only its picture between renders,
   * not the scratch images its layers and masks were drawn in). */
  bool loose = false;
  /* Its images' own size, at least width by height (0: width by height), for a target drawn with a depth-stencil it
   * doesn't own: a renderer keeps its layer runs' images through a smaller canvas (target_resize). */
  int stored_width = 0, stored_height = 0;
};


/* New loose targets' images are rounded up to this many pixels each way. */
constexpr int TARGET_STEP = 256;

/* A kind of draw's share of a render (Device::timings). */
struct Timing {
  std::string kind;
  double gpu_ms = 0.0, cpu_ms = 0.0;
  int calls = 0;
};

struct Caps {
  int max_samples = 1;
  /* Multisampled colour can be a texture. */
  bool sample_textures = false;
  /* Program::Run works (per-sample shading). */
  bool sample_shading = false;
  /* Program::Batch works. */
  bool batching = false;
  /* Program::GrainThrough works. */
  bool grain_through = false;
  /* Program::BrushOrdered works (OpenGL 4.5 and ARB_fragment_shader_interlock). */
  bool glaze_ordered = false;
  /* Device::paint_field works (compute shaders, OpenGL 4.3); without, a field is worked out on the CPU and uploaded. */
  bool paint_fields = false;
  /* Blend::Glaze works (a shader's second output blended by: OpenGL 3.3 has it, WebGL2 only with
   * WEBGL_blend_func_extended). */
  bool glaze_blend = true;
};

class Device {
 public:
  virtual ~Device() = default;

  /* False if the GPU can't do what the renderer needs (then nothing else may be called). */
  virtual bool init() = 0;
  virtual const Caps &caps() const = 0;

  /* Around a render: begin puts the GPU in a known state (anything else may have changed it since), end leaves it
   * as the rest of the app expects. */
  virtual void begin() = 0;
  virtual void end() = 0;

  /* With `indices`, its triangles' corners as indices into the vertices too (Draw::indexed). */
  virtual Mesh make_mesh(Layout layout, const void *data, size_t bytes, const uint32_t *indices = nullptr,
                         size_t index_count = 0) = 0;
  virtual void free_mesh(Mesh &mesh) = 0;

  /* An RGBA image (8 bits a channel, its first row at v 0) with mipmaps, filtered, clamped at its edges (or
   * repeating, as a grain's tile). Upload again for a new picture, of any size. */
  /* `sharp`: read nearest where shown smaller than its texels (no mipmaps), smooth where larger: a paper's grain
   * keeps its speckles however small it is drawn. */
  virtual Texture make_texture(bool repeat = false, bool sharp = false) = 0;
  virtual void upload_texture(Texture texture, int width, int height, const uint8_t *rgba) = 0;
  /* RGBA as half floats (16 bits a channel), mipmapped as upload_texture's. */
  virtual void upload_texture_half(Texture texture, int width, int height, const uint16_t *rgba) = 0;
  /* Floats (32 bits), `channels` 1 (red) or 4 (RGBA) a texel, no mipmaps, clamped at its edges: read whole by texelFetch
   * (a paint's ramp, pieces and field). make_texture's, its picture uploaded this way instead. */
  virtual void upload_texture_float(Texture texture, int width, int height, int channels, const float *data) = 0;
  /* Works a paint's field out on the GPU (Caps::paint_fields), ahead of the draws that read it. */
  virtual void paint_field(const PaintField &field) = 0;
  virtual void free_texture(Texture &texture) = 0;

  virtual DepthStencil make_depth_stencil(int width, int height, int samples) = 0;
  virtual void free_depth_stencil(DepthStencil &depth_stencil) = 0;
  virtual Target make_target(const TargetDesc &desc) = 0;
  virtual void free_target(Target &target) = 0;
  /* A target made without a depth-stencil (TargetDesc::depth_stencil unset, depth_slots_on) borrows one of the shared
   * depth slots when bound, the smallest free one that fits (grown if none does), and keeps it until given back here
   * (or freed): what it drew in its depth and stencil holds only while it keeps it. */
  virtual void target_depth_give(Target target) = 0;
  /* Draws, clears, resolves and reads keep within `width` by `height` from now on, at most its images' own size (a
   * target kept for a smaller canvas). */
  virtual void target_resize(Target target, int width, int height) = 0;
  /* Its images' own size (bigger than it is drawn when loose or kept for a smaller canvas). */
  virtual void target_stored(Target target, int &r_width, int &r_height) const = 0;
  /* Where the target lies on the canvas it is drawn for: its corner on canvas pixel `x`, `y` of a canvas `frame_width`
   * by `frame_height`, which draws reach through it as through the canvas, clipped to it (an image only as big as what
   * it holds: an Alpha Mask's layer, a pupil, in an image of the pupil's size, not the canvas's). Scissors, part
   * resolves and what the shaders read by the pixel are in the canvas's pixels. 0, 0 and its own size (as made): the
   * canvas itself. */
  virtual void target_place(Target target, int x, int y, int frame_width, int frame_height) = 0;
  /* Whether its samples are a texture (Run can read them). */
  virtual bool has_sample_texture(Target target) const = 0;
  /* Its resolved image, and its samples, as textures to draw from. */
  virtual Texture resolved_texture(Target target) const = 0;
  virtual Texture sample_texture(Target target) const = 0;
  /* The resolved image as the API names it (an OpenGL texture), for the UI to show. */
  virtual unsigned int native_texture(Target target) const = 0;
  /* Another device's image (native_texture's) to draw from, read where it lies at 0, 0 of the canvas: one slot, so the
   * handle stands for that image until the next call. Never freed here (its device owns it). */
  virtual Texture texture_borrow(unsigned int native) = 0;

  /* Draws (and clears) touch only pixels x0 <= x < x1, y0 <= y < y1 of the target's canvas (y up from its bottom;
   * target_place), or, off, all of it. */
  virtual void set_scissor(bool on, int x0 = 0, int y0 = 0, int x1 = 0, int y1 = 0) = 0;
  /* Draws go into this target, all of it. */
  virtual void bind_target(Target target) = 0;
  /* The bound target's colour to `premultiplied`, its stencil and depth to 0. */
  virtual void clear(const float premultiplied[4]) = 0;
  virtual void draw(const Draw &draw) = 0;
  /* Averages the target's samples into its resolved image. */
  virtual void resolve(Target target) = 0;
  /* Pixels x0..x1 by y0..y1 of `from`'s own image copied into `to`'s own at to_x, to_y, unchanged (each in its canvas's
   * pixels: a placed target's origin taken off; cut to both). Both one sample a pixel, the same
   * colour: anything else copies nothing. The scissor doesn't clip it. */
  virtual void copy_part(Target from, Target to, int x0, int y0, int x1, int y1, int to_x, int to_y) = 0;
  /* The resolved image's pixels, RGBA, bottom row first. */
  virtual void read_pixels(Target target, std::vector<uint8_t> &r_rgba) = 0;
  /* As read_pixels without waiting for the GPU: starts copying them aside (replacing a copy not yet taken), and
   * read_pixels_take hands them over once the GPU has finished it (false until then, or with nothing started).
   * `shrink` above 1: the image made that many times smaller each way first (each pixel the average of those it
   * covers), so far fewer bytes cross over; its size is what read_pixels_take gives. */
  virtual void read_pixels_begin(Target target, int shrink) = 0;
  virtual bool read_pixels_take(std::vector<uint8_t> &r_rgba, int *r_width, int *r_height) = 0;

  /* Timing (render statistics, for benchmarks): while on, by kind of draw ("batches", "fill fans", "fill covers",
   * "mask passes", ...): the GPU's time from one kind to the next, the CPU's time in the device's calls, and how many
   * calls. Off, nothing is measured. */
  virtual void set_timing(bool on) = 0;
  /* After end(): each kind's times in milliseconds, in the order each first came (waits for the GPU to finish the
   * render). Empty unless timing. */
  virtual std::vector<Timing> timings() = 0;
};

std::unique_ptr<Device> make_gl_device();

/* The app's GL context has been destroyed (App::window_exit): devices destroyed after it (renderers held in statics,
 * which go at exit) free nothing, as their objects went with the context. */
void gl_context_destroyed();

/* GPU memory held, by what it is for, worked out from each image's size, format and samples (the driver adds its own
 * padding): to find what fills the card when Windows starts moving images on and off it. A name's bytes replace what
 * it held before; 0 lets it go. Main thread only, as GL is. */
void memory_held_set(unsigned int name, bool renderbuffer, const char *kind, int64_t bytes);
/* Each kind's bytes, and how many images. */
struct MemoryHeld {
  std::string kind;
  int64_t bytes = 0;
  int count = 0;
};
std::vector<MemoryHeld> memory_held();
/* Targets let go of and kept for any renderer to take (TargetDesc::loose): their images' size, samples a pixel, half
 * floats, bytes and seconds since let go of. */
struct SpareHeld {
  int width = 0, height = 0, samples = 0;
  bool float_color = false;
  int64_t bytes = 0;
  double age = 0.0;
};
std::vector<SpareHeld> spares_held();
/* Spares let go of a while ago dropped while they hold more than their budget, and deletes that waited (deletes_hold)
 * done, one at a time: called every frame, as nothing is let go of while the views rest. */
void spares_tidy();
/* While a view moves (a zoom, the camera, a zoom's rest), no GPU image is deleted: deleting one then (a spare, a
 * renderer's images at a size it no longer draws, a picture kept for the frame cache) waits until this hasn't been
 * called for DELETES_QUIET seconds, and they go one at a time (spares_tidy). A delete of hundreds of megabytes on a
 * nearly full card took the driver 0.1 to 1.3 s in the middle of a zoom (a test rig). */
void deletes_hold();
constexpr double DELETES_QUIET = 1.0;
/* An OpenGL texture deleted, now or once deletes are no longer held (camera_image's halved copies and views). */
void texture_delete(unsigned int name);
/* Deletes waiting for deletes to be no longer held, and the bytes they hold. While held, those past
 * DELETES_HELD_MOST_BYTES (gpu_device_gl.cc) go anyway, oldest first, one at a time (spares_tidy). */
int deletes_waiting();
int64_t deletes_waiting_bytes();
/* Meshes let go of whose GL objects are still to be deleted (a few each frame, spares_tidy). */
int meshes_waiting();
/* Meshes made so far (each its vertices' bytes, and how many GL buffer objects that took), all devices: a test's and a
 * profile's count. */
struct MeshesMade {
  int64_t meshes = 0, bytes = 0, buffers = 0;
  /* Bytes by layout (Color, Batch, Brush). */
  int64_t color_bytes = 0, batch_bytes = 0, brush_bytes = 0;
};
MeshesMade meshes_made();
/* Render targets made new (none spare that fitted) and spares deleted so far, with their bytes: a test's and a
 * profile's count. */
struct TargetsMade {
  int64_t made = 0, made_bytes = 0, deleted = 0, deleted_bytes = 0;
  /* Depth slots grown (made bigger, or made) and their new bytes. */
  int64_t slots_grown = 0, slots_grown_bytes = 0;
};
TargetsMade targets_made();
/* Depth slots (Device::target_depth_give): a render's images borrow their depth and stencil, one slot for each image
 * alive at once, shared by every renderer on the context, rather than each image (and each spare, and each view's
 * kept picture) having its own. A kept picture's own was half of what four views held between renders (a test rig:
 * seven at 4 samples a pixel, 447 of 1060 MB). Grown only, so a zoom doesn't make new ones at each size; one unused
 * for DEPTH_SLOT_IDLE seconds is let go of (to a pixel) when nothing moves. Off: each target has its own, as before
 * (a test's comparison). */
void depth_slots_set(bool on);
bool depth_slots_on();
constexpr double DEPTH_SLOT_IDLE = 20.0;
struct DepthSlotHeld {
  int width = 0, height = 0, samples = 0;
  bool busy = false;
  double idle = 0.0;
};
std::vector<DepthSlotHeld> depth_slots_held();
/* What spares may hold (bytes; while deletes are held), whether a new loose image grows over the spares it outgrew,
 * and what deletes waiting while held may hold, 0 for no limit (spares_trim, spares_outgrow in gpu_device_gl.cc):
 * changed only to measure. */
struct SpareBudget {
  int64_t most = 0, held_most = 0;
  bool outgrow = true;
  int64_t waiting_most = 0;
  /* A loose image takes a spare up to SPARE_MOST_BIGGER times the pixels it would be stored at (off: the pixels
   * asked, as before, to measure). */
  bool fit_stored = true;
};
void spare_budget_set(const SpareBudget &budget);
SpareBudget spare_budget();

}  // namespace oanim::gpu
