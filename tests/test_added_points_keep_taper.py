"""Points added to a drawn line (Subdivide, the Resample modifier) leave its By Speed tapers as they were drawn: those go by
how far apart the pen's samples were at each end, not by the points put between them since (MeshPoint::added), and so once
the file is saved and opened again. A slowly drawn line's tapers are still shorter than a quick one's.

Run with:  OpenAnimate --background --python tests/test_added_points_keep_taper.py
"""

import json
import math
import os
import tempfile

import _oanim
import oanim

ops, wm = oanim.ops, oanim.wm
FIN = {"FINISHED"}
PIXEL = 2.0 / 1080.0
PATH = os.path.join(tempfile.mkdtemp(), "taper.oanim")
TAPER = json.dumps({"size": {"taper": {"min": 0.0, "max": 1.0}}})


def draw(step):
    """A gentle wave of 60 samples, `step` pixels apart, whose tapers would be 300 pixels long drawn quickly."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new() == FIN
    ops.draw.preset_load(name="Ink")
    wm.set_draw(line_width=20 * PIXEL, weld=False, fill=False, trim=False)
    for k, v in {"stabilizeWindow": 0, "postCorrection": 0, "sharpenCorners": 0, "continuousSpray": 1, "dynamics": TAPER,
                 "taperOn": 1, "taperKind": 1, "taperStartOn": 1, "taperEndOn": 1, "taperBySpeed": 1, "fadeOn": 0,
                 "taperStartLength": 300 * PIXEL, "taperEndLength": 300 * PIXEL}.items():
        assert ops.brush.setting_set(setting=k, value=str(v), target="TOOL") == FIN, k
    rows = ";".join("%r,%r,0.7,%r" % ((i - 30) * step * PIXEL, 20 * math.sin(i / 9.0) * PIXEL, 0.01 * i) for i in range(60))
    assert ops.draw.stroke(samples=rows, pixel=PIXEL, live="0") == FIN
    return oanim.data.layers.active


def sizes(layer):
    """The line's half width in pixels at 30 places along it, by the nearest stamp."""
    stamps = [(d[0], d[6]) for d in _oanim.traced_line_stamps(layer.id, 0, PIXEL)["dabs"]]
    lo, hi = min(s[0] for s in stamps), max(s[0] for s in stamps)
    return [min(stamps, key=lambda s: abs(s[0] - lo - (hi - lo) * i / 29))[1] for i in range(30)]


def same(a, b, what):
    assert max(abs(x - y) for x, y in zip(a, b)) < 0.35, (what, [round(v, 2) for v in a], [round(v, 2) for v in b])


layer = draw(12)
drawn = sizes(layer)
assert drawn[0] < 2 and drawn[-1] < 2 and max(drawn) > 9, drawn
short = sizes(draw(6))
assert short[10] > drawn[1] + 1, ("the slower line is tapered over less of the page", short, drawn)

for how in ("Subdivide", "Subdivide, 3 cuts", "Subdivide twice", "Resample", "Resample by length"):
    layer = draw(12)
    count = len(layer.points)
    if how.startswith("Subdivide"):
        for _ in range(2 if how.endswith("twice") else 1):
            ops.mesh.select_all()
            assert ops.mesh.subdivide(**({"number_cuts": "3"} if "3" in how else {})) == FIN
        assert len(layer.points) > count * 1.9, (how, count, len(layer.points))
    else:
        assert ops.object.modifier_add(type="RESAMPLE") == FIN
        if "length" in how:
            layer.modifier_set(0, split="LENGTH", spacing=0.01)
    same(sizes(layer), drawn, how)
    assert ops.wm.save_as_mainfile(filepath=PATH) == FIN
    assert ops.wm.open_mainfile(filepath=PATH, confirmed="1") == FIN
    same(sizes(oanim.data.layers.active or oanim.data.layers.all()[0]), drawn, how + ", opened again")

print("added points keep taper ok")
