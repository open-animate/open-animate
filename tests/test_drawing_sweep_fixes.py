"""The drawing sweep of 2026-12-07: each `# --- ` section builds its own scene and checks one fixed bug.

1. Ctrl C / Ctrl V of a shape with a sub shape keeps the sub shape tree (the pasted hole stays a hole).
2. An older file's Mirror modifier, left out as it opens, takes no driver with it onto the next modifier.
3. The Alt eyedropper takes the line drawn where it is pointed, round sub shapes with their own line and without.
4. A root with its Outline off places no sub shape's own line by its hidden Placement.
5. Erasing on a reference that can't keep point edits changes nothing and pushes no undo step.
6. The Fill eraser cuts a picked layer scaled up as finely as it cuts it active.
7. An Alpha Mask refuses the settings only a Shape Mask has.
8. mesh.style_copy_from refuses a shape= that isn't a shape's number.
9. mask.set refuses a negative child=.
"""
import json
import math
import os
import tempfile
import zipfile

import oanim
from oanim import _oanim

ops, L, wm = oanim.ops, oanim.data.layers, oanim.wm
doc = oanim.data.document
RED, BLACK = (1.0, 0.0, 0.0, 1.0), (0.0, 0.0, 0.0, 1.0)
TMP = tempfile.mkdtemp(prefix="oanim_drawing_sweep_")


def home():
    assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
    doc.frame_current = 0


def fresh():
    ops.layer.new()
    return L.active


def steps():
    return wm.undo_history()[1]


def rows(points):
    return ";".join("%r,%r,%r,%r" % (x, y, 1.0, 0.008 * i) for i, (x, y) in enumerate(points))


def along(ax, ay, bx, by, count=40):
    return [(ax + (bx - ax) * i / (count - 1), ay + (by - ay) * i / (count - 1)) for i in range(count)]


def eraser(preset, size):
    ops.wm.tool_draw(mode="STROKE_ERASER")
    ops.draw.preset_load(name=preset)
    ops.draw.preset_reset(name=preset)
    wm.set_draw(fill_size=size, use_pressure=False, stabilization=0.0)


def square_with_circle(layer):
    """A square with a circle sub shape over its right edge (the square shape 0, the circle 1)."""
    assert layer.add_primitive("BOX", [(0.0, 0.0), (1.0, 1.0)], fill=True)
    assert layer.add_primitive("CIRCLE", [(0.65, 0.1), (1.45, 0.9)], fill=True)
    ops.mesh.select_none()
    ids = layer.shape_ids
    assert ops.mesh.shape_parent_set(shape=str(ids[1]), parent=str(ids[0])) == {"FINISHED"}


# --- 1. Paste keeps the sub shape tree
home()
src = L.active
assert src.add_primitive("BOX", [(0.0, 0.0), (1.0, 1.0)], fill=True)
assert src.add_primitive("BOX", [(0.3, 0.3), (0.7, 0.7)], fill=True)
ids = src.shape_ids
ops.mesh.select_none()
assert ops.mesh.shape_parent_set(shape=str(ids[1]), parent=str(ids[0])) == {"FINISHED"}
assert ops.mesh.shape_op_set(shape=str(ids[1]), op="SUBTRACT") == {"FINISHED"}
src.select_points(list(range(src.point_count)))
assert wm.event_simulate("C", ctrl=True, area="Viewport")
copied = [(src.shape_style(i)["parent"], src.shape_style(i)["op"]) for i in range(src.shape_count)]
for into_same in (False, True):
    dst = src if into_same else fresh()
    first = dst.shape_count
    assert ops.mesh.paste() == {"FINISHED"}
    pasted = [(dst.shape_style(i)["parent"], dst.shape_style(i)["op"]) for i in range(first, dst.shape_count)]
    want = [(-1 if p < 0 else p + first, op) for p, op in copied]
    assert pasted == want, f"pasted into {'the same' if into_same else 'a new'} layer: copied {copied}, pasted {pasted}"
    oanim.data.layers.active = src

