#pragma once

#include <array>
#include <string>

#include "wm/context.hh"

namespace oanim {

/* Ctrl Tab's pie of tools: eight slots for each kind of active layer, clockwise from the top, each a tool or nothing
 * (-1). Kept for every project, in %LOCALAPPDATA%\OpenAnimate\<version>\tool_pie.json. */
constexpr int TOOL_PIE_SLOTS = 8;
constexpr int TOOL_PIE_KINDS = 7;
using ToolPieSlots = std::array<int, TOOL_PIE_SLOTS>;

/* A tool's name in Python and in the file ("TRANSFORM_POINTS"); and the tool of one (-1 where there is none). */
const char *tool_identifier(Tool tool);
int tool_from_identifier(const std::string &name);

/* The slots of a kind of layer (ToolSettings::tool_layer_kind's numbering). */
ToolPieSlots &tool_pie_slots(int kind);
/* Read from and written to the file (`path`, else the user's own). In background mode (tests) the user's is neither
 * read nor written. A kind the file doesn't have, or no file, is the slots the app comes with. */
void tool_pie_load(const std::string &path = "");
bool tool_pie_save(const std::string &path = "");

}  // namespace oanim
