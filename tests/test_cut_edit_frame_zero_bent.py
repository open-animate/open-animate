"""Cuts and paint made in Edit Frame 0 on a frame where the drawing is bent, by a turned bone, by its weights over two bones or
by a bent cage, and keyed turned or resized too, leave what the same ones made on frame 0 do, on every frame. What the new
edge's keys change was taken from the drawing as bent, as if it were its rest, and tore the edge on frame 0 and on the other
keyed frames.

Run with:  OpenAnimate --background --python tests/test_cut_edit_frame_zero_bent.py
"""

import math

import _oanim
import oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {'FINISHED'}
RED = (0.9, 0.3, 0.2, 1.0)
FRAMES = (0, 12, 24)


def line(ax, ay, bx, by, count=40):
    return [(ax + (bx - ax) * i / (count - 1), ay + (by - ay) * i / (count - 1)) for i in range(count)]


def stroke(mode, points, size):
    ops.wm.tool_draw(mode=mode)
    wm.set_draw(fill_size=size, line_width=size, stabilize_window=0, fill_color=RED)
    rows = ";".join("%r,%r,1.0,%r" % (x, y, 0.008 * i) for i, (x, y) in enumerate(points))
    assert ops.draw.stroke(samples=rows, pixel=repr(2.0 / 1080 * size / 0.06)) == FIN
    ops.mesh.select_none()


CAGE = [(-0.8, -0.6), (0.8, -0.6), (0.8, 0.6), (-0.8, 0.6)]
# How the bend goes on, on frame 12 (1) and on 24 (1.6).
BENDS = {
    "a turned bone": lambda other, by: other.bone_set("top", angle=0.9 * by),
    "weights": lambda other, by: other.bone_set("top", angle=0.5 * by),
    "a turned cage": lambda other, by: [other.set_point(i, (math.cos(0.7 * by) * x - math.sin(0.7 * by) * y,
                                                            math.sin(0.7 * by) * x + math.cos(0.7 * by) * y))
                                        for i, (x, y) in enumerate(CAGE)],
    "a bent cage": lambda other, by: [other.set_point(i, (x * (1 + math.copysign(0.25 * by, y)) + 0.2 * by * y,
                                                          y * 1.1 + 0.1 * by * x)) for i, (x, y) in enumerate(CAGE)],
}