# --- 2. A Mirror modifier left out on opening keeps each driver on its own modifier
home()
lay = L.active
lay.name = "Art"
assert lay.add_primitive("BOX", [(-0.5, -0.5), (0.5, 0.5)], fill=True)
for amount in (0.01, 0.02):
    assert ops.object.modifier_add(type="BEVEL") == {"FINISHED"}
    lay.modifier_set(len(lay.modifiers) - 1, amount=amount)
saved = os.path.join(TMP, "mirror_src.oanim")
assert ops.wm.save_as_mainfile(filepath=saved) == {"FINISHED"}
with zipfile.ZipFile(saved) as z:
    files = {n: z.read(n) for n in z.namelist()}
root = json.loads(files["document.json"])
# A driver as the app writes it, on Bevel A, taken from another save (the plain one keeps the amounts as set).
assert ops.anim.driver_add(layer=str(lay.id), path="modifiers[0].amount", expression="0.05") == {"FINISHED"}
driven = os.path.join(TMP, "mirror_driven.oanim")
assert ops.wm.save_as_mainfile(filepath=driven) == {"FINISHED"}
with zipfile.ZipFile(driven) as z:
    root["document"]["drivers"] = json.loads(z.read("document.json"))["document"]["drivers"]


def layers_of(node):
    for child in node.get("layers", []):
        yield child
        yield from layers_of(child)


art = next(x for x in layers_of(root["document"]) if x.get("name") == "Art")
# As an older file had it: a Mirror first, so the driver on Bevel A named modifiers[1].
art["modifiers"].insert(0, {"type": "MIRROR", "name": "Mirror"})
text = json.dumps(root["document"]["drivers"]).replace("modifiers[0].amount", "modifiers[1].amount")
root["document"]["drivers"] = json.loads(text)
files["document.json"] = json.dumps(root).encode()
old = os.path.join(TMP, "mirror_old.oanim")
with zipfile.ZipFile(old, "w") as z:
    for n, b in files.items():
        z.writestr(n, b)
assert ops.wm.open_mainfile(filepath=old) == {"FINISHED"}
lay = next(x for x in L.all() if x.name == "Art")
doc.frame_current = 1
doc.frame_current = 0
amounts = [round(m["amount"], 4) for m in lay.modifiers]
assert [m["type"] for m in lay.modifiers] == ["BEVEL", "BEVEL"], lay.modifiers
assert amounts == [0.05, 0.02], f"the driver on Bevel A (saved as modifiers[1]) now drives: amounts {amounts}"
# A driver on the Mirror itself goes with it.
text = json.dumps(root["document"]["drivers"]).replace("modifiers[1].amount", "modifiers[0].amount")
root["document"]["drivers"] = json.loads(text)
files["document.json"] = json.dumps(root).encode()
with zipfile.ZipFile(old, "w") as z:
    for n, b in files.items():
        z.writestr(n, b)
assert ops.wm.open_mainfile(filepath=old) == {"FINISHED"}
lay = next(x for x in L.all() if x.name == "Art")
doc.frame_current = 1
doc.frame_current = 0
amounts = [round(m["amount"], 4) for m in lay.modifiers]
assert amounts == [0.01, 0.02], f"a driver on the Mirror left out drives another modifier: amounts {amounts}"

# --- 3. The Alt eyedropper takes the line drawn there, round sub shapes
home()
layer = L.active
square_with_circle(layer)
layer.set_shape_style(0, line_width=0.02, line=BLACK)
layer.set_shape_style(1, line_width=0.04, line=RED)


def picked(x, y):
    u = _oanim.color_under(x, y, 0.001)
    return u["found"], tuple(round(c, 3) for c in u["color"])


