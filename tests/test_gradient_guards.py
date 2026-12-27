"""Gradient layers kept whole at their edges: a number no place reaches (NaN, inf) shows nothing rather than crashing,
Resample and Bevel add no points to them, Move to Layer leaves them and the drawing moved from as they were, a
script's extra point is put back on any frame, a CANCELLED operator changes nothing, a hex colour is hex digits only,
and + puts the new stop on the tick as it is drawn on a bent gradient.

Run with:  OpenAnimate --background --python tests/test_gradient_guards.py
"""

import json
import math
import os
import tempfile
import zipfile

import oanim

ops, L = oanim.ops, oanim.data.layers
doc = oanim.data.document


def scene(**kw):
    ops.wm.read_homefile(confirmed="1")
    args = dict(x1="-1", y1="0", x2="1", y2="0")
    args.update(kw)
    assert ops.layer.new_gradient(**args) == {'FINISHED'}
    return L.active


def finite(color):
    return all(math.isfinite(c) for c in color)


# --- A NaN Squash isn't stored: the setter and the handle drag leave it as it was ------------------------------------
g = scene()
g.gradient_type = 'RADIAL'
try:
    g.gradient_squash = float('nan')
except ValueError:
    pass  # refused, as every float property refuses nan and inf
assert g.gradient["squash"] == 1.0, g.gradient["squash"]
g.gradient_squash = 1e30
assert g.gradient["squash"] == 100.0, g.gradient["squash"]
g.gradient_squash = 1.0
assert g.gradient_handle_drag(-1, float('nan'), 0.0) == 1.0
assert g.gradient["squash"] == 1.0
assert finite(g.gradient_sample(0.0, 0.3)["color"])
assert finite(g.gradient_sample(float('nan'), 0.3)["color"])

# --- A stop at NaN shows nothing and doesn't crash; a file's at 1e39 is put right as it opens --------------------------
g = scene()
g.set_point(0, (float('nan'), 0.0))
c = g.gradient_sample(0.0, 0.0)["color"]
assert finite(c) and c[3] == 0.0, c
assert len(g.gradient_image(8, 8)) == 8 * 8 * 4
L.active = g
assert ops.gradient.stop_add() == {'CANCELLED'}
g = scene()
folder = tempfile.mkdtemp()
a, b = os.path.join(folder, "a.oanim"), os.path.join(folder, "b.oanim")
assert ops.wm.save_as_mainfile(filepath=a) == {'FINISHED'}
d = json.loads(zipfile.ZipFile(a).read("document.json"))
layer = next(l for l in d["document"]["layers"] if "gradient" in l)
layer["drawing"]["points"][0]["pos"] = [1e39, 0.0]
layer["gradient"]["squash"] = 1e300
with zipfile.ZipFile(b, "w") as z:
    z.writestr("document.json", json.dumps(d))
assert ops.wm.open_mainfile(filepath=b) == {'FINISHED'}
g = next(l for l in L.all() if l.type == 'VECTOR' and l.is_gradient)
assert g.gradient["squash"] == 1.0, g.gradient["squash"]
c = g.gradient_sample(0.0, 0.0)["color"]
assert finite(c) and c[3] == 1.0, c
assert len(g.gradient_image(8, 8)) == 8 * 8 * 4
L.active = g
assert ops.gradient.stop_add() == {'FINISHED'}

# --- Resample, Bevel and Resample Self leave a gradient's stops its only points -------------------------------------
g = scene(color1="#2040a0", color2="#ffe080")
before = g.gradient_sample(0.0, 0.3)["color"]
assert ops.object.modifier_add(type="RESAMPLE") == {'FINISHED'}
g = L.active
after = g.gradient_sample(0.0, 0.3)["color"]
assert after[3] > 0.99 and all(abs(x - y) < 1e-4 for x, y in zip(before, after)), (before, after)
assert max(g.gradient_image(16, 9)[3::4]) == 255
assert len(g.gradient_places()["stops"]) == 2
g = scene()
assert ops.gradient.stop_add() == {'FINISHED'}
g = L.active
g.set_point(2, (0.0, 0.8))
ops.mesh.select_none()
g.select_points([2])
assert ops.mesh.peak() == {'FINISHED'}
assert ops.object.modifier_add(type="BEVEL") == {'FINISHED'}
g = L.active
g.modifier_set(0, amount=0.3)
assert g.gradient_sample(0.0, 0.3)["color"][3] > 0.99
assert len(g.gradient_places()["stops"]) == 3
ops.wm.read_homefile(confirmed="1")
ops.layer.new()
line = L.active
line.name = "Line"
line.add_curve([(-1.5, 0.0), (-0.5, 0.0), (0.5, 0.0), (1.5, 0.0)], closed=False, fill=False)
assert ops.layer.new_gradient(x1="-1", y1="0", x2="1", y2="0") == {'FINISHED'}
gn = L.active.name
assert ops.object.modifier_add(type="CURVE_DEFORM") == {'FINISHED'}
L[gn].modifier_set(0, layer="Line", shape=line.shapes[0][0], precision=0.0, resample_self=True)
assert L[gn].gradient_sample(0.0, 0.2)["color"][3] > 0.99

