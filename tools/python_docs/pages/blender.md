title: Coming from Blender
card: Most of it works the same way here. See what is different.
---
The API has the same shape as Blender's: operators, data and context, with `'FINISHED'` and `'CANCELLED'`. These are the differences.

## Names

| In Blender | Here |
| `import bpy` | `import oanim` |
| `bpy.ops`, `bpy.data`, `bpy.context` | `oanim.ops`, `oanim.data`, `oanim.context` |
| `bpy.types.Operator` | `oanim.types.Operator` |
| `bl_idname`, `bl_label` | `idname`, `label` |
| `bl_options = {'REGISTER', 'UNDO'}` | Nothing to write: it is an undo step unless you set `undo = False` |
| `bpy.data.objects["Ball"]` | `oanim.data.layers["Ball"]` |
| `context.scene` | `oanim.data.document` |
| `scene.frame_set(12)` | `oanim.data.document.frame_current = 12` |

## What works differently

- There are layers, not objects. An operator works on the active layer and the picked ones.
- Set `frame_current` and everything is up to date at once. There is nothing to refresh first.
- A layer's place is `location_x` and `location_y`, not one vector. Its turn is in degrees, and a bone's in radians.
- Frame 0 is the setup pose. Keys hold the change from it, not the place itself.
- Positions key as one channel: `layer.keyframe_insert("position")` keys both `x` and `y`.
- `oanim.keymap.add` puts an operator on a key in one line.
- An operator that can't run returns `{'CANCELLED'}`. It doesn't raise an error.

## What isn't here yet

- Options on operators of your own.
- Panels and menus of your own.
- Add-ons you can turn on and off. Scripts in your [startup folder](shortcuts.html#keep-it-for-next-time) do the job for now.
