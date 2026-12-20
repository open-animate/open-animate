#include "wm/ipad_link.hh"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <type_traits>

#include <miniz.h>
#include <qrcodegen.hpp>

#include "imgui.h"

#include "anim/animation.hh"
#include "anim/onion.hh"
#include "assets/brushes.hh"
#include "assets/draw_presets.hh"
#include "core/profile.hh"
#include "data/camera.hh"
#include "data/document.hh"
#include "data/ink_stroke.hh"
#include "data/media_layer.hh"
#include "data/raster.hh"
#include "editors/draw_tile.hh"
#include "gpu/brush_dabs.hh"
#include "gpu/scene_renderer.hh"
#include "gpu/traced_line.hh"
#include "io/svg_export.hh"
#include "io/vector_export.hh"
#include "media/media.hh"
#include "ops/edit_ops.hh"
#include "ops/operator.hh"
#include "ops/undo.hh"
#include "python/py_runtime.hh"
#include "wm/context.hh"
#include "wm/ipad_server.hh"
#include "io/oanim_file.hh"
#include "io/stroke_json.hh"
#include "ui/ui_colors.hh"
#include "web/ipad_live.hh"

namespace oanim {

namespace {

void num(std::string &out, double v, int decimals = 2)
{
  ipad_num(out, v, decimals);
}

void color_json(std::string &out, const Color &c)
{
  ipad_color_json(out, c);
}

std::string json_string(const std::string &text)
{
  std::string out = "\"";
  for (const char ch : text) {
    const unsigned char c = static_cast<unsigned char>(ch);
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (c < 0x20) {
          char esc[8];
          std::snprintf(esc, sizeof(esc), "\\u%04x", c);
          out += esc;
        }
        else {
          out += ch;
        }
    }
  }
  return out + "\"";
}

IpadLive g_stroke;
/* Brush images the pages have, by id. */
std::set<uint64_t> g_images_sent;

}  // namespace

Transform2D ipad_canvas_transform(const Document &doc, int width, int height)
{
  /* As Render Frame and the SVG: the camera's frame, 2 units tall, fills the picture; y runs down. */
  const float scale = float(height) * 0.5f;
  return Transform2D{1, 0, 0, -1, 0, float(height)} *
         Transform2D{scale, 0, 0, scale, float(width) * 0.5f, float(height) * 0.5f} * camera_to_frame(doc);
}

/* The canvas's layers as last made, kept for the next (only the layers an edit changed are worked out again). */
static VectorSceneCache &canvas_cache()
{
  static VectorSceneCache cache;
  return cache;
}

void ipad_canvas_cache_counts(int *r_reused, int *r_made, int *r_lines_reused, int *r_lines_made)
{
  *r_reused = canvas_cache().reused;
  *r_made = canvas_cache().made;
  if (r_lines_reused) {
    *r_lines_reused = canvas_cache().lines_reused;
    *r_lines_made = canvas_cache().lines_made;
  }
}

static void onion_append(std::string &out, Context &C, int width, int height);

std::string ipad_canvas_message(Context &C, int width, int height, bool cached)
{
  OANIM_PROFILE("ipad_canvas");
  const Document &doc = *C.document;
  SvgExport options;
  options.width = width;
  options.height = height;
  options.cache = cached ? &canvas_cache() : nullptr;
  /* The canvas the iPad draws over is the viewport's: reference pictures on guide layers show. */
  options.guides = true;
  /* Each layer in a group of its own: the page swaps in what its engine cuts from one as the eraser goes. */
  options.mark_layers = true;
  std::string out = "{\"t\":\"canvas\",\"w\":" + std::to_string(width) + ",\"h\":" + std::to_string(height) +
                    ",\"frame\":" + std::to_string(doc.frame_current) + ",\"svg\":" + json_string(svg_frame(doc, options));
  onion_append(out, C, width, height);
  out += "}";
  return out;
}

/* ,"onion":[...]: the onion skins (the drawings being edited, on the frames around), furthest first, in the canvas's
 * pixels. */
static void onion_append(std::string &out, Context &C, int width, int height)
{
  const Document &doc = *C.document;
  out += ",\"onion\":[";
  const std::vector<uint64_t> layers = onion_layers(doc, editable_layers(C));
  const std::vector<OnionGhost> ghosts = onion_ghosts(doc, layers);
  std::vector<OnionWires> wires = onion_wires(doc, layers, ghosts);
  /* The furthest first, so the nearest show on top. */
  std::stable_sort(wires.begin(), wires.end(),
                   [](const OnionWires &a, const OnionWires &b) { return a.ghost.distance > b.ghost.distance; });
  const Transform2D to_canvas = ipad_canvas_transform(doc, width, height);
  bool first = true;
  for (const OnionWires &w : wires) {
    if (!first) {
      out += ',';
    }
    first = false;
    Color c = w.ghost.after ? doc.onion_color_after : doc.onion_color_before;
    c.a *= onion_ghost_alpha(doc, w.ghost);
    out += "{\"c\":";
    color_json(out, c);
    out += ",\"lines\":[";
    for (size_t l = 0; l < w.lines.size(); l++) {
      out += l ? ",[" : "[";
      for (size_t i = 0; i < w.lines[l].size(); i++) {
        const float2 p = to_canvas.apply(w.lines[l][i]);
        if (i) {
          out += ',';
        }
        num(out, p.x, 1);
        out += ',';
        num(out, p.y, 1);
      }
      out += ']';
    }
    out += "]}";
  }
  out += "]";
}

std::string ipad_draw_refused(Context &C)
{
  Document &doc = *C.document;
  const ToolSettings &ts = C.wm->tool_settings;
  if (ts.tool != Tool::Draw) {
    return "Switch to Draw in Open Animate";
  }
  if (doc.frame_current != 0) {
    return "Switch to Setup (frame 0) to draw";
  }
  if (ts.draw_mode == DrawMode::Pen) {
    return "The Bezier Pen draws in Open Animate: pick a pen that draws by dragging";
  }
  Layer *layer = document_active_layer(doc);
  const std::vector<Layer *> layers = editable_layers(C);
  if (!layer || std::find(layers.begin(), layers.end(), layer) == layers.end()) {
    return "Pick a drawing to draw on";
  }
  return {};
}

