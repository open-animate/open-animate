#include "wm/keymap.hh"

#include <nlohmann/json.hpp>

namespace oanim {

KeyMaps &keymaps()
{
  static KeyMaps maps;
  return maps;
}

void KeyMaps::add(const std::string &keymap, KeyMapItem item)
{
  std::vector<KeyMapItem> &items = maps_[keymap];
  /* Re-adding an operator's key replaces it; other operators can share the key
   * (the first that can run takes it: X deletes points in a drawing and bones in a bone layer). */
  std::erase_if(items, [&](const KeyMapItem &existing) {
    return existing.event == item.event && existing.idname == item.idname;
  });
  items.push_back(std::move(item));
}

const KeyMapItem *KeyMaps::match(const std::string &keymap, const KeyEvent &event) const
{
  auto it = maps_.find(keymap);
  if (it == maps_.end()) {
    return nullptr;
  }
  for (const KeyMapItem &item : it->second) {
    if (item.active && item.event == event) {
      return &item;
    }
  }
  return nullptr;
}

std::vector<const KeyMapItem *> KeyMaps::match_all(const std::string &keymap, const KeyEvent &event) const
{
  std::vector<const KeyMapItem *> found;
  if (auto it = maps_.find(keymap); it != maps_.end()) {
    for (const KeyMapItem &item : it->second) {
      if (item.active && item.event == event) {
        found.push_back(&item);
      }
    }
  }
  return found;
}

std::string KeyMaps::shortcut_for(const std::string &idname) const
{
  for (const auto &[name, items] : maps_) {
    for (const KeyMapItem &item : items) {
      if (item.active && item.idname == idname && !item.event.type.empty()) {
        return key_event_label(item.event);
      }
    }
  }
  return {};
}

const std::vector<KeyMapItem> &KeyMaps::defaults_of(const std::string &keymap) const
{
  static const std::vector<KeyMapItem> none;
  auto it = defaults_.find(keymap);
  return it == defaults_.end() ? none : it->second;
}

void KeyMaps::set_items(const std::string &keymap, std::vector<KeyMapItem> items)
{
  maps_[keymap] = std::move(items);
}

void KeyMaps::restore(const std::string &keymap)
{
  if (auto it = defaults_.find(keymap); it != defaults_.end()) {
    maps_[keymap] = it->second;
  }
  else {
    maps_.erase(keymap);
  }
}

void KeyMaps::restore_all()
{
  maps_ = defaults_;
}

bool KeyMaps::changed(const std::string &keymap) const
{
  static const std::vector<KeyMapItem> none;
  auto it = maps_.find(keymap);
  return (it == maps_.end() ? none : it->second) != defaults_of(keymap);
}

std::string KeyMaps::changes_json() const
{
  using json = nlohmann::ordered_json;
  json list = json::array();
  for (const auto &[name, items] : maps_) {
    if (!changed(name)) {
      continue;
    }
    json js = json::array();
    for (const KeyMapItem &item : items) {
      js.push_back({{"idname", item.idname},
                    {"type", item.event.type},
                    {"ctrl", item.event.ctrl},
                    {"shift", item.event.shift},
                    {"alt", item.event.alt},
                    {"active", item.active}});
    }
    list.push_back({{"keymap", name}, {"items", js}});
  }
  return list.empty() ? std::string() : list.dump();
}

bool KeyMaps::changes_load(const std::string &text)
{
  using json = nlohmann::ordered_json;
  const json list = json::parse(text, nullptr, false);
  if (!list.is_array()) {
    return false;
  }
  maps_ = defaults_;
  for (const json &entry : list) {
    if (!entry.is_object() || !entry.contains("keymap") || !entry["keymap"].is_string() || !entry.contains("items") ||
        !entry["items"].is_array())
    {
      continue;
    }
    std::vector<KeyMapItem> items;
    for (const json &j : entry["items"]) {
      if (!j.is_object()) {
        continue;
      }
      KeyMapItem item;
      item.idname = j.value("idname", std::string());
      item.event.type = j.value("type", std::string());
      item.event.ctrl = j.value("ctrl", false);
      item.event.shift = j.value("shift", false);
      item.event.alt = j.value("alt", false);
      item.active = j.value("active", true);
      items.push_back(std::move(item));
    }
    maps_[entry["keymap"].get<std::string>()] = std::move(items);
  }
  return true;
}

std::string key_event_label(const KeyEvent &event)
{
  std::string label;
  if (event.ctrl) {
    label += "Ctrl ";
  }
  if (event.shift) {
    label += "Shift ";
  }
  if (event.alt) {
    label += "Alt ";
  }
  return label + event.type;
}

}  // namespace oanim
