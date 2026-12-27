#pragma once

/* Keymaps: data that maps key presses to operators, grouped by editor.
 * The default keymap is defined in Python (scripts/startup/oanim_keymap_default.py). */

#include <map>
#include <string>
#include <vector>

namespace oanim {

struct KeyEvent {
  /* Key name, in capitals: "A", "F3", "SPACE", "ESC", "RET", ... */
  std::string type;
  bool ctrl = false;
  bool shift = false;
  bool alt = false;

  bool operator==(const KeyEvent &other) const = default;
};

struct KeyMapItem {
  std::string idname;
  KeyEvent event;
  /* Unticked in Preferences' Keymap: kept, but its key does nothing. */
  bool active = true;
  bool operator==(const KeyMapItem &other) const = default;
};

class KeyMaps {
 public:
  /* keymap: "Window" for global shortcuts, or an editor's keymap name such as "Viewport". */
  void add(const std::string &keymap, KeyMapItem item);
  void clear() { maps_.clear(); }
  const KeyMapItem *match(const std::string &keymap, const KeyEvent &event) const;
  /* Every item for the key, in keymap order: the first whose operator can run takes it. */
  std::vector<const KeyMapItem *> match_all(const std::string &keymap, const KeyEvent &event) const;
  /* First shortcut bound to an operator, for showing in menus. Empty if none. */
  std::string shortcut_for(const std::string &idname) const;
  const std::map<std::string, std::vector<KeyMapItem>> &all() const { return maps_; }

  /* Preferences' Keymap: what the app's own keymap (the startup scripts') made is kept as the defaults, and each
   * keymap a person changed is kept whole as theirs. */
  void mark_defaults();
  const std::vector<KeyMapItem> &defaults_of(const std::string &keymap) const;
  void set_items(const std::string &keymap, std::vector<KeyMapItem> items);
  /* Back to the app's own (Restore). */
  void restore(const std::string &keymap);
  void restore_all();
  bool changed(const std::string &keymap) const;
  /* The keymaps changed, as JSON (preferences.json's "keymap"), and read back over the defaults; false if the text
   * isn't such a list. */
  std::string changes_json() const;
  bool changes_load(const std::string &text);

 private:
  std::map<std::string, std::vector<KeyMapItem>> maps_;
  std::map<std::string, std::vector<KeyMapItem>> defaults_;
  bool defaults_marked_ = false;
};

KeyMaps &keymaps();

/* "Ctrl Shift Z" style label. */
std::string key_event_label(const KeyEvent &event);

}  // namespace oanim