std::string ipad_stroke_begin(Context &C, int width, int height, float zoom, bool eraser)
{
  g_stroke = IpadLive();
  if (std::string refused = ipad_draw_refused(C); !refused.empty()) {
    return refused;
  }
  if (width <= 0 || height <= 0 || !(zoom > 0.0f) || !std::isfinite(zoom)) {
    return "The canvas has no size";
  }
  Document &doc = *C.document;
  Layer *layer = document_active_layer(doc);
  const StrokeSetup setup = draw_stroke_setup(C.wm->tool_settings, doc);
  ipad_live_begin(g_stroke, setup, eraser, ipad_canvas_transform(doc, width, height) * layer_world_transform(doc, layer->id),
                  zoom, layer->id, int(layer->drawing.shapes.size()));
  return {};
}

std::string ipad_stroke_add(Context &C, const std::vector<IpadSample> &samples)
{
  if (!g_stroke.active) {
    return {};
  }
  ipad_live_add(g_stroke, samples);
  return ipad_live_message(g_stroke, draw_stroke_setup(C.wm->tool_settings, *C.document), g_images_sent);
}

std::string ipad_stroke_end(Context &C)
{
  if (!g_stroke.active) {
    return {};
  }
  g_stroke.active = false;
  /* Undrawable since it began (a frame change, the layer gone): nothing. */
  if (!ipad_draw_refused(C).empty()) {
    return {};
  }
  Document &doc = *C.document;
  Layer *layer = document_active_layer(doc);
  if (!layer || layer->id != g_stroke.layer) {
    return {};
  }
  const DrawMode mode = g_stroke.mode;
  if (!draw_stroke_commit(C, *layer, g_stroke.ink, mode)) {
    return {};
  }
  const char *name = draw_stroke_undo_name(C.wm->tool_settings, mode);
  C.undo->push(name, doc);
  return name;
}

std::string ipad_stroke_cut_canvas(Context &C, int width, int height)
{
  if (!g_stroke.active || !draw_mode_cuts(g_stroke.mode) || g_stroke.ink.empty() || !ipad_draw_refused(C).empty()) {
    return {};
  }
  Document &doc = *C.document;
  Layer *layer = document_active_layer(doc);
  if (!layer || layer->id != g_stroke.layer) {
    return {};
  }
  /* The canvas shows the cut, the document stays as it was until the stroke ends (one undo step, cut from the drawings
   * as they were). Every layer is kept to put back, not only the drawings cut: the frame is worked out again with the
   * cut as the app's next update would (points that follow a cut line's points, as the inside of a mouth
   * follows its lip line; else the canvas showed them where they were and the fill the lift took away). */
  /* The eraser cuts every drawing picked (draw_stroke_cut_so_far). */
  const std::vector<Layer *> layers = editable_layers(C);
  const std::vector<Layer> kept = doc.layers;
  const bool applied = doc.action_bones_applied;
  std::string out;
  if (draw_stroke_cut_so_far(C, *layer, g_stroke.ink, g_stroke.mode)) {
    /* New revisions for what the cut changed, so what is kept by them is worked out again. */
    for (Layer *l : layers) {
      layer_touch(*l);
    }
    if (doc.evaluated_frame == doc.frame_current) {
      animation_sync(doc);
    }
    out = ipad_canvas_message(C, width, height, true);
  }
  /* Copied back into the same layers (none were added or removed), so pointers to them stay good; their revisions go
   * back with them, as what they were made for. */
  doc.layers = kept;
  doc.action_bones_applied = applied;
  return out;
}

/* What a brush is, as the iPad's engine draws with it: its name, defaults and pictures' bytes. The Round tip is the
 * engine's own. */
static uint64_t engine_brush_fnv(uint64_t h, const void *data, size_t size)
{
  const unsigned char *p = static_cast<const unsigned char *>(data);
  for (size_t i = 0; i < size; i++) {
    h = (h ^ p[i]) * 1099511628211ull;
  }
  return h;
}

static uint64_t engine_brush_text(uint64_t h, const std::string &text)
{
  const uint64_t n = text.size();
  return engine_brush_fnv(engine_brush_fnv(h, &n, sizeof(n)), text.data(), text.size());
}

std::string ipad_engine_brush_hash(const std::string &name)
{
  const Brush *brush = brush_find(name);
  if (!brush) {
    return "";
  }
  if (brush->round_tip) {
    return "round";
  }
  /* Worked out again only when the library may have changed: reading a brush's pictures is slow. */
  struct Kept {
    uint64_t generation = 0;
    std::string hash;
  };
  static std::map<std::string, Kept> kept;
  Kept &k = kept[name];
  if (k.generation == brushes_generation() + 1) {
    return k.hash;
  }
  std::vector<BrushImagePixels> pixels;
  std::vector<std::string> bytes;
  std::string hash;
  if (brush_pictures_pixels(*brush, pixels, &bytes)) {
    uint64_t h = 1469598103934665603ull;
    h = engine_brush_text(h, brush->name);
    h = engine_brush_text(h, brush_settings_to_json(brush->defaults));
    for (const std::string &b : bytes) {
      h = engine_brush_text(h, b);
    }
    char text[24];
    std::snprintf(text, sizeof(text), "%016llx", (unsigned long long)h);
    hash = text;
  }
  k = {brushes_generation() + 1, hash};
  return hash;
}

std::string ipad_engine_brush(const std::string &name)
{
  const Brush *brush = brush_find(name);
  const std::string hash = ipad_engine_brush_hash(name);
  std::vector<BrushImagePixels> pixels;
  if (!brush || hash.empty() || brush->round_tip || !brush_pictures_pixels(*brush, pixels)) {
    return "{}";
  }
  nlohmann::ordered_json pictures = nlohmann::ordered_json::array();
  for (const BrushImagePixels &px : pixels) {
    /* Deflated: a tip's pictures are mostly flat. */
    mz_ulong size = mz_compressBound(mz_ulong(px.rgba.size()));
    std::vector<unsigned char> packed(size);
    if (mz_compress2(packed.data(), &size, px.rgba.data(), mz_ulong(px.rgba.size()), 6) != MZ_OK) {
      return "{}";
    }
    pictures.push_back({{"w", px.width},
                        {"h", px.height},
                        {"reduced", px.reduced},
                        {"rgba", ipad_base64_text(packed.data(), size)}});
  }
  const nlohmann::ordered_json j = {{"name", brush->name},
                                    {"hash", hash},
                                    {"max_size", brush_picture_max_size()},
                                    {"defaults", nlohmann::ordered_json::parse(brush_settings_to_json(brush->defaults))},
                                    {"pictures", pictures}};
  return j.dump();
}

/* Keeps only the layers in `cut` and the layers around them, their masks left out (an eraser's scene is the cut
 * drawings alone). True when any is kept. */
