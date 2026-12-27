#pragma once

/* The Properties editor's Text tab, for the active text layer. */

namespace oanim {

struct Context;

void properties_text_tab(Context &C);
/* Whether its words are being typed: one step as the box is left ("Edit Text"). */
bool properties_words_typed();
/* Whether the mouse is over the Text tab, or a list or colour picker opened from it. */
bool text_panel_hovered();
/* Whether the eyedropper picks one of its colours. */
bool text_panel_eyedropper();

}  // namespace oanim
