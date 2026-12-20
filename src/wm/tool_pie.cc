#include "wm/tool_pie.hh"

#include <filesystem>
#include <fstream>
#include <iterator>

#include <nlohmann/json.hpp>

#include "assets/asset_library.hh"
#include "ops/user_settings.hh"

namespace oanim {

using json = nlohmann::ordered_json;

static const char *const TOOL_NAMES[] = {"SELECT",          "SELECT_LAYER",  "CURSOR",          "ANNOTATE",
                                         "DRAW",            "SHAPE",         "KNIFE",           "WEIGHT_SELECT",
                                         "WEIGHT_PAINT",    "TRANSFORM_BONES", "TRANSFORM_POINTS", "SCULPT",
                                         "TRANSFORM_LAYER", "EDIT_TEXT",     "MOTION_PATH"};
static_assert(std::size(TOOL_NAMES) == size_t(Tool::MotionPath) + 1);

/* The kinds of layer as ToolSettings::tool_layer_kind numbers them. */
static const char *const KIND_NAMES[TOOL_PIE_KINDS] = {"VECTOR", "BONE", "GROUP", "OTHER", "TEXT", "NONE", "RASTER"};

const char *tool_identifier(Tool tool)
{
  return TOOL_NAMES[int(tool)];
}

int tool_from_identifier(const std::string &name)
{
  for (int i = 0; i < int(std::size(TOOL_NAMES)); i++) {
    if (name == TOOL_NAMES[i]) {
      return i;
    }
  }
  return -1;
}

/* What a kind of layer starts with: a drawing's eight, and for another kind those of them it has, in the same
 * places. */
static ToolPieSlots default_slots(int kind)
{
  ToolPieSlots s = {int(Tool::Select),   int(Tool::TransformLayer),  int(Tool::MotionPath), int(Tool::Annotate),
                    int(Tool::Sculpt),   int(Tool::TransformPoints), int(Tool::Draw),       int(Tool::Shape)};
  const std::string name = KIND_NAMES[kind];
  if (name == "VECTOR") {
    return s;
  }
  const bool inside = name == "BONE" || name == "GROUP", raster = name == "RASTER";
  for (int &slot : s) {
    switch (Tool(slot)) {
      case Tool::Select:
        slot = inside || raster ? slot : -1;
        break;
      case Tool::TransformLayer:
        slot = name != "NONE" ? slot : -1;
        break;
      case Tool::Sculpt:
      case Tool::TransformPoints:
        slot = inside ? slot : -1;
        break;
      case Tool::Draw:
        slot = raster ? slot : -1;
        break;
      case Tool::Shape:
        slot = -1;
        break;
      default:
        break;
    }
  }
  return s;
}

static std::array<ToolPieSlots, TOOL_PIE_KINDS> &all_slots()
{
  static std::array<ToolPieSlots, TOOL_PIE_KINDS> slots = [] {
    std::array<ToolPieSlots, TOOL_PIE_KINDS> s;
    for (int k = 0; k < TOOL_PIE_KINDS; k++) {
      s[size_t(k)] = default_slots(k);
    }
    return s;
  }();
  return slots;
}

ToolPieSlots &tool_pie_slots(int kind)
{
  return all_slots()[size_t(kind)];
}

static std::filesystem::path pie_path(const std::string &path)
{
  const std::string own = path.empty() ? settings_dir() : path;
  const std::filesystem::path p(std::u8string(own.begin(), own.end()));
  return path.empty() ? p / "tool_pie.json" : p;
}

void tool_pie_load(const std::string &path)
{
  if (path.empty() && !preferences_persistent()) {
    return;
  }
  json j;
  if (std::ifstream in(pie_path(path)); in) {
    j = json::parse(in, nullptr, false);
  }
  for (int k = 0; k < TOOL_PIE_KINDS; k++) {
    ToolPieSlots slots = default_slots(k);
    const auto it = j.is_object() ? j.find(KIND_NAMES[k]) : j.end();
    if (it != j.end() && it->is_array() && it->size() == size_t(TOOL_PIE_SLOTS)) {
      for (size_t i = 0; i < size_t(TOOL_PIE_SLOTS); i++) {
        const json &v = (*it)[i];
        slots[i] = v.is_string() ? tool_from_identifier(v.get<std::string>()) : -1;
        /* A tool used for one go (Split Curve and Select Layer were on the tool bar once) isn't kept in a slot. */
        if (slots[i] >= 0 && tool_one_go(Tool(slots[i]))) {
          slots[i] = -1;
        }
      }
    }
    tool_pie_slots(k) = slots;
  }
}

bool tool_pie_save(const std::string &path)
{
  if (path.empty() && !preferences_persistent()) {
    return true;
  }
  json j = {{"version", 1}};
  for (int k = 0; k < TOOL_PIE_KINDS; k++) {
    json slots = json::array();
    for (const int tool : tool_pie_slots(k)) {
      slots.push_back(tool >= 0 ? json(TOOL_NAMES[tool]) : json(nullptr));
    }
    j[KIND_NAMES[k]] = std::move(slots);
  }
  std::ofstream out(pie_path(path), std::ios::trunc);
  out << j.dump(2) << "\n";
  return bool(out);
}

}  // namespace oanim
