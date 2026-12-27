title: Add a shortcut
card: Put your command on a key, everywhere or in one editor.
---
Any operator can go on a key: the ones in the app, and your own.

## Pick a key

```python shortcut.py
import oanim

oanim.keymap.add("Window", "layer.new_raster", "F6")
```

Run it, then press F6. You get a new raster layer.

The first name is where the key works. `Window` is everywhere. An editor's name, such as `Viewport`, `Timeline`, `Layers` or `Text Editor`, is only with the mouse over that editor.

## With Ctrl, Shift or Alt

```python shortcut_shift.py
import oanim

oanim.keymap.add("Viewport", "layer.duplicate", "F6", shift=True)
```

Letters go by their capital, such as `A`. Other keys have names like `F5`, `SPACE`, `TAB`, `ESC`, `RET`, `DEL` and `LEFT_ARROW`.

> **A key already in use?** It gets the new operator instead of the old one. Spell the operator and the key as shown: a misspelled one does nothing, with no error.

## See what is taken

```python list_shortcuts.py
import oanim

for keymap, idname, key in oanim.keymap.items():
    print(f"{keymap:12} {key:16} {idname}")
```

## Keep it for next time

Shortcuts and operators added by a script last until Open Animate closes. To have them every time, save the script in your startup folder:

```text
%LOCALAPPDATA%\OpenAnimate\0.1\scripts\startup
```

Make the folder if it isn't there. Each Python file in it runs when Open Animate starts, and its `register` function is called:

```python my_tools.py
import oanim


class HideOthers(oanim.types.Operator):
    """Hide every layer but the active one"""
    idname = "layer.hide_others"
    label = "Hide Others"

    def execute(self, context):
        active = oanim.data.layers.active
        for layer in oanim.data.layers:
            layer.visible = layer == active
        return {'FINISHED'}


def register():
    oanim.utils.register_class(HideOthers)
    oanim.keymap.add("Viewport", "layer.hide_others", "F7")
```