static bool engine_scene_prune(std::vector<Layer> &layers, const std::set<uint64_t> &cut)
{
  bool any = false;
  std::vector<Layer> kept;
  for (Layer &l : layers) {
    const bool inside = engine_scene_prune(l.children, cut);
    if (!inside && !cut.contains(l.id)) {
      continue;
    }
    l.masks.clear();
    l.clip_to_below = false;
    kept.push_back(std::move(l));
    any = true;
  }
  layers = std::move(kept);
  return any;
}

/* The most of a scene the iPad is sent (JSON bytes): past it, erasing waits for Open Animate's canvas. */
static constexpr size_t ENGINE_SCENE_MOST = size_t(4) << 20;

/* A grain's pixels and their hash, worked out again only when the library may have changed (reading a grain is
 * slow). False when there's none of that name. */
static bool engine_grain(const std::string &name, BrushImagePixels *r_pixels, std::string *r_hash)
{
  struct Kept {
    uint64_t generation = 0;
    std::string hash;
  };
  static std::map<std::string, Kept> kept;
  Kept &k = kept[name];
  if (!r_pixels && k.generation == brushes_generation() + 1) {
    *r_hash = k.hash;
    return !k.hash.empty();
  }
  BrushImagePixels px;
  std::string hash;
  if (grain_pixels(name, px)) {
    uint64_t h = 1469598103934665603ull;
    h = engine_brush_text(h, name);
    h = engine_brush_text(h, std::to_string(px.width) + "x" + std::to_string(px.height));
    h = engine_brush_text(h, std::string(px.rgba.begin(), px.rgba.end()));
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(h));
    hash = text;
  }
  k.generation = brushes_generation() + 1;
  k.hash = hash;
  *r_hash = hash;
  if (r_pixels) {
    *r_pixels = std::move(px);
  }
  return !hash.empty();
}

std::string ipad_engine_grain(const std::string &name)
{
  BrushImagePixels px;
  std::string hash;
  if (!engine_grain(name, &px, &hash)) {
    return "{}";
  }
  mz_ulong size = mz_compressBound(mz_ulong(px.rgba.size()));
  std::vector<unsigned char> packed(size);
  if (mz_compress2(packed.data(), &size, px.rgba.data(), mz_ulong(px.rgba.size()), 6) != MZ_OK) {
    return "{}";
  }
  const nlohmann::ordered_json j = {{"name", name},
                                    {"hash", hash},
                                    {"w", px.width},
                                    {"h", px.height},
                                    {"reduced", px.reduced},
                                    {"rgba", ipad_base64_text(packed.data(), size)}};
  return j.dump();
}

/* Every grain a document's lines are printed through (each "grainName" its file names). */
static void engine_grain_names(const nlohmann::ordered_json &j, std::set<std::string> &r_names)
{
  if (j.is_object()) {
    for (const auto &[key, value] : j.items()) {
      if (key == "grainName" && value.is_string() && !value.get<std::string>().empty()) {
        r_names.insert(value.get<std::string>());
      }
      else {
        engine_grain_names(value, r_names);
      }
    }
  }
  else if (j.is_array()) {
    for (const auto &value : j) {
      engine_grain_names(value, r_names);
    }
  }
}

std::string ipad_engine_view(Context &C)
{
  const std::string doc = oanim_document_to_json(*C.document);
  std::set<std::string> names;
  engine_grain_names(nlohmann::ordered_json::parse(doc, nullptr, false), names);
  nlohmann::ordered_json grains = nlohmann::ordered_json::array();
  for (const std::string &name : names) {
    std::string hash;
    if (engine_grain(name, nullptr, &hash)) {
      grains.push_back({{"name", name}, {"hash", hash}});
    }
  }
  return "{\"grains\":" + grains.dump() + ",\"doc\":" + doc + "}";
}

/* The iPad's view, a layer at a time (ipad_engine_view_message): each layer as last made (CBOR), the revision it was
 * made at, a hash of its JSON text (the same text the same hash in every run: the page keeps layers by it between
 * visits) and the grains and brushes its lines use. */
struct ViewLayer {
  uint64_t revision = 0;
  std::string cbor;
  std::string hash;
  std::set<std::string> grains, brushes;
  /* A raster layer: the tiles it is sent with (at the level the page's view needs, those on screen), and what they
   * were picked for (its revision, the level and the tiles' range): the same again, nothing made again. */
  std::map<int64_t, RasterTilePtr> tiles;
  std::string view_key;
};
static std::map<uint64_t, ViewLayer> g_view_layers;
/* What the pages have: each layer's text's hash (a layer given a new revision with its data as it was isn't sent
 * again), the document without its layers, raster tiles by entry (their serials), media pictures by layer (their
 * frames' serials); and the layers the page kept from before (ipad_view_have), by hash. */
static std::map<uint64_t, std::string> g_view_sent;
static std::string g_view_shell_sent;
static std::map<std::string, uint64_t> g_view_tiles_sent;
static std::map<uint64_t, uint64_t> g_view_media_sent;
static std::set<std::string> g_view_have;

void ipad_view_reset()
{
  g_view_sent.clear();
  g_view_shell_sent.clear();
  g_view_tiles_sent.clear();
  g_view_media_sent.clear();
  g_view_have.clear();
}

void ipad_view_have(const std::vector<std::string> &hashes)
{
  g_view_have.insert(hashes.begin(), hashes.end());
}

/* The page's view at rest (ipad_view_rect): the canvas's pixels it shows, and how many of the screen's pixels a
 * canvas pixel takes. Unset (scale 0): the whole canvas, a screen pixel each. */
static float g_view_rect[4] = {0, 0, 0, 0};
static float g_view_scale = 0.0f;

void ipad_view_rect(float x0, float y0, float x1, float y1, float scale)
{
  if (scale == 0.0f) {
    /* Unset. */
    g_view_scale = 0.0f;
    return;
  }
  if (!(std::isfinite(x0) && std::isfinite(y0) && std::isfinite(x1) && std::isfinite(y1) && x1 > x0 && y1 > y0 &&
        scale > 1e-3f && scale <= 1e3f && x1 - x0 < 1e6f && y1 - y0 < 1e6f))
  {
    return;
  }
  g_view_rect[0] = x0;
  g_view_rect[1] = y0;
  g_view_rect[2] = x1;
  g_view_rect[3] = y1;
  g_view_scale = scale;
}

/* Raster layers go by the view: at the level whose pixels (the layer's, 2^level of them across, averaged) are no
 * bigger than the screen's, and only the tiles on screen and RASTER_VIEW_MARGIN of the view round it (a pan within it
 * needs nothing new), so what the iPad holds goes with its screen, not the layer's size. */
