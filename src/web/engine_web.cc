/* The iPad's page's drawing engine: the PC's own C++ (data, anim, gpu/traced_stroke and the rest), built for Safari
 * as WebAssembly (tools/build_web_engine.py), so a line drawn on the iPad is made as the PC makes it, to the bit. The
 * page talks to it in JSON through oa_call (scripts/ipad/engine.js):
 *
 *   {"t": "setup", "setup": {...}}        the Draw tool's setup, as draw_stroke_setup gives it (io/stroke_json.hh)
 *   {"t": "drawing", "drawing": {...}}    the drawing lines go on, in its layer's space, as the file writes it
 *   {"t": "line", "samples": [...], "pixel": p, "touch": false, "keep": true}
 *                                         a stroke's line on the drawing: samples [x, y, pressure, seconds(, tilt x,
 *                                         tilt y)] or ["hold", seconds]; `pixel` layer units a screen pixel; kept on
 *                                         the drawing with `keep`. Answers {"made", "closed", "drawing"}
 *   {"t": "live", "samples": [...], "pixel": p, "touch": false}
 *                                         the line a stroke still being drawn shows (to the stabilizer's tail),
 *                                         {"made", "drawing"}: a drawing of that one line
 *   {"t": "brush_pixels", "file", "max_size", "width", "height", "rgba" (base64), "reduced"}
 *                                         a brush picture's pixels, as the PC decoded them (assets/brushes.hh)
 *   {"t": "brush", "name", "hash", "max_size", "defaults", "pictures": [{"w", "h", "reduced", "halved", "rgba"}]}
 *                                         a brush, as ipad_engine_brush gives it: its pictures' pixels deflated
 *                                         (zlib) and base64'd, as the PC decoded them; kept under its hash
 *
 * And a stroke drawn on the iPad, made as Open Animate makes it (web/ipad_live.hh), so the page shows its line at once:
 *   {"t": "context", "setup", "to_canvas", "layer", "shapes", "brushes": [{"name", "hash"}],
 *    "grains": [{"name", "hash"}]}
 *                                         as ipad_engine_context gives it; answers {"want": [hashes], "want_grains":
 *                                         [names]}, the brushes and the papers it hasn't been sent
 *                                         ("follow_guides" and "guides", [{"type", "points"}] in canvas pixels:
 *                                         strokes go along them)
 *                                         ("raster", "raster_erase", "selection": the layer is a raster one, painted
 *                                         on the view's, in the selection {"t": "engine_selection"} gave)
 *   {"t": "down", "eraser", "zoom"}       a stroke begins; answers {"local"}: whether the engine can show it (a line
 *                                         with a brush it hasn't been sent, as it now is, is left to Open Animate)
 *   {"t": "move", "s": [[x, y, pressure, tilt x, tilt y, seconds], ...]}, {"t": "up", "s": [...]}
 *                                         samples in canvas pixels; each answers the "live" message showing the
 *                                         stroke as it now stands ({} when nothing changed), "up" with its end
 *                                         tapered as it ends; "up" with "id" (the page's for it) keeps it shown
 *                                         finished until a view's or scene's "pending" no longer names it, and kept
 *                                         for Undo here
 *   {"t": "cancel"}
 *   {"t": "areas"}                        Trim at Line Art's areas worked out ahead of the next line, while nothing is
 *                                         drawn; {"ok"} whether there are any
 *   {"t": "unpredict", "id"}              the PC refused the stroke (or an undo or redo done here): it goes
 *   {"t": "undo", "stroke", "id"}, {"t": "redo", "stroke", "id"}
 *                                         the stroke lifted here (the page's id for it) undone here or redone: its
 *                                         layers' drawings before it (after it) put back at once, shown until a
 *                                         "pending" no longer names "id" (the page's for the undo); {"ok"} false when
 *                                         it isn't kept (the last 64)
 *
 * And an eraser's stroke (the Stroke Eraser, Fill Eraser, Trimmer or the Pencil's other end), cut as it goes:
 *   {"t": "scene", "active", "layers", "doc"}   what it cuts, as ipad_engine_scene gives it
 *   {"t": "cut", "w", "h"}                the stroke so far cut from the scene's drawings (as draw_stroke_cut_so_far):
 *                                         {"layers": [{"id", "svg"}]}, what draws each drawing it cut now, as the
 *                                         canvas (w by h pixels) writes it inside the layer's <g data-layer>; {} for
 *                                         none
 *
 * And the PC's renderer (gpu/scene_renderer.cc) on the page's WebGL2, so what the iPad shows is what the PC renders:
 *   {"t": "gl", "canvas": "#id"}         a WebGL2 context on that canvas (once), the renderer on it; answers {"ok",
 *                                         "dual_source", "max_samples"}, or {"error"} without WebGL2
 *   {"t": "view", "doc": {...}, "grains": [{"name", "hash"}]}
 *                                         the document it renders, as the file writes it (ipad_engine_view); answers
 *                                         {"want": [names]}, the grains its lines use that it hasn't been sent
 *   {"t": "view", "w", "h", "frame", "to_canvas", "shell", "tree", "blob", "raster", ...}
 *                                         the same sent a layer at a time (ipad_engine_view_message): its layers
 *                                         CBOR, one after another in the bytes oa_blob was last given, "blob" listing
 *                                         them ([[id, bytes]]; "layers", {id: JSON}, is read too); the layers and
 *                                         tiles it brings kept, the document put together from all it has; a big one
 *                                         comes in parts ("more": the rest follow), each part's layers kept until the
 *                                         last: answers {"ok": false, "waiting": n} until then, n the layers its
 *                                         tree names it hasn't been sent at all; and "want_brushes", the hashes of its "brushes" it
 *                                         hasn't been sent
 *   {"t": "view_doc"}                     the document it renders, as the file writes it, and how many raster tiles'
 *                                         bytes it holds (for tests)
 *   {"t": "media", "file", "w", "h", "rgba"}   a media layer's picture now (deflated, base64), as the PC decoded it
 *   {"t": "grain", "name", "hash", "w", "h", "reduced", "rgba"}
 *                                         a paper grain, as ipad_engine_grain gives it (deflated, base64)
 *   {"t": "render", "w", "h", "to_pixels": [6] or "camera": true, "quality", "samples", "background", "guides",
 *    "solid", "read"}                    the view's frame drawn onto the canvas (w by h pixels): document to pixels
 *                                         (origin bottom left), or the camera's frame filling it as Render Frame does;
 *                                         `background` a final render (the document's background, layers hidden from
 *                                         renders left out); with `read`, {"rgba"}: its pixels, base64, bottom row
 *                                         first, premultiplied; "complete" false when it stood in for something
 *                                         it is still making (render again); "shading" ("solid" or "rendered",
 *                                         with "line_art" and "camera_quality": "fast", "default" or "high"), the
 *                                         iPad's own Viewport Shading: Rendered at the camera's pixels shown through
 *                                         the PC's filter, Solid too zoomed out past them
 *
 * Every answer is JSON; a message it can't take answers {"error": "..."}. */

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <string>
#include <vector>

#include <map>
#include <memory>
#include <set>

#include <emscripten/emscripten.h>
#include <emscripten/html5_webgl.h>
#include <miniz.h>
#include <nlohmann/json.hpp>

#include "anim/animation.hh"
#include "anim/deform.hh"
#include "anim/edit_frame_zero.hh"
#include "anim/frame_by_frame.hh"
#include "assets/brushes.hh"
#include "anim/onion.hh"
#include "data/annotations.hh"
#include "data/camera.hh"
#include "data/camera_canvas.hh"
#include "data/document.hh"
#include "data/raster.hh"
#include "data/raster_mask.hh"
#include "data/layer_mirror.hh"
#include "data/stroke_cut.hh"
#include "data/ink_stroke.hh"
#include "data/vector.hh"
#include "data/view_settings.hh"
#include "gpu/camera_image.hh"
#include "gpu/gl.hh"
#include "gpu/line_art_trim.hh"
#include "gpu/onion_pictures.hh"
#include "gpu/scene_renderer.hh"
#include "gpu/traced_stroke.hh"
#include "io/oanim_file.hh"
#include "media/media.hh"
#include "io/oanim_json.hh"
#include "io/stroke_json.hh"
#include "io/svg_export.hh"
#include "io/vector_export.hh"
#include "web/ipad_live.hh"

