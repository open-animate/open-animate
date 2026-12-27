"""Edit Frame 0 on a frame where a shape's sides bulge and at rest are straight (its points turned there, not only moved): what is
cut out of it or painted onto it beside a side lies beside it at rest too, not past it, and one side's the same as the
other's. Each point put in goes along, however many there are."""
import math

import _oanim
import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
FIN = {"FINISHED"}
HALF_X, HALF_Y = 0.6, 0.35


def box(turn, wide, up):
    """A box, on frame 16 fanned out: its corners apart by `wide` below and above, moved `up`, and turned by `turn` each way."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    art = layers.active
    art.add_primitive("BOX", [(-HALF_X, -HALF_Y), (HALF_X, HALF_Y)], fill=True)
    art.set_shape_style(0, fill=(0.9, 0.7, 0.2, 1.0), line_width=0.02)
    ops.mesh.select_none()
    doc.frame_current = 16
    for i, (x, y) in enumerate([tuple(p[:2]) for p in art.points]):
        side = math.copysign(1.0, x)
        art.select_points([i])
        assert ops.mesh.translate(move_x=repr(side * wide[0 if y < 0 else 1]), move_y=repr(up)) == FIN
        assert ops.mesh.rotate(angle=repr(side * turn)) == FIN
        ops.mesh.select_none()
    wm.set_edit_mode("EDIT_FRAME_0")
    return art


def stroke(mode, places, size, window=0):
    ops.wm.tool_draw(mode=mode)
    wm.set_draw(fill_size=size, fill_color=(0.9, 0.7, 0.2, 1.0), stabilize_window=window)
    assert ops.draw.stroke(samples=";".join("%r,%r,1,0,%r" % (x, y, i * 0.01) for i, (x, y) in enumerate(places)),
                           pixel=2 / 1080) == FIN


def at(art, frame):
    doc.frame_current = 3
    doc.frame_current = frame
    return [tuple(p[:2]) for p in art.shown()[0]]


def side_low(art):
    """Where the lower side is in the middle, on the frame shown."""
    points, sides = [p[:2] for p in _oanim.layer_evaluated(art.id)[0]], _oanim.layer_evaluated_handles(art.id, 0, True)
    on = art.curve_points(0)
    for i in range(len(on)):
        j = (i + 1) % len(on)
        a, b = points[on[i]], points[on[j]]
        if a[1] < 0.2 and b[1] < 0.2 and a[0] * b[0] < 0:
            return (a[1] + 3 * sides[i][2][1] + 3 * sides[j][1][1] + b[1]) / 8
    raise AssertionError("no lower side")


def outline(art):
    """Places along the outline on the frame shown, close together."""
    points, out = [p[:2] for p in _oanim.layer_evaluated(art.id)[0]], []
    for c in range(art.curve_count):
        on, sides = art.curve_points(c), _oanim.layer_evaluated_handles(art.id, c, True)
        for i in range(len(on)):
            j = (i + 1) % len(on)
            b = (points[on[i]], sides[i][2], sides[j][1], points[on[j]])
            out += [tuple(b[0][k] * (1 - t) ** 3 + 3 * b[1][k] * t * (1 - t) ** 2 + 3 * b[2][k] * t * t * (1 - t) +
                          b[3][k] * t ** 3 for k in (0, 1)) for t in (q / 60 for q in range(60))]
    return out


def other_side(art, new, frame):
    """How far the outline is from its own mirror image at the new points, at most."""
    points, line = at(art, frame), outline(art)
    return max(min(math.hypot(points[i][0] + u, points[i][1] - v) for u, v in line) for i in new)


# --- Cut into from a side that bulges down there: two cuts, each other's mirror image. ----------------------------------------
art = box(-40.0, (0.4, 0.1), 0.1)
low = side_low(art)
own = art.point_count
cut = [(0.33 + 0.03 * math.sin(i / 6), low - 0.06 + 0.3 * i / 30) for i in range(31)]
stroke("FILL_ERASER", cut, 0.08)
stroke("FILL_ERASER", [(-x, y) for x, y in cut], 0.08)
new = range(own, art.point_count)
assert len(new) > 12, len(new)
there, rest = at(art, 16), at(art, 0)
assert other_side(art, new, 16) < 0.01, other_side(art, new, 16)
assert other_side(art, new, 0) < 0.015, other_side(art, new, 0)
for i in new:
    assert rest[i][1] > -HALF_Y - 0.004, ("past the side at rest", i, there[i], rest[i])

# --- Painted over a side that bulges up there, both ways: every point goes along. ---------------------------------------------
art = box(25.0, (-0.15, 0.15), 0.4)
low = side_low(art)
own = art.point_count
paint = [(0.12 - 0.21 * i / 30, low - 0.01 - 0.08 * i / 30 + 0.02 * math.sin(i / 5)) for i in range(31)]
stroke("FILL_PEN", paint, 0.04, 25)
stroke("FILL_PEN", [(-x, y) for x, y in paint], 0.04, 25)
new = range(own, art.point_count)
assert len(new) > 12, len(new)
there, rest = at(art, 16), at(art, 0)
for i in new:
    # (On frame 16 it is about the side, which is that much higher there than at rest.)
    off_there, off_rest = there[i][1] - low, rest[i][1] + HALF_Y
    assert abs(off_there - off_rest) < 0.05, ("stayed behind", i, there[i], rest[i])
assert other_side(art, new, 16) < 0.01, other_side(art, new, 16)
assert other_side(art, new, 0) < 0.015, other_side(art, new, 0)
print("Cut and paint beside bulging sides in Edit Frame 0 tests passed", flush=True)