constexpr float RASTER_VIEW_MARGIN = 0.25f;
/* The most tiles a raster layer is sent with (each 512 KB there): past it, a coarser level. */
constexpr int RASTER_VIEW_TILES = 160;
constexpr int RASTER_LEVELS = 16;

/* Reduced tiles, by layer and (level, tile): each with the serials of the four it was made from. */
struct ReducedTile {
  uint64_t from[4] = {0, 0, 0, 0};
  RasterTilePtr tile;
};
static std::map<uint64_t, std::map<std::pair<int, int64_t>, ReducedTile>> g_reduced;

/* Tile (tx, ty) of level `level` of the picture: four of the level below averaged into one (kept until they change);
 * null where nothing is painted. `painted`: the tiles with paint at each level up to `level`. */
static RasterTilePtr raster_level_tile(uint64_t id, const RasterImage &image, int level, int tx, int ty,
                                       const std::vector<std::set<int64_t>> &painted)
{
  const int64_t key = raster_tile_key(tx, ty);
  if (!painted[level].count(key)) {
    return nullptr;
  }
  if (level == 0) {
    return image.tiles.at(key);
  }
  RasterTilePtr kids[4];
  uint64_t from[4];
  for (int q = 0; q < 4; q++) {
    kids[q] = raster_level_tile(id, image, level - 1, tx * 2 + (q & 1), ty * 2 + (q >> 1), painted);
    from[q] = kids[q] ? kids[q]->serial : 0;
  }
  ReducedTile &made = g_reduced[id][{level, key}];
  if (made.tile && std::equal(from, from + 4, made.from)) {
    return made.tile;
  }
  std::copy(from, from + 4, made.from);
  constexpr int T = RASTER_TILE, H = RASTER_TILE / 2;
  std::vector<float> out(size_t(T) * T * 4, 0.0f), in(size_t(T) * T * 4);
  for (int q = 0; q < 4; q++) {
    if (!kids[q]) {
      continue;
    }
    raster_tile_floats(*kids[q], in.data());
    const int ox = (q & 1) * H, oy = (q >> 1) * H;
    for (int j = 0; j < H; j++) {
      for (int i = 0; i < H; i++) {
        const float *p = &in[(size_t(2 * j) * T + 2 * i) * 4];
        const float *n = p + size_t(T) * 4;
        float *o = &out[(size_t(oy + j) * T + ox + i) * 4];
        for (int c = 0; c < 4; c++) {
          o[c] = 0.25f * (p[c] + p[c + 4] + n[c] + n[c + 4]);
        }
      }
    }
  }
  made.tile = raster_tile_make(out.data());
  return made.tile;
}

/* What of raster layer `layer` the page's view needs (see RASTER_VIEW_MARGIN): r_tiles at `r_level` and r_key naming
 * them; the layer's own tiles where it has no more than RASTER_VIEW_TILES on screen at full size. */
static void raster_view_tiles(const Document &doc, const Layer &layer, int width, int height, int &r_level,
                              std::map<int64_t, RasterTilePtr> &r_tiles, std::string &r_key)
{
  const RasterImage &image = layer.raster;
  const float scale = g_view_scale > 0.0f ? g_view_scale : 1.0f;
  float rect[4] = {0, 0, float(width), float(height)};
  if (g_view_scale > 0.0f) {
    std::copy(g_view_rect, g_view_rect + 4, rect);
  }
  const float mx = (rect[2] - rect[0]) * RASTER_VIEW_MARGIN, my = (rect[3] - rect[1]) * RASTER_VIEW_MARGIN;
  /* The canvas's pixels to the layer's space. */
  const Transform2D to_layer = layer_world_transform(doc, layer.id).inverted() *
                               ipad_canvas_transform(doc, width, height).inverted();
  float2 lo = {1e30f, 1e30f}, hi = {-1e30f, -1e30f};
  for (const float2 corner : {float2{rect[0] - mx, rect[1] - my}, float2{rect[2] + mx, rect[1] - my},
                              float2{rect[0] - mx, rect[3] + my}, float2{rect[2] + mx, rect[3] + my}})
  {
    const float2 p = to_layer.apply(corner);
    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
  }
  const float units = std::sqrt(std::fabs(to_layer.a * to_layer.d - to_layer.b * to_layer.c)) / scale;
  int level = 0;
  if (units > image.pixel_size && std::isfinite(units)) {
    level = std::clamp(int(std::floor(std::log2(units / image.pixel_size))), 0, RASTER_LEVELS - 1);
  }
  int64_t tx0 = 0, tx1 = -1, ty0 = 0, ty1 = -1;
  for (;; level++) {
    const double span = double(image.pixel_size) * double(1 << level) * RASTER_TILE;
    tx0 = int64_t(std::floor(std::clamp(double(lo.x) / span, -2e9, 2e9)));
    tx1 = int64_t(std::floor(std::clamp(double(hi.x) / span, -2e9, 2e9)));
    ty0 = int64_t(std::floor(std::clamp(double(lo.y) / span, -2e9, 2e9)));
    ty1 = int64_t(std::floor(std::clamp(double(hi.y) / span, -2e9, 2e9)));
    if ((tx1 - tx0 + 1) * (ty1 - ty0 + 1) <= RASTER_VIEW_TILES || level == RASTER_LEVELS - 1) {
      break;
    }
  }
  r_level = level;
  r_key = std::to_string(layer.revision.value) + "/" + std::to_string(level) + "/" + std::to_string(tx0) + "," +
          std::to_string(ty0) + "," + std::to_string(tx1) + "," + std::to_string(ty1);
  r_tiles.clear();
  /* The tiles with paint at each level (a level's tile has paint where any of the four under it has). */
  std::vector<std::set<int64_t>> painted(size_t(level) + 1);
  for (const auto &[key, tile] : image.tiles) {
    int x = raster_tile_x(key), y = raster_tile_y(key);
    for (int l = 0; l <= level; l++, x >>= 1, y >>= 1) {
      painted[l].insert(raster_tile_key(x, y));
    }
  }
  for (const int64_t key : painted[level]) {
    const int x = raster_tile_x(key), y = raster_tile_y(key);
    if (x >= tx0 && x <= tx1 && y >= ty0 && y <= ty1) {
      if (RasterTilePtr tile = raster_level_tile(layer.id, image, level, x, y, painted)) {
        r_tiles.emplace(key, std::move(tile));
      }
    }
  }
}