# --- A deform's Precision cuts the path to follow the bend: its stops stay on their own points -----------------------
def caged(stops=2, precision=0.002):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    assert ops.layer.new() == {'FINISHED'}
    cage = L.active
    cage.name = "Cage"
    assert cage.add_primitive("BOX", [(-0.25, -0.25), (0.25, 0.25)], fill=False)
    assert ops.layer.new_gradient(x1="-1.3", y1="0", x2="1.3", y2="0", color1="#000000", color2="#ffffff") == {'FINISHED'}
    name = L.active.name
    if stops == 3:
        assert ops.gradient.stop_add() == {'FINISHED'}
        assert ops.gradient.stop_set(stop="1", color="#ff0000") == {'FINISHED'}
    assert ops.object.modifier_add(type="CAGE_DEFORM") == {'FINISHED'}
    L[name].modifier_set(0, layer="Cage", shape=L["Cage"].shapes[0][0], cage_method="ENVELOPE", precision=precision)
    doc.frame_current = 1
    cage = L["Cage"]
    for i, p in enumerate(cage.points):
        if p[0] > 0.0:
            cage.set_point(i, (p[0] + 0.05, p[1] - 0.1))
    return L[name]


for stops in (2, 3):
    g = caged(stops)
    points = g.evaluated()[0]
    assert len(points) > stops + 4, ("the deform cut the path", len(points))
    places = g.gradient_places()["stops"]
    assert len(places) == stops, places
    # (points: the stops' own first, the cuts' after)
    for n, at in enumerate(sorted(points[:stops])):
        assert math.dist(at, places[n][1:]) < 1e-5, ("a stop on its own point", stops, n, at, places[n])
    for n, want in enumerate([(0, 0, 0), (1, 1, 1)] if stops == 2 else [(0, 0, 0), (1, 0, 0), (1, 1, 1)]):
        c = g.gradient_sample(*places[n][1:])["color"]
        assert c[3] > 0.99 and all(abs(a - b) < 0.02 for a, b in zip(c, want)), ("its colour there", stops, n, c)
    # The same bend followed less closely is nearly the same gradient.
    cut = [g.gradient_sample(x / 4, 0.1)["color"][0] for x in range(-6, 7)]
    plain = [caged(stops, 0.0).gradient_sample(x / 4, 0.1)["color"][0] for x in range(-6, 7)]
    assert max(abs(a - b) for a, b in zip(cut, plain)) < 0.15, (cut, plain)

# --- Move to Layer into a gradient is refused, and out of one moves nothing -----------------------------------------
grad = scene()
gname, gid = grad.name, grad.id
assert ops.layer.new() == {'FINISHED'}
art = L.active
aname = art.name
art.add_curve([(0.0, 0.5), (0.5, 0.6), (0.8, 0.2)])
ops.mesh.select_all()
assert ops.mesh.move_to_layer(target=str(gid)) == {'CANCELLED'}
assert len(L[aname].points) == 3 and len(L[gname].points) == 2
L.active = L[gname]
ops.mesh.select_all()
assert ops.mesh.move_to_layer(target=str(art.id)) == {'CANCELLED'}
assert len(L[aname].points) == 3 and len(L[gname].points) == 2

# --- A script's extra point is put back on another frame too, the stops kept -----------------------------------------
g = scene()
was = g.gradient_sample(-0.5, 0.0)["color"]
doc.frame_current = 5
g.split_segment(0, 0, 0.5)
assert len(g.points) == 3
assert ops.gradient.stop_set(stop="1", color="#ffffff") == {'FINISHED'}
assert len(g.points) == 2 and len(g.gradient["stops"]) == 2, (g.points, g.gradient["stops"])
assert all(abs(c - 1.0) < 1e-6 for c in g.gradient["stops"][1]["color"][:3]), g.gradient["stops"]

# --- CANCELLED leaves the stops and picks as they were ----------------------------------------------------------------
g = scene()
assert ops.gradient.stop_add() == {'FINISHED'}
g = L.active
ops.gradient.pick(stop="0")
before = g.gradient
assert ops.gradient.span_set(span="0", midpoint="0.2", falloff="BAD") == {'CANCELLED'}
assert g.gradient["stops"][0]["midpoint"] == before["stops"][0]["midpoint"]
# (The largest number there is, too: one more than it is below 0, so it once passed for a span and the app went down.)
for span in ("2147483647", "2", "-1"):
    assert ops.gradient.span_set(span=span, midpoint="0.2") == {'CANCELLED'}, span
assert ops.gradient.pick(stop="1", span="99") == {'CANCELLED'}
assert g.gradient["active_stop"] == before["active_stop"]

# --- A hex colour is hex digits only --------------------------------------------------------------------------------
g = scene()
had = g.gradient["stops"][0]["color"]
for text in ("#-12345", "#+12345", "# 12345", "#12345g"):
    assert ops.gradient.stop_set(stop="0", color=text) == {'CANCELLED'}, text
assert g.gradient["stops"][0]["color"] == had
assert ops.gradient.stop_set(stop="0", color="#ff8000") == {'FINISHED'}
assert abs(g.gradient["stops"][0]["color"][1] - 128 / 255) < 1e-6

print("gradient guards: ok")
