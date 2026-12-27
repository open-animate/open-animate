"""Mirror X is each layer's own: an edit is mirrored on the layers that have it on and on no other; turning it on takes
the active layer and the selected ones, and a sided layer's other side with it; it is one undo step.

Run with:  OpenAnimate --background --python tests/test_mirror_per_layer.py
"""

import os
import tempfile

import _oanim
import oanim

layers, ops, wm = oanim.data.layers, oanim.ops, oanim.wm


def named(name):
    return next(l for l in layers.all() if l.name == name)


def drawn(name):
    assert ops.layer.new() == {"FINISHED"}
    layer = layers.active
    layer.name = name
    layer.add_curve([(-0.4, 0.0), (0.0, 0.2), (0.4, 0.0)])
    return layer


for name in ("On", "Off", "Ear_L", "Ear_R"):
    drawn(name)
layers.active = named("On")
assert ops.layer.mirror_x_set(layer=str(named("On").id), on="1") == {"FINISHED"}
assert ops.layer.mirror_x_set(layer=str(named("On").id), on="1") == {"CANCELLED"}, "nothing to change"
assert {l.name for l in layers.all() if l.mirror_x} == {"On"}
ops.ed.undo()
assert not any(l.mirror_x for l in layers.all()), "one undo step"
ops.ed.redo()
assert named("On").mirror_x


def push(layer):
    """Its left point moved: where the right one went."""
    layers.active = layer
    layer.select_points(range(layer.point_count), False)
    layer.select_points([0])
    layer.move_points((-0.1, 0.05))
    return tuple(round(v, 4) for v in layer.points[2][:2])


assert push(named("On")) == (0.5, 0.05)
assert push(named("Off")) == (0.4, 0.0)

# A sided layer's other side goes with it, and is edited with it.
assert ops.layer.mirror_x_set(layer=str(named("Ear_L").id), on="1") == {"FINISHED"}
assert named("Ear_L").mirror_x and named("Ear_R").mirror_x and not named("Off").mirror_x
push(named("Ear_L"))
assert tuple(round(v, 4) for v in named("Ear_R").points[2][:2]) == (0.5, 0.05), named("Ear_R").points

# Only a layer that has it renames its other side.
named("Ear_L").name = "Horn_L"
assert ops.layer.new() == {"FINISHED"}  # A step: names are matched as one is made.
assert "Horn_R" in [l.name for l in layers.all()]
assert ops.layer.mirror_x_set(layer=str(named("Horn_L").id), on="0") == {"FINISHED"}
named("Horn_L").name = "Fin_L"
assert ops.layer.new() == {"FINISHED"}  # A step: names are matched as one is made.
assert "Horn_R" in [l.name for l in layers.all()]

# On a frame-by-frame layer what is new is new on the drawing shown, whichever drawing the step before showed.
doc = oanim.data.document
TRIANGLE = [(0.2, 0.1), (0.5, 0.1), (0.5, 0.4)]
SQUARE = [(0.2, 0.1), (0.5, 0.1), (0.5, 0.4), (0.2, 0.5)]


def two_drawings():
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    ops.layer.new_fbf_vector()
    for frame, points in ((1, TRIANGLE), (5, SQUARE)):
        doc.frame_current = frame
        assert ops.fbf.drawing_new() == {"FINISHED"}
        layers.active.add_curve(points, closed=True, fill=True)
        ops.mesh.select_none()
    assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}


def points_at(frame):
    doc.frame_current = frame
    return layers.active.point_count


def line():
    layers.active.add_curve([(0.3, 0.6), (0.6, 0.7)])
    ops.mesh.select_none()


two_drawings()
points_at(1)
ops.mesh.select_all()
points_at(5)
ops.mesh.select_all()
points_at(1)
line()
assert points_at(1) == 7, ("a line on the drawing with fewer points, after a step on the other", points_at(1))
points_at(5)
line()
assert (points_at(5), points_at(1)) == (8, 7), (points_at(5), points_at(1))
points_at(9)
assert ops.fbf.drawing_new() == {"FINISHED"}
line()
assert points_at(9) == 4, ("the first line of a new drawing", points_at(9))