/* FNV-1a, 64 bits, as hex: the same in every run and on every machine. */
static std::string text_hash(const std::string &text)
{
  uint64_t h = 1469598103934665603ull;
  for (const unsigned char c : text) {
    h = (h ^ c) * 1099511628211ull;
  }
  char hex[17];
  std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(h));
  return hex;
}

/* Each layer's text made again where its revision changed, those side by side (the first view of a big document
 * writes every layer). */
static void view_layers_update(const Document &doc, int width, int height)
{
  std::vector<const Layer *> stale;
  /* Raster layers as the view needs them: copies at its level with its tiles. */
  std::vector<std::unique_ptr<Layer>> raster_views;
  for (const Layer *layer : document_layers_flat(doc)) {
    if (layer->is_raster()) {
      int level = 0;
      std::map<int64_t, RasterTilePtr> tiles;
      std::string key;
      raster_view_tiles(doc, *layer, width, height, level, tiles, key);
      ViewLayer &v = g_view_layers[layer->id];
      if (v.view_key == key && !v.cbor.empty()) {
        continue;
      }
      v.view_key = key;
      v.tiles = tiles;
      auto view = std::make_unique<Layer>(*layer);
      view->raster.pixel_size = layer->raster.pixel_size * float(1 << level);
      view->raster.tiles = std::move(tiles);
      stale.push_back(view.get());
      raster_views.push_back(std::move(view));
      continue;
    }
    const auto it = g_view_layers.find(layer->id);
    if (it == g_view_layers.end() || it->second.cbor.empty() || it->second.revision != layer->revision.value) {
      stale.push_back(layer);
    }
  }
  if (stale.empty()) {
    return;
  }
  std::vector<std::string> cbor;
  const std::vector<std::string> texts = oanim_layers_alone_json(stale, &cbor);
  for (size_t i = 0; i < stale.size(); i++) {
    const Layer &layer = *stale[i];
    ViewLayer &v = g_view_layers[layer.id];
    v.revision = layer.revision.value;
    if (!layer.is_raster()) {
      v.tiles.clear();
      v.view_key.clear();
    }
    v.cbor = std::move(cbor[i]);
    v.hash = text_hash(texts[i]);
    v.grains.clear();
    if (texts[i].find("\"grainName\"") != std::string::npos) {
      engine_grain_names(nlohmann::ordered_json::parse(texts[i], nullptr, false), v.grains);
    }
    v.brushes.clear();
    if (layer.has_drawing()) {
      for (const Shape &shape : layer.drawing.shapes) {
        v.brushes.insert(shape.style.brush.name);
        for (const BrushSettings &tip : shape.style.brush.dual.tip) {
          v.brushes.insert(tip.name);
        }
      }
      v.brushes.erase("");
    }
  }
}

std::string ipad_engine_view_message(Context &C, int width, int height, std::string &r_blob, size_t budget,
                                     bool *r_more)
{
  r_blob.clear();
  OANIM_PROFILE("ipad_view");
  const Document &doc = *C.document;
  std::string out = "{\"t\":\"view\",\"w\":" + std::to_string(width) + ",\"h\":" + std::to_string(height) +
                    ",\"frame\":" + std::to_string(doc.frame_current);
  const Transform2D t = ipad_canvas_transform(doc, width, height);
  out += ",\"to_canvas\":[";
  for (const float v : {t.a, t.b, t.c, t.d, t.tx, t.ty}) {
    num(out, v, 6);
    out += ',';
  }
  out.back() = ']';
  if (std::string shell = oanim_document_shell_json(doc); shell != g_view_shell_sent) {
    out += ",\"shell\":" + shell;
    g_view_shell_sent = std::move(shell);
  }
  view_layers_update(doc, width, height);
  /* The tree by ids; the layers the pages lack, in order: the active one first. */
  std::string tree;
  std::set<std::string> grains, brushes;
  std::set<uint64_t> present;
  std::vector<const Layer *> lacking;
  const Layer *active = document_active_layer(const_cast<Document &>(doc));
  const auto walk = [&](auto &&self, const std::vector<Layer> &list) -> void {
    for (const Layer &layer : list) {
      present.insert(layer.id);
      const ViewLayer &v = g_view_layers[layer.id];
      grains.insert(v.grains.begin(), v.grains.end());
      brushes.insert(v.brushes.begin(), v.brushes.end());
      tree += "[" + std::to_string(layer.id);
      if (layer.is_group()) {
        tree += ",[";
        self(self, layer.children);
        if (tree.back() == ',') {
          tree.pop_back();
        }
        tree += "]";
      }
      tree += "],";
      const auto sent = g_view_sent.find(layer.id);
      if (sent == g_view_sent.end() || sent->second != v.hash) {
        lacking.push_back(&layer);
      }
    }
  };
  walk(walk, doc.layers);
  if (!tree.empty()) {
    tree.pop_back();
  }
  std::stable_partition(lacking.begin(), lacking.end(), [&](const Layer *l) { return l == active; });
  /* Up to `budget` bytes of them (one at least), the rest left for the next; one the page kept, named by its hash. */
  std::string blob, hashes, stored, tiles;
  size_t spent = 0;
  bool more = false;
  for (const Layer *layer : lacking) {
    const ViewLayer &v = g_view_layers[layer->id];
    const std::string id = "\"" + std::to_string(layer->id) + "\"";
    /* A raster layer's tiles are the engine's alone (not kept with the page's layers): always sent. */
    if (!layer->is_raster() && g_view_have.count(v.hash)) {
      stored += id + ":\"" + v.hash + "\",";
      g_view_sent[layer->id] = v.hash;
      continue;
    }
    if (spent > 0 && spent + v.cbor.size() > budget) {
      more = true;
      continue;
    }
    std::string layer_tiles;
    if (layer->is_raster()) {
      /* Its tiles (those the view needs) go as the file stores them, each once (by serial); the engine lets go of
       * those the layer no longer names, and so is taken to. */
      const std::string prefix = "raster/" + std::to_string(layer->id) + "/";
      std::set<std::string> named;
      for (const auto &[key, tile] : v.tiles) {
        const std::string entry = prefix + std::to_string(raster_tile_x(key)) + "_" +
                                  std::to_string(raster_tile_y(key));
        named.insert(entry);
        uint64_t &tile_sent = g_view_tiles_sent[entry];
        if (tile_sent != tile->serial) {
          tile_sent = tile->serial;
          const std::shared_ptr<const std::string> bytes = raster_tile_pack(*tile);
          layer_tiles += json_string(entry) + ":\"" +
                         ipad_base64_text(reinterpret_cast<const uint8_t *>(bytes->data()), bytes->size()) + "\",";
        }
      }
      for (auto it = g_view_tiles_sent.lower_bound(prefix);
           it != g_view_tiles_sent.end() && it->first.compare(0, prefix.size(), prefix) == 0;)
      {
        it = named.count(it->first) ? std::next(it) : g_view_tiles_sent.erase(it);
      }
    }
    spent += v.cbor.size() + layer_tiles.size();
    tiles += layer_tiles;
    blob += "[" + std::to_string(layer->id) + "," + std::to_string(v.cbor.size()) + "],";
    r_blob += v.cbor;
    if (!layer->is_raster()) {
      hashes += id + ":\"" + v.hash + "\",";
    }
    g_view_sent[layer->id] = v.hash;
  }
  for (auto it = g_view_sent.begin(); it != g_view_sent.end();) {
    it = present.count(it->first) ? std::next(it) : g_view_sent.erase(it);
  }
  for (auto it = g_view_layers.begin(); it != g_view_layers.end();) {
    it = present.count(it->first) ? std::next(it) : g_view_layers.erase(it);
  }
  for (auto it = g_reduced.begin(); it != g_reduced.end();) {
    it = present.count(it->first) ? std::next(it) : g_reduced.erase(it);
  }
  out += ",\"tree\":[" + tree + "]";
  const auto object = [&](const char *key, std::string &items) {
    if (!items.empty()) {
      items.pop_back();
      out += std::string(",\"") + key + "\":{" + items + "}";
    }
  };
  if (!blob.empty()) {
    blob.pop_back();
    out += ",\"blob\":[" + blob + "]";
  }
  object("hashes", hashes);
  object("stored", stored);
  object("raster", tiles);
  if (more) {
    out += ",\"more\":true";
  }
  nlohmann::ordered_json list = nlohmann::ordered_json::array();
  for (const std::string &name : grains) {
    std::string hash;
    if (engine_grain(name, nullptr, &hash)) {
      list.push_back({{"name", name}, {"hash", hash}});
    }
  }
  out += ",\"grains\":" + list.dump();
  list = nlohmann::ordered_json::array();
  for (const std::string &name : brushes) {
    if (std::string hash = ipad_engine_brush_hash(name); !hash.empty()) {
      list.push_back({{"name", name}, {"hash", hash}});
    }
  }
  out += ",\"brushes\":" + list.dump();
  onion_append(out, C, width, height);
  out += "}";
  if (r_more) {
    *r_more = more;
  }
  return out;
}

