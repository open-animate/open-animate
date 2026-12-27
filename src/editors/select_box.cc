#include "editors/select_box.hh"
#include "editors/ui.hh"
#include "ui/icons.hh"
#include "ui/theme.hh"
#include "ui/ui_colors.hh"

#include <algorithm>
#include <cmath>

namespace oanim {

SelectBoxKind select_box_kind(bool shift, bool ctrl, bool alt, bool alt_removes)
{
  if (ctrl || (alt && alt_removes)) {
    return SelectBoxKind::Remove;
  }
  return shift ? SelectBoxKind::Add : SelectBoxKind::Set;
}

SelectBoxKind select_box_kind_now(bool alt_removes)
{
  const ImGuiIO &io = ImGui::GetIO();
  return select_box_kind(io.KeyShift, io.KeyCtrl, io.KeyAlt, alt_removes);
}

/* A dashed line: dashes of 5 pixels, gaps of 4. */
static void dashed_line(ImDrawList *dl, ImVec2 p, ImVec2 q, ImU32 color)
{
  const float dx = q.x - p.x, dy = q.y - p.y;
  const float length = std::sqrt(dx * dx + dy * dy);
  if (length < 1e-3f || !(length < 1e5f)) {
    return;
  }
  const float ux = dx / length, uy = dy / length;
  for (float s = 0.0f; s < length; s += 9.0f) {
    const float e = std::min(s + 5.0f, length);
    dl->AddLine(ImVec2(p.x + ux * s, p.y + uy * s), ImVec2(p.x + ux * e, p.y + uy * e), color);
  }
}

void select_box_draw(ImDrawList *dl, ImVec2 a, ImVec2 b, SelectBoxKind kind)
{
  const ImVec2 lo(std::min(a.x, b.x), std::min(a.y, b.y)), hi(std::max(a.x, b.x), std::max(a.y, b.y));
  if (kind == SelectBoxKind::Remove) {
    const ImU32 line = ui_col(UiColor::CanvasBoxRemoveLine);
    dl->AddRectFilled(lo, hi, ui_col(UiColor::CanvasBoxRemoveFill));
    dashed_line(dl, lo, ImVec2(hi.x, lo.y), line);
    dashed_line(dl, ImVec2(hi.x, lo.y), hi, line);
    dashed_line(dl, hi, ImVec2(lo.x, hi.y), line);
    dashed_line(dl, ImVec2(lo.x, hi.y), lo, line);
  }
  else {
    dl->AddRectFilled(lo, hi, ui_col(UiColor::CanvasBoxFill));
    dl->AddRect(lo, hi, ui_col(UiColor::CanvasBoxLine));
  }
  if (kind == SelectBoxKind::Set) {
    return;
  }
  /* A small tag past the corner the mouse holds, clear of the cursor: a sign icon (a text "-" is a speck). */
  const ImVec2 at(b.x + 12.0f, b.y + 12.0f);
  const float size = 14.0f, half = size * 0.5f;
  dl->AddRectFilled(at, ImVec2(at.x + size, at.y + size),
                    kind == SelectBoxKind::Add ? ui_col(UiColor::AccentFill) : ui_col(UiColor::CanvasBoxRemoveTag), 3.0f);
  /* The app's plus and minus icons, a 16 grid's sign drawn a little bigger than the tag so it fills it as the lines
   * did. */
  const IconOnScope icon_on(kind == SelectBoxKind::Add ? IconOn::Accent : IconOn::Plain);
  ui_icon_centered(dl, kind == SelectBoxKind::Add ? "plus" : "minus", ImVec2(at.x + half, at.y + half), size + 2.0f,
                   ui_col(UiColor::CanvasBoxTagIcon));
}

bool select_box_cancelled()
{
  return ui_drag_let_go();
}

}  // namespace oanim
