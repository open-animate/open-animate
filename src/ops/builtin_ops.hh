#pragma once

namespace oanim {

/* Registers the operators written in C++: undo, redo, quit, interface scale. */
void builtin_operators_register();

/* Edits with no step yet (a held camera move, the colour being picked) get theirs. */
void waiting_edits_push(struct Context &C);

}  // namespace oanim
