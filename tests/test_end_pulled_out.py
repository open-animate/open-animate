"""A line's last point pulled out on a posed frame (gpu/raster_traced.cc's setup_end_follow): its End Taper runs to the new
end and a Stretched tip's strip goes on there, just as with the point moved on the setup frame, for Fade In and Draw Into
Gaps. It comes in smoothly as the point leaves, and a line only stretched or bent keeps its taper where it was on it.

Run with:  OpenAnimate --background --python tests/test_end_pulled_out.py
"""

import json
import math
import pathlib
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

wm, ops, doc = oanim.wm, oanim.ops, oanim.data.document
FIN = {"FINISHED"}


def png(width, height):
    rows = b"".join(b"\0" + bytes(width) for _ in range(height))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_end_"))
(library / "Brush Shapes").mkdir()
(library / "Brush Shapes" / "Wide.png").write_bytes(png(64, 32))
assert ops.preferences.asset_library_set(directory=str(library)) == FIN

BASE = {"dynamics": "{}", "spacing": 0.5, "falloff": 0, "antiAliasPx": 0.0, "minWidthPx": 0.0, "flow": 1.0, "jitter": 0.0,
        "roundness": 1.0, "rendering": 2, "blend": 0, "stabilizeWindow": 0, "scattering": 0, "ribbon": 0,
        "continuousSpray": 1, "taperOn": True, "fadeOn": False, "taperStartOn": False, "taperEndOn": True, "taperKind": 1,
        "taperStartLength": 0.0, "taperEndLength": 0.1, "taperEndShare": 0.3, "animMiddle": 1, "animFollow": 1.0,
        "animFrom": 0, "boilMode": 0}
TAPER = {"dynamics": json.dumps({"size": {"taper": {"min": 0.0, "max": 1.0}}})}
STRIP = {"ribbon": 1, "name": "Wide", "stretchLength": 1.0, "stretchFit": 0}


def line(**settings):
    """A straight line of 51 points from x -200 to 200 pixels, 10 wide."""
    ops.wm.read_homefile(confirmed="1")
    doc.frame_current = 0
    ps = 2.0 / doc.height
    assert ops.layer.new() == FIN
    ops.draw.preset_load(name="Ink")
    wm.set_draw(line_width=10.0 * ps, weld=False, trim=False, fill=False)
    for k, v in {**BASE, **settings}.items():
        assert ops.brush.setting_set(setting=k, value=str(v), target="TOOL") == FIN, k
    rows = ";".join("%r,0.0,1.0,%r,0.0,0.0" % ((-200.0 + 8.0 * i) * ps, 0.012 * i) for i in range(51))
    assert ops.draw.stroke(samples=rows, pixel=ps) == FIN
    doc.auto_key = True
    return oanim.data.layers.active, ps


def laid(move, frame, **settings):
    """The line's stamps [(x, y, half widths along and across)] in pixels, its points moved by `move` on `frame`."""
    layer, ps = line(**settings)
    doc.frame_current = frame
    for i, p in enumerate([(p[0] / ps, p[1] / ps) for p in layer.points]):
        to = move(*p)
        if to != p:
            layer.set_point(i, (to[0] * ps, to[1] * ps))
    doc.frame_current = 3
    doc.frame_current = frame
    return [tuple(v / ps for v in d[:4]) for d in _oanim.traced_line_stamps(layer.id, 0)["dabs"]]


def pulled(dx, dy=0.0):
    return lambda x, y: (x + dx, y + dy) if x > 199.0 else (x, y)


def same(a, b, tolerance=0.05):
    return len(a) == len(b) and all(abs(p - q) < tolerance for s, t in zip(a, b) for p, q in zip(s, t))


# --- As on the setup frame, whichever way the stamps follow, the taper by length or by share, straight on or aside. --------
for name, settings in (("fade in", TAPER), ("gaps", {**TAPER, "animMiddle": 2}), ("share", {**TAPER, "taperKind": 2}),
                       ("strip", STRIP), ("tapered strip", {**TAPER, **STRIP})):
    for off in ((60.0, 0.0), (30.0, 40.0)):
        posed, setup = laid(pulled(*off), 10, **settings), laid(pulled(*off), 0, **settings)
        assert same(posed, setup), (name, off, len(posed), len(setup), posed[-3:], setup[-3:])

# The taper left its old place: full width there now.
rest, posed = laid(pulled(0.0), 0, **TAPER), laid(pulled(80.0), 10, **TAPER)
at = lambda stamps, x: min(stamps, key=lambda s: abs(s[0] - x))[3]
assert at(rest, 195.0) < 0.5 * at(rest, 100.0) and at(posed, 195.0) > 0.95 * at(posed, 100.0), (at(posed, 195.0), at(rest, 195.0))
assert at(posed, 275.0) < 0.5 * at(posed, 100.0), at(posed, 275.0)

# --- Nothing jumps as the point leaves. ------------------------------------------------------------------------------------
was = laid(pulled(0.0), 10, **STRIP)
for step in range(1, 13):
    now = laid(pulled(step * 1.0), 10, **STRIP)
    far = max(math.dist(a[:2], b[:2]) for a, b in zip(now, was))
    assert far < 1.6, ("a picture jumps", step, far)
    was = now

# --- Stretched or bent whole, the taper keeps its place on the line. ---------------------------------------------------------
wide = laid(lambda x, y: (2.0 * x, y), 10, **TAPER)
for x in range(-180, 181, 20):
    assert abs(at(wide, 2.0 * x) - at(rest, float(x))) < 0.35, ("stretched evenly", x, at(wide, 2.0 * x), at(rest, float(x)))
arc = lambda x, y=0.0: (200.0 * math.sin(x / 200.0), 200.0 - 200.0 * math.cos(x / 200.0))
bent = laid(arc, 10, **TAPER)
for x in range(-180, 181, 20):
    here = min(bent, key=lambda s: math.dist(s[:2], arc(x)))
    assert abs(here[3] - at(rest, float(x))) < 0.35, ("bent", x, here[3], at(rest, float(x)))

print("end pulled out tests passed")
