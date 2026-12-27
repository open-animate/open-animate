title: Run your first script
card: Open the Text Editor, paste a few lines and press Run Script.
---
This script draws a ball and moves it across the canvas in one second. You only need Open Animate: Python comes with it.

## Open the Text Editor

Click the **Scripting** workspace at the top of the window. No such tab? Press the + beside the tabs and add it. In the **Text Editor**, press **New**.

## Paste this in

```python ball.py
import oanim

# Draw a ball on a layer of its own
oanim.ops.layer.new()
ball = oanim.data.layers.active
ball.name = "Ball"
corners = [(-0.2, -0.2), (0.2, 0.2)]
ball.add_primitive("CIRCLE", corners, fill=True)

# Move it across, from frame 1 to frame 24
doc = oanim.data.document
for frame, x in [(1, -1.0), (24, 1.0)]:
    doc.frame_current = frame
    ball.location_x = x
    ball.keyframe_insert("position")
```

## Run it

Press **Run Script**, or Alt P with the mouse over the text. Then press Space over the viewport to play it.

## What it does

- `import oanim` gets Open Animate's Python. Every script starts with it.
- `oanim.ops` holds commands, the same ones the menus run. `oanim.ops.layer.new()` is **New Layer**.
- `oanim.data` holds what is in the file. `oanim.data.layers.active` is the layer you are working on, and you can read and change its properties.
- Places are in the layer's own space. The middle of the canvas is (0, 0), and the camera's frame is 2 units tall, so `y` runs from -1 to 1.

## Try one line at a time

The **Python Console** runs a line as soon as you press Enter. It already has `oanim`, and two short names: `C` for `oanim.context` and `D` for `oanim.data`.

```python Python Console
D.layers["Ball"].opacity = 0.5
```

> **Something went wrong?** The error is in the Python Console, with the line it happened on.
