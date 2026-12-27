#include "io/svg_export.hh"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>

#ifdef __EMSCRIPTEN__
#  include <miniz.h>
#else
#  include <SDL3/SDL.h>
#endif

#include "anim/animation.hh"
#include "anim/edit_pose.hh"
#include "core/profile.hh"
#include "io/vector_export.hh"

namespace oanim {

namespace {

std::string hex(const Color &c)
{
  const auto byte = [](float v) { return int(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
  char text[8];
  std::snprintf(text, sizeof(text), "#%02x%02x%02x", byte(c.r), byte(c.g), byte(c.b));
  return text;
}

std::string base64(const uint8_t *data, size_t size)
{
  static const char *ABC = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((size + 2) / 3 * 4);
  for (size_t i = 0; i < size; i += 3) {
    const uint32_t n = uint32_t(data[i]) << 16 | (i + 1 < size ? uint32_t(data[i + 1]) << 8 : 0u) |
                       (i + 2 < size ? uint32_t(data[i + 2]) : 0u);
    out += ABC[n >> 18 & 63];
    out += ABC[n >> 12 & 63];
    out += i + 1 < size ? ABC[n >> 6 & 63] : '=';
    out += i + 2 < size ? ABC[n & 63] : '=';
  }
  return out;
}

/* A picture as a PNG, base64. */
#ifdef __EMSCRIPTEN__
/* (The iPad's engine has no SDL: miniz writes it.) */
std::string png_base64(const VectorPicture &picture)
{
  size_t size = 0;
  void *png = tdefl_write_image_to_png_file_in_memory_ex(picture.rgba.data(), picture.width, picture.height, 4, &size,
                                                         MZ_DEFAULT_LEVEL, MZ_FALSE);
  if (!png) {
    return {};
  }
  std::string out = base64(static_cast<const uint8_t *>(png), size);
  mz_free(png);
  return out;
}
#else
std::string png_base64(const VectorPicture &picture)
{
  std::vector<uint8_t> rgba = picture.rgba;
  SDL_Surface *surface = SDL_CreateSurfaceFrom(picture.width, picture.height, SDL_PIXELFORMAT_ABGR8888, rgba.data(),
                                               picture.width * 4);
  SDL_IOStream *io = SDL_IOFromDynamicMem();
  std::string png;
  if (surface && io && SDL_SavePNG_IO(surface, io, false)) {
    const auto *data = static_cast<const uint8_t *>(
        SDL_GetPointerProperty(SDL_GetIOProperties(io), SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER, nullptr));
    const Sint64 size = SDL_GetIOSize(io);
    if (data && size > 0) {
      png = base64(data, size_t(size));
    }
  }
  if (io) {
    SDL_CloseIO(io);
  }
  if (surface) {
    SDL_DestroySurface(surface);
  }
  return png;
}
#endif

std::string path_data(const VectorPath &path)
{
  std::string d;
  d.reserve(path.points.size() * 14);
  const auto point = [&](size_t p) {
    vector_number_append(d, path.points[p].x);
    d += ' ';
    vector_number_append(d, path.points[p].y);
  };
  size_t p = 0;
  VectorPath::Op last = VectorPath::Close;
  for (const VectorPath::Op op : path.ops) {
    switch (op) {
      case VectorPath::Move:
        d += 'M';
        point(p++);
        break;
      case VectorPath::Line:
        d += last == VectorPath::Line ? ' ' : 'L';
        point(p++);
        break;
      case VectorPath::Cubic:
        d += 'C';
        for (int k = 0; k < 3; k++) {
          if (k) {
            d += ' ';
          }
          point(p++);
        }
        break;
      case VectorPath::Close:
        d += "Z";
        break;
    }
    last = op;
  }
  return d;
}

/* How nodes are written: layers marked, and masks left out (a layer written alone, its scene's masks not the page's).
 * Marked, a layer with a group of its own has it marked data-layer-group, and one without has each of its elements
 * marked data-layer (so each stays a piece of its own on the iPad's canvas, which sends only the pieces that changed). */
struct Writing {
  bool mark_layers = false;
  bool masks = true;
  /* The layer the elements written now draw (0: none, or its group marked). */
  uint64_t layer = 0;
};

std::string layer_attr(const Writing &w)
{
  return w.mark_layers && w.layer != 0 ? " data-layer=\"" + std::to_string(w.layer) + "\"" : "";
}

std::string mask_attr(int mask, const Writing &w)
{
  return mask >= 0 && w.masks ? " mask=\"url(#m" + std::to_string(mask) + ")\"" : "";
}

void write_nodes(const VectorScene &scene, const std::vector<VectorNode> &nodes, std::string &out, const Writing &w);

void write_node(const VectorScene &scene, const VectorNode &n, std::string &out, const Writing &w)
{
  const auto &num = vector_number;
  switch (n.kind) {
    case VectorNode::Path: {
      if (n.path.empty()) {
        return;
      }
      out += "<path" + layer_attr(w) + " d=\"" + path_data(n.path) + "\" fill=\"" + hex(n.color) + "\"";
      const float alpha = n.color.a * n.alpha;
      if (alpha < 0.9995f) {
        out += " fill-opacity=\"" + num(std::max(alpha, 0.0f)) + "\"";
      }
      if (n.even_odd) {
        out += " fill-rule=\"evenodd\"";
      }
      out += mask_attr(n.mask, w) + "/>\n";
      return;
    }
    case VectorNode::Picture: {
      const std::string png = png_base64(scene.pictures[size_t(n.picture)]);
      if (png.empty()) {
        return;
      }
      /* The mask in the picture's group: an element's own transform would move it. */
      out += "<g" + layer_attr(w) + mask_attr(n.mask, w);
      if (n.alpha < 0.9995f) {
        out += " opacity=\"" + num(n.alpha) + "\"";
      }
      const Transform2D &t = n.place;
      out += "><image x=\"0\" y=\"0\" width=\"1\" height=\"1\" preserveAspectRatio=\"none\" transform=\"matrix(" +
             num(t.a) + " " + num(t.b) + " " + num(t.c) + " " + num(t.d) + " " + num(t.tx) + " " + num(t.ty) +
             ")\" xlink:href=\"data:image/png;base64," + png + "\"/></g>\n";
      return;
    }
    case VectorNode::Group: {
      /* Only what fades or masks needs a group of its own. */
      const bool own = (n.mask >= 0 && w.masks) || n.opacity < 0.9995f;
      Writing inside = w;
      if (n.layer != 0) {
        inside.layer = own ? 0 : n.layer;
      }
      if (own) {
        out += "<g" + layer_attr(w) + mask_attr(n.mask, w);
        if (w.mark_layers && n.layer != 0) {
          out += " data-layer-group=\"" + std::to_string(n.layer) + "\"";
        }
        if (n.opacity < 0.9995f) {
          out += " opacity=\"" + num(n.opacity) + "\"";
        }
        out += ">\n";
      }
      write_nodes(scene, n.children, out, inside);
      if (own) {
        out += "</g>\n";
      }
      return;
    }
  }
}

void write_nodes(const VectorScene &scene, const std::vector<VectorNode> &nodes, std::string &out, const Writing &w)
{
  for (const VectorNode &n : nodes) {
    write_node(scene, n, out, w);
  }
}

/* The groups drawing `layers`, wherever they are in `nodes`. */
void find_layers(const std::vector<VectorNode> &nodes, const std::set<uint64_t> &layers,
                 std::vector<const VectorNode *> &r_found)
{
  for (const VectorNode &n : nodes) {
    if (n.kind != VectorNode::Group) {
      continue;
    }
    if (n.layer != 0 && layers.contains(n.layer)) {
      r_found.push_back(&n);
    }
    find_layers(n.children, layers, r_found);
  }
}

}  // namespace

std::string svg_frame(const Document &doc, const SvgExport &options, SvgExportReport *r_report)
{
  VectorSceneOptions scene_options;
  scene_options.width = options.width;
  scene_options.height = options.height;
  scene_options.transparent = options.transparent;
  scene_options.guides = options.guides;
  scene_options.cache = options.cache;
  const VectorScene scene = vector_scene(doc, scene_options);
  OANIM_PROFILE("svg_write");
  Writing writing;
  writing.mark_layers = options.mark_layers;
  const std::string w = std::to_string(scene.width), h = std::to_string(scene.height);
  std::string defs;
  for (size_t i = 0; i < scene.masks.size(); i++) {
    defs += "<mask id=\"m" + std::to_string(i) + "\" maskUnits=\"userSpaceOnUse\" x=\"-" + w + "\" y=\"-" + h +
            "\" width=\"" + std::to_string(scene.width * 3) + "\" height=\"" + std::to_string(scene.height * 3) +
            "\">\n";
    /* (Unmarked: the canvas swaps what layers draw, not what they mask with.) */
    write_nodes(scene, scene.masks[i].content, defs, Writing{});
    defs += "</mask>\n";
  }
  std::string out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
  out += "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"" + w +
         "\" height=\"" + h + "\" viewBox=\"0 0 " + w + " " + h + "\">\n";
  if (!defs.empty()) {
    out += "<defs>\n" + defs + "</defs>\n";
  }
  write_nodes(scene, scene.nodes, out, writing);
  out += "</svg>\n";
  if (r_report) {
    r_report->fills = scene.fills;
    r_report->lines = scene.lines;
    r_report->masks = int(scene.masks.size());
    r_report->brushed = scene.brushed;
    int pictures = int(scene.pictures.size());
    r_report->pictures = pictures - scene.brushed - scene.masking;
  }
  return out;
}

std::vector<std::pair<uint64_t, std::string>> svg_layers(const Document &doc, const SvgExport &options,
                                                         const std::vector<uint64_t> &layers)
{
  VectorSceneOptions scene_options;
  scene_options.width = options.width;
  scene_options.height = options.height;
  scene_options.transparent = true;
  scene_options.guides = options.guides;
  scene_options.cache = options.cache;
  const VectorScene scene = vector_scene(doc, scene_options);
  std::vector<const VectorNode *> found;
  find_layers(scene.nodes, std::set<uint64_t>(layers.begin(), layers.end()), found);
  Writing writing;
  writing.masks = false;
  std::vector<std::pair<uint64_t, std::string>> out;
  for (const VectorNode *n : found) {
    std::string text;
    write_nodes(scene, n->children, text, writing);
    out.emplace_back(n->layer, std::move(text));
  }
  /* One that draws nothing now (all of it cut away): nothing in its group. */
  for (const uint64_t id : layers) {
    if (std::none_of(found.begin(), found.end(), [&](const VectorNode *n) { return n->layer == id; })) {
      out.emplace_back(id, std::string());
    }
  }
  return out;
}

bool svg_export_frame(const Document &doc, const std::string &path, const SvgExport &options, std::string *r_error,
                      SvgExportReport *r_report)
{
  /* As it plays: frame 0 with its pose, where it has one. */
  std::unique_ptr<Document> posed;
  if (const int frame = document_frame_played(doc, document_frame(doc)); frame != doc.frame_current) {
    posed = std::make_unique<Document>(doc);
    animation_record(*posed);
    posed->frame_current = frame;
    animation_evaluate(*posed, frame);
  }
  const std::string text = svg_frame(posed ? *posed : doc, options, r_report);
  std::ofstream out(std::filesystem::path(std::u8string(path.begin(), path.end())),
                    std::ios::binary | std::ios::trunc);
  out.write(text.data(), std::streamsize(text.size()));
  out.close();
  if (!out) {
    if (r_error) {
      *r_error = "Could not write " + path;
    }
    return false;
  }
  return true;
}

}  // namespace oanim
