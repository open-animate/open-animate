"""Sculpting and cages by nothing or by far too much, a smooth point on the mirror axis, and layer ids that aren't numbers."""
import json
import math
import os
import tempfile
import zipfile

import _oanim
import oanim

ops, wm = oanim.ops, oanim.wm


def new():
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.auto_key, doc.auto_freeze_keys = True, False
    return doc, oanim.data.layers


def drawing(points, **kw):
    doc, layers = new()
    ops.layer.new()
    layers.active.add_curve(points, **kw)
    ops.mesh.select_none()
    return doc, layers.active


# --- A brush at strength 0 does nothing: no undo step, no key.
for brush in ("GRAB", "PUSH", "PINCH", "TWIST", "SMOOTH", "THICKNESS"):
    doc, l = drawing([(0.0, 0.0), (1.0, 1.0), (2.0, 1.4), (3.0, 1.0), (4.0, 0.0)])
    doc.frame_current = 10
    steps = wm.undo_history()[1]
    r = ops.sculpt.stroke(brush=brush, path="2.1,1.3;2.2,1.3", radius=2.0, strength=0, falloff="CONSTANT", selected_only=0,
                          mirror=0)
    doc.frame_current = 11
    assert r == {'CANCELLED'} and wm.undo_history()[1] == steps, (brush, r)
    assert not l.keyframes("points[0].pos") and not l.keyframes("points[0].radius"), brush

# --- A place far past anything drawn is refused, in a stroke and in a cage.
doc, l = drawing([(0.0, 0.0), (1.0, 1.0), (2.0, 1.4)])
was = [tuple(p[:2]) for p in l.points]
for brush in ("GRAB", "PUSH"):
    for path in ("1,1;3e38,1;-3e38,1;3e38,1", "1,1;1e30,1"):
        assert ops.sculpt.stroke(brush=brush, path=path, radius=2.0, strength=1.0, falloff="CONSTANT",
                                 selected_only=0) == {'CANCELLED'}, (brush, path)
ops.mesh.select_all()
for nodes in ("0 0 2 0 0 2 1e30 1e30", "0 0 2 0 0 2 nan 2", "0 0 2 0 0 2 inf 2"):
    assert ops.mesh.cage_transform(lo_x=0, lo_y=0, hi_x=2, hi_y=2, cells=1, nodes=nodes) == {'CANCELLED'}, nodes
assert [tuple(p[:2]) for p in l.points] == was

# --- Sculpting one side (Selected Only, X Mirror): the smooth point on the axis stays smooth.
doc, l = drawing([(0.0, 1.0), (0.8, 0.6), (1.0, 0.0), (0.6, -0.7), (0.0, -1.0), (-0.6, -0.7), (-1.0, 0.0), (-0.8, 0.6)],
                 closed=True)
ops.mesh.select_all()
assert ops.mesh.handles_align() in ({'FINISHED'}, {'CANCELLED'})
ops.mesh.select_none()
l.select_points([0, 1])
ops.mesh.select_mode_point()
assert ops.sculpt.stroke(brush="GRAB", path="0.5,0.9;0.5,1.2", radius=1.2, strength=1, falloff="SMOOTH", selected_only=1,
                         mirror=1) == {'FINISHED'}
p = l.points[0][:2]
kind, a, b = l.curve_handles(0)[0]
turn = math.atan2(a[1] - p[1], a[0] - p[0]) - math.atan2(b[1] - p[1], b[0] - p[0])
bend = abs(180 - abs(math.degrees((turn + math.pi) % (2 * math.pi) - math.pi)))
assert p[1] > 1.05 and bend < 0.5, (p, kind, bend)

# --- A layer's or point's id that isn't one is no such layer, not an error from inside.
new()
ops.layer.new()
for name in dir(ops.anim):
    if name.startswith(("motion_path", "timing_")):
        for kw in ({"layer": "abc"}, {"layer": "99999999999999999999999"}, {"layer": "1", "point": "nan"}):
            if set(kw) <= set(_oanim.ops_option_names("anim." + name)):
                getattr(ops.anim, name)(**kw)
