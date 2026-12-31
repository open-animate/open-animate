"""A stop added to a gradient on a frame where a Cage or a Curve Deform bends its path goes in where the tick shows,
and the colours stay as they are, in Pose and in Edit Frame 0, wherever the tick is; a stop duplicated too. It went in halfway along the path as it
is stored, which shows somewhere else, and drew the colours along with it.

Run with:  OpenAnimate --background --python tests/test_gradient_stop_bent.py
"""

import math

import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}


def bent(kind):
    """A gradient from left to right, bent on frame 10 more at one end than at the other."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    ops.layer.select_none()
    assert ops.layer.new() == FIN
    other = layers.active
    if kind == "CAGE_DEFORM":
        other.add_curve([(-1.6, -0.9), (1.6, -0.9), (1.6, 0.9), (-1.6, 0.9)], closed=True)
    else:
        other.add_curve([(-0.9, 0.0), (-0.3, 0.0), (0.3, 0.0), (0.9, 0.0)])
    ops.mesh.select_none()
    ops.layer.select_none()
    other.name = "Bend"
    assert ops.layer.new_gradient() == FIN
    layer = layers.active
    layer.name = "Sky"
    ops.gradient.stop_set(stop="0", color="#ff0000")
    ops.gradient.stop_set(stop="1", color="#0000ff")
    ops.gradient.span_set(span="0", midpoint="0.5", falloff="LINEAR")
    assert ops.object.modifier_add(type=kind) == FIN
    layer.modifier_set(len(layer.modifiers) - 1, layer="Bend", shape=other.shapes[0][0])
    if kind == "CAGE_DEFORM":
        layer.modifier_set(len(layer.modifiers) - 1, cage_method="MEAN_VALUE")
    doc.frame_current = 10
    layers.active = other
    if kind == "CAGE_DEFORM":
        other.set_point(1, (2.8, 0.1))
        other.set_point(2, (2.4, 2.0))
    else:
        other.set_point(2, (0.6, 0.3))
        other.set_point(3, (0.7, 0.8))
    ops.mesh.select_none()
    ops.layer.select_none()
    layers.active = layer
    return layer


PLACES = [(-0.8 + 0.2 * i, -0.4 + 0.2 * j) for i in range(9) for j in range(5)]
for kind in ("CURVE_DEFORM", "CAGE_DEFORM"):
    for mode in ("POSE", "EDIT_FRAME_0"):
        for middle in (0.5, 0.3):
            layer = bent(kind)
            ops.gradient.span_set(span="0", midpoint=repr(middle))
            wm.set_edit_mode(mode)
            tick = layer.gradient_places()["ticks"][0][1:]
            was = [layer.gradient_sample(*p)["color"] for p in PLACES]
            assert ops.gradient.stop_add(span="0") == FIN
            stops = [s[1:] for s in layer.gradient_places()["stops"]]
            off = min(math.dist(tick, s) for s in stops)
            assert len(stops) == 3 and off < 0.005, (kind, mode, middle, "the stop is off the tick by", off)
            now = [layer.gradient_sample(*p)["color"] for p in PLACES]
            moved = max(abs(a - b) * 255 for p, q in zip(was, now) for a, b in zip(p, q))
            assert moved <= 3, (kind, mode, middle, "the colours change by", moved)
    layer = bent(kind)
    tick = layer.gradient_places()["ticks"][0][1:]
    assert ops.gradient.stop_duplicate(stop="0") == FIN
    off = min(math.dist(tick, s[1:]) for s in layer.gradient_places()["stops"])
    assert off < 0.005, (kind, "duplicated, the stop is off the tick by", off)

# --- A tick off the middle: the two new spans' ticks go on with its easing, so the picture stays -----------------------------
for falloff, most in (("LINEAR", 2), ("SMOOTH", 19)):
    for middle in (0.5, 0.35, 0.2, 0.8):
        assert ops.wm.read_homefile(confirmed="1") == FIN
        ops.layer.select_none()
        assert ops.layer.new_gradient(x1="-1", y1="0", x2="1", y2="0", color1="#000000", color2="#ffffff") == FIN
        layer = layers.active
        ops.gradient.span_set(span="0", midpoint=repr(middle), falloff=falloff)
        across = [-0.98 + 0.02 * i for i in range(99)]
        was = [layer.gradient_sample(x, 0)["color"][0] for x in across]
        assert ops.gradient.stop_add(span="0") == FIN
        now = [layer.gradient_sample(x, 0)["color"][0] for x in across]
        moved = max(abs(a - b) * 255 for a, b in zip(was, now))
        assert moved <= most, (falloff, middle, "the picture changes by", moved)
print("gradient stop on a bent path: ok", flush=True)
