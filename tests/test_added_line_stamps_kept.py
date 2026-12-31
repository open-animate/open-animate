"""A line made without a pen (Shift A) in a brush with Scattering keeps its stamps as a pen's line does: in a duplicate and a
live copy of its layer, with another shape of the layer deleted, once frames were visited, and after saving and opening. A
stroke on a raster layer in Edit Frame 0 stays inside the line art where it shows on that frame.

Run with:  OpenAnimate --background --python tests/test_added_line_stamps_kept.py
"""

import json
import os
import tempfile
import zipfile

import oanim
from oanim import _oanim

doc, layers, ops, wm = oanim.data.document, oanim.data.layers, oanim.ops, oanim.wm
FIN = {"FINISHED"}
PS = 2.0 / doc.height
DIR = tempfile.mkdtemp(prefix="oanim_added_line_")


def tool(name, value):
    assert ops.brush.setting_set(setting=name, value=str(value), target="TOOL") == FIN, name


def make(before=True):
    """A layer with a filled box and, over it, a circle added in a scattering brush."""
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    ops.layer.new()
    layers.active.name = "A"
    ops.wm.tool_draw()
    ops.draw.preset_load(name="Ink")
    for name, value in (("drawSize", 0.03), ("scattering", 1), ("scatter", 1.5), ("spacing", 1.0)):
        tool(name, value)
    if before:
        layers.active.add_curve([(-1.6, -0.9), (-1.4, -0.9), (-1.4, -0.8), (-1.6, -0.8)], closed=True, fill=True)
        layers.active.set_shape_style(0, has_outline=False)
        ops.mesh.select_none()
    assert ops.mesh.primitive_circle_add() == FIN
    return layers["A"]


def stamps(layer, shape):
    return [tuple(round(v, 5) for v in d) for d in _oanim.traced_line_stamps(layer.id, shape, PS)["dabs"]]


layer = make()
was = stamps(layer, 1)
assert len(was) > 20 and len({s[1] for s in was}) > 10, len(was)
assert ops.layer.duplicate() == FIN
assert layers.active.id != layer.id and stamps(layers.active, 1) == was, "duplicated"
layers.active = layer
assert ops.layer.make_reference() == FIN
assert layers.active.id != layer.id and stamps(layers.active, 1) == was, "a live copy"
for n in (5, 0):
    doc.frame_current = n
assert stamps(layer, 1) == was and stamps(layers.active, 1) == was, "frames visited"
ops.layer.select_none()
layers.active = layer
ops.mesh.select_none()
layer.select_points(range(4))
assert ops.mesh.delete() == FIN
assert len(layer.shapes) == 1 and stamps(layer, 0) == was, "the shape under it deleted"

# --- A file from before: the line as it was drawn in it, by its layer and its place there, and from then on that ---------------
layer = make()
place = os.path.join(DIR, "a.oanim")
assert ops.wm.save_copy(filepath=place) == FIN
before = os.path.join(DIR, "before.oanim")
with zipfile.ZipFile(place) as z, zipfile.ZipFile(before, "w") as out:
    for name in z.namelist():
        data = z.read(name)
        if name == "document.json":
            whole = json.loads(data)
            seeds = []

            def strip(v):
                if isinstance(v, dict):
                    if "seed" in v:
                        seeds.append(v.pop("seed"))
                    v = list(v.values())
                if isinstance(v, list):
                    for w in v:
                        strip(w)
            strip(whole)
            assert len(seeds) == 1, ("a plain line, or a fill, has none", seeds)
            data = json.dumps(whole)
        out.writestr(name, data)
was = stamps(layer, 1)
for path in (place, before):
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == FIN
    layer = layers["A"]
    assert stamps(layer, 1) == was, path
    layers.active = layer
    assert ops.layer.duplicate() == FIN and stamps(layers.active, 1) == was, path

# --- Line art moved on another frame: a stroke in Edit Frame 0 ends at it as it shows ------------------------------------------
for frame_by_frame in (False, True):
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    ops.layer.new()
    ops.wm.tool_draw()
    ops.draw.preset_load(name="Ink")
    art = layers.active
    art.name = "Art"
    art.add_curve([(-0.3, -0.3), (0.3, -0.3), (0.3, 0.3), (-0.3, 0.3)], closed=True, fill=False)
    art.set_shape_style(0, has_outline=True, line=(0, 0, 0, 1), line_width=0.03)
    art.line_art = True
    doc.frame_current = 10
    art.location_x = 0.5
    assert ops.anim.keyframe_insert() == FIN
    doc.frame_current = 0
    ops.layer.select_none()
    assert (ops.layer.new_fbf_raster() if frame_by_frame else ops.layer.new_raster()) == FIN
    paint = layers.active
    paint.name = "Paint"
    doc.frame_current = 10
    wm.set_edit_mode("EDIT_FRAME_0")
    ops.wm.tool_draw()
    ops.draw.preset_load(name="Ink")
    for name, value in (("stabilizeWindow", 0), ("scattering", 0), ("spacing", 0.05)):
        tool(name, value)
    wm.set_draw(line_width=0.05, line_color=(1, 0, 0, 1), stay_inside_line_art=True)
    rows = ";".join("%r,0,1,%r" % (0.4 + 0.02 * i, 0.012 * i) for i in range(40))
    assert ops.draw.stroke(samples=rows, pixel=PS) == FIN
    wm.set_draw(stay_inside_line_art=False)
    paint = layers["Paint"]
    inside, outside = (paint.raster_pixel(x, 0.0)[3] for x in (0.7, 0.95))
    assert inside > 0.9 and outside == 0, (frame_by_frame, inside, outside)

print("Added lines keep their stamps: passed")