namespace oanim {
namespace {

using json = nlohmann::ordered_json;

struct Engine {
  StrokeSetup setup;
  VectorDrawing drawing;
  /* The iPad's stroke: the context it is drawn in, and the stroke. */
  bool context = false;
  Transform2D to_canvas;
  /* Follow Guides, as the PC has it or as switched here since, and the guides (canvas pixels). */
  bool follow_guides = false;
  /* The layer is a raster one; its brush takes paint away (as the PC has it, or switched here since); and the raster
   * selection its strokes stay in, `selection_wanted` the one the context names. */
  bool raster = false, raster_erase = false;
  std::optional<bool> erase_owned;
  RasterMaskPtr selection;
  uint64_t selection_serial = 0, selection_wanted = 0;
  /* The stroke being drawn on a raster layer of the view, and how many of its samples are painted. */
  RasterStroke live_raster;
  size_t live_raster_samples = 0;
  std::optional<bool> follow_owned;
  std::vector<DrawingGuide> guides;
  uint64_t layer = 0;
  int shapes = 0;
  IpadLive live;
  /* Pictures the page has been sent, by id (the engine's own: the page keeps them apart from Open Animate's). */
  std::set<uint64_t> images_sent;
  /* Brushes it has been sent, by name, with the hash of each; and those the context's lines are stamped with. */
  std::map<std::string, std::pair<std::string, Brush>> brushes;
  std::vector<std::pair<std::string, std::string>> brushes_used;
  /* What an eraser's stroke cuts (ipad_engine_scene): the drawings, the stroke's own layer's first, and the layers
   * around them. */
  std::unique_ptr<Document> scene;
  uint64_t scene_active = 0;
  std::vector<uint64_t> scene_layers;
  /* Those and, with Mirror X, their other sides: every layer it may change. */
  std::vector<uint64_t> scene_reached;
  VectorSceneCache scene_cache;
  /* The renderer on the page's WebGL2 context, and the document it shows. */
  EMSCRIPTEN_WEBGL_CONTEXT_HANDLE gl = 0;
  std::unique_ptr<SceneRenderer> renderer;
  /* The view as sent a layer at a time ("view" with a "tree"): the document without its layers, and raster tiles by
   * entry. Its layers are the view's own, read once each (a layer sent again is read again, the rest kept). */
  json view_shell;
  std::map<std::string, std::string> view_raster;
  std::unique_ptr<Document> view;
  /* Layers read from a view sent in parts, waiting for the rest its tree names (each part brings some). */
  std::map<uint64_t, Layer> view_pending;
  /* Grains it has been sent: their hashes by name. */
  std::map<std::string, std::string> grains;
  /* A stroke drawn by the renderer as it goes (the PC's draw_live_brushed): its line rendered alone by a renderer of
   * its own and laid over the view's picture, kept (main_*) while nothing else changed (view_gen counts changes). */
  std::unique_ptr<SceneRenderer> live_renderer;
  unsigned int main_texture = 0, main_framebuffer = 0;
  int main_w = 0, main_h = 0;
  /* The camera's pixels with the live line laid on, shown through camera_image's filter as one picture. */
  unsigned int laid_texture = 0, laid_framebuffer = 0;
  int laid_w = 0, laid_h = 0;
  std::string main_key;
  /* With camera detail, the kept picture is the camera canvas (the PC's viewport_canvas_plan: the camera frame and a
   * quarter round it at the view's level), refiltered for each new view while zooming and panning: what it was
   * rendered with (`main_content`, the key without its size and place) and its plan. */
  std::string main_content;
  CanvasPlan main_plan;
  uint64_t view_gen = 0;
  /* The faded onion skins of the view's layers `ghost_layers` (gpu/onion_pictures.hh), under the drawing. */
  std::unique_ptr<OnionPictures> onion;
  std::vector<uint64_t> ghost_layers;
  /* Where the last render was seen from (kept after it unless the view moves: a pan keeps nothing each frame). */
  Transform2D render_to_pixels;
  bool rendered = false;
  unsigned int lay_program = 0, lay_vertices = 0;
  /* An eraser's cut shown as it goes: the view's drawings it took the place of, by layer, to put back, and how many of
   * the stroke's samples it was cut with. */
  std::map<uint64_t, VectorDrawing> live_cut_kept;
  size_t live_cut_samples = 0;
  /* Strokes lifted here and shown finished until the PC's layers have them: the iPad owns them meanwhile. Whenever the
   * PC sends a layer before it has them (it was a stroke or more behind), they go on it again; one it refuses goes.
   * `view_base` and `scene_base`: the drawings as the PC last sent them, by layer, under the strokes. */
  /* What a layer's strokes change: its drawing, or a raster layer's pixels. */
  struct Artwork {
    VectorDrawing drawing;
    RasterImage raster;
    /* A frame-by-frame layer's drawings and timing: one drawn where there is none makes one. */
    std::vector<FrameDrawing> frame_drawings;
    int frame_next_id = 1;
    float frame_value = 0.0f;
    Channel<float> frame_keys;
    int frame_loaded = 0;
    std::shared_ptr<const FrameTiming> frame_group;
  };
  struct ShownStroke {
    std::string id;
    DrawMode mode = DrawMode::Freehand;
    StrokeSetup setup;
    /* Finished. */
    InkStroke ink;
    /* A line's layer, or the layers an eraser cut, then with Mirror X their other sides (`direct` of them the
     * stroke's own). */
    std::vector<uint64_t> layers;
    size_t direct = 1;
    /* The eraser's scene as the PC last sent it has it already. */
    bool in_scene = false;
    /* An undo or redo done here (its id the page's for it): these drawings put in its layers, in place of a stroke. */
    std::map<uint64_t, Artwork> put;
    /* The frame it was drawn on: on another it isn't shown (the PC's layers bring it). */
    int frame = 0;
    /* On a raster layer: painted, or taking paint away, in the selection there was. */
    bool raster = false, erase = false;
    RasterMaskPtr selection;
  };
  std::vector<ShownStroke> shown;
  /* The strokes lifted here, for Undo and Redo here: each one's layers' drawings before it and after, by the page's id
   * for it (the last STEPS_KEPT). */
  struct KeptStep {
    /* The frame it was drawn on. */
    int frame = 0;
    std::string id;
    std::map<uint64_t, Artwork> before, after;
  };
  std::vector<KeptStep> steps;
  std::map<uint64_t, Artwork> view_base, scene_base;
  /* The Fill Pen's paint shown as it goes, already joined to the fills: its layers without it, and how many of the
   * stroke's samples it has. */
  std::map<uint64_t, Artwork> live_fill_kept;
  size_t live_fill_samples = 0;
  /* Layers a view brought since its last whole one, to put shown strokes on again. */
  std::set<uint64_t> view_fresh;
  /* The setup as the PC sent it, and the header's values changed here it hasn't answered yet (by item id): the setup
   * strokes take is the PC's with them (stroke_setup_header_set). */
  StrokeSetup pc_setup;
  std::map<std::string, float> owned;
};

/* Whether the engine has every brush the context's lines use, as each now is. */
bool brushes_here(const Engine &e)
{
  for (const auto &[name, hash] : e.brushes_used) {
    if (hash == "round") {
      continue;
    }
    const auto it = e.brushes.find(name);
    if (hash.empty() || it == e.brushes.end() || it->second.first != hash) {
      return false;
    }
  }
  return true;
}

/* The papers a message names ("grains": [{"name", "hash"}]) that the engine hasn't been sent as they now are: names. */
json grains_wanted(const Engine &e, const json &m)
{
  json want = json::array();
  for (const json &g : m.value("grains", json::array())) {
    const std::string name = g.value("name", ""), hash = g.value("hash", "");
    const auto it = e.grains.find(name);
    if (!name.empty() && (it == e.grains.end() || it->second != hash)) {
      want.push_back(name);
    }
  }
  return want;
}

json brushes_wanted(const Engine &e)
{
  json want = json::array();
  for (const auto &[name, hash] : e.brushes_used) {
    const auto it = e.brushes.find(name);
    if (hash != "round" && !hash.empty() && (it == e.brushes.end() || it->second.first != hash)) {
      want.push_back(hash);
    }
  }
  return want;
}

/* The brushes a view's lines are stamped with ("brushes": [{"name", "hash"}]) that the engine hasn't, as each now is. */
json view_brushes_wanted(const Engine &e, const json &m)
{
  json want = json::array();
  const auto it = m.find("brushes");
  if (it == m.end() || !it->is_array()) {
    return want;
  }
  for (const json &b : *it) {
    if (!b.is_object()) {
      continue;
    }
    const std::string name = b.value("name", ""), hash = b.value("hash", "");
    const auto kept = e.brushes.find(name);
    if (hash != "round" && !hash.empty() && (kept == e.brushes.end() || kept->second.first != hash)) {
      want.push_back(hash);
    }
  }
  return want;
}

Engine &engine()
{
  static Engine e;
  return e;
}

/* The stroke's samples into `ink`, begun with the setup's pen at `pixel`, as draw.stroke feeds them. */
void ink_fill(InkStroke &ink, const json &m)
{
  const StrokeSetup &setup = engine().setup;
  const float pixel = m.value("pixel", setup.document_pixel);
  InkSettings settings = setup.ink;
  settings.touch = m.value("touch", false);
  ink.begin(settings, {pixel, stroke_setup_half_width(setup, pixel, setup.mode), setup.document_pixel});
  const json samples = m.value("samples", json::array());
  for (const json &s : samples) {
    if (!s.is_array() || s.empty()) {
      continue;
    }
    if (s[0].is_string()) {
      if (s[0].get<std::string>() == "hold" && s.size() > 1 && s[1].is_number()) {
        ink.hold(s[1].get<double>());
      }
      continue;
    }
    if (s.size() < 4) {
      continue;
    }
    InkSample sample;
    sample.pos = {s[0].get<float>(), s[1].get<float>()};
    sample.pressure = s[2].get<float>();
    sample.time = s[3].get<double>();
    if (s.size() >= 6) {
      sample.tilt = {s[4].get<float>(), s[5].get<float>()};
    }
    if (std::isfinite(sample.pos.x) && std::isfinite(sample.pos.y)) {
      ink.add(sample);
    }
  }
}

std::vector<uint8_t> base64_decode(const std::string &text)
{
  static const std::string chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::vector<uint8_t> out;
  out.reserve(text.size() * 3 / 4);
  uint32_t bits = 0;
  int count = 0;
  for (const char c : text) {
    const size_t v = chars.find(c);
    if (v == std::string::npos) {
      continue;
    }
    bits = (bits << 6) | uint32_t(v);
    count += 6;
    if (count >= 8) {
      count -= 8;
      out.push_back(uint8_t((bits >> count) & 0xff));
    }
  }
  return out;
}

std::vector<IpadSample> samples_of(const json &m)
{
  std::vector<IpadSample> out;
  const auto it = m.find("s");
  if (it == m.end() || !it->is_array()) {
    return out;
  }
  for (const json &r : *it) {
    if (!r.is_array() || r.size() < 6) {
      continue;
    }
    bool numbers = true;
    for (size_t i = 0; i < 6; i++) {
      numbers = numbers && r[i].is_number();
    }
    if (!numbers) {
      continue;
    }
    /* As the PC reads them (oanim.ipad's _samples, then ipad_stroke_add): floats, the time a double. */
    out.push_back({r[0].get<float>(), r[1].get<float>(), r[2].get<float>(), r[3].get<float>(), r[4].get<float>(),
                   r[5].get<double>()});
  }
  return out;
}

/* The live message as an answer, or {} when there is none. */
json live_answer(const std::string &text, size_t count)
{
  if (text.empty()) {
    return json::object();
  }
  json j = json::parse(text, nullptr, false);
  if (j.is_object()) {
    j["n"] = count;
  }
  return j;
}

/* A "view" sent a layer at a time (ipad_engine_view_message): the layers it brings read, those it doesn't taken from
 * the document shown, put together as its tree nests them and settled as a file's are once read, then worked out at its
 * frame. False when it can't be read; the layers its tree names that it has neither been sent nor has go in r_missing,
 * and those it brought wait for them (the document shown is left as it was). */
static void view_layers_take(std::vector<Layer> &list, std::map<uint64_t, Layer> &r_pool)
{
  for (Layer &layer : list) {
    std::vector<Layer> children = std::move(layer.children);
    layer.children.clear();
    view_layers_take(children, r_pool);
    const uint64_t id = layer.id;
    r_pool.insert_or_assign(id, std::move(layer));
  }
}

static void view_layer_ids(const std::vector<Layer> &list, std::set<uint64_t> &r_ids)
{
  for (const Layer &layer : list) {
    r_ids.insert(layer.id);
    view_layer_ids(layer.children, r_ids);
  }
}

/* A raster layer just read: the tile bytes it no longer names let go (the PC sends a raster layer with the tiles its
 * view needs, and takes the engine to keep only those: ipad_link.cc's raster_view_tiles). */
static void view_raster_trim(const Layer &layer)
{
  if (!layer.is_raster()) {
    return;
  }
  Engine &e = engine();
  const std::string prefix = "raster/" + std::to_string(layer.id) + "/";
  for (auto it = e.view_raster.lower_bound(prefix);
       it != e.view_raster.end() && it->first.compare(0, prefix.size(), prefix) == 0;)
  {
    const std::string tile = it->first.substr(prefix.size());
    const size_t cut = tile.find('_');
    const bool named = cut != std::string::npos &&
                       layer.raster.tiles.count(raster_tile_key(std::atoi(tile.c_str()), std::atoi(tile.c_str() + cut + 1)));
    it = named ? std::next(it) : e.view_raster.erase(it);
  }
}

/* The bytes oa_blob was given: the next view's layers (CBOR), as its "blob" lists them. */
static std::string g_blob;

/* How long the last view took to read, in its parts (milliseconds): its layers, the document put together, worked out. */
static double g_view_ms[3];

static bool view_parts_take(const json &m, json &r_missing)
{
  Engine &e = engine();
  g_view_ms[0] = g_view_ms[1] = g_view_ms[2] = 0.0;
  double clock = emscripten_get_now();
  const json &tree = m["tree"];
  if (!tree.is_array()) {
    r_missing = "a tree of layers";
    return false;
  }
  if (const auto it = m.find("raster"); it != m.end() && it->is_object()) {
    for (const auto &[entry, bytes] : it->items()) {
      if (bytes.is_string()) {
        const std::vector<uint8_t> raw = base64_decode(bytes.get<std::string>());
        e.view_raster[entry] = std::string(raw.begin(), raw.end());
      }
    }
  }
  /* The layers sent, read (each without its children), with those earlier parts brought. */
  std::map<uint64_t, Layer> &fresh = e.view_pending;
  if (const auto it = m.find("blob"); it != m.end() && it->is_array()) {
    std::string blob = std::move(g_blob);
    g_blob.clear();
    size_t at = 0;
    for (const json &entry : *it) {
      if (!entry.is_array() || entry.size() != 2 || !entry[0].is_number_unsigned() || !entry[1].is_number_unsigned() ||
          entry[1].get<uint64_t>() > blob.size() - at)
      {
        r_missing = "the layers' bytes";
        return false;
      }
      const size_t size = entry[1].get<size_t>();
      const json j = json::from_cbor(blob.begin() + at, blob.begin() + at + size, true, false);
      at += size;
      Layer layer;
      if (!oanim_layer_from_json_value(j, layer, &e.view_raster)) {
        r_missing = "layer " + std::to_string(entry[0].get<uint64_t>());
        return false;
      }
      view_raster_trim(layer);
      layer_touch(layer);
      fresh.insert_or_assign(entry[0].get<uint64_t>(), std::move(layer));
    }
  }
  if (const auto it = m.find("layers"); it != m.end() && it->is_object()) {
    for (const auto &[key, text] : it->items()) {
      Layer layer;
      if (!oanim_layer_from_json_value(text, layer, &e.view_raster)) {
        r_missing = "layer " + key;
        return false;
      }
      view_raster_trim(layer);
      /* New to the renderer: what it kept of the layer before is out of date. */
      layer_touch(layer);
      fresh.insert_or_assign(std::strtoull(key.c_str(), nullptr, 10), std::move(layer));
    }
  }
  g_view_ms[0] = emscripten_get_now() - clock;
  clock = emscripten_get_now();
  std::set<uint64_t> have;
  if (e.view) {
    view_layer_ids(e.view->layers, have);
  }
  const auto ids = [&](auto &&self, const json &list, int depth) -> bool {
    if (!list.is_array() || depth > 64) {
      return false;
    }
    for (const json &item : list) {
      if (!item.is_array() || item.empty() || !item[0].is_number_unsigned()) {
        return false;
      }
      const uint64_t id = item[0].get<uint64_t>();
      if (!fresh.count(id) && !have.count(id)) {
        r_missing.push_back(id);
      }
      if (item.size() > 1 && !self(self, item[1], depth + 1)) {
        return false;
      }
    }
    return true;
  };
  if (!ids(ids, tree, 0)) {
    r_missing = "a tree of layers";
    return false;
  }
  if (const auto it = m.find("shell"); it != m.end() && it->is_object()) {
    e.view_shell = *it;
  }
  /* More parts to come: their layers would be the document shown's meanwhile (another document's, perhaps). */
  if (!r_missing.empty() || m.value("more", false)) {
    return true;
  }
  const int frame = m.value("frame", 0);
  if (!m.contains("shell") && fresh.empty() && !m.contains("raster") && e.view) {
    /* The same layers in the same tree: only the frame, worked out again there. */
    std::string tree_now;
    const auto shape = [&](auto &&self, const std::vector<Layer> &list) -> void {
      for (const Layer &layer : list) {
        tree_now += "[" + std::to_string(layer.id);
        if (layer.is_group()) {
          tree_now += ",[";
          self(self, layer.children);
          tree_now += "]";
        }
        tree_now += "]";
      }
    };
    shape(shape, e.view->layers);
    std::string tree_sent;
    const auto sent = [&](auto &&self, const json &list) -> void {
      for (const json &item : list) {
        tree_sent += "[" + std::to_string(item[0].get<uint64_t>());
        if (item.size() > 1) {
          tree_sent += ",[";
          self(self, item[1]);
          tree_sent += "]";
        }
        tree_sent += "]";
      }
    };
    sent(sent, tree);
    if (tree_now == tree_sent) {
      if (e.view->frame_current != frame) {
        e.view->frame_current = frame;
        animation_sync(*e.view);
      }
      return true;
    }
  }
  if (!e.view_shell.is_object() || !e.view_shell.contains("document")) {
    r_missing = "the document";
    return false;
  }
  /* Every layer there is, by id: those kept from the document shown, those sent over them. */
  std::map<uint64_t, Layer> pool;
  if (e.view) {
    view_layers_take(e.view->layers, pool);
    e.view->layers.clear();
  }
  for (auto &[id, layer] : fresh) {
    /* Strokes shown on the layer that the PC hasn't had yet go on it again once it is built (shown_view_take). An
     * eraser's cut shown on it is made again from it. */
    e.view_fresh.insert(id);
    if (e.live_cut_kept.erase(id)) {
      e.live_cut_samples = 0;
    }
    pool.insert_or_assign(id, std::move(layer));
  }
  fresh.clear();
  const auto build = [&](auto &&self, const json &list) -> std::vector<Layer> {
    std::vector<Layer> out;
    for (const json &item : list) {
      auto it = pool.find(item[0].get<uint64_t>());
      if (it == pool.end()) {
        /* Named twice: once. */
        continue;
      }
      Layer layer = std::move(it->second);
      pool.erase(it);
      if (item.size() > 1) {
        layer.children = self(self, item[1]);
      }
      out.push_back(std::move(layer));
    }
    return out;
  };
  std::vector<Layer> layers = build(build, tree);
  json shell = e.view_shell;
  shell["document"]["frame_current"] = frame;
  auto doc = std::make_unique<Document>();
  std::string error;
  if (!oanim_document_from_shell(shell.dump(), std::move(layers), *doc, &error)) {
    e.view.reset();
    r_missing = error;
    return false;
  }
  g_view_ms[1] = emscripten_get_now() - clock;
  clock = emscripten_get_now();
  animation_sync(*doc);
  g_view_ms[2] = emscripten_get_now() - clock;
  e.view = std::move(doc);
  return true;
}

Layer *view_layer(Engine &e, uint64_t id)
{
  return e.view ? layer_find(*e.view, id) : nullptr;
}

/* While one is on, `doc` has its artwork as Edit Frame 0 and Edit Drawing work on it, on another frame than 0; nothing
 * on frame 0. (Whether the PC is in one isn't in the document sent: it refuses the stroke where it isn't.) */
class ArtworkEdit {
 public:
  explicit ArtworkEdit(Document &doc)
      : doc_(doc), zero_(doc.edit_frame_zero), mode_layer_(doc.edit_mode_layer), off_(doc.frame_current != 0)
  {
    if (off_) {
      doc.edit_frame_zero = true;
      doc.edit_mode_layer = doc.active_layer;
      edit_.begin(doc);
    }
  }
  ~ArtworkEdit()
  {
    if (off_) {
      edit_.cancel();
      doc_.edit_frame_zero = zero_;
      doc_.edit_mode_layer = mode_layer_;
    }
  }
  ArtworkEdit(const ArtworkEdit &) = delete;
  ArtworkEdit &operator=(const ArtworkEdit &) = delete;
  bool off_frame_zero() const
  {
    return off_;
  }
  /* False, and the document as it was, where a deform shows no place at rest. */
  bool finish()
  {
    return edit_.finish();
  }

