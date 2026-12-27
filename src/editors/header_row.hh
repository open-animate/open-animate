#pragma once

/* A header's row of buttons and fields that slides sideways when it is wider than its room, and the same up and down for
 * a column of buttons. The wheel over it, a middle-button drag and a trackpad's two fingers move it; with Ctrl the wheel
 * is a number field's. Where there is more, the row fades out at that edge. A row that fits stays as it is and leaves the
 * wheel alone.
 *
 * Nothing is ever folded away, squeezed or dropped for want of room: a header lays everything out at its full size and
 * this moves it. Each row keeps its own place while the app is open (not saved, no undo step). */

#include <map>
#include <string>

struct ImVec2;

namespace oanim {

/* The row being drawn, as it is slid: where it starts, and where its room ends when it all fits. */
struct HeaderRow {
  float x = 0.0f;
  float right = 0.0f;
  /* Wider than its room, as drawn last. */
  bool over = false;
};

/* Starts the row `name` (its own in this window) across `min` to `max`; `back` is what is behind it, for the fade.
 * What follows is laid out from `x` on and cut at the edges. `input` off: the wheel is something else's now (a grab under
 * way). `cover`: there is something under the header that would take the mouse between its items (a canvas), so they
 * need covering while it slides. The cursor goes to its start; one row at a time. */
HeaderRow header_row_begin(const char *name, ImVec2 min, ImVec2 max, unsigned int back, bool input = true, bool cover = false);
/* Ends it, `pad` after its last item. */
void header_row_end(float pad);
/* How far the row being drawn is slid (0: none is). */
float header_row_shift();
/* Moves the cursor to where `width` ends `pad` short of the room's right edge, or leaves it where it is when what came
 * before reaches that far: what sits at the right follows on in the row when there is no room. */
void header_row_right(float width, float pad);
/* The room left from the cursor to `pad` short of the room's right edge, for a field that takes what there is of it
 * (never less than it is useful at: past that the row slides). */
float header_row_room(float pad);
/* Slides the row so the last item is in sight (a field a key jumps to). */
void header_row_reveal();

/* Columns of buttons, the tallest `content`, in the room from `min` to `max`, slid up and down the same way: how far they are
 * slid. Drawn between these, moved up by that. Each is `width` across and `gap` from the next (what shows between them
 * doesn't fade). */
float header_column_begin(const char *name, ImVec2 min, ImVec2 max, float content, bool input = true);
void header_column_end(unsigned int back, float width, float gap);

/* For the tests: each row and column drawn in the last frames, by its window and name. */
struct HeaderRowPlace {
  float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
  float scroll = 0.0f, content = 0.0f;
};
std::map<std::string, HeaderRowPlace> header_rows_shown();

}  // namespace oanim
