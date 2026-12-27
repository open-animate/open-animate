"""A line's paper that arrives after its stamps were made is used once it is there. The iPad's engine is sent the papers
after the layers that use them (grain_put in src/assets/brushes.cc), so its first stamps of a grainy line are made with
no paper to read; the renderer keeps a line's stamps from render to render (SceneRenderer's line_dabs_, by kept_key),
and once kept them without the brushes' generation in the key: the line showed with no paper level forever, its paper
a scrambled fine noise unlike the PC's. The same on the PC when a paper is added to the asset library after a line
using it was drawn. Here: a Traced line with a paper missing from the library, rendered by a kept renderer, then the
paper put in the library and the brushes reloaded; the kept renderer must then draw what a fresh one does, at the
camera's pixels (zoomed out) and at the screen's (zoomed in).

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_paper_arrives_late.py   (or run_python over remote control)

Run with:  OpenAnimate --background --python tests/test_paper_arrives_late.py
"""

import math
import pathlib
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
W, H = 480, 270


def png_write(path, width, height, grey):
    rows = b"".join(b"\x00" + bytes(grey[y * width:(y + 1) * width]) for y in range(height))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


library_was = _oanim.asset_library()
library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_late_paper_")) / "library"
(library / "Grains").mkdir(parents=True)
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}
NAME = "Late Paper"


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
doc.frame_current = 0
ps = 2.0 / doc.height
assert ops.layer.new() == {"FINISHED"}
layer = oanim.data.layers.active
ops.draw.preset_load(name="Ink")
wm.set_draw(line_width=24.0 * ps, line_color=(0.1, 0.1, 0.1, 1.0))
for k, v in {"dynamics": "{}", "spacing": 0.1, "grain": 1, "grainName": NAME, "grainScale": 0.05,
             "grainEachStamp": 0, "grainDepth": 1.0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
             "stabilizeWindow": 0, "stabilizeSettle": 0}.items():
    tool(k, v)
samples = ";".join("%r,%r,%r,%r,%r,%r" % ((-200.0 + 14.0 * i) * ps, (60.0 * math.sin(i * 0.2)) * ps, 0.8, 0.012 * i,
                                          0.0, 0.0) for i in range(30))
assert ops.draw.stroke(samples=samples, pixel=ps) == {"FINISHED"}
assert layer.shape_brush(0)["grainName"] == NAME, layer.shape_brush(0)["grainName"]

camera_zoom = doc.height / 2.0
zooms = (camera_zoom * 0.5, camera_zoom * 2.0)


def render(zoom, renderer, fresh=False):
    got = _oanim.render_kept(W, H, zoom, 0.0, 0.0, fresh=fresh, renderer=renderer)
    return None if got is None else got[0]


def differ(a, b):
    return sum(1 for i in range(3, len(a), 4) if abs(a[i] - b[i]) > 8)


before = [render(z, n + 1) for n, z in enumerate(zooms)]
if before[0] is None:
    print("test_paper_arrives_late: skipped (no OpenGL in a background run)")
else:
    # The paper comes: a paper with strong dark and light patches, so the line's alpha shows it.
    GW = GH = 64
    png_write(str(library / "Grains" / (NAME + ".png")), GW, GH,
              [255 if ((x // 8) + (y // 8)) % 2 else 20 for y in range(GH) for x in range(GW)])
    assert ops.preferences.brushes_reload() == {"FINISHED"}
    for n, zoom in enumerate(zooms):
        kept = render(zoom, n + 1)
        whole = render(zoom, 0, fresh=True)
        ink = sum(1 for i in range(3, len(whole), 4) if whole[i] > 8)
        assert ink > 2000, (zoom, "line drawn", ink)
        # The paper shows (else this proves nothing), and the kept renderer draws it as a fresh one does.
        assert differ(before[n], whole) > ink // 20, (zoom, "paper changes the line", differ(before[n], whole), ink)
        assert differ(kept, whole) == 0, (zoom, "kept renderer still draws the line without its paper",
                                          differ(kept, whole), ink)
    print("test_paper_arrives_late: OK")
# In a window the library is a kept preference: put it back.
if library_was:
    assert ops.preferences.asset_library_set(directory=library_was) == {"FINISHED"}
