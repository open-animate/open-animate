"""A closed line ended by a mask with a Reach past its edge, in an SVG: both its ends go past the edge as far as Reach
says, wherever the line starts; and with all of it within reach,
the whole line shows.

Run with:  OpenAnimate --background --python tests/test_closed_line_reach.py
"""

import os
import re
import tempfile

import oanim

ops, doc, layers = oanim.ops, oanim.data.document, oanim.data.layers
FIN = {'FINISHED'}
OUT = os.path.join(tempfile.mkdtemp(), "reach.svg")
WIDTH = 0.12


def ends(turn, reach, edge=0.0):
    """How far left of the mask's edge (x = edge) the circle's line goes, above and below its middle (units)."""
    assert ops.wm.read_homefile(confirmed="1") == FIN
    doc.width, doc.height = 640, 360
    area = layers.active
    area.add_curve([(edge, -1.5), (3, -1.5), (3, 1.5), (edge, 1.5)], closed=True, fill=True)
    ops.mesh.select_all()
    ops.mesh.peak()
    ops.mesh.select_none()
    area.visible = False
    assert ops.layer.new() == FIN
    art = layers.active
    art.add_primitive("CIRCLE", [(-0.6, -0.6), (0.6, 0.6)], fill=True)
    art.set_shape_style(0, has_outline=True, line=(0, 0, 0.7, 1), line_width=WIDTH, fill=(1, 0, 0, 1))
    ops.mesh.select_none()
    art.rotation = turn
    assert ops.mask.add(layer=str(art.id), sources=str(area.id), end_lines="1", reach=str(reach), shape="FILLS_ONLY") == FIN
    assert ops.export.svg(filepath=OUT) == FIN
    text = open(OUT, encoding="utf-8").read()
    paths = re.findall(r'<path[^>]*d="([^"]*)"[^>]*>', text)
    assert paths, text[:600]
    line = [tuple(map(float, p)) for p in re.findall(r"(-?[\d.]+)[ ,](-?[\d.]+)", paths[-1])]
    upper = [x for x, y in line if y < 170]
    lower = [x for x, y in line if y > 190]
    return tuple(edge - (min(half) - 320) / 180 for half in (upper, lower))


for turn in range(0, 360, 30):
    # The end's middle is Reach's share of a width past the edge, its round end half a width more.
    for past in ends(turn, 1.0):
        assert abs(past - WIDTH) < 0.012, ("an end of the line stops short of its Reach", turn, past)
# All of what is hidden within reach: the whole circle, 0.6 and half its width across.
for past in ends(40, 1.0, edge=-0.58):
    assert abs(past - (0.6 + WIDTH / 2 - 0.58)) < 0.012, ("the whole line isn't drawn", past)

print("Closed line reach tests passed")
