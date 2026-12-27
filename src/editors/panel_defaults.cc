/* SPDX-License-Identifier: GPL-3.0-or-later */

/* The Properties cards' built-in layout: which start folded and each tab's order, where a file hasn't said
 * otherwise (Document::ui_open, ui_panel_order). Set for every tab of every layer kind. A key without a tab ("Properties/Transform") is every tab's card of that name, as a fold kept before
 * the tabs folded apart is (ui_fold_scope_set). */

#include "editors/editors.hh"

#include <map>

namespace oanim {

static const std::map<std::string, bool> &fold_defaults()
{
  static const std::map<std::string, bool> folds = {
#include "editors/panel_defaults_folds.inc"
  };
  return folds;
}

static const std::map<std::string, std::vector<std::string>> &order_defaults()
{
  static const std::map<std::string, std::vector<std::string>> orders = {
#include "editors/panel_defaults_order.inc"
  };
  return orders;
}

bool ui_fold_default(const std::string &key, const std::string &before, bool default_open)
{
  const std::map<std::string, bool> &folds = fold_defaults();
  if (const auto it = folds.find(key); it != folds.end()) {
    return it->second;
  }
  if (const auto it = folds.find(before); !before.empty() && it != folds.end()) {
    return it->second;
  }
  return default_open;
}

const std::vector<std::string> *ui_panel_order_default(const std::string &scope)
{
  const auto &orders = order_defaults();
  const auto it = orders.find(scope);
  return it == orders.end() ? nullptr : &it->second;
}

}  // namespace oanim
