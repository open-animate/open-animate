"""A switch wrapped in a switch still shows its one pick; a pose copied from a pinned leg pastes back exactly; and what an
operator refuses changes nothing: a brush setting or a colour that is no number, a gradient's stretch past the last, a row with
nothing to key.

Run with:  OpenAnimate --background --python tests/test_switch_in_switch.py
"""

import math
import os
import tempfile

import _oanim
import oanim

ops, layers, doc, wm = oanim.ops, oanim.data.layers, oanim.data.document, oanim.wm
FIN, NO = {"FINISHED"}, {"CANCELLED"}


def go(frame):
    doc.frame_current = frame


def by(name):
    return next(layer for layer in layers.all() if layer.name == name)


def new_file():
    ops.wm.read_homefile(confirmed="1")
    go(0)
    doc.auto_key = True


def drawing(name, x):
    ops.layer.new()
    layers.active.name = name
    layers.active.add_curve([(x, 0), (x + .4, 0), (x + .4, .4), (x, .4)], closed=True, fill=True)


def reopen():
    path = os.path.join(tempfile.mkdtemp(prefix="oanim_switch_"), "scene.oanim")
    assert ops.wm.save_copy(filepath=path) == FIN and ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN


# --- A switch in a switch shows its pick, keyed, opened again and under the outer one's own pick
new_file()
drawing("A", 0)
drawing("B", 1)
assert ops.layer.wrap_in_switch() == FIN
inner = layers.active if layers.active.type == "SWITCH" else layers.active.parent
inner.name = "Inner"
layers.active = by("A")
assert ops.layer.move_to_group(group=str(by("Inner").id)) == FIN
drawn = lambda: sorted(n for n in oanim.data.draw_order if n in "ABC")
pick = lambda name, switch="Inner": ops.layer.switch_set(child=name, layer=str(by(switch).id))
assert pick("A") == FIN and drawn() == ["A"], drawn()
layers.active = by("Inner")
assert ops.layer.wrap_in_switch() == FIN
by("Inner").parent.name = "Outer"
assert drawn() == ["A"], drawn()
assert pick("B") == FIN and drawn() == ["B"] and by("Inner").switch_active == "B", drawn()
go(10)
assert pick("A") == FIN and drawn() == ["A"], drawn()
reopen()
for frame, name in ((10, "A"), (3, "B"), (12, "A"), (0, "B")):
    go(frame)
    assert drawn() == [name] and by("Inner").switch_active == name, (frame, drawn(), by("Inner").switch_active)
drawing("C", 2)
if by("C").parent is None or by("C").parent.name != "Outer":
    layers.active = by("C")
    assert ops.layer.move_to_group(group=str(by("Outer").id)) == FIN
assert pick("C", "Outer") == FIN
go(3)
assert drawn() == ["C"], drawn()

# --- A pinned leg's pose, near its full reach, pastes back where it was, however often
new_file()
ops.layer.new_bone()
layers.active.name = "Rig"
for i, name in enumerate(("B1", "B2", "B3")):
    if i == 0:
        ops.armature.select_none()
    assert ops.armature.bone_add(name=name, head_x=str(i * .5), head_y="0", tail_x=str(i * .5 + .5), tail_y="0",
                                 parent="B%d" % i if i else "") == FIN
assert ops.armature.ik_end_add(bone="B3") == FIN
assert ops.armature.ik_pin_set(bone="B3", type="IK_END", to="SCENE") == FIN
ends = lambda: [v for b in by("Rig").bones for v in (*b["head"], *b["tail"])]
go(8)
assert ops.armature.ik_drag(bone="B3", x="1.46", y="-.1") == FIN
posed = ends()
for frame in (8, 8, 20, 20):
    assert ops.armature.select_all() == FIN and ops.pose.copy() is not None
    go(frame)
    ops.armature.select_all()
    ops.pose.paste()
    off = max(abs(a - b) for a, b in zip(ends(), posed))
    assert off < 1e-4, (frame, off)

# --- A brush setting that is no number is refused, one out of range is held where a file would hold it
new_file()
layers.active.add_curve([(0, 0), (.4, .1), (.8, 0)], closed=False)
assert ops.mesh.select_all() == FIN
setting = lambda name, value: ops.brush.setting_set(setting=name, value=value)
for name in ("roundness", "spacing", "hueDrift", "sizeJitter"):
    was = layers.active.shape_brush(0)[name]
    for value in ("nan", "inf", "-inf"):
        assert setting(name, value) == NO and layers.active.shape_brush(0)[name] == was, (name, value)
for name, value, held in (("sizeJitter", "3", 1), ("roundness", "-2", .01), ("spacing", "-1", .001), ("roundnessJitter", "9", 1)):
    assert setting(name, value) == FIN and math.isclose(layers.active.shape_brush(0)[name], held, rel_tol=1e-5), name

# --- A gradient's stretch past the last one is refused
new_file()
assert ops.layer.new_gradient() == FIN
for span in ("2147483646", "2147483647", "-2147483648", "1"):
    assert ops.gradient.stop_add(span=span) == NO, span
assert ops.gradient.stop_add(span="0") == FIN

# --- A row with nothing to key leaves the playhead where it is
new_file()
go(10)
layers.active.location_x = 1.0
go(5)
row = str(layers.active.id)
for args in ({"layers": row, "path": "nope"}, {"layers": "999", "path": "position"}):
    assert ops.anim.keys_insert(frame="7", **args) == NO and doc.frame_current == 5, args
assert ops.anim.keys_insert(frame="7", layers=row, path="position") == FIN and doc.frame_current == 7

# --- A motion path's colour that is no number is refused
assert ops.anim.motion_path_style(color="nan,1,1") == NO

# --- With Edit on already, pixels refused off frame 0 don't say to turn it on
new_file()
assert ops.layer.new_raster() == FIN and ops.raster.select_all() == FIN and ops.raster.fill() == FIN
go(6)
wm.set_edit_mode("EDIT_FRAME_0")
assert ops.raster.select_all() == FIN and ops.raster.transform_start() == NO
assert "`" not in wm.banner_report()[3] and "Tab" in wm.banner_report()[3], wm.banner_report()

print("switch in switch: ok")
