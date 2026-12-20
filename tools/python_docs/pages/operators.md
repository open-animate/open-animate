title: Write an operator
card: Turn a script into a command with a name and an undo step.
---
An operator is one command, like Duplicate Layer. Yours get a name, a shortcut if you want one, and an undo step.

## The whole script

Open a **Text Editor**, paste this in and press **Run Script**.

```python spread_layers.py
import oanim


class SpreadLayers(oanim.types.Operator):
    """Spread the picked layers in a row"""
    idname = "layer.spread"
    label = "Spread Layers"

    def execute(self, context):
        picked = [layer for layer in oanim.data.layers if layer.selected]
        if len(picked) < 2:
            return {'CANCELLED'}
        for i, layer in enumerate(picked):
            layer.location_x = i * 0.5
        return {'FINISHED'}


oanim.utils.register_class(SpreadLayers)
```

## What each part does

| Part | What it is |
| `idname` | Its name in Python, as `group.name`. This one runs with `oanim.ops.layer.spread()`. |
| `label` | Its name in the app. |
| `execute` | The work itself. Return `{'FINISHED'}`, or `{'CANCELLED'}` if nothing changed. |

The text in quotes under `class` is its tooltip.

Running it is one undo step. If yours changes nothing in the file, such as one that only prints, add `undo = False`.

## Try it

Pick a few layers in the Layers editor, then run it from the Python Console:

```python Python Console
oanim.ops.layer.spread()
```

Ctrl Z takes the whole move back in one go.

> **Nothing moved?** The script works on picked layers only. Click one, then Ctrl click the others.

## Only when it can run

Add a `poll` to say when it makes sense. When it returns `False`, the operator doesn't run.

```python spread_poll.py
import oanim


class CenterLayer(oanim.types.Operator):
    """Put the active layer back in the middle"""
    idname = "layer.center"
    label = "Center Layer"

    @classmethod
    def poll(cls, context):
        return oanim.data.layers.active is not None

    def execute(self, context):
        layer = oanim.data.layers.active
        layer.location_x = layer.location_y = 0
        return {'FINISHED'}


oanim.utils.register_class(CenterLayer)
```

## Why not a plain script?

A plain script has no undo step of its own: what it changes joins the step of whichever command runs next. An operator undoes in one step.

Operators of your own can't take options yet, only the ones that come with the app.
