"""What a small shape bent by a deform of its own bends doesn't shimmer: the shape's handles, fitted to it bent, are read place by
place, so the last digits of its points don't pick other handles for the same line (a face's hair, bent by its small
mouth's shape, jumped about while the head turned by nothing to see).

Run with:  OpenAnimate --background --python tests/test_shape_read_steady.py
"""

import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}
assert ops.wm.read_homefile(confirmed="1") == FIN
doc.auto_key = True
first = layers.active


def new_layer(name):
    layers.active = first
    assert ops.layer.new() == FIN
    layers.active.name = name
    return layers.active


def bent_by(layer, by):
    layers.active = layer
    assert ops.object.modifier_add(type="MESH_DEFORM") == FIN
    layer.modifier_set(0, layer=by.name, shape=by.shapes[0][0], mesh_method="CELLS")


grid = new_layer("Grid")
assert grid.add_primitive("GRID", [(-1, -1), (1, 1)], columns=3, rows=3)
mouth = new_layer("Mouth")
mouth.add_curve([(0.058, 0.182), (0.023, 0.193), (-0.019, 0.193), (-0.057, 0.184), (-0.069, 0.166), (-0.057, 0.148),
                 (-0.023, 0.137), (0.02, 0.137), (0.055, 0.147), (0.069, 0.164)], closed=True, fill=True)
hair = new_layer("Hair")
hair.add_curve([(0.141, 0.529), (0.09, 0.569), (-0.199, 0.571), (0.3, 0.4)])
bent_by(mouth, grid)
bent_by(hair, mouth)

doc.frame_current = 10
bends = [(0.12 * math.sin(2.1 * i + 0.3), 0.1 * math.cos(1.7 * i)) for i in range(len(grid.points))]
places = [(p[0] + b[0], p[1] + b[1]) for p, b in zip(grid.points, bends)]


def hair_at(nudge):
    for i, (x, y) in enumerate(places):
        grid.set_point(i, (x + nudge * math.sin(i), y + nudge * math.cos(3 * i)))
    doc.frame_current = 11
    doc.frame_current = 10
    points, _ = hair.shown()[:2]
    return points


still = hair_at(0.0)
worst = 0.0
for k in range(1, 25):
    worst = max(worst, max(math.dist(a, b) for a, b in zip(still, hair_at(k * 2e-7))))
print("the hair moves by at most %.6f as the grid does by .000005" % worst)
assert max(math.dist(a, b) for a, b in zip(still, [(0.141, 0.529), (0.09, 0.569), (-0.199, 0.571), (0.3, 0.4)])) > 0.02
assert worst < 2e-4, worst
print("Shape read steady tests passed")

# --- A line far from a small closed shape that bends it by its edges (Envelope): the shape's ways are read finely enough
#     that its last digits don't turn what is far off.
assert ops.wm.read_homefile(confirmed="1") == FIN
first = layers.active
palm = new_layer("Palm")
ring = [(.44, -.36), (.43, -.34), (.41, -.33), (.385, -.33), (.365, -.345), (.36, -.37), (.37, -.395), (.39, -.41),
        (.415, -.405), (.435, -.385)]
palm.add_curve([(-x, y) for x, y in ring], closed=True, fill=True)
eye = new_layer("Eye")
eye.add_curve([(.164, .32), (.144, .348), (.107, .36), (.066, .354), (.042, .33), (.035, .3), (.056, .272)], closed=True)
layers.active = eye
assert ops.object.modifier_add(type="CAGE_DEFORM") == FIN
eye.modifier_set(0, layer="Palm", shape=palm.shapes[0][0], cage_method="ENVELOPE")
doc.auto_key = True
doc.frame_current = 10
rest = [(p[0], p[1]) for p in palm.points]


def eye_at(nudge):
    for i, (x, y) in enumerate(rest):
        x, y = x + .02 + .04 * (y + .37), y + .03 - .05 * (x + .4)
        palm.set_point(i, (x + nudge * math.sin(i), y + nudge * math.cos(3 * i)))
    doc.frame_current = 11
    doc.frame_current = 10
    return eye.shown()[0]


still = eye_at(0.0)
assert max(math.dist(a[:2], b[:2]) for a, b in zip(still, eye.points)) > .01, still
worst = max(max(math.dist(a, b) for a, b in zip(still, eye_at(k * 3e-8))) for k in range(1, 25))
print("the eye moves by at most %.7f as the palm does by .0000007" % worst)
assert worst < 5e-5, worst
print("Envelope read steady tests passed")