 private:
  Document &doc_;
  const bool zero_;
  const uint64_t mode_layer_;
  const bool off_;
  FrameZeroEdit edit_;
};

/* An eraser's stroke, finished, as it cuts: the Fill Eraser's smoothed (stroke_cut in ops/draw_ops.cc). */
InkStroke cut_ink(const InkStroke &ink, const StrokeSetup &setup, DrawMode mode)
{
  return mode == DrawMode::FillEraser ? eraser_smoothed(ink, stroke_setup_erase(setup, mode)) : ink;
}

/* The scene as the eraser's stroke so far leaves it, in `r_doc`: cut from the drawings as they were, as Open Animate
 * cuts the stroke so far (draw_stroke_cut_so_far), with new revisions for what the cut changed and the frame worked out
 * again (ipad_stroke_cut_canvas). False when it cut nothing. */
bool scene_cut(Engine &e, Document &r_doc)
{
  r_doc = *e.scene;
  InkStroke ink = e.live.ink;
  ink.finish();
  ink = cut_ink(ink, e.setup, e.live.mode);
  ArtworkEdit edit(r_doc);
  bool cut = stroke_cut_layers(r_doc, e.scene_layers, ink, stroke_setup_erase(e.setup, e.live.mode),
                               e.setup.erase_selected, {});
  cut = edit.finish() && cut;
  for (const uint64_t id : e.scene_reached) {
    shown_layer_settle(r_doc, *layer_find(r_doc, id));
  }
  if (r_doc.evaluated_frame == r_doc.frame_current) {
    animation_sync(r_doc);
  }
  return cut;
}

/* The view's drawings an eraser's cut stood in for, put back. */
void live_cut_put_back(Engine &e)
{
  for (auto &[id, drawing] : e.live_cut_kept) {
    if (Layer *l = view_layer(e, id)) {
      l->drawing = std::move(drawing);
      layer_touch(*l);
    }
  }
  if (!e.live_cut_kept.empty()) {
    e.view_gen++;
  }
  e.live_cut_kept.clear();
  e.live_cut_samples = 0;
}

/* The view shows the eraser's cut as far as it has come (worked out again only when samples came since), as the PC's
 * viewport shows a cut copy while dragging. */
void live_cut_show(Engine &e)
{
  const size_t samples = e.live.ink.inputs().size();
  if (!e.scene || e.live.ink.empty() || samples == e.live_cut_samples) {
    return;
  }
  Document doc;
  scene_cut(e, doc);
  for (const uint64_t id : e.scene_reached) {
    Layer *l = view_layer(e, id);
    const Layer *cut = layer_find(doc, id);
    if (!l || !cut) {
      continue;
    }
    if (!e.live_cut_kept.count(id)) {
      e.live_cut_kept.emplace(id, l->drawing);
    }
    l->drawing = cut->drawing;
    layer_touch(*l);
  }
  e.live_cut_samples = samples;
  e.view_gen++;
}

using ShownStroke = Engine::ShownStroke;

Engine::Artwork artwork_of(const Layer &l)
{
  return {l.drawing,    l.raster,      l.frame_drawings, l.frame_next_id,
          l.frame_value, l.frame_keys, l.frame_loaded,   l.frame_group};
}

void artwork_put(Layer &l, const Engine::Artwork &a)
{
  l.drawing = a.drawing;
  l.raster = a.raster;
  l.frame_drawings = a.frame_drawings;
  l.frame_next_id = a.frame_next_id;
  l.frame_value = a.frame_value;
  l.frame_keys = a.frame_keys;
  l.frame_loaded = a.frame_loaded;
  l.frame_group = a.frame_group;
  layer_touch(l);
}

/* Whether `s` touches layer `id`. */
bool shown_touches(const ShownStroke &s, uint64_t id)
{
  return std::find(s.layers.begin(), s.layers.end(), id) != s.layers.end();
}

/* `s` on `doc`'s drawings (of the layers in `only`, or all it touches), as the PC will make it: a line on the setup
 * frame as the "line" message makes one, or an eraser's cut (each drawing cut on its own, as stroke_cut_drawings does),
 * new points then following their neighbours on the setup frame as animation_record does there. False when it changed
 * nothing. */
bool shown_apply(const ShownStroke &s, Document &doc, const std::set<uint64_t> *only)
{
  if (!s.put.empty()) {
    /* An undo or redo: the drawings it puts back. */
    bool changed = false;
    for (const auto &[id, artwork] : s.put) {
      Layer *l = layer_find(doc, id);
      if (l && (!only || only->count(id))) {
        artwork_put(*l, artwork);
        changed = true;
      }
    }
    return changed;
  }
  if (s.layers.empty() || !layer_find(doc, s.layers.front()) || doc.frame_current != s.frame) {
    return false;
  }
  const auto cuts = [&](uint64_t id) { return !only || only->count(id) > 0; };
  if (s.raster) {
    Layer *layer = layer_find(doc, s.layers.front());
    if (!layer->is_raster() || !cuts(layer->id)) {
      return false;
    }
    doc.raster_selection = s.selection;
    RasterStroke stroke;
    raster_stroke_start(stroke, doc, *layer, s.setup.style.brush, s.erase, s.setup.line_art.on, true);
    const bool painted = raster_stroke_paint(stroke, s.setup.style, s.ink, s.setup.pressure_curve, true, *layer);
    raster_stroke_end(stroke, *layer);
    layer_touch(*layer);
    return painted;
  }
  /* On another frame than 0, drawn as Edit Frame 0 and Edit Drawing draw (anim/edit_frame_zero.hh). */
  /* (Copied only for what is mirrored after it.) */
  const Layer *drawn_on = layer_find(doc, s.layers.front());
  const Layer before = drawn_on->mirror_x ? *drawn_on : Layer();
  ArtworkEdit edit(doc);
  if (draw_mode_cuts(s.mode)) {
    const std::vector<uint64_t> direct(s.layers.begin(), s.layers.begin() + std::min(s.direct, s.layers.size()));
    if (!stroke_cut_layers(doc, direct, cut_ink(s.ink, s.setup, s.mode), stroke_setup_erase(s.setup, s.mode), s.setup.erase_selected, {}, only)) {
      return false;
    }
  }
  else {
    Layer *layer = layer_find(doc, s.layers.front());
    if (!layer->has_drawing() || !cuts(layer->id)) {
      return false;
    }
    if (s.mode == DrawMode::FillPen) {
      /* (Its image on the other side is painted with it.) */
      if (s.ink.empty() ||
          !stroke_fill_paint(doc, *layer, traced_fill_area(s.setup.style, s.ink, true, s.setup.pressure_curve),
                             s.setup.style, s.ink.view().pixel, s.ink.settings().fidelity, s.ink.points().front().pos,
                             s.setup.join_fills))
      {
        return false;
      }
    }
    else {
      VectorDrawing drawing = layer->drawing;
      bool closed = false;
      if (!traced_line_add(drawing, s.setup.style, s.ink, s.setup.options, s.setup.pressure_curve, &closed)) {
        return false;
      }
      line_art_trim_added(doc, *layer, drawing, s.setup.line_art);
      if (edit.off_frame_zero()) {
        layer->drawing = std::move(drawing);
        if (!edit.finish()) {
          return false;
        }
        layer = layer_find(doc, s.layers.front());
        if (layer && layer->mirror_x) {
          layer_mirror_new_geometry(doc, layer->id, before, edits_go_into_setup(doc));
        }
      }
      else if (layer->mirror_x) {
        /* Its image, made as the PC makes it when the stroke is done. */
        layer->drawing = std::move(drawing);
        layer_mirror_new_geometry(doc, layer->id, before, edits_go_into_setup(doc));
      }
      else {
        layer->drawing = std::move(drawing);
      }
    }
  }
  if (!edit.finish()) {
    return false;
  }
  for (const uint64_t id : s.layers) {
    Layer *l = layer_find(doc, id);
    if (!l || !l->has_drawing() || !cuts(id)) {
      continue;
    }
    shown_layer_settle(doc, *l);
  }
  return true;
}

/* The drawings of `ids` in `doc` as the PC last sent them (`base`), with the strokes shown since that it hasn't had put
 * on again (`scene`: those the scene doesn't have); a layer no stroke is shown on any more is let go of. */
void shown_redo(Engine &e, Document *doc, std::map<uint64_t, Engine::Artwork> &base, std::set<uint64_t> ids,
                bool scene)
{
  /* A line and its image on the other side (Mirror X) are put on together. */
  for (bool more = true; more;) {
    more = false;
    for (const ShownStroke &s : e.shown) {
      if (draw_mode_cuts(s.mode) || !s.put.empty() ||
          std::none_of(s.layers.begin(), s.layers.end(), [&](uint64_t id) { return ids.count(id) > 0; }))
      {
        continue;
      }
      for (const uint64_t id : s.layers) {
        more = ids.insert(id).second || more;
      }
    }
  }
  std::set<uint64_t> redo;
  for (const uint64_t id : ids) {
    const auto it = base.find(id);
    if (it == base.end()) {
      continue;
    }
    Layer *l = doc ? layer_find(*doc, id) : nullptr;
    if (l) {
      artwork_put(*l, it->second);
    }
    bool used = false;
    for (const ShownStroke &s : e.shown) {
      used = used || ((!scene || !s.in_scene) && shown_touches(s, id));
    }
    if (!used) {
      base.erase(it);
    }
    else if (l) {
      redo.insert(id);
    }
  }
  if (redo.empty()) {
    return;
  }
  for (const ShownStroke &s : e.shown) {
    if (!scene || !s.in_scene) {
      shown_apply(s, *doc, &redo);
    }
  }
}

/* `s` put on the view and the eraser's scene, and shown on them until the PC's layers have it, the drawings as the PC
 * sent them under it kept for putting it on again. False when it changed nothing. */
bool shown_put(Engine &e, ShownStroke s)
{
  std::map<uint64_t, Engine::Artwork> view_was, scene_was;
  for (const uint64_t layer : s.layers) {
    if (const Layer *l = view_layer(e, layer); l && !e.view_base.count(layer)) {
      view_was.emplace(layer, artwork_of(*l));
    }
    if (const Layer *l = e.scene ? layer_find(*e.scene, layer) : nullptr; l && !e.scene_base.count(layer)) {
      scene_was.emplace(layer, artwork_of(*l));
    }
  }
  if (!shown_apply(s, *e.view, nullptr)) {
    return false;
  }
  if (e.scene) {
    shown_apply(s, *e.scene, nullptr);
  }
  e.view_base.merge(view_was);
  e.scene_base.merge(scene_was);
  e.shown.push_back(std::move(s));
  e.view_gen++;
  return true;
}

/* How many strokes lifted here Undo and Redo here can take (the PC keeps 64 steps). */
constexpr size_t STEPS_KEPT = 64;

/* The stroke being drawn painted on the view's raster layer as far as it has come (`lifted`: all of it, as it ends);
 * nothing when no samples came since. */
void live_raster_paint(Engine &e, bool lifted)
{
  Layer *layer = view_layer(e, e.live.layer);
  const size_t samples = e.live.ink.inputs().size();
  if (!layer || !layer->is_raster() || e.live.ink.empty() || (!lifted && samples == e.live_raster_samples)) {
    return;
  }
  if (!e.live_raster.active) {
    e.view->raster_selection = e.selection;
    raster_stroke_start(e.live_raster, *e.view, *layer, e.setup.style.brush, e.live.raster_erase, e.setup.line_art.on,
                        true);
  }
  if (raster_stroke_paint(e.live_raster, e.setup.style, e.live.ink, e.setup.pressure_curve, lifted, *layer)) {
    layer_touch(*layer);
    e.view_gen++;
  }
  e.live_raster_samples = samples;
}

/* The view's raster layer as it was before the stroke being drawn. */
void live_raster_put_back(Engine &e)
{
  Layer *layer = view_layer(e, e.live.layer);
  if (e.live_raster.active && layer && layer->is_raster()) {
    layer->raster = e.live_raster.before;
    layer_touch(*layer);
    e.view_gen++;
  }
  e.live_raster = {};
  e.live_raster_samples = 0;
}

/* A stroke on a raster layer lifted (`id`, the page's): what is painted stays, as shown_add keeps a line. */
void shown_add_raster(Engine &e, const std::string &id)
{
  live_raster_paint(e, true);
  Layer *layer = e.view ? view_layer(e, e.live.layer) : nullptr;
  if (!e.live_raster.active || !layer || !layer->is_raster()) {
    e.live_raster = {};
    e.live_raster_samples = 0;
    return;
  }
  Engine::Artwork before = artwork_of(*layer);
  before.raster = e.live_raster.before;
  const bool changed = layer->raster.tiles != e.live_raster.before.tiles;
  raster_stroke_end(e.live_raster, *layer);
  e.live_raster = {};
  e.live_raster_samples = 0;
  if (!changed) {
    return;
  }
  ShownStroke s;
  s.id = id;
  s.frame = e.view->frame_current;
  s.setup = e.setup;
  s.ink = e.live.ink;
  s.layers = {layer->id};
  s.raster = true;
  s.erase = e.live.raster_erase;
  s.selection = e.view->raster_selection;
  e.view_base.emplace(layer->id, before);
  e.shown.push_back(std::move(s));
  e.view_gen++;
  Engine::KeptStep step;
  step.id = id;
  step.frame = e.view->frame_current;
  step.before.emplace(layer->id, before);
  step.after.emplace(layer->id, artwork_of(*layer));
  e.steps.push_back(std::move(step));
  if (e.steps.size() > STEPS_KEPT) {
    e.steps.erase(e.steps.begin());
  }
}

/* The layers a line or paint on `layer` goes on: with its other side (Mirror X), and the frame-by-frame group a new drawing
 * is made in. */
std::vector<uint64_t> stroke_layers(const Engine &e, uint64_t layer)
{
  std::vector<uint64_t> out = stroke_cut_reached(*e.view, {layer});
  if (const Layer *owner = frames_owner(*e.view, layer); owner && std::find(out.begin(), out.end(), owner->id) == out.end()) {
    out.push_back(owner->id);
  }
  return out;
}

/* The view's drawings the Fill Pen's paint stood in, put back. */
void live_fill_put_back(Engine &e)
{
  for (const auto &[id, artwork] : e.live_fill_kept) {
    if (Layer *l = view_layer(e, id)) {
      artwork_put(*l, artwork);
      e.view_gen++;
    }
  }
  e.live_fill_kept.clear();
  e.live_fill_samples = 0;
}

/* The view shows the Fill Pen's paint as far as it has come, as if the pen lifted now, as the PC's viewport shows it
 * (draw_fill_shown_update); worked out again only when samples came since. */
void live_fill_show(Engine &e)
{
  const size_t samples = e.live.ink.inputs().size();
  if (e.live.ink.empty() || samples == e.live_fill_samples || !view_layer(e, e.live.layer)) {
    return;
  }
  live_fill_put_back(e);
  ShownStroke s;
  s.frame = e.view->frame_current;
  s.mode = e.live.mode;
  s.setup = e.setup;
  s.ink = e.live.ink;
  s.ink.finish();
  s.layers = stroke_layers(e, e.live.layer);
  for (const uint64_t id : s.layers) {
    if (const Layer *l = view_layer(e, id)) {
      e.live_fill_kept.emplace(id, artwork_of(*l));
    }
  }
  if (shown_apply(s, *e.view, nullptr)) {
    e.view_gen++;
  }
  else {
    live_fill_put_back(e);
  }
  e.live_fill_samples = samples;
}

/* The stroke just lifted (`id`, the page's) shown finished in the view and the eraser's scene, as the PC will make it,
 * until the PC's layers have it. Only with a view (the renderer's): a line on the setup frame, or an eraser's cut. */
void shown_add(Engine &e, const std::string &id)
{
  if (e.live.raster) {
    shown_add_raster(e, id);
    return;
  }
  if (draw_mode_cuts(e.live.mode)) {
    live_cut_put_back(e);
  }
  live_fill_put_back(e);
  if (!e.view || e.live.ink.empty()) {
    return;
  }
  ShownStroke s;
  s.id = id;
  s.frame = e.view->frame_current;
  s.mode = e.live.mode;
  s.setup = e.setup;
  s.ink = e.live.ink;
  s.ink.finish();
  if (draw_mode_cuts(s.mode)) {
    if (!e.scene) {
      return;
    }
    s.layers = e.scene_reached;
    s.direct = e.scene_layers.size();
  }
  else if (draw_mode_brushed(s.mode) && view_layer(e, e.live.layer)) {
    s.layers = stroke_layers(e, e.live.layer);
  }
  else {
    return;
  }
  /* Its layers' drawings before it, for Undo here (the stroke shown and drawings put by undos before it in them). */
  Engine::KeptStep step;
  step.id = id;
  step.frame = e.view->frame_current;
  for (const uint64_t layer : s.layers) {
    if (const Layer *l = view_layer(e, layer); l) {
      step.before.emplace(layer, artwork_of(*l));
    }
  }
  if (!shown_put(e, std::move(s))) {
    return;
  }
  for (const auto &item : step.before) {
    step.after.emplace(item.first, artwork_of(*view_layer(e, item.first)));
  }
  e.steps.push_back(std::move(step));
  if (e.steps.size() > STEPS_KEPT) {
    e.steps.erase(e.steps.begin());
  }
}

/* An undo or redo of the stroke lifted here with the page's id `stroke` (`redo`: its drawings after it, else before),
 * shown until the PC has done it too (the page's id for it `id`). False when it isn't kept. */
bool shown_undo(Engine &e, const std::string &stroke, const std::string &id, bool redo)
{
  const auto it = std::find_if(e.steps.begin(), e.steps.end(),
                               [&](const Engine::KeptStep &k) { return k.id == stroke; });
  if (!e.view || it == e.steps.end() || id.empty() || it->frame != e.view->frame_current) {
    return false;
  }
  ShownStroke s;
  s.id = id;
  s.put = redo ? it->after : it->before;
  for (const auto &item : s.put) {
    s.layers.push_back(item.first);
  }
  shown_put(e, std::move(s));
  return true;
}

/* The ids a message's "pending" names: the page's strokes the PC's layers it came with don't have yet. Without one,
 * none. */
std::set<std::string> pending_of(const json &m)
{
  std::set<std::string> out;
  for (const json &id : m.value("pending", json::array())) {
    if (id.is_string()) {
      out.insert(id.get<std::string>());
    }
  }
  return out;
}

/* A view just built: strokes its layers have are let go of, and those they don't go on again on the layers it brought
 * (which are as the PC has them). */
void shown_view_take(Engine &e, const std::set<std::string> &pending)
{
  std::set<uint64_t> fresh = std::move(e.view_fresh);
  e.view_fresh.clear();
  std::set<uint64_t> gone;
  std::erase_if(e.shown, [&](const ShownStroke &s) {
    if (pending.count(s.id)) {
      return false;
    }
    gone.insert(s.layers.begin(), s.layers.end());
    return true;
  });
  /* The PC's drawings of the layers it brought are what the strokes go on now. */
  for (const uint64_t id : fresh) {
    if (const Layer *l = view_layer(e, id); l && e.view_base.count(id)) {
      e.view_base[id] = artwork_of(*l);
    }
  }
  /* With the layers of the strokes let go of that it didn't bring: the PC put such a stroke on another layer (its active
   * one changed as the Pencil touched), and here it stayed on this one too. */
  fresh.insert(gone.begin(), gone.end());
  shown_redo(e, e.view.get(), e.view_base, fresh, false);
  /* Layers it didn't bring keep what they show; with no stroke on them any more there is nothing to put back. */
  std::erase_if(e.view_base, [&](const auto &item) {
    return std::none_of(e.shown.begin(), e.shown.end(),
                        [&](const ShownStroke &s) { return shown_touches(s, item.first); });
  });
  e.view_gen++;
}

/* A scene just sent: the strokes it doesn't have go on it again. */
void shown_scene_take(Engine &e, const std::set<std::string> &pending)
{
  e.scene_base.clear();
  std::set<uint64_t> ids;
  for (ShownStroke &s : e.shown) {
    s.in_scene = !pending.count(s.id);
    for (const uint64_t id : s.layers) {
      if (const Layer *l = layer_find(*e.scene, id); l && !s.in_scene && !e.scene_base.count(id)) {
        e.scene_base.emplace(id, artwork_of(*l));
        ids.insert(id);
      }
    }
  }
  shown_redo(e, e.scene.get(), e.scene_base, ids, true);
}

/* The PC refused stroke `id` (or, with none, every one shown): it goes, the others stay. */
void shown_drop(Engine &e, const std::string *id)
{
  std::set<uint64_t> ids;
  std::erase_if(e.shown, [&](const ShownStroke &s) {
    if (id && s.id != *id) {
      return false;
    }
    ids.insert(s.layers.begin(), s.layers.end());
    return true;
  });
  if (ids.empty()) {
    return;
  }
  shown_redo(e, e.view.get(), e.view_base, ids, false);
  shown_redo(e, e.scene.get(), e.scene_base, ids, true);
  e.view_gen++;
}

/* The areas a line drawn now is trimmed to (Trim at Line Art), as Open Animate's draw_line_art_regions. */
std::shared_ptr<const LineArtRegions> trim_regions(const Engine &e)
{
  const Layer *layer = e.view && e.setup.line_art.on && e.setup.mode == DrawMode::Freehand ? layer_find(*e.view, e.layer) :
                                                                                            nullptr;
  return layer && layer->type == LayerType::Vector ? line_art_regions(*e.view, *layer) : nullptr;
}

/* Whether the renderer draws the stroke as it goes: a line, paint or an eraser on a layer of the view. */
bool live_rendered(const Engine &e)
{
  return e.live.active && e.renderer && e.view && layer_find(*e.view, e.live.layer) &&
         (draw_mode_brushed(e.live.mode) || draw_mode_cuts(e.live.mode));
}

/* The program that lays a picture (premultiplied) over the canvas, made once. */
bool lay_ready(Engine &e)
{
  if (e.lay_program) {
    return true;
  }
  /* One triangle over the whole canvas, made from the vertex's number (no buffers). */
  const char *vs =
      "#version 300 es\n"
      "out vec2 uv;\n"
      "void main() {\n"
      "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
      "  uv = p;\n"
      "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
      "}\n";
  const char *fs =
      "#version 300 es\n"
      "precision highp float;\n"
      "in vec2 uv;\n"
      "uniform sampler2D picture;\n"
      "out vec4 color;\n"
      "void main() { color = texture(picture, uv); }\n";
  const auto compile = [](GLenum kind, const char *text) {
    const GLuint s = gl::CreateShader(kind);
    gl::ShaderSource(s, 1, &text, nullptr);
    gl::CompileShader(s);
    GLint ok = 0;
    gl::GetShaderiv(s, GL_COMPILE_STATUS, &ok);
    return ok ? s : 0u;
  };
  const GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
  if (!v || !f) {
    return false;
  }
  const GLuint p = gl::CreateProgram();
  gl::AttachShader(p, v);
  gl::AttachShader(p, f);
  gl::LinkProgram(p);
  GLint ok = 0;
  gl::GetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    return false;
  }
  e.lay_program = p;
  GLuint vao = 0;
  gl::GenVertexArrays(1, &vao);
  e.lay_vertices = vao;
  return true;
}

/* `texture` (w by h, premultiplied) laid over the canvas, or copied onto it (`over` false). */
/* `texture` (w by h) laid over what the bound framebuffer (w by h) holds, premultiplied. */
void lay_over(Engine &e, unsigned int texture, int w, int h)
{
  glViewport(0, 0, w, h);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_CULL_FACE);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glEnable(GL_BLEND);
  gl::BlendEquation(GL_FUNC_ADD);
  gl::BlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  gl::UseProgram(e.lay_program);
  gl::ActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  gl::Uniform1i(gl::GetUniformLocation(e.lay_program, "picture"), 0);
  gl::BindVertexArray(e.lay_vertices);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  gl::BindVertexArray(0);
  gl::UseProgram(0);
  glBindTexture(GL_TEXTURE_2D, 0);
  glDisable(GL_BLEND);
}

