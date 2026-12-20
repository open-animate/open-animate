"""A mask's Inside the Stroke ends its area where the line is seen to end, so no strip of what is under the line shows
between them. A Traced line with the Round tip is narrower than its width by its soft edge (Edges: 5/8 of a ramp of
1.5, 2.5 or 3.5 of the document's pixels, traced_round_trim), and the area ended at the whole width while the line's
faint inner edge cleared it too: a brown fill masked inside a skin-coloured circle's black line showed a strip of the
skin between them, a pixel wide at the document's size and as wide zoomed in. The fixture is two ovals made for this.

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_inside_stroke_edge.py
"""

import json
import os
import tempfile
import zipfile

import oanim
from oanim import _oanim

HERE = os.path.dirname(os.path.abspath(__file__)) if "__file__" in globals() else os.path.join(os.getcwd(), "tests")
FIXTURE = os.path.join(HERE, "data", "inside_stroke_edge.oanim")
W, H = 200, 9
EDGE_X, EDGE_Y = 0.3, 0.2  # Layer 1's oval's rightmost point (its handles upright).
BROWN = (0x99, 0x66, 0x00)
SKIN = (0xf2, 0xd9, 0xb3)


def light(p):
    return 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2]


def with_edges(edges):
    """The fixture with both ovals' lines at Edges `edges`, as a file of its own."""
    z = zipfile.ZipFile(FIXTURE)
    doc = json.loads(z.read("document.json"))
    layers = doc["layers"] if "layers" in doc else doc["document"]["layers"]
    for layer in layers:
        for shape in layer["drawing"]["shapes"]:
            shape["style"]["brush"]["antiAliasPx"] = {1: 1.5, 2: 2.5, 3: 3.5}[edges]
    path = os.path.join(tempfile.mkdtemp(), "edges_%d.oanim" % edges)
    with zipfile.ZipFile(path, "w") as out:
        out.writestr("document.json", json.dumps(doc))
    return path


def row(zoom):
    """The pixels of a row through the oval's rightmost point, from inside it to its line, the point at x = W/2."""
    pixels, _ = _oanim.render_kept(W, H, zoom, EDGE_X, EDGE_Y, fresh=True)
    y = H // 2
    return [tuple(pixels[(y * W + x) * 4:(y * W + x) * 4 + 3]) for x in range(W // 2)]


if _oanim.render_kept(W, H, 540.0, 0.0, 0.0) is None:
    print("test_inside_stroke_edge: skipped (no GL in a background run)")
else:
    for edges in (1, 2, 3):
        assert oanim.ops.wm.open_mainfile(filepath=with_edges(edges), confirmed="1") == {"FINISHED"}
        doc = oanim.data.document
        for times in (1.0, 2.0, 4.9, 12.0):
            pixels = row(doc.height / 2.0 * times)
            assert pixels[0] == BROWN, ("Edges", edges, "zoom", times, "inside", pixels[0])
            assert min(map(light, pixels)) < 15, ("Edges", edges, "zoom", times, "no line", pixels[-1])
            # From the brown to the black line nothing much lighter than the brown (its edge pixel can take a little of the
            # line's soft edge over the skin): the skin (light 220) never shows.
            worst = max(pixels, key=light)
            assert light(worst) <= light(BROWN) + 20, ("Edges", edges, "zoom", times, "skin shows", worst,
                                                     [p for p in pixels if light(p) > light(BROWN) + 20])
    print("Inside the Stroke edge tests passed")
