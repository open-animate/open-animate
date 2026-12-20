#include "data/stroke_cut.hh"

#include "data/fill_area.hh"
#include "data/fill_paint.hh"
#include "data/ink_stroke.hh"
#include "data/line_cut.hh"
#include "data/vector.hh"

namespace oanim {

/* The pieces moved by `t`. */
static std::vector<FillPiece> pieces_moved(std::vector<FillPiece> pieces, const Transform2D &t)
{
  for (FillPiece &piece : pieces) {
    for (std::vector<float2> &ring : piece.rings) {
      for (float2 &p : ring) {
        p = t.apply(p);
      }
    }
  }
  return pieces;
}

bool stroke_cut_drawings(const InkStroke &ink, const EraseSettings &erase, bool selected_only,
                         const std::vector<CutDrawing> &drawings, const std::vector<CutCrossing> &crossing)
{
  if (drawings.empty()) {
    return false;
  }
  const float pixel = ink.view().pixel;
  const Transform2D from = drawings.front().world;
  bool cut = false;
  const InkSweep sweep = ink_sweep(ink.points(), ink.settings(), ink.view());
  /* The sweep in `other`'s space, and its pixel there. */
  const auto sweep_in = [&](const CutDrawing &other, Transform2D &r_to_other, float &r_pixel) {
    r_to_other = other.world.inverted();
    const Transform2D to = r_to_other * from;
    InkSweep moved = sweep;
    r_pixel = pixel * to.scale();
    const float2 x = to.apply_vector({1.0f, 0.0f}), y = to.apply_vector({0.0f, 1.0f});
    const float size = to.scale() * to.scale();
    if (std::fabs(dot(x, x) - dot(y, y)) > size * 1e-3f || std::fabs(dot(x, y)) > size * 1e-3f) {
      moved.apart = true;
      moved.to_discs = to.inverted();
      return moved;
    }
    for (float2 &c : moved.centers) {
      c = to.apply(c);
    }
    for (float &r : moved.radii) {
      r *= to.scale();
    }
    return moved;
  };
  /* Lines' Touched Part or Whole Line. */
  const auto erase_lines = [&](bool whole, bool edge_ends) {
    for (const CutDrawing &other : drawings) {
      if (other.locked) {
        continue;
      }
      Transform2D to_other;
      float other_pixel = pixel;
      const InkSweep moved = sweep_in(other, to_other, other_pixel);
      cut |= drawing_lines_erase(*other.drawing, moved, other_pixel, selected_only, whole, edge_ends);
    }
  };
  /* To Crossings: the lines it may stop at, as they were before any was cut. */
  const auto trim_lines = [&]() {
    for (const CutDrawing &other : drawings) {
      if (other.locked) {
        continue;
      }
      Transform2D to_other;
      float other_pixel = pixel;
      const InkSweep moved = sweep_in(other, to_other, other_pixel);
      std::vector<std::vector<float2>> others;
      for (const CutCrossing &c : crossing) {
        if (c.layer == other.layer) {
          continue;
        }
        for (std::vector<float2> path : c.paths) {
          for (float2 &q : path) {
            q = to_other.apply(q);
          }
          others.push_back(std::move(path));
        }
      }
      cut |= drawing_lines_trim(*other.drawing, moved, others, other_pixel, selected_only);
    }
  };
  const auto cut_fills = [&]() {
    /* A little closer than a line's: a blob is fitted again each time it grows. */
    const float tolerance = ink_tolerance(ink.settings().fidelity) * 0.6f;
    const std::vector<FillPiece> area = ink_area(ink.points(), ink.settings(), ink.view());
    if (area.empty()) {
      return;
    }
    for (const CutDrawing &other : drawings) {
      if (other.locked) {
        continue;
      }
      const Transform2D to = other.world.inverted() * from;
      cut |= drawing_fill_erase(*other.drawing, &other == &drawings.front() ? area : pieces_moved(area, to),
                                pixel * to.scale(), tolerance, selected_only);
    }
  };
  const bool edge_ends = erase.ends == EraseEnds::EraserEdge;
  if (!erase.lines()) {
    cut_fills();
  }
  else if (!erase.fills()) {
    if (erase.line == EraseLine::ToCrossings) {
      trim_lines();
    }
    else {
      erase_lines(erase.line == EraseLine::Whole, edge_ends);
    }
  }
  else if (erase.line == EraseLine::ToCrossings) {
    /* Both, To Crossings: trimmed to the crossings as they were, then the fills cut, and the outline the fills' cut
     * gave them where the eraser went taken too (as the Touched Part's are below). */
    trim_lines();
    cut_fills();
    erase_lines(false, false);
  }
  else {
    /* Both: the fills cut first, so the outline their cut gives them where the eraser went goes with the lines. */
    cut_fills();
    erase_lines(erase.line == EraseLine::Whole, edge_ends);
  }
  /* A line cut keeps no handle past its new end, here as well as after the PC's operator, so the iPad's engine
   * (which runs no operator) and the PC's preview of the cut show what the cut makes. */
  if (cut) {
    for (const CutDrawing &other : drawings) {
      if (!other.locked) {
        drawing_open_end_handles_clear(*other.drawing);
      }
    }
  }
  return cut;
}

}  // namespace oanim