layer.set_shape_style(1, use_parent_line=False)
# Drawn: the square's left edge black (the root's), the arc past x = 1 red (the sub shape's own).
assert picked(0.0, 0.5) == (True, BLACK), f"Use Parent Line off, the square's left edge: {picked(0.0, 0.5)}"
assert picked(1.45, 0.5) == (True, RED), f"Use Parent Line off, the arc: {picked(1.45, 0.5)}"
layer.set_shape_style(1, use_parent_line=True)
assert picked(1.45, 0.5) == (True, BLACK), f"Use Parent Line on, the arc (drawn black): {picked(1.45, 0.5)}"
assert picked(0.0, 0.5) == (True, BLACK), f"Use Parent Line on, the square's left edge: {picked(0.0, 0.5)}"

# --- 4. A root with Outline off places no sub shape's line
home()
layer = L.active
square_with_circle(layer)
layer.set_shape_style(0, line_width=0.02, line=BLACK, line_align="OUTSIDE")
layer.set_shape_style(1, line_width=0.1, line=RED, use_parent_line=False)
layer.set_shape_style(0, has_outline=False)


def sub_radius():
    placed, _ = layer.shape_placed(1)
    return max(math.hypot(p[0] - 1.05, p[1] - 0.5) for p in placed[0][0] if p[0] > 1.2)


hidden = sub_radius()
layer.set_shape_style(0, line_align="MIDDLE")
middle = sub_radius()
assert abs(hidden - middle) < 1e-3, f"Outline off, its hidden Outside still moves the sub's line: r {hidden:.4f} vs {middle:.4f}"
assert abs(middle - 0.4) < 0.01, middle

# --- 5. Erasing a reference that can't keep point edits changes nothing
home()
a = fresh()
a.add_curve([(-0.8 + 0.08 * i, 0.0) for i in range(21)], fill=False)
a.set_shape_style(0, line_width=0.05, line=BLACK)
assert ops.layer.make_reference() == {"FINISHED"}
ref = L.active
assert not ref.reference["edit_points"]
curves, points, step = ref.curve_count, ref.point_count, steps()
eraser("Stroke Eraser", 0.06)
r = ops.draw.stroke(samples=rows(along(0.0, -0.3, 0.0, 0.3)), pixel=2.0 / doc.height)
assert r == {"CANCELLED"} and steps() == step, f"erasing a locked reference: {r}, undo steps {step} -> {steps()}"
assert (ref.curve_count, ref.point_count) == (curves, points)

# --- 6. The Fill eraser cuts a picked layer scaled up as finely as an active one
S = 4.0


def scaled_scene():
    home()
    far = fresh()
    far.name = "A"
    far.add_curve([(-0.8 + 0.08 * i, 0.9) for i in range(21)], fill=False)
    disc = fresh()
    disc.name = "B"
    assert disc.add_primitive("CIRCLE", [(-0.15, -0.15), (0.15, 0.15)], fill=True)
    disc.set_shape_style(0, line_width=0.0)
    disc.scale_x = S
    disc.scale_y = S
    return far, disc


def cut_points(disc):
    return len(disc.points)


ink = along(0.0, -0.9, 0.0, 0.9, 60)
far, disc = scaled_scene()
oanim.data.layers.active = disc
far.selected = False
eraser("Fill Eraser", 0.08 / S)
assert ops.draw.stroke(samples=rows([(x / S, y / S) for x, y in ink]), pixel=2.0 / doc.height / S) == {"FINISHED"}
own = cut_points(disc)
far, disc = scaled_scene()
oanim.data.layers.active = far
disc.selected = True
eraser("Fill Eraser", 0.08)
assert ops.draw.stroke(samples=rows(ink), pixel=2.0 / doc.height) == {"FINISHED"}
other = cut_points(disc)
assert own == other, f"scaled {S}: {own} points cut active, {other} cut picked beside the active"

# --- 7. An Alpha Mask refuses a Shape Mask's settings
home()
for name, x0, x1 in (("soft", -1.0, 1.0), ("art", -3.0, 3.0)):
    layer = fresh()
    layer.name = name
    assert layer.add_primitive("BOX", [(x0, x0), (x1, x1)], fill=True)
