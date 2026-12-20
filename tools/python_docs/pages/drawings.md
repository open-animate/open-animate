title: Edit drawings and shapes
card: Read and move points, add shapes and change their style.
---
A vector layer is made of points. Curves run through the points, and shapes fill the curves or draw a line along them.

## Draw something

Draw on frame 0, the setup pose, as you would by hand.

```python draw.py
import oanim

oanim.data.document.frame_current = 0
oanim.ops.layer.new()
layer = oanim.data.layers.active
layer.name = "Sign"

# A filled box from two corners
layer.add_primitive("BOX", [(-0.6, -0.3), (0.6, 0.3)], fill=True)

# A line through three points
layer.add_curve([(-0.4, 0), (0, 0.15), (0.4, 0)])

print(layer.point_count, "points,", layer.shape_count, "shapes")
```

## Change how a shape looks

Colours are red, green, blue and alpha, each from 0 to 1.

```python style.py
import oanim

layer = oanim.data.layers["Sign"]
for index, (name, curves) in enumerate(layer.shapes):
    print(index, name)

layer.set_shape_style(0, fill=(0.27, 0.78, 0.6, 1), line_width=0.02)
print(layer.shape_style(0)["fill"])
```

## Move points

A point goes by its place in `layer.points`, which gives each as `(x, y, selected)`.

```python wobble.py
import math
import oanim

layer = oanim.data.layers["Sign"]
for i, (x, y, selected) in enumerate(layer.points):
    layer.set_point(i, (x, y + 0.05 * math.sin(x * 10)))
```

## Work on a selection

The `oanim.ops.mesh` operators work on selected points.

```python round_corners.py
import oanim

layer = oanim.data.layers["Sign"]
oanim.data.layers.active = layer
oanim.ops.mesh.select_none()
layer.select_points([0, 1, 2, 3])
oanim.ops.mesh.smooth()
```

## Animate points

Points take keys too, one channel for each.

```python bend.py
import oanim

doc = oanim.data.document
layer = oanim.data.layers["Sign"]
doc.frame_current = 12
x, y, selected = layer.points[0]
layer.set_point(0, (x - 0.2, y))
layer.keyframe_insert("points[0].pos")
doc.frame_current = 0
```