def scene(bend, kind, key, path=()):
    """The drawing keyed, then bent, on two frames. `path` goes in as a line of its own, moved along."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.frame_current = 0
    boned = bend in ("a turned bone", "weights")
    if boned:
        ops.layer.select_none()
        assert ops.layer.new_bone() == FIN
        other = layers.active
        for name, head, tail, parent in (("low", -0.6, 0.0, ""), ("top", 0.0, 0.6, "low")):
            assert ops.armature.bone_add(name=name, head_x=repr(head), head_y="0", tail_x=repr(tail), tail_y="0",
                                         parent=parent) == FIN
        ops.layer.new()
        art = layers.active
        if art.parent is None or art.parent.id != other.id:
            assert ops.layer.move_to_group(group=str(other.id)) == FIN
        layers.active = art
    else:
        art = layers.active
    if kind == "LINE":
        art.add_curve([(-0.4, 0.0), (-0.1, 0.15), (0.15, -0.1), (0.4, 0.1)])
        art.set_shape_style(0, line_width=0.05)
    else:
        art.add_primitive(kind, [(-0.4, -0.25), (0.4, 0.25)], fill=True)
        art.set_shape_style(0, fill=RED)
    own = art.point_count
    if path:
        art.add_curve(path)
    if bend == "a turned bone":
        assert ops.layer.parent_bone_set(bone="top", deform="POINTS") == FIN
    elif bend == "weights":
        ops.mesh.select_all()
        other.select_bone("low")
        other.select_bone("top", extend=True)
        assert ops.weight.automatic() == FIN
        ops.armature.select_none()
        layers.active = art
    rest = [complex(*p[:2]) for p in art.points]
    for frame, by in ((12, 0.5), (24, 1.2)):
        doc.frame_current = frame
        ops.mesh.select_none()
        art.select_points(range(own))
        assert (ops.mesh.rotate(angle=repr(180 * by)) if key == "turned" else
                ops.mesh.resize(scale_x=repr(by), scale_y=repr(by)) if key == "resized" else
                ops.mesh.translate(move_x="0.15" if frame == 12 else "0", move_y="0" if frame == 12 else "0.15")) == FIN
        now = [complex(*p[:2]) for p in art.points]
        turn = (now[1] - now[0]) / (rest[1] - rest[0])
        for i in range(own, len(now)):
            at = now[0] + turn * (rest[i] - rest[0])
            art.set_point(i, (at.real, at.imag))
        ops.mesh.select_none()
    if not boned:
        doc.frame_current = 0
        ops.layer.new()
        other = layers.active
        other.name = "Cage"
        other.add_primitive("BOX", [CAGE[0], CAGE[2]])
        layers.active = art
        assert ops.object.modifier_add(type="CAGE_DEFORM") == FIN
        art.modifier_set(0, cage_method="MEAN_VALUE", layer="Cage", shape=other.shapes[0][0])
    for frame, by in ((12, 1.0), (24, 1.6)):
        doc.frame_current = frame
        layers.active = other
        BENDS[bend](other, by)
        ops.mesh.select_none()
        ops.armature.select_none()
    layers.active = art
    doc.frame_current = 0
    return art, own


def shown(art, frame, steps=12):
    """The outline as it shows on `frame`: runs of places."""
    doc.frame_current = frame
    points, out = [p[:2] for p in _oanim.layer_evaluated(art.id)[0]], []
    for c in range(art.curve_count):
        on, sides = art.curve_points(c), _oanim.layer_evaluated_handles(art.id, c, True)
        for i in range(len(on) if art.curve_closed(c) else len(on) - 1):
            j = (i + 1) % len(on)
            b = (points[on[i]], sides[i][2], sides[j][1], points[on[j]])
            out.append([tuple(b[0][k] * (1 - t) ** 3 + 3 * b[1][k] * t * (1 - t) ** 2 + 3 * b[2][k] * t * t * (1 - t) +
                              b[3][k] * t ** 3 for k in (0, 1)) for t in (q / steps for q in range(steps + 1))])
    return out


def off(place, outline):
    best = 9.0
    for run in outline:
        for (ax, ay), (bx, by) in zip(run, run[1:]):
            dx, dy = bx - ax, by - ay
            t = max(0.0, min(1.0, ((place[0] - ax) * dx + (place[1] - ay) * dy) / max(dx * dx + dy * dy, 1e-18)))
            best = min(best, math.hypot(place[0] - ax - t * dx, place[1] - ay - t * dy))
    return best


BITE = ("a bite", "CIRCLE", "FILL_ERASER", line(0.1, 0.5, 0.08, 0.1), 0.06)
HOLE = ("a hole", "CIRCLE", "FILL_ERASER", line(0.0, 0.0, 0.05, 0.02, 6), 0.08)
ACROSS = ("cut across", "BOX", "FILL_ERASER", line(0.12, -0.5, 0.12, 0.5), 0.06)
PAINT = ("paint", "CIRCLE", "FILL_PEN", line(0.1, 0.15, 0.35, 0.45), 0.08)
CUT = ("a line cut", "LINE", "STROKE_ERASER", line(0.0, -0.3, 0.02, 0.3), 0.04)
# How near the two are: a bend that isn't the same all over takes a cut's edge a little otherwise than its ends.
for bend, near, strokes in (("a turned bone", 0.003, (BITE, HOLE, ACROSS, PAINT, CUT)), ("weights", 0.015, (BITE, HOLE)),
                            ("a turned cage", 0.014, (BITE, HOLE, ACROSS, CUT)),
                            ("a bent cage", 0.014, (BITE, HOLE, ACROSS, CUT))):
    for name, kind, mode, points, size in strokes:
        for key in ("turned", "resized"):
            if key == "resized" and name == "a line cut":
                continue  # Resized, the line is as wide as it was: the cut isn't the same one.
            art, own = scene(bend, kind, key, points)
            doc.frame_current = 12
            there = [tuple(p[:2]) for p in _oanim.layer_evaluated(art.id)[0][own:own + len(points)]]
            made = []
            for here in (True, False):
                art, _ = scene(bend, kind, key)
                before = art.point_count
                if here:
                    doc.frame_current = 12
                    wm.set_edit_mode("EDIT_FRAME_0")
                    stroke(mode, there, size * (0.5 if key == "resized" else 1.0))
                else:
                    stroke(mode, points, size)
                assert art.point_count > before, (bend, name, key, "did nothing")
                made.append({f: shown(art, f) for f in FRAMES})
            for f in FRAMES:
                worst = max(off(p, b[f]) for a, b in (made, made[::-1]) for run in a[f] for p in run)
                # (A hole goes by its shape's sides, bent round it, too: a little further off in the middle, nearer at an edge.)
                assert worst < (0.017 if (bend, name) == ("a bent cage", "a hole") else near), (bend, name, key, "on frame", f, "off by", worst)

# --- Between two keys, moved sideways first and then up. ----------------------------------------------------------------------
for name, kind, mode, points, size in (BITE, PAINT, CUT):
    art, own = scene("a turned bone", kind, "moved", points)
    doc.frame_current = 16
    there = [tuple(p[:2]) for p in _oanim.layer_evaluated(art.id)[0][own:own + len(points)]]
    made = []
    for here in (True, False):
        art, _ = scene("a turned bone", kind, "moved")
        if here:
            doc.frame_current = 16
            wm.set_edit_mode("EDIT_FRAME_0")
        stroke(mode, there if here else points, size)
        made.append({f: shown(art, f) for f in FRAMES})
    for f in FRAMES:
        worst = max(off(p, b[f]) for a, b in (made, made[::-1]) for run in a[f] for p in run)
        assert worst < 0.003, ("between keys", name, "on frame", f, "off by", worst)
print("Cut in Edit Frame 0 on a bent drawing tests passed", flush=True)