art = L.active
assert ops.mask.add(sources="soft", mode="ADD", kind="ALPHA") == {"FINISHED"}
assert art.masks[0]["kind"] == "ALPHA"
before, step = json.dumps(art.masks, sort_keys=True), steps()
shape_only = ({"grow": "3"}, {"expand": "1"}, {"line": "UNDER"}, {"inside_stroke": "1"}, {"fills_only": "1"},
              {"strokes_only": "1"}, {"filled": "1"}, {"shape": "FILLS_ONLY"}, {"extend": "UP"}, {"cuts": "LINES"},
              {"lines_only": "1"}, {"end_lines": "1"}, {"ends": "FLAT"}, {"reach": "1"})
took = {str(kw): ops.mask.set(index=0, **kw) for kw in shape_only}
wrong = {k: v for k, v in took.items() if v != {"CANCELLED"}}
assert not wrong, f"an Alpha Mask took Shape-only settings: {wrong}"
assert json.dumps(art.masks, sort_keys=True) == before and steps() == step
# Adding to it, or adding a new Alpha Mask, with one is refused too; its own settings are still taken.
assert ops.mask.add(card=0, sources="soft", mode="SUBTRACT", grow="2") == {"CANCELLED"}
assert ops.mask.add(sources="soft", mode="ADD", kind="ALPHA", fills_only="1") == {"CANCELLED"}
assert json.dumps(art.masks, sort_keys=True) == before and steps() == step
assert ops.mask.set(index=0, invert="1", name="Soft") == {"FINISHED"}
assert art.masks[0]["steps"][0]["invert"] and art.masks[0]["name"] == "Soft"
# A Shape Mask still takes them.
assert ops.mask.add(sources="soft", mode="ADD", kind="SHAPE", grow="3") == {"FINISHED"}

# --- 8. style_copy_from refuses a shape= that isn't a number of a shape
home()
layer = L.active
for i in range(3):
    x0 = -1.5 + i * 0.6
    layer.add_curve([(x0, 0), (x0 + 0.4, 0), (x0 + 0.4, 0.4), (x0, 0.4)], closed=True, fill=True)
layer.set_shape_style(1, line=(0.9, 0.9, 0.0, 1.0))
layer.set_shape_style(2, line=(0.0, 0.0, 1.0, 1.0))
ops.mesh.select_none()
layer.select_points([8, 9, 10, 11])
for bad in ("1e6", "2abc", "nan", "", "-1", "3"):
    r = ops.mesh.style_copy_from(layer=str(layer.id), shape=bad, what="LINE")
    assert r == {"CANCELLED"} and layer.shape_style(2)["line"] == (0.0, 0.0, 1.0, 1.0), (bad, r, layer.shape_style(2))
assert ops.mesh.style_copy_from(layer=str(layer.id), shape="1", what="LINE") == {"FINISHED"}
assert tuple(round(c, 3) for c in layer.shape_style(2)["line"]) == (0.9, 0.9, 0.0, 1.0)

# --- 9. mask.set refuses a negative child=
home()
for name, x0, x1 in (("head", -1.0, 1.0), ("art", -3.0, 3.0)):
    layer = fresh()
    layer.name = name
    assert layer.add_primitive("BOX", [(x0, x0), (x1, x1)], fill=True)
art = L.active
assert ops.mask.add(sources="head", mode="ADD") == {"FINISHED"}
step = steps()
r = ops.mask.set(index=0, child=-7, invert=1)
assert r == {"CANCELLED"} and not art.masks[0]["steps"][0]["invert"] and steps() == step, \
    f"mask.set child=-7: {r}, step 0 invert {art.masks[0]['steps'][0]['invert']}"
assert ops.mask.set(index=0, invert=1) == {"FINISHED"} and art.masks[0]["steps"][0]["invert"]

print("test_drawing_sweep_fixes passed")