# Opened again, the first step (even picking nothing) adds no image of what was there; nor does a copy of a drawing.
two_drawings()
path = os.path.join(tempfile.gettempdir(), "oa_mirror_drawings_%d.oanim" % os.getpid())
assert ops.wm.save_copy(filepath=path) == {"FINISHED"}
for first in (ops.mesh.select_none, ops.fbf.drawing_duplicate):
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
    points_at(5)
    assert first() == {"FINISHED"}
    assert (points_at(5), points_at(1)) == (4, 3), (first, points_at(5), points_at(1))
os.remove(path)

# A copy shown at once isn't new either, though its original shows on another frame.
two_drawings()
points_at(1)
assert ops.fbf.drawing_new(mode="DUPLICATE") == {"FINISHED"}
assert layers.active.point_count == 3, ("a copy of a drawing drawn without Mirror X", layers.active.point_count)

# Drawn on a frame that shows nothing, after a step made while another drawing showed.
two_drawings()
points_at(5)
assert ops.fbf.block_clear() == {"FINISHED"}
points_at(1)
ops.mesh.select_all()
ops.mesh.select_none()
points_at(5)
layers.active.add_curve([(0.3, 0.6), (0.6, 0.7), (0.8, 0.5)])
ops.mesh.select_none()
assert (points_at(5), points_at(1)) == (6, 3), ("a line on an empty frame", points_at(5), points_at(1))

# The same on a sided pair, whose other side shows a drawing with points of the same ids.
assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
for name in ("Ear_L", "Ear_R"):
    ops.layer.new_fbf_vector()
    layers.active.name = name
layers.active = named("Ear_L")
assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}
doc.frame_current = 1
assert ops.fbf.drawing_new() == {"FINISHED"}
layers.active.add_curve([(0.3, 0.1), (0.6, 0.2)])
ops.mesh.select_none()
doc.frame_current = 4
assert ops.fbf.drawing_new(mode="BLANK") == {"FINISHED"}
assert ops.fbf.block_clear() == {"FINISHED"}
layers.active = named("Ear_L")
stroke = ";".join("%f,%f,1,%f,0,0" % (0.15 + i * 0.03, 0.5 - i * 0.01, i * 0.01) for i in range(21))
had = [named(n).point_count for n in ("Ear_L", "Ear_R")]
assert ops.draw.stroke(samples=stroke, pixel=2.0 / doc.height) == {"FINISHED"}
sides = [named(n).point_count - h for n, h in zip(("Ear_L", "Ear_R"), had)]
assert sides[0] == sides[1] > 0, ("a stroke on a cleared block of a sided pair", sides)

# A live copy with Mirror X on, let go of (Break Reference, or its original deleted), is as it showed: none of it is new.
for pair in (False, True):
    for how in ("broken", "original deleted"):
        assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
        original = layers.active
        original.name = "Lid_L" if pair else "Lid"
        original.add_curve([(0.1, 0.1), (0.4, 0.3), (0.8, 0.1)])
        ops.mesh.select_none()
        assert ops.layer.make_reference() == {"FINISHED"}
        copy = layers.active
        copy.name = name = "Lid_R" if pair else "Copy"
        assert _oanim.layer_reference_source(copy.id) != 0
        assert ops.layer.mirror_x_set(on="1") == {"FINISHED"}
        # (Opened afresh, a live copy's drawing is worked out from its original's.)
        path = os.path.join(tempfile.mkdtemp(prefix="oanim_mirror_"), "copy.oanim")
        assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
        assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
        layers.active = named(name)
        shown = sorted(tuple(round(v, 4) for v in p[:2]) for p in named(name).points)
        assert shown
        if how == "broken":
            assert ops.layer.break_reference() == {"FINISHED"}
        else:
            layers.active = named("Lid_L" if pair else "Lid")
            assert ops.layer.delete() == {"FINISHED"}
        now = sorted(tuple(round(v, 4) for v in p[:2]) for p in named(name).points)
        assert now == shown, ("a live copy let go of with Mirror X on", pair, how, len(shown), len(now))

print("mirror_per_layer: ok")
