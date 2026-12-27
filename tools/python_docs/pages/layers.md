title: Make and animate layers
card: Add layers, move them and set keys on any frame.
---
Layers hold everything you draw. A script can add them, find them, move them and key them.

## Add layers

```python add_layers.py
import oanim

oanim.ops.layer.new()
arm = oanim.data.layers.active
arm.name = "Arm"

oanim.ops.layer.new()
body = oanim.data.layers.active
body.name = "Body"
```

A new layer goes above the active one and becomes active. There is an operator for each kind: `oanim.ops.layer.new_group()`, `oanim.ops.layer.new_raster()`, `oanim.ops.layer.new_bone()` and [more](ops-layer.html).

## Find layers

```python find_layers.py
import oanim

arm = oanim.data.layers["Arm"]          # by name

for layer in oanim.data.layers:         # the top level, top first
    print(layer.name, layer.type)

for layer in oanim.data.layers.all():   # the layers inside groups too
    print(layer.name, layer.visible)
```

## Say what to work on

Operators work on the active layer and the picked ones, as the menus do.

```python pick_layers.py
import oanim

arm, body = oanim.data.layers["Arm"], oanim.data.layers["Body"]
oanim.data.layers.active = body
arm.selected = True
oanim.ops.layer.group()
```

## Change properties

```python properties.py
import oanim

arm = oanim.data.layers["Arm"]
arm.opacity = 0.8
arm.rotation = 15        # degrees, counter-clockwise
arm.location_y = 0.25
arm.blend_mode = 'MULTIPLY'
```

[Layer](layer.html) lists them all.

## Set keys

Go to a frame, change something, and key it.

```python wave.py
import oanim

doc = oanim.data.document
arm = oanim.data.layers["Arm"]
for frame, angle in [(1, 0), (8, 40), (16, -10), (24, 0)]:
    doc.frame_current = frame
    arm.rotation = angle
    arm.keyframe_insert("rotation")
```

The channels of a layer are `position`, `rotation`, `scale`, `shear` and `opacity`.

> **Frame 0 is the setup pose.** The animation starts on frame 1, and keys hold the change from frame 0. Move a layer on frame 0 and its whole animation moves with it.

## Read and change keys

```python ease.py
import oanim

arm = oanim.data.layers["Arm"]
for key in arm.keyframes("rotation"):
    print(key["frame"], key["value"], key["interp"])

arm.keyframe_set("rotation", 8, interp='EASE_IN_OUT')
arm.keyframe_delete("rotation", 16)
```
