#pragma once

/* The Fill Pen and Fill Eraser: a brushed area joined to every fill of its colour it touches, and one cut out of every
 * shape it touches.
 *
 * Both work the area into a shape as the shape tree's Apply does (Clipper2 on its outline and the area): the points
 * its outline still runs through stay, with their keys, and new ones fitted to Bezier curves go in only where it
 * changed. */

#include <vector>

#include "data/fill_area.hh"

namespace oanim {

/* What a Fill Pen's paint went into, by the shapes' ids: the shape it is part of now (0: a new one), those gone into that one
 * with it, and new shapes made of it alone (told to the other side of a mirrored stroke: those it joins only where the two
 * meet). */
struct FillJoin {
  uint64_t into = 0;
  std::vector<uint64_t> others, near;
};

/* The Fill Pen: joins `area` (layer space) to every shown fill of `style`'s fill colour it touches, several becoming one
 * shape: the one at `start` (where the stroke began), or else the lowest, whose place, name, line and points stay, the
 * others' points staying where their outlines don't change. A fill under one of another look that lies over the paint is
 * left alone, as is one whose going into that shape's place would show, a material's and an open one. None to join: a
 * new shape on top. `join_from`: only shapes from this place on are joined (their number: none). `pixel`: layer units a
 * screen pixel stands for; `tolerance`: how far (screen pixels) new curves may be off.
 * `own_from`: points with ids from this on are the same stroke's, mirrored: a keyed fill moves the paint as if they weren't
 * there, so both sides' goes alike.
 * `images`: with Mirror X on, each shape's mirror image in the drawing (-1: none), which the paint's own image joins as the
 * paint does the shape: it doesn't keep another from going into the shape's place.
 * `as`: the paint is a mirrored stroke's other side, and joins these; `r_join`: what was joined. */
void drawing_fill_paint(VectorDrawing &drawing, const std::vector<FillPiece> &area, const Style &style, float pixel,
                        float tolerance, float2 start, int join_from = 0,
                        uint64_t own_from = UINT64_MAX, const std::vector<int> &images = {},
                        const FillJoin *as = nullptr, FillJoin *r_join = nullptr);

/* The Fill Eraser: cuts `area` out of the fill of every shown shape it touches, wherever the stroke started
 * (`selected_only`: the selected ones), each keeping its points where its outline doesn't change; one all cut goes. `frame`
 * is the one the drawing is shown on. False: nothing was cut. */
bool drawing_fill_erase(VectorDrawing &drawing, const std::vector<FillPiece> &area, float pixel, float tolerance,
                        bool selected_only, int frame = 0);

/* The points put into shape `s` since the drawing was `was`, where it was `shapes` (their indices there, itself first), go on
 * as the fill does where they are: they take its motion, widths and bone weights, and their handles turn with it. One outside
 * it goes on as the part by it. (Corners on the old outlines do already: drawing_shape_apply.) `pixel`: how near an
 * outline a place is on it; `frame` the one the drawing is shown on. */
void drawing_fill_points_follow(VectorDrawing &drawing, int s, const VectorDrawing &was, const std::vector<int> &shapes,
                                float pixel, int frame,
                                uint64_t own_from = UINT64_MAX);

}  // namespace oanim
