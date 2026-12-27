"""A tapered line longer or shorter than it was drawn (moved by its keys, a bone or a deform) tapers in an exported SVG where
it does in a render: over the same share of the line, not over as many pixels as when it was drawn.

Run with:  OpenAnimate --background --python tests/test_export_taper_stretched.py
"""

import os
import re
import tempfile

import oanim

ops, doc, layers, wm = oanim.ops, oanim.data.document, oanim.data.layers, oanim.wm
FIN = {'FINISHED'}
OUT = os.path.join(tempfile.mkdtemp(), "line.svg")


def widths(shares, masks=False):
    """How tall the exported line is, its outline read at `shares` of the way from its left end to its right; with `masks`
    where it is a mask."""
    assert ops.export.svg(filepath=OUT, transparent="1") == FIN
    text = open(OUT, encoding="utf-8").read()
    if masks:
        text = "".join(re.findall(r"<mask.*?</mask>", text, re.S))
    numbers = []
    for d in re.findall(r'<path[^>]* d="([^"]+)"', text):
        for part in re.findall(r'[ML]([^A-Za-z]+)', d):
            v = [float(n) for n in re.findall(r'-?[\d.]+(?:e-?\d+)?', part)]
            # (Not a mask's own frame, past the picture's edges.)
            numbers += [p for p in zip(v[::2], v[1::2]) if 0 < p[0] < doc.width]
    assert len(numbers) > 20, text[:600]
    left, right = min(p[0] for p in numbers), max(p[0] for p in numbers)
    found = []
    for s in shares:
        x = left + (right - left) * s
        near = [p[1] for p in numbers if abs(p[0] - x) < (right - left) * 0.02]
        assert near, (s, "no outline there")
        found.append(max(near) - min(near))
    return found


def line():
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.auto_key = True
    doc.width, doc.height = 1280, 720
    doc.frame_current = 0
    assert ops.layer.new() == FIN
    ops.wm.tool_draw(mode="FREEHAND")
    ops.draw.preset_load(name="Tapered")
    wm.set_draw(line_width=0.1, stabilize_window=0, line_color=(0, 0, 0, 1))
    layers.active.add_curve([(-0.3, 0.0), (0.1, 0.0), (0.5, 0.0)])
    layers.active.set_shape_style(0, line_width=0.1)


SHARES = (0.1, 0.2, 0.35, 0.5, 0.65, 0.8, 0.9)
line()
drawn = widths(SHARES)
assert drawn[0] < 0.7 * drawn[3] and drawn[-1] < 0.7 * drawn[3], ("it tapers", drawn)
for longer in (1.6, 0.6):
    line()
    doc.frame_current = 10
    assert ops.mesh.select_all() == FIN
    assert ops.mesh.resize(scale_x=repr(longer), scale_y="1") == FIN
    doc.frame_current = 11
    doc.frame_current = 10
    now = widths(SHARES)
    for s, a, b in zip(SHARES, drawn, now):
        assert abs(a - b) < 1.5, ("at", s, "of a line", longer, "times as long", drawn, now)

# The same line as a mask on a box.
line()
layers.active.name = "Line"
doc.frame_current = 10
assert ops.mesh.select_all() == FIN
assert ops.mesh.resize(scale_x="1.6", scale_y="1") == FIN
doc.frame_current = 0
ops.layer.select_none()
assert ops.layer.new() == FIN
box = layers.active
box.add_primitive("BOX", [(-1.6, -0.8), (1.6, 0.8)], fill=True)
box.set_shape_style(0, fill=(0, 0, 0, 1), has_outline=False)
assert ops.mask.add(sources="Line", mode="ADD") == FIN
next(l for l in layers.all() if l.name == "Line").visible = False
doc.frame_current = 10
now = widths(SHARES, masks=True)
for s, a, b in zip(SHARES, drawn, now):
    assert abs(a - b) < 2.0, ("at", s, "of the line as a mask", drawn, now)
print("ok")
