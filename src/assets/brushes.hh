#pragma once

/* Brush shapes: the stamp images a brushed line is painted with (dabs placed along it by the
 * brush's settings, which live in the shape's style and in presets, never in the shape).
 *
 * - <library>/Brush Shapes/Name.png: a shape of one image.
 * - <library>/Brush Shapes/Name/: a folder of PNGs, a multi-image shape, used in turn (or at
 *   random) along the line.
 * - The built-in Round tip, drawn by the app (BRUSH_ROUND_TIP).
 *
 * Images are dark ink on white (darkness is coverage), or coloured with alpha for colour brushes.
 * A library from before (version 1, brush pictures in Brushes/) is left as it is. */

#include <cstdint>
#include <string>
#include <vector>

#include "data/vector.hh"

namespace oanim {

struct BrushImage {
  int width = 0, height = 0;
  /* Premultiplied RGBA. Ink brushes are white with coverage as alpha (the line colour tints
   * them); colour brushes keep their colours. */
  std::vector<uint8_t> rgba;
  /* Unique for the life of the app: lets the GPU side cache a texture per image. */
  uint64_t id = 0;
  /* How many times it was halved to load (BRUSH_PICTURE_HALVINGS at most): so many fewer a stamp drawn small may be
   * read halved further. */
  int halved = 0;
};
/* The most times a tip's picture is halved, to load it and to read it small, both together. */
inline constexpr int BRUSH_PICTURE_HALVINGS = 2;

/* An image file's pixels as image_load reads them: RGBA, row after row, made smaller where over `max_size` squared's
 * worth (`reduced`), a tip's by whole halvings (`halved`). The PC decodes them (SDL); the iPad's page (src/web) is given the PC's, brush_image_pixels_put. */
struct BrushImagePixels {
  int width = 0, height = 0;
  std::vector<uint8_t> rgba;
  bool reduced = false;
  int halved = 0;
};
bool brush_image_pixels(const std::string &file, const std::string *bytes, int max_size, BrushImagePixels &r,
                        bool tip = false);
#ifdef __EMSCRIPTEN__
void brush_image_pixels_put(const std::string &file, int max_size, BrushImagePixels pixels);
#endif

struct Grain;
struct Brush {
  std::string name;
  /* The settings a shape starts a line with when none are given (the defaults, named for it). */
  BrushSettings defaults;
  /* Image files (UTF-8 paths), in the order a multi-brush uses them. */
  std::vector<std::string> files;
  /* Or the images themselves (PNG bytes): a shape a file preset carries (assets/brush_presets.hh). */
  std::vector<std::string> data;
  /* Loaded on first use (brush_images), and whether any was made smaller to load. */
  mutable std::vector<BrushImage> images;
  mutable bool loaded = false;
  mutable bool reduced = false;
  /* Where `reduced`, the same pictures at their own size (up to IMAGE_FULL_SIZE's worth), loaded when first asked for
   * (brush_images_full): what a line stamped finer than the document's pixels (zoomed in) draws with. */
  mutable std::vector<BrushImage> images_full;
  mutable bool loaded_full = false;
  /* Any image has colour of its own: drawn in its colours unless the style tints it. */
  mutable bool is_color = false;
  /* The same pictures read as Ink ([0]) or as Color ([1]) for a brush whose Image Mode says so (brush_images_read),
   * loaded when first asked for. */
  struct ReadAs {
    std::vector<BrushImage> images, images_full;
    bool loaded = false, loaded_full = false;
  };
  mutable ReadAs read_as[2];
  /* The built-in Round tip: its image is drawn by the app, faded by the settings' falloff. */
  bool round_tip = false;
};

/* The built-in Round tip's name (brush_find finds it; it's in no library, so it's never missing). */
/* The spacing a brush given the Round tip takes: tight, so the line reads as a line. */
inline constexpr float BRUSH_ROUND_SPACING = 0.02f;
/* Every brush that draws a new line has a tip: one with none (a solid line, from before) takes the Round tip. */
inline void brush_tip_required(BrushSettings &b)
{
  if (b.name.empty()) {
    b.name = BRUSH_ROUND_TIP;
    b.spacing = BRUSH_ROUND_SPACING;
    brush_tip_order_set(b, int(BrushTipOrder::InTurn));
    /* Built up to the line's opacity and no further, as the solid line it was. */
    b.rendering = int(BrushRendering::LightGlaze);
  }
}
/* A shape's name as the UI shows it ("Round" for the built-in tip). */
std::string brush_display_name(const std::string &name);
/* The images a line with `settings` is drawn with: the brush's or the Round tip, each faded out to its edge by the
 * falloff (its Hardness), made when first asked for. Those made for a falloff nothing has asked for in a while (a
 * Custom curve edited on) are let go. */
const std::vector<BrushImage> &brush_tip_images(const Brush &brush, const BrushSettings &settings, bool full = false);
/* (`full`: from brush_images_full, for a line stamped finer than the document's pixels, zoomed in.) The brush's
 * pictures at their own size, up to IMAGE_FULL_SIZE's worth (brush_images where none was made smaller to load, or one
 * can't be read again). */
const std::vector<BrushImage> &brush_images_full(const Brush &brush);
/* The brush's pictures read as `mode` (BrushTipImageMode; Auto is brush_images / brush_images_full). */
const std::vector<BrushImage> &brush_images_read(const Brush &brush, int mode, bool full = false);
/* Whether a line with `settings` draws `brush`'s pictures in their own colours (its Image Mode, else whether they
 * have colour): what brush_tip_colors is given. */
bool brush_tip_is_color(const Brush &brush, const BrushSettings &settings);
/* The ids of the images brush_tip_images has let go since `cursor` (a count of them, which moves on), for a texture
 * cache to free. */
void brush_tip_images_dropped(uint64_t &cursor, std::vector<uint64_t> &r_ids);

/* How strong a stamp drawn with `settings` is `t` of the way from its middle (0) to its edge (1): its falloff (Random
 * the same for each `seed`, a pixel), 0-1. */
float brush_falloff_at(const BrushSettings &settings, float t, int seed);
/* A falloff's shape as Bezier points, what Custom starts from when picked after it: exact for Constant, Smooth, Inverse
 * Square, Sharp and Linear, close for Sphere and Root; Random as Linear, Custom Smooth. */
TimingCurve brush_falloff_curve(BrushFalloff falloff);
/* A taper's shape as a Custom curve, from its tip (x 0, nothing) to the line's width (x 1): Hardness's curve of the
 * shape read from the edge in. */
TimingCurve taper_shape_curve(BrushFalloff shape);
/* Its name in the menu ("Inverse Square"). */
const char *brush_falloff_name(BrushFalloff falloff);
/* A Custom curve as a script gives and reads it: "x,y,in_x,in_y,out_x,out_y,aligned" for each point, ";" between
 * (handles as offsets from their point, aligned 1 or 0); "" for none. Parsing fails on anything else. */
std::string brush_falloff_curve_string(const TimingCurve &curve);
bool brush_falloff_curve_parse(const std::string &text, TimingCurve &r_curve);

/* The shapes in the asset library, sorted by name. */
const std::vector<Brush> &brushes();
const Brush *brush_find(const std::string &name);
/* Changes whenever what brush_find finds may have (the library rescanned, file presets' shapes set). */
uint64_t brushes_generation();
/* Rescans the library's Brush Shapes (upgrading a version 1 library first) and its presets. */
void brushes_reload();
/* Reads a Brush Shapes folder into `r_brushes`. */
void brushes_scan(const std::string &folder, std::vector<Brush> &r_brushes);
/* The brush's images, loaded (and scaled to at most 256 by 256 pixels' worth) on first use. Empty if none
 * could be read. */
const std::vector<BrushImage> &brush_images(const Brush &brush);
/* A brush's pictures' pixels as brush_images loads them (at most brush_picture_max_size by as many pixels' worth), and
 * (`r_bytes`) the bytes each is read from: what the iPad's engine is sent, under a hash of them. False: one couldn't
 * be read. */
bool brush_pictures_pixels(const Brush &brush, std::vector<BrushImagePixels> &r_pixels,
                           std::vector<std::string> *r_bytes = nullptr);
int brush_picture_max_size();
/* Whether file name `a` comes before `b` among a brush's pictures (numbers by their value, "Tip.png" before
 * "Tip 2.png"). */
bool picture_name_before(const std::string &a, const std::string &b);
/* The shapes file presets carry, found by brush_find when the library has none by that name. */
void brushes_set_packed(std::vector<Brush> packed);
/* A shape's images as file names and PNG bytes (read from its files, or its own copies). False when
 * there's no such shape or a file can't be read. */
bool brush_shape_bytes(const std::string &name, std::vector<std::string> &r_files, std::vector<std::string> &r_data);
/* The tips and papers open files carry (assets/brush_carry.hh), kept for the session: found by name (brush_find,
 * grain_image) where the library has none. One already kept by that name stays. */
void brush_carry(Brush brush);
void grain_carry(Grain grain);
const Brush *brush_carried(const std::string &name);
const Grain *grain_carried(const std::string &name);
/* A paper's PNG as it was, the library's or a carried one. False: there's none, or it can't be read. */
bool grain_bytes(const std::string &name, std::string &r_bytes);
/* Whether the library (not a file preset) has a shape by this name. */
const Brush *brush_find_in_library(const std::string &name);

/* A grain: a picture a brush's stamps are printed through (BrushSettings::grain_name), tiling, read as an ink image
 * (dark is where paint doesn't take). PNGs in the library's Grains folder, then those that come with the app (a
 * library one of the same name winning); read with brushes_reload. */
struct Grain {
  std::string name;
  std::string file;
  /* Its PNG's bytes, for one in no file (a pack's, brushes_set_guests). */
  std::string data;
  mutable BrushImage image;
  mutable bool loaded = false;
};
const std::vector<Grain> &grains();
void grains_reload();
/* Tips and grains in no library, for the previews of brushes not imported yet: found by brush_find and grain_image under
 * names that start with BRUSH_GUEST, which no library's can. Each call replaces the last one's. */
inline constexpr char BRUSH_GUEST = '\x01';
void brushes_set_guests(std::vector<Brush> tips, std::vector<Grain> papers);
/* Its picture (loaded on first use, at most 512 pixels), or nullptr when there's none of that name or it can't be
 * read. */
const BrushImage *grain_image(const std::string &name);
/* A grain's file's pixels as grain_image reads them (before it makes them an ink image): what the iPad's engine is
 * sent of it. False when there's none of that name or it can't be read. */
bool grain_pixels(const std::string &name, BrushImagePixels &r);
#ifdef __EMSCRIPTEN__
/* The iPad's engine: a grain by name, its pixels as the PC read them (grain_pixels), in place of one of that name. */
void grain_put(const std::string &name, BrushImagePixels pixels);
#endif

}  // namespace oanim
