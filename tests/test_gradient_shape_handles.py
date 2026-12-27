"""With Handles set to Shape, a gradient's path counts as one shape (it is a line no shape is made of): any of its stops
picked shows every stop's handles, which can then be taken. Nothing picked shows none.

Run with:  OpenAnimate --background --python tests/test_gradient_shape_handles.py
"""

import math

import oanim

wm, ops = oanim.wm, oanim.ops
ops.wm.read_homefile(confirmed="1")
oanim.data.document.frame_current = 0
assert ops.layer.new_gradient(x1="-1", y1="0", x2="1", y2="0") == {'FINISHED'}
assert ops.gradient.stop_add(span="0") == {'FINISHED'}
g = oanim.data.layers.active
assert len(g.points) == 3, g.points
wm.set_overlay("handles", "SHAPE")
zoom = 100.0

# The last stop's handle into it, well apart from every stop.
far = g.curve_handles(0)[2][1]
assert min(math.dist(far, p[:2]) for p in g.points) * zoom > 4.0 * wm.click_reach(), (far, g.points)

ops.mesh.select_none()
assert wm.select_press_takes(*far, zoom) != "HANDLE", "nothing picked: no handles shown"

# The first stop picked: the last stop's handle shows too, and is taken.
wm.select_click(*g.points[0][:2], zoom)
assert [i for i, p in enumerate(g.points) if p[2]] == [0], g.points
assert wm.select_press_takes(*far, zoom) == "HANDLE", "every stop's handles show once one is picked"

# Selected shows only the picked stop's, as before.
wm.set_overlay("handles", "SELECTED")
assert wm.select_press_takes(*far, zoom) != "HANDLE"

print("gradient shape handles: ok")
