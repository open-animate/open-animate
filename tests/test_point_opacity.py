"""Point opacity (MeshPoint::opacity): each point's opacity multiplies the line's, not animated. Saved and opened,
carried through subdivide, Hold to Shape and Symmetrize, and Mean Opacity beside Mean Radius. (A Traced line draws it:
tests/test_traced_vector.py.)

The Properties field needs the window: checked live on a private copy.

Run with:  OpenAnimate --background --python tests/test_point_opacity.py
"""

import os
import tempfile

import oanim

wm = oanim.wm
ops = oanim.ops


def close(a, b, tolerance=1e-4):
    return abs(a - b) < tolerance


def fresh():
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    doc = oanim.data.document
    doc.frame_current = 0
    ops.draw.preset_load(name="Ink")
    return oanim.data.layers.active, 2.0 / doc.height


def stroke_text(path, pressure, count=80, seconds=0.5):
    rows = []
    for i in range(count):
        u = i / (count - 1)
        x, y = path(u)
        rows.append("%f,%f,%f,%f" % (x, y, pressure(u), u * seconds))
    return ";".join(rows)


ramp = stroke_text(lambda u: (-0.5 + u, 0.1), lambda u: 1.0)


def fade(layer):
    """The line's points faint at its start, solid at its end."""
    for i, (x, _y, _selected) in enumerate(layer.points):
        oanim._oanim.layer_point_pen_data_set(layer.id, i, {"opacity": 0.05 + 0.95 * min(max(x + 0.5, 0.0), 1.0)})

# --- Drawn: every point solid; set, the line fades where they do --------------------------------------------------------
layer, pixel = fresh()
ops.draw.stroke(samples=ramp, pixel=pixel)
assert all(o == 1.0 for o in layer.opacities), layer.opacities
first_count = len(layer.opacities)
ops.draw.stroke(samples=ramp, pixel=pixel)
fade(layer)
line = layer.opacities[first_count:]
assert len(line) >= 2 and line[0] < 0.4 and line[-1] > 0.95, line

# --- Not animated: the same on another frame -----------------------------------------------------------------------------
before = list(layer.opacities)
oanim.data.document.frame_current = 6
assert layer.opacities == before
oanim.data.document.frame_current = 0

# --- Saved and opened (written only where it isn't 1) --------------------------------------------------------------------
path = os.path.join(tempfile.mkdtemp(prefix="oanim_point_opacity_"), "opacity.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
ops.wm.read_homefile(confirmed="1")
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
layer = oanim.data.layers.active
assert all(close(a, b, 1e-6) for a, b in zip(layer.opacities, before)) and len(layer.opacities) == len(before)

# --- Mean Opacity: the selected points' mean, each moved by as much --------------------------------------------------------
layer, pixel = fresh()
ops.draw.stroke(samples=ramp, pixel=pixel)
fade(layer)
ops.mesh.select_none()
assert layer.mean_opacity is None
was = list(layer.opacities)
layer.select_points([0, 1])
mean = (was[0] + was[1]) / 2.0
assert close(layer.mean_opacity, mean)
layer.mean_opacity = mean + 0.1
assert close(layer.opacities[0], min(was[0] + 0.1, 1.0)) and close(layer.opacities[1], min(was[1] + 0.1, 1.0))
assert all(close(a, b) for a, b in list(zip(layer.opacities, was))[2:]), "the others as they were"
layer.mean_opacity = 5.0
assert all(o <= 1.0 for o in layer.opacities), "kept to 1"

# --- Subdivide: a new point between two takes the opacity the line had there -------------------------------------------
layer, pixel = fresh()
ops.draw.quick_shape(shape="LINE", a="-0.5,0", b="0.5,0", pixel=pixel)
ops.mesh.select_none()
layer.select_points([0])
layer.mean_opacity = 0.2
layer.select_points([0, 1])
assert ops.mesh.subdivide() == {"FINISHED"}
assert layer.point_count == 3
assert close(layer.opacities[2], 0.6, 1e-3), layer.opacities

# --- Hold to Shape keeps the stroke's opacity ---------------------------------------------------------------------------
layer, pixel = fresh()
assert ops.draw.quick_shape(shape="LINE", a="-0.5,0", b="0.5,0", pixel=pixel, opacity="0.3") == {"FINISHED"}
assert all(close(o, 0.3) for o in layer.opacities), layer.opacities
assert wm.redo_last(opacity="0.6") == "FINISHED" and all(close(o, 0.6) for o in layer.opacities)

# --- Symmetrize: the mirrored point takes its partner's opacity ------------------------------------------------------------
layer, pixel = fresh()
ops.draw.quick_shape(shape="LINE", a="-0.5,0.2", b="-0.1,0.3", pixel=pixel, opacity="0.4")
ops.draw.quick_shape(shape="LINE", a="0.5,0.2", b="0.1,0.3", pixel=pixel)
assert [round(o, 4) for o in layer.opacities] == [0.4, 0.4, 1.0, 1.0], layer.opacities
ops.mesh.select_all()
assert ops.mesh.symmetrize(direction="LEFT_TO_RIGHT") == {"FINISHED"}
assert layer.point_count == 4 and all(close(o, 0.4) for o in layer.opacities), layer.opacities

print("point opacity: ok")
