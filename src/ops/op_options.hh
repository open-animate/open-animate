#pragma once

/* What each operator's options are called and do: the list the Python docs are made from. */

#include <string>
#include <vector>

namespace oanim {

struct OperatorType;

struct OpOption {
  std::string name;
  /* "bool", "int", "float", "str" or "choice". */
  std::string type;
  std::vector<std::string> choices;
  std::string description;
  /* Passed by the app itself, or an older spelling still taken: not in the docs. */
  bool internal = false;
};

const std::vector<OpOption> &operator_options(const OperatorType &ot);
/* Whether it only makes sense with a mouse (a menu, a drag), and so is left out of the docs. */
bool operator_mouse_only(const std::string &idname);
/* Every operator the lists name, for a test that each of them is there. */
std::vector<std::string> operator_options_listed();

}  // namespace oanim