std::string ipad_standin_message(Context &C, int width, int height)
{
  OANIM_PROFILE("ipad_standin");
  const Document &doc = *C.document;
  if (C.wm->background || width <= 0 || height <= 0) {
    return {};
  }
  static std::unique_ptr<SceneRenderer> renderer;
  if (!renderer) {
    renderer = std::make_unique<SceneRenderer>();
  }
  /* As the page's own render will be (and the canvas was): the camera's frame, guides shown, on the background. */
  const float scale = float(height) * 0.5f;
  const Transform2D to_pixels = Transform2D{scale, 0, 0, scale, float(width) * 0.5f, float(height) * 0.5f} *
                                camera_to_frame(doc);
  renderer->set_show_guides(true);
  renderer->set_wait_for_media(true);
  if (renderer->render(doc, width, height, to_pixels, doc.render_quality, doc.render_samples, &doc.background) == 0) {
    return {};
  }
  std::vector<uint8_t> rgba;
  int w = 0, h = 0;
  if (!renderer->read_pixels(rgba, &w, &h)) {
    return {};
  }
  size_t size = 0;
  void *png = tdefl_write_image_to_png_file_in_memory_ex(rgba.data(), w, h, 4, &size, 3, MZ_FALSE);
  if (!png) {
    return {};
  }
  std::string out = "{\"t\":\"standin\",\"w\":" + std::to_string(w) + ",\"h\":" + std::to_string(h) +
                    ",\"frame\":" + std::to_string(doc.frame_current) + ",\"png\":\"" +
                    ipad_base64_text(static_cast<const unsigned char *>(png), size) + "\"}";
  mz_free(png);
  return out;
}

std::vector<std::string> ipad_engine_media_messages(Context &C)
{
  const Document &doc = *C.document;
  std::vector<std::string> out;
  for (const Layer *layer : document_layers_flat(doc)) {
    if (!layer->is_media() || !layer->shown()) {
      continue;
    }
    const MediaShown now = media_shown_at(doc, *layer, doc.frame_current);
    if (!now.clip) {
      continue;
    }
    const MediaFramePtr frame = media_frame(media_clip_file(*now.clip), now.clip->sequence, now.seconds, true);
    if (!frame || frame->rgba.empty() || frame->width <= 0 || frame->height <= 0) {
      continue;
    }
    uint64_t &sent = g_view_media_sent[layer->id];
    if (sent == frame->serial) {
      continue;
    }
    sent = frame->serial;
    mz_ulong size = mz_compressBound(mz_ulong(frame->rgba.size()));
    std::vector<unsigned char> packed(size);
    if (mz_compress2(packed.data(), &size, frame->rgba.data(), mz_ulong(frame->rgba.size()), 1) != MZ_OK) {
      continue;
    }
    out.push_back("{\"t\":\"engine_media\",\"file\":" + json_string(media_clip_file(*now.clip)) +
                  ",\"w\":" + std::to_string(frame->width) + ",\"h\":" + std::to_string(frame->height) +
                  ",\"rgba\":\"" + ipad_base64_text(packed.data(), size) + "\"}");
  }
  return out;
}

std::string ipad_engine_scene(Context &C)
{
  if (!ipad_draw_refused(C).empty()) {
    return "{}";
  }
  Document &doc = *C.document;
  Layer *active = document_active_layer(doc);
  if (!active || !active->has_drawing()) {
    return "{}";
  }
  std::set<uint64_t> cut;
  std::string ids;
  for (const Layer *l : draw_cut_layers(C, *active)) {
    /* Plain drawings only: a gradient's or a reference's is worked out from elsewhere. */
    if (l->type != LayerType::Vector || l->is_gradient() || l->reference_source != 0) {
      return "{}";
    }
    cut.insert(l->id);
    ids += std::string(ids.empty() ? "" : ",") + "\"" + std::to_string(l->id) + "\"";
  }
  Document scene = doc;
  engine_scene_prune(scene.layers, cut);
  const std::string text = oanim_document_to_json(scene);
  if (text.size() > ENGINE_SCENE_MOST) {
    return "{}";
  }
  return "{\"active\":\"" + std::to_string(active->id) + "\",\"layers\":[" + ids + "],\"doc\":" + text + "}";
}

