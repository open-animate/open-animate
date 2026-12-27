"""The order a line uses its tip's images in (BrushSettings::tip_order, BrushTipOrder; the Traced engine's count of the
images it has laid in gpu/raster_traced.cc): a line starts with the first image even where its stamps follow it and the
stamp at its very start is left out; a spray moves on an image a particle, Scatter one a place; Once lays each image
one time and then nothing (a tip of one picture is laid once), Once at Random the same in an order each line draws for
itself; stretched along the line each image is a copy long.

Run with:  OpenAnimate --background --python tests/test_tip_image_order.py
"""

import pathlib
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
IN_TURN, BACK_AND_FORTH, HOLD_LAST, RANDOM, OLD_HOLD_LAST, LIST, ONCE, ONCE_RANDOM = range(8)


def png_grey(size, grey):
    rows = b"".join(b"\0" + bytes([grey]) * size for _ in range(size))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_image_order_"))
(library / "Brush Shapes" / "Three").mkdir(parents=True)
for i in range(3):
    (library / "Brush Shapes" / "Three" / f"{i + 1}.png").write_bytes(png_grey(16, 40 * i))
(library / "Brush Shapes" / "One.png").write_bytes(png_grey(16, 0))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def images(order, name="Three", length=400, **settings):
    """The images a straight line's stamps use, in the order laid (20 pixel stamps 20 pixels apart)."""
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    ps = oanim.data.layers.active.raster_info["pixel_size"]
    wm.set_draw(line_width=20.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    base = {"stabilizeWindow": 0, "name": name, "dynamics": "{}", "spacing": 1.0, "falloff": 0, "antiAliasPx": 1.0,
            "flow": 1.0, "jitter": 0.0, "roundness": 1.0, "rendering": 2, "blend": 0, "taperOn": 0, "fadeOn": 0,
            "minWidthPx": 0.0, "ribbon": 0, "givenSize": 1.0, "shapeDynamics": 1, "align": 0, "colorDynamics": 0,
            "tipAngle": 0.0, "scattering": 0, "count": 1, "countJitter": 0.0, "sprayFixed": 0, "tipOrder": order}
    base.update(settings)
    for k, v in base.items():
        tool(k, v)
    return line(ps, length)


def line(ps, length=400, y=0.5):
    rows = ["%r,%r,1.0,%r" % (x * ps, y * ps, 0.005 * i) for i, x in enumerate(range(0, length + 1, 4))]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live="0") == {"FINISHED"}
    return [s[11] for s in _oanim.raster_traced_stamps()[0]]


def copies(got):
    """A stretched line's pictures, a copy each (its slices of one image run together)."""
    return [v for i, v in enumerate(got) if i == 0 or got[i - 1] != v]


# --- Each order from its first image, the stamps square to the page or following the line ------------------------------
for follow in (0, 1):
    got = images(IN_TURN, align=follow)
    assert len(got) >= 18 and got == [i % 3 for i in range(len(got))], (follow, got)
    got = images(BACK_AND_FORTH, align=follow)
    assert got[:6] == [0, 1, 2, 1, 0, 1], (follow, got)
    got = images(HOLD_LAST, align=follow)
    assert got[:3] == [0, 1, 2] and set(got[3:]) == {2}, (follow, got)
    assert images(ONCE, align=follow) == [0, 1, 2], (follow, "each once, then nothing")
    assert sorted(images(ONCE_RANDOM, align=follow)) == [0, 1, 2], (follow, "each once, in some order")
assert images(LIST, tipList="3,1", align=1)[:4] == [2, 0, 2, 0]
assert len(images(ONCE, length=22)) == 2, "a line shorter than its images uses as many as it has room for"

# --- A tip of one picture is laid once; the Round tip has no images to use up -------------------------------------------
assert images(ONCE, name="One") == [0] and images(ONCE_RANDOM, name="One", align=1) == [0]
assert len(images(IN_TURN, name="One")) >= 18
assert len(images(ONCE, name="Round (built-in)")) >= 18

# --- Once at Random: an order of each line's own ------------------------------------------------------------------------
orders = {tuple(images(ONCE_RANDOM))}
orders |= {tuple(line(oanim.data.layers.active.raster_info["pixel_size"], y=30.0 * i)) for i in range(1, 13)}
assert all(sorted(o) == [0, 1, 2] for o in orders), orders
assert len(orders) > 1, "lines differ"

# --- A spray moves on an image a particle, over its places; Scatter an image a place ------------------------------------
SPRAY = dict(scattering=1, scatterMode=1, particleUnit=1, particleSize=0.4, count=2, sprayBias=0.0, spacing=2.0)
for follow in (0, 1):
    got = images(IN_TURN, align=follow, **SPRAY)
    assert len(got) >= 12 and got == [i % 3 for i in range(len(got))], (follow, got)
    assert images(ONCE, align=follow, **SPRAY) == [0, 1, 2], follow
assert sorted(images(ONCE_RANDOM, **SPRAY)) == [0, 1, 2]
assert images(ONCE, **dict(SPRAY, count=5)) == [0, 1, 2], "used up within a place"
got = images(IN_TURN, scattering=1, scatterMode=0, scatter=0.5, count=2)
assert len(got) >= 36 and got == [(i // 2) % 3 for i in range(len(got))], got

# --- Stretched along the line: an image a copy ---------------------------------------------------------------------------
STRETCHED = dict(ribbon=1, align=1, stretchLength=1.0, stretchFit=0)
assert copies(images(IN_TURN, **STRETCHED))[:6] == [0, 1, 2, 0, 1, 2]
assert copies(images(ONCE, **STRETCHED)) == [0, 1, 2], "then nothing"
assert sorted(copies(images(ONCE_RANDOM, **STRETCHED))) == [0, 1, 2]

# --- The old order that also held the last image reads as Hold Last --------------------------------
got = images(OLD_HOLD_LAST)
assert got[:3] == [0, 1, 2] and len(got) >= 18 and set(got[3:]) == {2}, got

# ... and is stored as it, so Brush Settings shows its name.
ops.wm.read_homefile(confirmed="1")
oanim.data.document.frame_current = 0
ops.layer.new()
art = oanim.data.layers.active
art.add_curve([(-0.5, 0.0), (0.5, 0.0)], fill=False)
ops.mesh.select_all()
assert ops.brush.setting_set(setting="tipOrder", value=str(OLD_HOLD_LAST)) == {"FINISHED"}
assert art.shape_brush(0)["tipOrder"] == HOLD_LAST, art.shape_brush(0)["tipOrder"]

print("tip image order ok")