/* `picture` with `over` laid on it (both w by h), in a picture of its own: the camera's pixels and the live line shown
 * through camera_image's filter as one, as the finished line will be (filtered apart, a line's edges zoomed out came
 * out a little different). `picture` itself when it can't. */
unsigned int laid_picture(Engine &e, unsigned int picture, unsigned int over, int w, int h)
{
  if (!lay_ready(e)) {
    return picture;
  }
  if (!e.laid_texture || e.laid_w != w || e.laid_h != h) {
    if (e.laid_texture) {
      glDeleteTextures(1, &e.laid_texture);
      gl::DeleteFramebuffers(1, &e.laid_framebuffer);
    }
    glGenTextures(1, &e.laid_texture);
    glBindTexture(GL_TEXTURE_2D, e.laid_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    gl::GenFramebuffers(1, &e.laid_framebuffer);
    gl::BindFramebuffer(GL_FRAMEBUFFER, e.laid_framebuffer);
    gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e.laid_texture, 0);
    e.laid_w = w;
    e.laid_h = h;
  }
  GLuint read = 0;
  gl::GenFramebuffers(1, &read);
  gl::BindFramebuffer(GL_READ_FRAMEBUFFER, read);
  gl::FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, picture, 0);
  gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, e.laid_framebuffer);
  glDisable(GL_SCISSOR_TEST);
  gl::BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  gl::BindFramebuffer(GL_FRAMEBUFFER, e.laid_framebuffer);
  gl::DeleteFramebuffers(1, &read);
  lay_over(e, over, w, h);
  gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
  return e.laid_texture;
}