/* The brushes a setup's lines are stamped with (the brush and its Brush Layers'), each under a hash of what it is: the
 * page asks for those it hasn't kept. */
static nlohmann::ordered_json engine_brushes(const StrokeSetup &setup)
{
  nlohmann::ordered_json brushes = nlohmann::ordered_json::array();
  std::set<std::string> named;
  std::vector<std::string> names = {setup.style.brush.name};
  for (const BrushSettings &tip : setup.style.brush.dual.tip) {
    names.push_back(tip.name);
  }
  for (const std::string &name : names) {
    if (!name.empty() && named.insert(name).second) {
      brushes.push_back({{"name", name}, {"hash", ipad_engine_brush_hash(name)}});
    }
  }
  return brushes;
}

std::string ipad_engine_context(Context &C, int width, int height)
{
  if (!ipad_draw_refused(C).empty() || width <= 0 || height <= 0) {
    return "{}";
  }
  Document &doc = *C.document;
  const Layer *layer = document_active_layer(doc);
  const Transform2D t = ipad_canvas_transform(doc, width, height) * layer_world_transform(doc, layer->id);
  /* Floats as doubles, which read back as the same floats. */
  const StrokeSetup setup = draw_stroke_setup(C.wm->tool_settings, doc);
  /* Floats as doubles, which read back as the same floats. */
  const nlohmann::ordered_json j = {{"setup", stroke_setup_to_json(setup)},
                                    {"to_canvas", {t.a, t.b, t.c, t.d, t.tx, t.ty}},
                                    {"layer", std::to_string(layer->id)},
                                    {"shapes", layer->drawing.shapes.size()},
                                    {"brushes", engine_brushes(setup)}};
  return j.dump();
}

std::string ipad_engine_pens(Context &C, const std::vector<std::string> &names)
{
  nlohmann::ordered_json out = nlohmann::ordered_json::object();
  if (!C.document) {
    return out.dump();
  }
  for (const std::string &name : names) {
    const DrawPreset *p = draw_preset_find(name);
    if (!p || p->mode == DrawMode::Pen || out.contains(name)) {
      continue;
    }
    /* The tool's settings as picking it leaves them, on a copy. */
    ToolSettings ts = C.wm->tool_settings;
    draw_preset_apply(ts, *p);
    const StrokeSetup setup = draw_stroke_setup(ts, *C.document);
    out[name] = {{"setup", stroke_setup_to_json(setup)}, {"brushes", engine_brushes(setup)}};
  }
  return out.dump();
}

void ipad_stroke_cancel()
{
  g_stroke = IpadLive();
}

bool ipad_stroke_active()
{
  return g_stroke.active;
}

void ipad_images_reset()
{
  g_images_sent.clear();
  ipad_view_reset();
}

std::string ipad_tiles_json(Context &C, float size)
{
  const ToolSettings &ts = C.wm->tool_settings;
  std::string out = "[";
  bool first = true;
  /* The shelf's pens: one for each kind. */
  for (const DrawShelfTool &tool : draw_shelf_tools()) {
    const DrawPreset *pen = draw_shelf_pen(ts, tool.mode);
    if (!pen) {
      continue;
    }
    const DrawPreset &p = *pen;
    const TilePicture pic = draw_tile_picture(ts, p, size);
    if (!first) {
      out += ',';
    }
    first = false;
    out += "{\"name\":" + json_string(p.name) + ",\"rects\":[";
    for (size_t i = 0; i < pic.rects.size(); i++) {
      const TileRect &r = pic.rects[i];
      out += i ? ",{\"a\":[" : "{\"a\":[";
      num(out, r.a.x);
      out += ',';
      num(out, r.a.y);
      out += "],\"b\":[";
      num(out, r.b.x);
      out += ',';
      num(out, r.b.y);
      out += "],\"c\":";
      color_json(out, r.color);
      out += ",\"r\":";
      num(out, r.rounding);
      out += '}';
    }
    out += "],\"strokes\":[";
    for (size_t i = 0; i < pic.strokes.size(); i++) {
      const TileStroke &s = pic.strokes[i];
      out += i ? ",{\"plain\":" : "{\"plain\":";
      out += s.plain ? "true" : "false";
      out += ",\"c\":";
      color_json(out, s.color);
      out += ",\"p\":[";
      for (size_t k = 0; k < s.points.size(); k++) {
        if (k) {
          out += ',';
        }
        num(out, s.points[k].x);
        out += ',';
        num(out, s.points[k].y);
        out += ',';
        num(out, s.widths[k]);
        out += ',';
        num(out, s.opacity.empty() ? 1.0f : s.opacity[k], 3);
      }
      out += "]}";
    }
    out += "],\"dots\":[";
    for (size_t i = 0; i < pic.dots.size(); i++) {
      const TileDot &d = pic.dots[i];
      out += i ? ",{\"x\":" : "{\"x\":";
      num(out, d.c.x);
      out += ",\"y\":";
      num(out, d.c.y);
      out += ",\"r\":";
      num(out, d.r);
      out += ",\"square\":";
      out += d.square ? "true" : "false";
      out += ",\"c\":";
      color_json(out, d.color);
      out += '}';
    }
    out += "]}";
  }
  return out + "]";
}

