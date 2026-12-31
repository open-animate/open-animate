#pragma once

namespace oanim {

/* Registers the operators written in C++: undo, redo, quit, interface scale. */
void builtin_operators_register();

/* Edits with no step yet (a held camera move, the colour being picked) get theirs. */
void waiting_edits_push(struct Context &C);
/* The document going to another frame, before what it had there is recorded: a colour being picked gets its step on the
 * frame it was picked on, as if the picker had closed there. Nothing where the frame is the one shown. */
void picked_color_frame_left(struct Context &C);

}  // namespace oanim