void canvas_put(Engine &e, unsigned int texture, int w, int h, bool over)
{
  if (!over) {
    /* Cleared first: a browser empties the canvas it has shown at the next draw or clear, and a copy counts as neither,
     * so a picture nothing was drawn in (every layer hidden or empty) was wiped after it was put there. */
    gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    GLuint read = 0;
    gl::GenFramebuffers(1, &read);
    gl::BindFramebuffer(GL_READ_FRAMEBUFFER, read);
    gl::FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    gl::BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
    gl::DeleteFramebuffers(1, &read);
    return;
  }
  if (!lay_ready(e)) {
    return;
  }
  gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
  lay_over(e, texture, w, h);
}

/* The view's picture kept to lay a live line over: copied from `texture` (w by h). */
void main_keep(Engine &e, unsigned int texture, int w, int h)
{
  if (!e.main_texture || e.main_w != w || e.main_h != h) {
    if (e.main_texture) {
      glDeleteTextures(1, &e.main_texture);
      gl::DeleteFramebuffers(1, &e.main_framebuffer);
    }
    glGenTextures(1, &e.main_texture);
    glBindTexture(GL_TEXTURE_2D, e.main_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    gl::GenFramebuffers(1, &e.main_framebuffer);
    gl::BindFramebuffer(GL_FRAMEBUFFER, e.main_framebuffer);
    gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e.main_texture, 0);
    e.main_w = w;
    e.main_h = h;
  }
  GLuint read = 0;
  gl::GenFramebuffers(1, &read);
  gl::BindFramebuffer(GL_READ_FRAMEBUFFER, read);
  gl::FramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
  gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, e.main_framebuffer);
  glDisable(GL_SCISSOR_TEST);
  gl::BlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
  gl::DeleteFramebuffers(1, &read);
}

/* The live line rendered alone, as the PC's draw_live_brushed renders it: a document of one layer (the stroke's own
 * id, so its stamps are seeded as the finished line's; its parents' opacity) at the layer's place. 0 with no line. */
unsigned int live_line_render(Engine &e, int w, int h, const Transform2D &to_pixels, int quality, int samples,
                              bool solid, bool line_art, bool *r_complete)
{
  VectorDrawing line;
  if (e.live.mode != DrawMode::Freehand || e.live.ink.empty() ||
      !traced_stroke_drawing(e.setup.style, e.live.ink, false, e.live.shapes_before, line, e.setup.pressure_curve))
  {
    return 0;
  }
  Document &doc = *e.view;
  const Layer *layer = layer_find(doc, e.live.layer);
  if (!layer) {
    return 0;
  }
  Document live;
  live.width = doc.width;
  live.height = doc.height;
  live.frame_current = doc.frame_current;
  live.shading = doc.shading;
  Layer drawn;
  drawn.id = layer->id;
  drawn.name = layer->name;
  drawn.opacity = 1.0f;
  for (const Layer *l = layer; l; l = layer_parent(doc, l->id)) {
    drawn.opacity *= l->opacity;
  }
  if (e.live.line_art) {
    line_art_fade_outside(line, int(line.shapes.size()) - 1, *e.live.line_art);
  }
  /* Mirror X: its image too, on this layer or its other side's. */
  if (Transform2D image; layer_mirror_shown_line_to(doc, *layer, image)) {
    drawing_shape_mirror_add(line, int(line.shapes.size()) - 1, image);
  }
  drawn.drawing = std::move(line);
  live.layers.push_back(std::move(drawn));
  if (!e.live_renderer) {
    e.live_renderer = std::make_unique<SceneRenderer>();
  }
  SceneRenderer &r = *e.live_renderer;
  r.set_interactive(false);
  r.set_stream_stamps(true);
  r.set_overscan(false);
  r.set_layer_runs(false);
  r.set_line_art_document(&doc);
  r.set_glaze_plain(solid);
  r.set_solid(solid, line_art);
  const unsigned int texture =
      r.render(live, w, h, to_pixels * layer_world_transform(doc, layer->id), quality, samples);
  *r_complete = r.complete();
  return texture;
}