std::string ipad_brush_preview_json(Context &C, float width, float height)
{
  const Document &doc = *C.document;
  ToolSettings ts = C.wm->tool_settings;
  /* The line across the button, in its pixels as a layer's units: a wave, pressing into its middle. A button is
   * small, so the line is drawn wider than true, as the shelf's tiles are. */
  const float half = std::clamp(ts.style.line_width * float(doc.height) * 0.25f * 3.0f, 0.75f, height * 0.3f);
  InkSettings ink = draw_ink(ts);
  ink.stabilization = 0.0f;
  InkStroke stroke;
  stroke.begin(ink, {1.0f, half, 1.0f});
  static constexpr int STEPS = 40;
  for (int i = 0; i <= STEPS; i++) {
    const float u = float(i) / float(STEPS);
    stroke.add({{width * (0.08f + 0.84f * u), height * 0.5f - std::sin(u * 2.0f * PI) * height * 0.18f},
                0.3f + 0.7f * std::sin(u * PI),
                {},
                double(u) * 0.5});
  }
  stroke.finish();
  const Transform2D identity;
  VectorDrawing live;
  ts.style.line.a = 1.0f;
  if (traced_stroke_drawing(ts.style, stroke, true, 0, live)) {
    BrushDabs dabs;
    const std::vector<BrushImage> *images = nullptr;
    int own = 0;
    if (ipad_line_dabs(0, live, 1.0f, dabs, &images, &own)) {
      /* With how the brush lays its stamps, so the page can stamp the tip it draws ahead of the line sent back. */
      const BrushSettings &brush = ts.style.brush;
      std::string tip = ",\"tip\":{\"spacing\":";
      num(tip, std::max(brush.spacing, 0.01f), 4);
      tip += ",\"angle\":";
      num(tip, brush.tip_angle, 4);
      tip += ",\"roundness\":";
      num(tip, brush.roundness, 4);
      tip += std::string(",\"align\":") + (brush_aligned(brush) ? "true" : "false") + ",\"flip_x\":" +
             (brush.flip_x ? "true" : "false") + ",\"flip_y\":" + (brush.flip_y ? "true" : "false");
      /* Every number and switch of the brush, by its saved name, for the stamps' random turns, sizes, places
       * and colours. */
      tip += ",\"brush\":{";
      bool first_setting = true;
      const auto setting = [&](const char *key, const auto &value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, int> || std::is_same_v<T, float>) {
          tip += first_setting ? "\"" : ",\"";
          first_setting = false;
          tip += key;
          tip += "\":";
          if constexpr (std::is_same_v<T, bool>) {
            tip += value ? "true" : "false";
          }
          else {
            num(tip, double(value), 4);
          }
        }
      };
#define OANIM_BRUSH_TIP(type, field, key) setting(key, brush.field);
      OANIM_BRUSH_SETTINGS(OANIM_BRUSH_TIP)
#undef OANIM_BRUSH_TIP
      tip += "},\"aspects\":[";
      for (size_t i = 0; i < images->size(); i++) {
        if (i > 0) {
          tip += ',';
        }
        const BrushImage &image = (*images)[i];
        num(tip, float(image.width) / float(std::max(image.height, 1)), 4);
      }
      tip += "]}";
      return "{" + ipad_dabs_json(dabs, *images, own, identity, nullptr, nullptr, g_images_sent) + tip + "}";
    }
  }
  return "{" + ipad_line_json(stroke.points(), half, identity, ts.style.line, nullptr) + "}";
}

void ipad_brush_shape_set(Context &C, const std::string &name)
{
  BrushSettings &brush = C.wm->tool_settings.style.brush;
  /* Every brush has a tip: none named is the Round tip. */
  brush.name = name == "Round" || name.empty() ? BRUSH_ROUND_TIP : name;
  brush.preset.clear();
}

namespace {
bool g_window = false;
}

void ipad_operators_register()
{
  OperatorType start;
  start.idname = "wm.ipad_draw_start";
  start.name = "Draw on iPad";
  start.description = "Draw on an iPad with its Pencil (same network as this computer)";
  start.exec = [](Context &) {
    if (!ipad_server_running()) {
      const std::u8string root = (python::scripts_dir() / "ipad").u8string();
      if (ipad_server_start(IPAD_PORT, std::string(root.begin(), root.end())) == 0) {
        return OpStatus::Cancelled;
      }
    }
    g_window = true;
    return OpStatus::Finished;
  };
  operators().add(std::move(start));
  OperatorType stop;
  stop.idname = "wm.ipad_draw_stop";
  stop.name = "Stop Drawing on iPad";
  stop.description = "Stop the iPad's drawing page; its QR code stops working";
  stop.poll = [](Context &) { return ipad_server_running(); };
  stop.exec = [](Context &) {
    ipad_stroke_cancel();
    ipad_server_stop();
    g_window = false;
    return OpStatus::Finished;
  };
  operators().add(std::move(stop));
}

bool ipad_window_shown()
{
  return g_window;
}

void ipad_window_draw(Context &C)
{
  if (!g_window) {
    return;
  }
  if (!ipad_server_running()) {
    g_window = false;
    return;
  }
  const float h = ImGui::GetFrameHeight();
  ImGui::SetNextWindowSize(ImVec2(0, 0), ImGuiCond_Always);
  if (!ImGui::Begin("Draw on iPad", &g_window,
                    ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize))
  {
    ImGui::End();
    return;
  }
  const std::string url = ipad_server_url();
  /* Made again only when the address changes (a new key each start). */
  static std::string coded;
  static std::vector<bool> modules;
  static int size = 0;
  if (coded != url) {
    coded = url;
    const qrcodegen::QrCode qr = qrcodegen::QrCode::encodeText(url.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
    size = qr.getSize();
    modules.assign(size_t(size * size), false);
    for (int y = 0; y < size; y++) {
      for (int x = 0; x < size; x++) {
        modules[size_t(y * size + x)] = qr.getModule(x, y);
      }
    }
  }
  /* Black on white with a quiet zone four modules wide, as a scanner wants. */
  const float module = std::max(std::floor(h * 11.0f / float(size + 8)), 2.0f);
  const float side = module * float(size + 8);
  const ImVec2 at = ImGui::GetCursorScreenPos();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(at, ImVec2(at.x + side, at.y + side), IM_COL32_WHITE, 4.0f);
  for (int y = 0; y < size; y++) {
    for (int x = 0; x < size; x++) {
      if (modules[size_t(y * size + x)]) {
        const ImVec2 a(at.x + module * float(x + 4), at.y + module * float(y + 4));
        dl->AddRectFilled(a, ImVec2(a.x + module, a.y + module), IM_COL32_BLACK);
      }
    }
  }
  ImGui::Dummy(ImVec2(side, side));
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
    ImGui::SetTooltip("Scan with the iPad's camera, on the same network");
  }
  const std::string address = "http://" + ipad_server_host() + ":" + std::to_string(ipad_server_port());
  ImGui::TextUnformatted(address.c_str());
  const int clients = ipad_server_clients();
  if (clients == 0) {
    ImGui::TextDisabled("Waiting for the iPad");
  }
  else {
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui_col(UiColor::MeaningGoodText)), clients == 1 ? "iPad connected" : "%d iPads connected", clients);
  }
  if (ImGui::Button("Stop", ImVec2(side, 0.0f))) {
    operator_call(C, "wm.ipad_draw_stop");
  }
  ImGui::End();
}

void ipad_process(Context &)
{
  if (!ipad_server_running()) {
    return;
  }
  OANIM_PROFILE("ipad");
  python::ipad_tick();
}

}  // namespace oanim
