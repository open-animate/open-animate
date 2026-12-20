"""Key bindings. A keymap is "Window" for global shortcuts or an editor name such as "Viewport".

Key names are event type names: "A", "F3", "SPACE", "ESC", "RET", "DEL", "TAB", "LEFT_ARROW", ...
"""

import _oanim


def add(keymap, idname, type, *, ctrl=False, shift=False, alt=False):
    """Bind a key to an operator. Binding the same key again replaces the old binding."""
    _oanim.keymap_add(keymap, idname, type, ctrl, shift, alt)


def items():
    """All bindings as (keymap, operator idname, key label) tuples."""
    return _oanim.keymap_items()


def changes():
    """The shortcuts changed in Preferences > Keymap, as JSON: each changed keymap whole."""
    return _oanim.keymap_changes() or "[]"


def load_changes(text):
    """Put back shortcuts changed in Preferences > Keymap (what Export... writes), and keep them in the preferences.
    Keymaps the text leaves out go back as the app has them."""
    if not _oanim.keymap_load_changes(text):
        raise ValueError("not a keymap's changes")
