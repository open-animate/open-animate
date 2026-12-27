"""Points turned, scaled and mirrored on a posed frame of a drawing a deform bends take their handles with them, whatever the
kind of cage: a box's corners too, whose straight sides any length of handle draws.

Run with:  OpenAnimate --background --python tests/test_turn_under_deform.py
"""

import cmath
import math

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}


def scene(method, bent):
    """A box under a cage a little larger, one corner of it pulled out on frame 12 with `bent`."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    art = layers.active
    art.add_primitive("BOX", [(-0.5, -0.3), (0.5, 0.3)], fill=True)
    if method:
        assert ops.layer.new() == FIN
        cage = layers.active
        cage.name = "Cage"
        cage.add_primitive("BOX", [(-0.8, -0.6), (0.8, 0.6)])
        layers.active = art
        assert ops.object.modifier_add(type="CAGE_DEFORM") == FIN
        art.modifier_set(0, cage_method=method)
        art.modifier_set(0, layer="Cage", shape=cage.shapes[0][0])
    doc.frame_current = 12
    if bent:
        layers.active = cage
        ops.mesh.select_none()
        cage.select_points([2])
        assert ops.mesh.translate(move_x="0.1", move_y="0.08") == FIN
        layers.active = art
        doc.frame_current = 0
        doc.frame_current = 12
    ops.mesh.select_all()
    return art


def handles(art, shown):
    """Each handle from its point, as stored or as the canvas shows it."""
    points = [p[:2] for p in (art.shown()[0] if shown else art.points)]
    ends = oanim.wm.handle_ends_shown(art) if shown else [h[1:] for h in art.curve_handles(0)]
    return [complex(*end) - complex(*points[p]) for p, pair in zip(art.curve_points(0), ends) for end in pair]


MOVES = (("rotate", {"angle": "90"}, lambda z: z * 1j), ("rotate", {"angle": "-35"}, lambda z: z * cmath.exp(-1j * math.radians(35))),
         ("resize", {"scale_x": "0.5", "scale_y": "1.4"}, lambda z: complex(z.real * 0.5, z.imag * 1.4)),
         ("resize", {"scale_x": "-1", "scale_y": "1"}, lambda z: complex(-z.real, z.imag)))
for method in (None, "MEAN_VALUE", "RIGID", "OUTLINE", "ENVELOPE"):
    for op, how, moved in MOVES:
        art = scene(method, False)
        before = handles(art, False)
        assert getattr(ops.mesh, op)(**how) == FIN
        off = max(abs(b - moved(a)) for a, b in zip(before, handles(art, False)))
        assert off < 2e-3, (method, op, how, off)

# Under a cage pulled out of shape, as the canvas shows them (a handle bends a hair otherwise where its point now is).
for method in ("MEAN_VALUE", "RIGID", "OUTLINE"):
    art = scene(method, True)
    before = handles(art, True)
    assert ops.mesh.rotate(angle="8") == FIN
    off = max(abs(b - a * cmath.exp(1j * math.radians(8))) for a, b in zip(before, handles(art, True)))
    assert off < 0.006, (method, "bent", off)
print("turn under deform: ok")