/* What a "render" draws: the iPad's own Viewport Shading ("shading": Solid or Rendered, with Solid's Clip Line Art
 * Lines and Rendered's Quality), as a PC viewport's. Rendered at the camera's pixels (camera_detail_grid over the view,
 * a pixel spare each side), shown through camera_image's filter; Solid too zoomed out past them (camera_detail_shown);
 * otherwise the screen's own pixels (`level` -1). No "shading": the screen's pixels, `r_solid` as asked. */
struct RenderPlan {
  ViewportShading shading;
  int width = 0, height = 0, level = -1;
  Transform2D to_image;
  CameraQuality quality = CameraQuality::Default;
  /* With camera detail: the camera canvas (viewport_canvas_plan after `last`), kept while it covers the view at its
   * level, so zooming and panning only refilter it. */
  CanvasPlan canvas;
};

RenderPlan render_plan(Document &doc, const json &m, int w, int h, const Transform2D &to_pixels,
                       const CanvasPlan &last, bool *r_solid)
{
  RenderPlan plan;
  ViewportShading &sh = plan.shading;
  const std::string shading = m.value("shading", std::string());
  if (!shading.empty()) {
    sh.mode = shading == "rendered" ? ShadingMode::Rendered : ShadingMode::Solid;
    *r_solid = !sh.rendered();
    sh.solid_line_art = m.value("line_art", true);
    const std::string q = m.value("camera_quality", std::string("default"));
    sh.camera_quality = q == "fast" ? CameraQuality::Fast : q == "high" ? CameraQuality::High : CameraQuality::Default;
  }
  plan.quality = sh.camera_quality;
  plan.width = w;
  plan.height = h;
  plan.to_image = to_pixels;
  int level = 0;
  if (shading.empty() || m.value("camera", false) || !camera_detail_level(doc, sh, to_pixels, &level)) {
    return plan;
  }
  camera_detail_shown(doc, sh, to_pixels, &plan.quality);
  /* The PC's own plan, planned with the iPad's shading as the document's. */
  const ViewportShading was = doc.shading;
  doc.shading = sh;
  plan.canvas = viewport_canvas_plan(doc, w, h, to_pixels, last);
  doc.shading = was;
  if (!plan.canvas.camera) {
    return plan;
  }
  plan.width = plan.canvas.width;
  plan.height = plan.canvas.height;
  plan.to_image = plan.canvas.document_to_image;
  plan.level = plan.canvas.level;
  return plan;
}

/* A "render"'s or "render_plan"'s document to pixels: its `to_pixels`, or with "camera" the camera's frame filling
 * w by h as Render Frame does. False when `to_pixels` isn't 6 numbers. */
bool render_to_pixels(const Document &doc, const json &m, int w, int h, Transform2D *r_to_pixels)
{
  if (m.value("camera", false)) {
    /* As Render Frame: the camera's frame, 2 units tall, fills the picture. */
    const float scale = float(h) * 0.5f;
    *r_to_pixels = Transform2D{scale, 0, 0, scale, float(w) * 0.5f, float(h) * 0.5f} * camera_to_frame(doc);
    return true;
  }
  const json tp = m.value("to_pixels", json::array());
  if (!tp.is_array() || tp.size() != 6) {
    return false;
  }
  for (const json &v : tp) {
    if (!v.is_number()) {
      return false;
    }
  }
  *r_to_pixels = {tp[0].get<float>(), tp[1].get<float>(), tp[2].get<float>(),
                  tp[3].get<float>(), tp[4].get<float>(), tp[5].get<float>()};
  return true;
}

