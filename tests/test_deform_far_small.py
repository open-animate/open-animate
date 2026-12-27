"""A small shape bends a drawing far from the middle of the scene as it does near it: which way it is drawn round was read
from its area measured about the middle, where rounding left more than the area itself, so the bend came and went.

Run with:  OpenAnimate --background --python tests/test_deform_far_small.py
"""

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}
SIZE = 0.02


def moved(kind, method, at):
    """How far a line beside a small shape at `at` goes when that is moved by its own size, point by point."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    x, y = at
    assert ops.layer.new() == FIN
    cage = layers.active
    cage.name = "Small"
    cage.add_curve([(x, y), (x + SIZE, y), (x + SIZE, y + SIZE), (x, y + SIZE)], closed=True, fill=True)
    assert ops.layer.new() == FIN
    line = layers.active
    line.name = "Line"
    line.add_curve([(x + SIZE * k, y + SIZE * (0.3 + 0.1 * k)) for k in (0.25, 0.5, 0.75)])
    assert ops.object.modifier_add(type=kind) == FIN
    line.modifier_set(0, layer="Small", shape=cage.shapes[0][0], **method)
    doc.frame_current = 10
    before = [tuple(p[:2]) for p in line.shown()[0]]
    for i, p in enumerate([tuple(p[:2]) for p in cage.points]):
        cage.set_point(i, (p[0] + SIZE, p[1]))
    doc.frame_current = 11
    doc.frame_current = 10
    after = [tuple(p[:2]) for p in line.shown()[0]]
    return [((b[0] - a[0]) / SIZE, (b[1] - a[1]) / SIZE) for a, b in zip(before, after)]


# --- Bent near the middle and far from it, on every side
for kind, method in (("MESH_DEFORM", {"mesh_method": "CELLS"}), ("CAGE_DEFORM", {"cage_method": "MEAN_VALUE"})):
    for at in ((0.0, 0.0), (60.0, 20.0), (-90.0, 50.0), (50.0, -90.0), (-31.0, -93.0), (77.7, 77.7), (101.3, -88.9)):
        for dx, dy in moved(kind, method, at):
            assert abs(dx - 1) < 0.05 and abs(dy) < 0.05, (kind, at, "the line goes with the shape", dx, dy)

print("test_deform_far_small: ok")
