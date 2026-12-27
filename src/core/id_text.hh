#pragma once

/* Things named to an operator: a name as typed, or an id. A name can be a number too (a drawing or a bone called "3"), so
 * what the panels send, which know the id, is written "#3": only ever the id, looked at before any name. */

#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>

namespace oanim {

inline std::string id_text(uint64_t id)
{
  return "#" + std::to_string(id);
}

/* The id "#3" names; none for any other text. */
inline std::optional<uint64_t> id_from_text(const std::string &text)
{
  if (text.size() < 2 || text[0] != '#' || text.find_first_not_of("0123456789", 1) != std::string::npos) {
    return std::nullopt;
  }
  return uint64_t(std::strtoull(text.c_str() + 1, nullptr, 10));
}

}  // namespace oanim
