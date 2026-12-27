"""A see-through layer fades as a whole when a mask cuts its lines and its fills apart (End Lines at Edge, or a mask that
cuts only lines or only fills) as it does under any other: its shapes and lines don't show through each other, in renders
and in Export SVG.

Background runs have no GL: there only the file is looked at. Run it in a window (a private copy) for the rest:
    OpenAnimate --python tests/test_faded_masked_apart.py
"""

import os
import tempfile
import xml.etree.ElementTree as ET

import oanim
from oanim import _oanim

ops, L = oanim.ops, oanim.data.layers
W, H, ZOOM = 320, 180, 90.0
SVG = "{http://www.w3.org/2000/svg}"
folder = tempfile.mkdtemp(prefix="oanim_faded_apart_")
# Nothing of it cut, its lines and fills apart, one of them alone; the mask away from the drawing or across it.
MASKS = {"none": None, "cut": {}, "ended": {"end_lines": "1"}, "lines": {"cuts": "LINES"}, "fills": {"cuts": "FILLS"}}


def scene(kind, across, group=False):
    """Two shapes over each other, wide lines, under a mask of this kind (on a group holding them: `group`)."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    ops.layer.new()
    art = L.active
    art.name = "art"
    for i, (kind_of, a, b, fill, line) in enumerate((
            ("BOX", (-1.0, -0.6), (0.2, 0.3), (1.0, 0.8, 0.0, 1.0), (0.0, 0.2, 0.7, 1.0)),
            ("CIRCLE", (-0.4, -0.3), (0.8, 0.6), (0.9, 0.2, 0.1, 1.0), (0.0, 0.5, 0.1, 1.0)))):
        art.add_primitive(kind_of, [a, b], fill=True)
        art.set_shape_style(i, fill=fill, line=line, line_width=0.12, has_outline=True)
    ops.layer.new()
    by = L.active
    by.name = "by"
    by.add_primitive("BOX", [(-0.3, -0.2), (0.1, 0.9)] if across else [(1.2, 0.6), (1.4, 0.8)], fill=True)
    by.visible = False
    ops.mesh.select_none()
    L.active = art
    if group:
        assert ops.layer.group() == {"FINISHED"}
    if MASKS[kind] is not None:
        assert ops.mask.add(sources="by", mode="SUBTRACT", **MASKS[kind]) == {"FINISHED"}, kind
    return art


def shown():
    """The layer alone (over nothing), drawn afresh: in Rendered, in Solid."""
    return [_oanim.render_kept(W, H, ZOOM, 0.0, 0.0, fresh=True, touch=True, solid=solid)[0] for solid in (False, True)]


# --- In the file: the layer's group has the opacity, not each shape ---------------------------------------------------
for kind in MASKS:
    scene(kind, True).opacity = 0.4
    path = os.path.join(folder, "a.svg")
    assert ops.export.svg(filepath=path) == {"FINISHED"}
    drawn = [e for e in ET.parse(path).getroot() if e.tag != SVG + "defs"]
    faded = [e for part in drawn for e in part.iter() if e.get("opacity") == "0.4" or e.get("fill-opacity") == "0.4"]
    assert len(faded) == 1 and faded[0].tag == SVG + "g", (kind, [(e.tag, e.attrib) for e in faded])
    assert len(list(faded[0].iter(SVG + "path"))) >= 4, (kind, "both shapes' fills and lines in it")

# --- As it is drawn (GL only) -----------------------------------------------------------------------------------------
if _oanim.render_kept(W, H, ZOOM, 0.0, 0.0) is None:
    print("test_faded_masked_apart: pictures skipped (no GL in a background run)")
else:
    for group in (False, True):
        for kind in MASKS:
            for across in (False, True):
                art = scene(kind, across, group)
                whole = shown()
                art.opacity = 0.4
                for name, solid, faded in zip(("rendered", "solid"), whole, shown()):
                    assert any(solid), (kind, name)
                    off = sum(abs(a * 0.4 - b) > 3 for a, b in zip(solid, faded))
                    assert off == 0, ("40% isn't the layer at 40%", kind, "across" if across else "away", name,
                                      "in a masked group" if group else "", off)

print("test_faded_masked_apart: ok")