json handle(const json &m)
{
  Engine &e = engine();
  const std::string t = m.value("t", "");
  /* Whatever may change the view's picture (a view, a brush, a grain, media) makes the one kept for live lines out of
   * date; these don't. */
  static const std::set<std::string> keeps_picture = {"setup", "drawing", "line", "live", "context", "down", "move",
                                                      "own", "scene", "cut", "areas", "render", "render_plan", "view_doc", "gl"};
  if (!keeps_picture.count(t)) {
    e.view_gen++;
  }
  /* What may change or take the view's drawings finds them without the Fill Pen's paint being drawn (the next render
   * puts it on again). */
  if (t == "view" || t == "down" || t == "cancel" || t == "undo" || t == "redo" || t == "unpredict") {
    live_fill_put_back(e);
  }
  if (t == "setup") {
    e.setup = stroke_setup_from_json(m.value("setup", json::object()));
    return {{"ok", true}};
  }
  if (t == "drawing") {
    e.drawing = vector_drawing_from_json(m.value("drawing", json::object()));
    return {{"ok", true}, {"shapes", e.drawing.shapes.size()}, {"points", e.drawing.points.size()}};
  }
  if (t == "line") {
    InkStroke ink;
    ink_fill(ink, m);
    if (ink.empty()) {
      return {{"made", false}};
    }
    ink.finish();
    VectorDrawing drawing = e.drawing;
    bool closed = false;
    const bool made = traced_line_add(drawing, e.setup.style, ink, e.setup.options, e.setup.pressure_curve, &closed);
    if (made) {
      /* As animation_record does after the PC's operator on the setup frame, where lines are drawn: new points take
       * their neighbours' motion and the pose shown becomes the setup (its ids are the PC's to give). */
      drawing_new_points_follow(drawing, 0);
      drawing_take_setup(drawing);
    }
    json out = {{"made", made}, {"closed", closed}, {"drawing", vector_drawing_to_json(drawing)}};
    if (made && m.value("keep", false)) {
      e.drawing = std::move(drawing);
    }
    return out;
  }
  if (t == "live") {
    InkStroke ink;
    ink_fill(ink, m);
    VectorDrawing line;
    const bool made = !ink.empty() &&
                      traced_stroke_drawing(e.setup.style, ink, false, 0, line, e.setup.pressure_curve);
    return {{"made", made}, {"drawing", made ? vector_drawing_to_json(line) : json()}};
  }
  if (t == "context") {
    if (!m.contains("setup")) {
      e.context = false;
      return {{"ok", true}};
    }
    e.pc_setup = stroke_setup_from_json(m["setup"]);
    e.setup = stroke_setup_owned(e.pc_setup, e.owned);
    const json tc = m.value("to_canvas", json::array());
    if (!tc.is_array() || tc.size() != 6) {
      e.context = false;
      return {{"error", "context: to_canvas takes 6 numbers"}};
    }
    e.to_canvas = {tc[0].get<float>(), tc[1].get<float>(), tc[2].get<float>(),
                   tc[3].get<float>(), tc[4].get<float>(), tc[5].get<float>()};
    e.layer = std::strtoull(m.value("layer", "0").c_str(), nullptr, 10);
    e.shapes = m.value("shapes", 0);
    e.follow_guides = m.value("follow_guides", false);
    e.raster = m.value("raster", false);
    e.raster_erase = m.value("raster_erase", false);
    e.selection_wanted = m.value("selection", uint64_t(0));
    e.guides.clear();
    for (const json &g : m.value("guides", json::array())) {
      DrawingGuide guide;
      guide.type = GuideType(std::clamp(g.value("type", 0), 0, int(GuideType::Grid)));
      guide.points.clear();
      for (const json &p : g.value("points", json::array())) {
        guide.points.push_back({p.at(0).get<float>(), p.at(1).get<float>()});
      }
      e.guides.push_back(std::move(guide));
    }
    e.brushes_used.clear();
    for (const json &b : m.value("brushes", json::array())) {
      if (b.is_object()) {
        e.brushes_used.emplace_back(b.value("name", ""), b.value("hash", ""));
      }
    }
    e.context = true;
    return {{"ok", true}, {"want", brushes_wanted(e)}, {"want_grains", grains_wanted(e, m)}};
  }
  if (t == "engine_selection") {
    /* The raster selection (ipad_engine_selection). */
    e.selection = nullptr;
    e.selection_serial = m.value("serial", uint64_t(0));
    if (e.selection_serial != 0) {
      RasterMask mask;
      mask.pixel_size = m.value("pixel_size", mask.pixel_size);
      mask.x0 = m.value("x0", 0);
      mask.y0 = m.value("y0", 0);
      mask.w = m.value("w", 0);
      mask.h = m.value("h", 0);
      mask.outside = uint8_t(m.value("outside", 0));
      mask.serial = e.selection_serial;
      if (mask.w < 0 || mask.h < 0 || mask.w > 2 * RASTER_MASK_REACH || mask.h > 2 * RASTER_MASK_REACH) {
        return {{"error", "engine_selection: a size it takes"}};
      }
      const std::vector<uint8_t> packed = base64_decode(m.value("px", ""));
      mask.px.resize(size_t(mask.w) * size_t(mask.h));
      mz_ulong size = mz_ulong(mask.px.size());
      if (!mask.px.empty() &&
          (mz_uncompress(mask.px.data(), &size, packed.data(), mz_ulong(packed.size())) != MZ_OK ||
           size != mask.px.size()))
      {
        e.selection_serial = 0;
        return {{"error", "engine_selection: its pixels don't match its size"}};
      }
      e.selection = std::make_shared<const RasterMask>(std::move(mask));
    }
    return {{"ok", true}};
  }
  if (t == "own") {
    /* The header's values changed here that the PC hasn't answered yet: strokes take them over its setup. */
    e.owned.clear();
    e.erase_owned.reset();
    if (m.contains("raster_erase") && m["raster_erase"].is_boolean()) {
      e.erase_owned = m["raster_erase"].get<bool>();
    }
    e.follow_owned.reset();
    if (m.contains("follow_guides") && m["follow_guides"].is_boolean()) {
      e.follow_owned = m["follow_guides"].get<bool>();
    }
    const json values = m.value("values", json::object());
    for (const auto &[id, value] : values.items()) {
      if (value.is_number() && std::isfinite(value.get<double>())) {
        e.owned[id] = value.get<float>();
      }
    }
    e.setup = stroke_setup_owned(e.pc_setup, e.owned);
    return {{"ok", true}, {"setup", stroke_setup_to_json(e.setup)}};
  }
  if (t == "down") {
    e.live = IpadLive();
    const float zoom = m.value("zoom", 1.0f);
    if (!e.context || !(zoom > 0.0f) || !std::isfinite(zoom)) {
      return {{"local", false}};
    }
    live_raster_put_back(e);
    const bool eraser = m.value("eraser", false);
    ipad_live_begin(e.live, e.setup, eraser && !e.raster, e.to_canvas, zoom, e.layer, e.shapes,
                    e.follow_owned.value_or(e.follow_guides) ? e.guides : std::vector<DrawingGuide>());
    e.live.raster = e.raster;
    e.live.raster_erase = e.raster && e.erase_owned.value_or(e.raster_erase) != eraser;
    bool local = true;
    if (e.live.raster) {
      /* Painted on the view's own layer: with the renderer, its brushes and the selection here. */
      const Layer *layer = view_layer(e, e.layer);
      local = live_rendered(e) && layer->is_raster() && brushes_here(e) && e.selection_serial == e.selection_wanted;
    }
    else if (draw_mode_cuts(e.live.mode)) {
      /* An eraser cuts the scene's drawings: sent for this layer, and with no lines of other layers to stop at (To
       * Crossings' All Layers is Open Animate's to show). */
      const EraseSettings erase = stroke_setup_erase(e.setup, e.live.mode);
      local = e.scene && e.scene_active == e.layer &&
              !(erase.lines() && erase.line == EraseLine::ToCrossings && erase.crossings_all_layers);
    }
    else if (e.live.mode == DrawMode::Freehand) {
      /* A brushed line needs its brushes: one the engine hasn't been sent (as it now is) is Open Animate's to show. */
      local = brushes_here(e);
    }
    if (!local) {
      e.live.active = false;
    }
    else {
      e.live.line_art = trim_regions(e);
    }
    /* "render": the renderer draws it as it goes (render with "live"), and the page shows nothing of its own. */
    json out = {{"local", local}, {"render", local && live_rendered(e)}};
    if (local && draw_mode_cuts(e.live.mode)) {
      /* The eraser's size (canvas pixels), for its circle at the Pencil. */
      out["r"] = e.live.ink.view().half_width * e.live.to_canvas.scale();
    }
    return out;
  }
  if (t == "move" || t == "up") {
    if (!e.live.active) {
      return json::object();
    }
    const std::vector<IpadSample> samples = samples_of(m);
    ipad_live_add(e.live, samples);
    const bool up = t == "up";
    if (up) {
      ipad_live_rest(e.live);
    }
    /* "quiet": the renderer shows it, so no live message for the page to draw. */
    json out = m.value("quiet", false)
                   ? json{{"n", e.live.ink.inputs().size()}}
                   : live_answer(ipad_live_message(e.live, e.setup, e.images_sent, up), e.live.ink.inputs().size());
    if (float2 at, way; e.live.guide.way(at, way)) {
      /* The guide's way it goes along, for the page to show meanwhile. */
      out["way"] = {at.x, at.y, way.x, way.y};
    }
    if (up) {
      /* Shown finished until the PC's layers have it. */
      shown_add(e, m.value("id", std::string()));
      e.live.active = false;
    }
    return out;
  }
  if (t == "areas") {
    /* Trim at Line Art's areas, kept for the next line. */
    return {{"ok", trim_regions(e) != nullptr}};
  }
  if (t == "cancel") {
    live_cut_put_back(e);
    live_raster_put_back(e);
    e.live = IpadLive();
    return {{"ok", true}};
  }
  if (t == "undo" || t == "redo") {
    /* An undo or redo of a stroke lifted here, done here: {"ok"} false when it isn't kept. */
    return {{"ok", shown_undo(e, m.value("stroke", std::string()), m.value("id", std::string()), t == "redo")}};
  }
  if (t == "unpredict") {
    /* The PC refused stroke "id" (without one, every stroke shown goes), or an undo or redo done here. */
    if (m.contains("id") && m["id"].is_string()) {
      const std::string id = m["id"].get<std::string>();
      shown_drop(e, &id);
      std::erase_if(e.steps, [&](const Engine::KeptStep &k) { return k.id == id; });
    }
    else {
      shown_drop(e, nullptr);
    }
    return {{"ok", true}};
  }
  if (t == "scene") {
    e.scene.reset();
    e.scene_layers.clear();
    e.scene_reached.clear();
    e.scene_base.clear();
    if (!m.contains("doc")) {
      return {{"ok", true}};
    }
    auto doc = std::make_unique<Document>();
    std::string error;
    if (!oanim_document_from_json(m["doc"].dump(), *doc, &error)) {
      return {{"error", "scene: " + error}};
    }
    for (const json &id : m.value("layers", json::array())) {
      if (id.is_string()) {
        e.scene_layers.push_back(std::strtoull(id.get<std::string>().c_str(), nullptr, 10));
      }
    }
    for (const json &id : m.value("reached", m.value("layers", json::array()))) {
      if (id.is_string()) {
        e.scene_reached.push_back(std::strtoull(id.get<std::string>().c_str(), nullptr, 10));
      }
    }
    e.scene_active = std::strtoull(m.value("active", "0").c_str(), nullptr, 10);
    if (e.scene_layers.empty() || e.scene_layers.front() != e.scene_active) {
      return {{"error", "scene: its layers begin with the active one"}};
    }
    if (e.scene_reached.size() < e.scene_layers.size() ||
        !std::equal(e.scene_layers.begin(), e.scene_layers.end(), e.scene_reached.begin()))
    {
      return {{"error", "scene: the layers it reaches begin with those it cuts"}};
    }
    for (const uint64_t id : e.scene_reached) {
      const Layer *l = layer_find(*doc, id);
      if (!l || !l->has_drawing()) {
        return {{"error", "scene: a layer it cuts isn't in it"}};
      }
    }
    e.scene = std::move(doc);
    /* Strokes shown here that it doesn't have ("pending") go on it again. */
    shown_scene_take(e, pending_of(m));
    return {{"ok", true}};
  }
  if (t == "cut") {
    const int w = m.value("w", 0), h = m.value("h", 0);
    if (!e.live.active || !draw_mode_cuts(e.live.mode) || !e.scene || e.live.ink.empty() || w <= 0 || h <= 0 ||
        w > 8192 || h > 8192)
    {
      return json::object();
    }
    Document doc;
    const bool cut = scene_cut(e, doc);
    SvgExport options;
    options.width = w;
    options.height = h;
    options.guides = true;
    options.mark_layers = true;
    options.cache = &e.scene_cache;
    json layers = json::array();
    for (auto &[id, svg] : svg_layers(doc, options, e.scene_reached)) {
      layers.push_back({{"id", std::to_string(id)}, {"svg", std::move(svg)}});
    }
    return {{"cut", cut}, {"layers", layers}};
  }
  if (t == "gl") {
    if (!e.gl) {
      const std::string canvas = m.value("canvas", "#oa_gl");
      EmscriptenWebGLContextAttributes a;
      emscripten_webgl_init_context_attributes(&a);
      a.majorVersion = 2;
      a.minorVersion = 0;
      /* The renderer draws into images of its own and the picture is copied onto the canvas: the canvas needs no
       * samples, depth or stencil of its own. Premultiplied, as the renderer's pictures are. */
      a.alpha = true;
      a.premultipliedAlpha = true;
      a.antialias = false;
      a.depth = false;
      a.stencil = false;
      a.preserveDrawingBuffer = m.value("keep", false);
      const EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context = emscripten_webgl_create_context(canvas.c_str(), &a);
      if (context <= 0) {
        return {{"error", "gl: no WebGL2 on " + canvas}};
      }
      e.gl = context;
    }
    emscripten_webgl_make_context_current(e.gl);
    if (!e.renderer) {
      /* WebGL2 draws only into images whose attachments are all one size: each image its own depth and stencil, not
       * one borrowed from a bigger shared slot (gpu::depth_slots_set). */
      gpu::depth_slots_set(false);
      e.renderer = std::make_unique<SceneRenderer>();
    }
    /* Started by an empty render, so its abilities can be told. */
    Document empty;
    e.renderer->render(empty, 1, 1, Transform2D(), 4, 1);
    const gpu::Caps *caps = e.renderer->caps();
    if (!caps) {
      return {{"error", "gl: the renderer can't start on this WebGL2"}};
    }
    return {{"ok", true}, {"dual_source", caps->glaze_blend}, {"max_samples", caps->max_samples}};
  }
  if (t == "view") {
    if (m.contains("tree")) {
      json missing = json::array();
      if (!view_parts_take(m, missing)) {
        return {{"error", "view: " + missing.dump()}};
      }
      if (!missing.empty() || m.value("more", false)) {
        /* The rest of its layers are still to come. */
        return {{"ok", false}, {"waiting", missing.size()}, {"want_brushes", view_brushes_wanted(e, m)}};
      }
    }
    else {
      auto doc = std::make_unique<Document>();
      std::string error;
      if (!m.contains("doc") || !oanim_document_from_json(m["doc"].dump(), *doc, &error)) {
        return {{"error", "view: " + error}};
      }
      animation_sync(*doc);
      e.view = std::move(doc);
      e.live_cut_kept.clear();
      e.live_cut_samples = 0;
      view_layer_ids(e.view->layers, e.view_fresh);
    }
    /* The layers whose faded onion skins show ("ghosts"). */
    std::vector<uint64_t> ghosts;
    for (const json &id : m.value("ghosts", json::array())) {
      if (id.is_string()) {
        ghosts.push_back(std::strtoull(id.get<std::string>().c_str(), nullptr, 10));
      }
    }
    e.ghost_layers = std::move(ghosts);
    /* Strokes shown here that its layers don't have ("pending") go on them again. */
    shown_view_take(e, pending_of(m));
    return {{"ok", true},
            {"want", grains_wanted(e, m)},
            {"want_brushes", view_brushes_wanted(e, m)},
            {"ms", {std::lround(g_view_ms[0]), std::lround(g_view_ms[1]), std::lround(g_view_ms[2])}}};
  }
  if (t == "view_doc") {
    /* The document it renders, as the file writes it: for tests, that the parts sent put it back together. */
    if (!e.view) {
      return {{"error", "view_doc: no view"}};
    }
    return {{"doc", json::parse(oanim_document_to_json(*e.view))}, {"raster_entries", e.view_raster.size()}};
  }
  if (t == "media") {
    /* A media layer's picture now, as the PC decoded it: the renderer finds it by file (media_web.cc). */
    auto frame = std::make_shared<MediaFrame>();
    frame->width = m.value("w", 0);
    frame->height = m.value("h", 0);
    const std::string file = m.value("file", "");
    if (file.empty() || frame->width <= 0 || frame->height <= 0 || frame->width > 8192 || frame->height > 8192) {
      return {{"error", "media: a file and size it takes"}};
    }
    const std::vector<uint8_t> packed = base64_decode(m.value("rgba", ""));
    frame->rgba.resize(size_t(frame->width) * frame->height * 4);
    mz_ulong size = mz_ulong(frame->rgba.size());
    if (mz_uncompress(frame->rgba.data(), &size, packed.data(), mz_ulong(packed.size())) != MZ_OK ||
        size != frame->rgba.size())
    {
      return {{"error", "media: its pixels don't match its size"}};
    }
    media_web_put(file, std::move(frame));
    return {{"ok", true}};
  }
  if (t == "grain") {
    const std::string name = m.value("name", ""), hash = m.value("hash", "");
    BrushImagePixels px;
    px.width = m.value("w", 0);
    px.height = m.value("h", 0);
    px.reduced = m.value("reduced", false);
    if (name.empty() || hash.empty() || px.width <= 0 || px.height <= 0 || px.width > 8192 || px.height > 8192) {
      return {{"error", "grain: a name, hash and size it takes"}};
    }
    const std::vector<uint8_t> packed = base64_decode(m.value("rgba", ""));
    px.rgba.resize(size_t(px.width) * px.height * 4);
    mz_ulong size = mz_ulong(px.rgba.size());
    if (mz_uncompress(px.rgba.data(), &size, packed.data(), mz_ulong(packed.size())) != MZ_OK ||
        size != px.rgba.size())
    {
      return {{"error", "grain: its pixels don't match its size"}};
    }
    grain_put(name, std::move(px));
    e.grains[name] = hash;
    return {{"ok", true}};
  }
  if (t == "render_plan") {
    /* What a "render" with these would draw (for tests: the engine has no WebGL under Node). */
    const int w = m.value("w", 0), h = m.value("h", 0);
    Transform2D to_pixels;
    if (!e.view || w <= 0 || h <= 0 || !render_to_pixels(*e.view, m, w, h, &to_pixels)) {
      return {{"error", "render_plan: needs a view, a size and to_pixels"}};
    }
    bool solid = m.value("solid", false);
    const RenderPlan plan = render_plan(*e.view, m, w, h, to_pixels, m.value("fresh", false) ? CanvasPlan() : e.main_plan,
                                        &solid);
    const Transform2D &t = plan.to_image;
    static const char *qualities[] = {"fast", "default", "high"};
    return {{"camera", plan.level >= 0}, {"level", plan.level}, {"w", plan.width}, {"h", plan.height},
            {"to_image", {t.a, t.b, t.c, t.d, t.tx, t.ty}}, {"quality", qualities[int(plan.quality)]},
            {"solid", solid}, {"line_art", plan.shading.solid_line_art}};
  }
  if (t == "render") {
    const int w = m.value("w", 0), h = m.value("h", 0);
    if (!e.renderer || !e.view || w <= 0 || h <= 0 || w > 8192 || h > 8192) {
      return {{"error", "render: needs gl, a view and a size"}};
    }
    emscripten_webgl_make_context_current(e.gl);
    Document &doc = *e.view;
    Transform2D to_pixels;
    if (!render_to_pixels(doc, m, w, h, &to_pixels)) {
      return {{"error", "render: to_pixels takes 6 numbers"}};
    }
    const bool background = m.value("background", false);
    bool solid = m.value("solid", false);
    const RenderPlan plan = render_plan(doc, m, w, h, to_pixels, e.main_plan, &solid);
    const ViewportShading &sh = plan.shading;
    const int iw = plan.width, ih = plan.height, level = plan.level;
    const Transform2D &to_image = plan.to_image;
    const CameraQuality shown_quality = plan.quality;
    const bool detail = level >= 0;
    const int quality = m.value("quality", doc.render_quality), samples = m.value("samples", doc.render_samples);
    SceneRenderer &r = *e.renderer;
    /* "live": the stroke being drawn shown too, an eraser's cut in the view, a line over its picture. */
    const bool live = m.value("live", false) && live_rendered(e);
    if (live && draw_mode_cuts(e.live.mode)) {
      live_cut_show(e);
    }
    if (live && e.live.mode == DrawMode::FillPen) {
      live_fill_show(e);
    }
    if (live && e.live.raster) {
      live_raster_paint(e, false);
    }
    const bool line = live && e.live.mode == DrawMode::Freehand && !e.live.raster;
    /* "moving" (a pinch or pan going on): below, and for the onion skins, which then stand as they are, moved. */
    const bool moving = m.value("moving", false);
    /* The faded onion skins, as a viewport's (update_onion_pictures): a few made a render, the page asking again for
     * the rest; as they were while a stroke is drawn. */
    if (!e.onion) {
      e.onion = std::make_unique<OnionPictures>();
    }
    if (!e.live.active || e.ghost_layers.empty()) {
      e.onion->update(doc, e.ghost_layers, onion_ghosts(doc, e.ghost_layers), e.view_gen + 1,
                      {iw, ih, to_image, quality, samples, solid, sh.solid_line_art, false}, ONION_BUDGET_MS, false,
                      moving);
    }
    r.set_ghosts(e.onion->shown());
    const bool onion_waiting = e.onion->pending();
    const std::string content = std::to_string(quality) + " " + std::to_string(samples) + " " +
                                std::to_string(int(background)) + " " +
                                std::to_string(int(m.value("guides", !background))) + " " +
                                std::to_string(int(solid)) + " " + std::to_string(int(sh.solid_line_art)) + " " +
                                std::to_string(e.view_gen) + " " + std::to_string(e.onion->shown().look);
    std::string key = std::to_string(iw) + " " + std::to_string(ih) + " " + content;
    for (const float v : {to_image.a, to_image.b, to_image.c, to_image.d, to_image.tx, to_image.ty}) {
      key += " " + std::to_string(v);
    }
    /* "moving" (a pinch or pan going on): the camera canvas kept is shown refiltered even where the plan has moved on
     * (another level, or panned past it), and is rendered anew once the view rests ("stale"). */
    const bool kept_camera = detail && e.main_texture && e.main_plan.camera && e.main_content == content &&
                             e.main_w == e.main_plan.width && e.main_h == e.main_plan.height;
    const bool stale = moving && !line && kept_camera && key != e.main_key;
    /* Both rendered first, then laid on the canvas: a render can draw on the canvas's own framebuffer on its way (the
     * live line's did, the picture put down before it lost). */
    bool complete = true;
    unsigned int picture = 0;
    bool drew = false;
    int pw = iw, ph = ih;
    Transform2D picture_to_image = to_image;
    if ((line || detail) && key == e.main_key && e.main_texture) {
      /* Only the line changed, or (camera detail) only the view: the picture as kept. */
      picture = e.main_texture;
    }
    else if (stale) {
      /* Moving: the camera canvas as kept, at its own size and place, shown for this view till the view rests. */
      picture = e.main_texture;
      pw = e.main_plan.width;
      ph = e.main_plan.height;
      picture_to_image = e.main_plan.document_to_image;
    }
    else {
      r.set_show_guides(m.value("guides", !background));
      r.set_over_page(true);
      r.set_wait_for_media(true);
      r.set_solid(solid, sh.solid_line_art);
      r.set_glaze_plain(solid);
      /* A render that stood in for what it is still making (a new brushed line's stamps, made "in the background",
       * here inline, and taken by the next render) is drawn again, a few times at most: the page asks again later when
       * it still isn't whole ("complete" false). */
      for (int pass = 0; pass < 4; pass++) {
        picture = r.render(doc, iw, ih, to_image, quality, samples, background ? &doc.background : nullptr);
        if (picture == 0 || r.complete()) {
          break;
        }
      }
      if (picture == 0) {
        return {{"error", "render: the renderer couldn't draw"}};
      }
      drew = true;
      complete = r.complete();
      /* With the line, or seen from where the render before was (a line just lifted, a view come after it: the next
       * line's first frame then lays itself over this rather than drawing everything again). */
      const bool still = e.rendered && to_image == e.render_to_pixels;
      if (complete && (line || detail || (!live && still))) {
        main_keep(e, picture, iw, ih);
        e.main_key = key;
        e.main_content = content;
        e.main_plan = detail ? plan.canvas : CanvasPlan();
      }
    }
    e.render_to_pixels = to_image;
    e.rendered = true;
    unsigned int over = 0;
    if (line) {
      bool line_complete = true;
      over = live_line_render(e, iw, ih, to_image, quality, samples, solid, sh.solid_line_art, &line_complete);
      complete = complete && line_complete;
    }
    if (detail) {
      /* The camera's pixels shown as a PC viewport shows them (camera_image_draw at the quality), the line laid on
       * them first, so it shows as the finished line will. */
      const Transform2D canvas_to_image = picture_to_image * to_pixels.inverted();
      const unsigned int shown = over != 0 ? laid_picture(e, picture, over, iw, ih) : picture;
      gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
      glViewport(0, 0, w, h);
      glDisable(GL_SCISSOR_TEST);
      glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
      glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
      glClear(GL_COLOR_BUFFER_BIT);
      camera_image_draw(shown, pw, ph, canvas_to_image, shown_quality);
      if (over != 0 && shown == picture) {
        camera_image_draw(over, iw, ih, canvas_to_image, shown_quality);
      }
      gl::UseProgram(0);
      glDisable(GL_BLEND);
    }
    else {
      /* Onto the canvas: the picture copied whole (bottom row first, as the canvas's), the line laid over it. */
      canvas_put(e, picture, w, h, false);
      if (over != 0) {
        canvas_put(e, over, w, h, true);
      }
    }
    json out = {{"ok", true}, {"complete", complete && !onion_waiting}, {"camera", detail}, {"stale", stale},
                {"rendered", drew}};
    if (m.value("read_canvas", false)) {
      /* The canvas as shown (the live line laid over), bottom row first. */
      std::vector<uint8_t> rgba(size_t(w) * h * 4);
      gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
      glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
      out["w"] = w;
      out["h"] = h;
      out["rgba"] = ipad_base64_text(rgba.data(), rgba.size());
    }
    if (m.value("read", false)) {
      std::vector<uint8_t> rgba;
      int rw = 0, rh = 0;
      if (!r.read_pixels(rgba, &rw, &rh)) {
        return {{"error", "render: its pixels couldn't be read"}};
      }
      out["w"] = rw;
      out["h"] = rh;
      out["rgba"] = ipad_base64_text(rgba.data(), rgba.size());
    }
    return out;
  }
  if (t == "brush_pixels") {
    BrushImagePixels px;
    px.width = m.value("width", 0);
    px.height = m.value("height", 0);
    px.reduced = m.value("reduced", false);
    px.rgba = base64_decode(m.value("rgba", ""));
    if (px.width <= 0 || px.height <= 0 || px.rgba.size() != size_t(px.width) * px.height * 4) {
      return {{"error", "brush_pixels: the picture's size and its pixels don't match"}};
    }
    brush_image_pixels_put(m.value("file", ""), m.value("max_size", 0), std::move(px));
    return {{"ok", true}};
  }
  if (t == "brush") {
    const std::string name = m.value("name", ""), hash = m.value("hash", "");
    const int max_size = m.value("max_size", 0);
    const json pictures = m.value("pictures", json::array());
    BrushSettings defaults;
    if (name.empty() || hash.empty() || max_size <= 0 || !pictures.is_array() || pictures.empty() ||
        !m.contains("defaults") || !brush_settings_from_json(m["defaults"].dump(), &defaults))
    {
      return {{"error", "brush: a name, hash, max_size, defaults and pictures it takes"}};
    }
    Brush brush;
    brush.name = name;
    brush.defaults = defaults;
    for (size_t i = 0; i < pictures.size(); i++) {
      const json &p = pictures[i];
      BrushImagePixels px;
      px.width = p.value("w", 0);
      px.height = p.value("h", 0);
      px.reduced = p.value("reduced", false);
      px.halved = p.value("halved", 0);
      if (px.width <= 0 || px.height <= 0 || px.width > 8192 || px.height > 8192) {
        return {{"error", "brush: a picture's size"}};
      }
      const std::vector<uint8_t> packed = base64_decode(p.value("rgba", ""));
      px.rgba.resize(size_t(px.width) * px.height * 4);
      mz_ulong size = mz_ulong(px.rgba.size());
      if (mz_uncompress(px.rgba.data(), &size, packed.data(), mz_ulong(packed.size())) != MZ_OK ||
          size != px.rgba.size())
      {
        return {{"error", "brush: a picture's pixels don't match its size"}};
      }
      /* Named after the hash, so a brush changed on the PC is new pictures here (brushes_set_packed keeps loaded
       * pictures by name). */
      const std::string file = hash + "/" + std::to_string(i);
      brush_image_pixels_put(file, max_size, std::move(px));
      brush.files.push_back(file);
    }
    e.brushes[name] = {hash, std::move(brush)};
    std::vector<Brush> all;
    for (const auto &kept : e.brushes) {
      all.push_back(kept.second.second);
    }
    brushes_set_packed(std::move(all));
    return {{"ok", true}};
  }
  return {{"error", "unknown message: " + t}};
}

}  // namespace
}  // namespace oanim

extern "C" {

/* Bytes for the next message (a view's layers, as its "blob" lists them): copied. */
void oa_blob(const uint8_t *data, size_t size)
{
  oanim::g_blob.assign(reinterpret_cast<const char *>(data), size);
}

/* One message in, its answer out (JSON). The answer stays until the next call. */
const char *oa_call(const char *text)
{
  static std::string answer;
  try {
    const nlohmann::ordered_json m = nlohmann::ordered_json::parse(text ? text : "", nullptr, false);
    answer = m.is_object() ? oanim::handle(m).dump() : R"({"error": "not a JSON object"})";
  }
  catch (const std::exception &ex) {
    answer = nlohmann::ordered_json({{"error", ex.what()}}).dump();
  }
  return answer.c_str();
}
}
