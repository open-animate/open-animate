"""A live copy whose own colour or line width a driver works out shows it on the frame it is for, as an ordinary shape does (it
showed the frame before's in renders, exports and scripts), and so does one driven by what another copy shows.

Run with:  OpenAnimate --background --python tests/test_driven_copy_look.py
"""
import json
import os
import re
import tempfile

import oanim

ops, layers, doc = oanim.ops, oanim.data.layers, oanim.data.document
DONE = {"FINISHED"}


def named(name):
    return next(l for l in layers.all() if l.name == name)


ops.wm.read_homefile(confirmed="1")
doc.frame_current, doc.auto_key = 0, True
layers.active.name = "Art"
oanim.wm.set_draw(line_width=.002, fill_color=(.2, .4, .9, 1), line_color=(.1, .2, .8, 1))
named("Art").add_curve([(-1.2, -.3), (-.3, -.3), (-.3, .3), (-1.2, .3)], closed=True, fill=True)
shape = named("Art").shape_ids[0]
for name in ("Copy", "Second"):
    ops.layer.select_none()
    layers.active = named("Art")
    assert ops.layer.make_reference() == DONE
    layers.active.name = name
    named(name).set_shape_style(0, fill=(1, .1, .1, 1))
for name in ("Art", "Copy"):
    assert ops.anim.driver_add(layer=str(named(name).id), path="shapes[%d].fill" % shape, component="1", expression="frame/20") == DONE
assert ops.anim.driver_add(layer=str(named("Copy").id), path="shapes[%d].line_width" % shape, expression="frame") == DONE

# (Second's green is how far Copy is moved, as its original is.)
for frame, x in ((0, 0.0), (20, 1.0)):
    doc.frame_current = frame
    layers.active = named("Art")
    named("Art").location_x = x
    assert ops.anim.keyframe_insert() == DONE
    assert ops.anim.keys_interpolation_set(interp="LINEAR") == DONE
# While nothing is driven by a copy.
for frame in (5, 12, 4):
    doc.frame_current = frame
    green = named("Copy").shape_style(0)["fill"][1]
    assert abs(green - frame / 20) < 1e-5, ("the copy's colour, no driver reading a copy", frame, green)
source = [{"name": "k", "layer": named("Copy").id, "path": "position", "component": 0}]
assert ops.anim.driver_add(layer=str(named("Second").id), path="shapes[%d].fill" % shape, component="1", expression="k",
                           vars=json.dumps(source)) == DONE


def look(name):
    s = named(name).shape_style(0)
    return s["fill"][1], s["line_width"]


folder = tempfile.mkdtemp(prefix="oanim_driven_copy_")
for frame in (1, 5, 10, 20, 4):
    doc.frame_current = frame
    assert abs(look("Art")[0] - frame / 20) < 1e-5, (frame, look("Art"))
    assert abs(look("Copy")[0] - frame / 20) < 1e-5, ("the copy's colour", frame, look("Copy")[0], frame / 20)
    # (Driven in pixels.)
    width = look("Copy")[1] * doc.height / 2
    assert abs(width - frame) < 1e-3, ("the copy's line width", frame, width)
    assert abs(look("Second")[0] - named("Copy").location_x) < 1e-5 < named("Copy").location_x, (
        "driven by where another copy is", frame, look("Second")[0], named("Copy").location_x)

for frame in (5, 15):
    path = os.path.join(folder, "x.svg")
    doc.frame_current = frame
    assert ops.export.svg(filepath=path) == DONE
    green = "%02x" % round(frame / 20 * 255)
    with open(path, encoding="utf-8") as f:
        fills = re.findall(r'fill="(#[0-9a-f]+)"', f.read().lower())
    assert [c[3:5] for c in fills].count(green) >= 2, (frame, green, fills)

print("a driven copy's look: ok")
