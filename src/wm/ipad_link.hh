#pragma once

/* Draw on iPad's side in Open Animate (the server is wm/ipad_server.hh; the messages are oanim.ipad's): the canvas
 * the iPad shows, and its Pencil's strokes drawn by this side's own Stroke Pen, so a line drawn on the iPad is the
 * line the viewport would make of the same hand.
 *
 * The iPad's canvas is the camera's frame as Render Frame draws it, `width` x `height` pixels, y down: its points
 * come in in those pixels and go back the same way. */

#include <cstdint>
#include <string>
#include <vector>

#include "core/math.hh"
#include "web/ipad_live.hh"

namespace oanim {

struct Context;
struct Document;

/* Document space to the canvas's pixels. */
Transform2D ipad_canvas_transform(const Document &doc, int width, int height);

/* The canvas as a message: {"t":"canvas","w","h","svg","frame","onion":[{"c":[r,g,b,a],"lines":[[x,y,...],...]}]},
 * the onion skins being the viewport's (the drawings being edited, on the frames around). Layers drawn as in the last
 * canvas are taken from it (VectorSceneCache) unless `cached` is off. */
std::string ipad_canvas_message(Context &C, int width, int height, bool cached = true);
/* In the last canvas made with the cache: layers' shapes taken from it, and worked out. */
void ipad_canvas_cache_counts(int *r_reused, int *r_made, int *r_lines_reused = nullptr, int *r_lines_made = nullptr);


/* Why the iPad can't draw now ("" when it can): as the viewport, only with the Draw tool, on the setup frame, on a
 * drawing being edited, and with a pen that draws by dragging. */
std::string ipad_draw_refused(Context &C);
/* Starts a stroke as the viewport's press does: the pen, or its eraser end (`eraser`) as Ctrl does. `zoom` is the
 * iPad's screen pixels per canvas pixel, so a pen sized on screen is that size on the iPad. "" when started, else
 * why not. */
std::string ipad_stroke_begin(Context &C, int width, int height, float zoom, bool eraser);
/* Adds samples, and gives the message showing the line as it now stands ("" with no stroke): what changed since the
 * last, {"t":"live","kind":"line"|"dabs",...}. */
std::string ipad_stroke_add(Context &C, const std::vector<IpadSample> &samples);
/* Ends it as the viewport's release does: the undo step's name it made ("Draw", "Erase Line", ...), "" for none. */
std::string ipad_stroke_end(Context &C);
/* While an eraser's or the Trimmer's stroke is drawn: the canvas (as ipad_canvas_message's) with what it has cut so
 * far, the document left as it was; empty when it cuts nothing yet (or isn't one). */
std::string ipad_stroke_cut_canvas(Context &C, int width, int height);
void ipad_stroke_cancel();
/* What the iPad's own engine (web/engine_web.cc) makes a stroke's live line from, as ipad_stroke_begin would begin it
 * now: {"setup", "to_canvas": [a, b, c, d, tx, ty], "layer", "shapes", "brushes": [{"name", "hash"}]}, or "{}" when the
 * iPad can't draw. */
std::string ipad_engine_context(Context &C, int width, int height);
/* The raster selection, for the engine's strokes on a raster layer to stay in: {"t": "engine_selection", "serial" (0:
 * nothing selected), "pixel_size", "x0", "y0", "w", "h", "outside", "px" (deflated, base64)}. */
std::string ipad_engine_selection(Context &C);
/* The drawing guides and the active layer's Mirror X axis, for the page to show over the canvas as the viewport does:
 * {"t": "guides", "hue", "opacity", "lines": [[x, y, x, y]], "ants" (the raster selection's edge, as "lines"),
 * "axis": [x, y, way x, way y] or null}, canvas pixels. */
std::string ipad_guides_message(Context &C, int width, int height);
/* What the iPad's engine draws with once each of the pens `names` is picked (draw.preset_load), so a pen picked there
 * draws at once: {name: {"setup", "brushes"}}, as ipad_engine_context's; names of no pen left out. */
std::string ipad_engine_pens(Context &C, const std::vector<std::string> &names);
/* A brush as the iPad's engine is sent it once (web/engine_web.cc's "brush"), and the hash it is kept under there
 * ("round" for the Round tip, the engine's own; "" for none). */
std::string ipad_engine_brush(const std::string &name);
/* What an eraser's stroke on the active layer cuts, for the iPad's engine to cut as it goes: {"active", "layers" (the
 * drawings it cuts, the active one's first), "doc" (a document of those layers and the layers around them, without
 * masks, as the file writes one)}; "{}" when the iPad can't erase there itself. */
std::string ipad_engine_scene(Context &C);
/* The whole document, as the file writes it, for the engine's renderer on the iPad ("view"): {"grains": [{"name",
 * "hash"}] (those its lines are printed through), "doc"}. */
std::string ipad_engine_view(Context &C);
/* The document for the engine's renderer on the iPad, sent a layer at a time: {"t":"view", "w", "h", "frame",
 * "to_canvas", "shell" (the document without its layers, when it changed), "tree" ([id] or [id, [children]] for each
 * layer, in order), "blob" ([[id, bytes]] for the layers changed since sent, up to `budget` bytes of them, the active
 * layer first: each without its children, as the file writes it but in CBOR, one after another in r_blob, sent as a
 * binary message after this one), "hashes" ({id: hash} of those sent: the page keeps layers by hash), "stored" ({id: hash} of those the page said it kept, ipad_view_have), "raster" ({entry: tile bytes, base64}
 * for the sent raster layers' tiles changed since sent), "more" (true: layers left for the next), "grains" and
 * "brushes" ([{"name", "hash"}] its lines use), "onion" (as the canvas message's, Wireframe ones), "ghosts" (the layers whose Faded ones show)}. */
std::string ipad_engine_view_message(Context &C, int width, int height, std::string &r_blob,
                                     size_t budget = size_t(2) << 20, bool *r_more = nullptr);
/* Layers the page kept from an earlier visit, by the hashes their view messages named. */
void ipad_view_have(const std::vector<std::string> &hashes);
/* The page's view at rest: the canvas's pixels it shows (x0, y0 to x1, y1) and the screen's pixels a canvas pixel
 * takes (0: unset, the whole canvas a screen pixel a canvas pixel). Raster layers are sent for it (those tiles, at that
 * level of detail). */
void ipad_view_rect(float x0, float y0, float x1, float y1, float scale);
/* While the page's view is incomplete (layers still coming): the frame rendered here, {"t":"standin", "w", "h",
 * "frame", "png" (base64)}; "" without a window to render with. */
std::string ipad_standin_message(Context &C, int width, int height);
/* The pictures media layers show now that weren't sent: {"t":"engine_media", "file", "w", "h", "rgba" (deflated,
 * base64)}. */
std::vector<std::string> ipad_engine_media_messages(Context &C);
/* The pages have none of it (a page connected, or one lost track): the next view message sends everything. */
void ipad_view_reset();
/* A grain as the iPad's engine is sent it once ("grain"): {"name", "hash", "w", "h", "reduced", "rgba" (deflated,
 * base64)}, "{}" for none of that name. */
std::string ipad_engine_grain(const std::string &name);
std::string ipad_engine_brush_hash(const std::string &name);
bool ipad_stroke_active();
/* The brush images sent so far are forgotten (a page connecting has none of them). */
void ipad_images_reset();

/* The Draw shelf's tiles, `size` pixels square, for each tile's pen (draw_shelf_pen): [{"name","rects","strokes","dots"}, ...]. */
std::string ipad_tiles_json(Context &C, float size);
/* The brush button's picture: the line brush along a short line `width` x `height` pixels, as a "live" message's
 * body ({"kind":"line"|"dabs",...}). */
std::string ipad_brush_preview_json(Context &C, float width, float height);
/* Gives the Draw tool's line the brush shape `name` ("" plain), its other brush settings as they are. */
void ipad_brush_shape_set(Context &C, const std::string &name);

/* Each frame, from the main loop: the pages' messages handled (oanim.ipad). */
void ipad_process(Context &C);

/* wm.ipad_draw_start and wm.ipad_draw_stop. */
void ipad_operators_register();
/* The Draw on iPad window (Window > Draw on iPad...): the QR code to scan, the address, who is connected, Stop. */
bool ipad_window_shown();
void ipad_window_draw(Context &C);
/* The port the server asks for first. */
inline constexpr int IPAD_PORT = 8765;

}  // namespace oanim
