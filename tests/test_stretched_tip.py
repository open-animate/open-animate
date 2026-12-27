"""Stretched tips and grain placement (BrushSettings' ribbon, stretch_length, stretch_fit, grain_place, grain_match;
gpu/raster_traced.cc). A Stretched tip lays its picture along the line as one strip of copies: Length sets a copy's
length (a share of the picture's own), the strip ends where the line does, Fit to Line makes the line hold a whole
number of copies, and Stretched wins over Scattering. Animated (Along the Stroke), From pins the pattern at the line's
start, end or middle, New Copies grows, pops or fades the copy the line is reaching, and Boil re-picks copies' pictures
and slides the whole pattern along. The grain's Placement: Canvas (fixed), Per Stamp (each stamp, or a Stretched
tip's copy, carries its own) or Stretched (run along the line), Match Picture repeating it a whole number of times a
copy; on the CPU's painted pixels and the GPU's grain places alike.

Run with:  OpenAnimate --background --python tests/test_stretched_tip.py
"""

import json
import math
import pathlib
import random
import struct
import tempfile
import zlib

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
Q = 1.0 / 255.0
SLICED = ("x", "y", "rx", "ry", "angle", "cap", "amount", "r", "g", "b", "depth", "image", "flips", "slice0",
          "slice1", "axis")


def close(a, b, tolerance=1e-3):
    return abs(a - b) < tolerance


def png_grey(width, height, value):
    rows = b"".join(b"\0" + bytes(value(x, y) for x in range(width)) for y in range(height))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


library = pathlib.Path(tempfile.mkdtemp(prefix="oanim_stretched_"))
(library / "Brush Shapes").mkdir()
# Twice as wide as tall: a copy 10 pixels along on a line 20 across. Solid and square: 20 along.
(library / "Brush Shapes" / "Wide.png").write_bytes(png_grey(64, 32, lambda x, y: 0))
(library / "Brush Shapes" / "Solid.png").write_bytes(png_grey(16, 16, lambda x, y: 0))
# A strong paper: 13 by 13 pixels of black and white at random (fixed), so where it lies is easy to tell.
(library / "Grains").mkdir()
NOISE = random.Random(4242).choices((0, 1), k=169)
(library / "Grains" / "Noise.png").write_bytes(png_grey(13, 13, lambda x, y: 255 * NOISE[y * 13 + x]))
assert ops.preferences.asset_library_set(directory=str(library)) == {"FINISHED"}


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


PLAIN = {"dynamics": "{}", "spacing": 0.5, "falloff": 0, "antiAliasPx": 1.0, "flow": 1.0, "jitter": 0.0,
         "roundness": 1.0, "rendering": 2, "blend": 0, "taperOn": 0, "fadeOn": 0, "scattering": 0,
         "shapeDynamics": 0, "colorDynamics": 0, "tipAngle": 0.0, "tipColor": 0, "stabilizeWindow": 0,
         "ribbon": 1, "name": "Wide", "stretchLength": 1.0, "stretchFit": 0, "grain": 0, "grainPlace": 0,
         "grainMatchPicture": 0, "minWidthPx": 0.0}


def raster(width_px=20.0, **settings):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=width_px * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    base = dict(PLAIN)
    base.update(settings)
    for k, v in base.items():
        tool(k, v)
    return layer, ps


def stroke(points, ps):
    rows = ";".join("%r,%r,1.0,%r" % (x * ps, y * ps, 0.01 * i) for i, (x, y) in enumerate(points))
    assert ops.draw.stroke(samples=rows, pixel=ps, live="0") == {"FINISHED"}


def slices():
    got, _ = _oanim.raster_traced_stamps()
    return [dict(zip(SLICED, t)) for t in got]


def copies(s):
    """The slices grouped by copy (a new one where a slice starts its picture)."""
    out = []
    for i, t in enumerate(s):
        if i == 0 or t["slice0"] <= 1e-5:
            out.append([])
        out[-1].append(t)
    return out


def alpha(layer, ps, x, y):
    return layer.raster_pixel((math.floor(x) + 0.5) * ps, (math.floor(y) + 0.5) * ps)[3]


# --- Settings: held to their ranges, saved with a vector line's brush ----------------------------------------------
ops.wm.read_homefile(confirmed="1")
oanim.data.document.frame_current = 0
ops.layer.new()
art = oanim.data.layers.active
vps = 2.0 / oanim.data.document.height
art.add_curve([(-40.0 * vps, 0.0), (40.0 * vps, 0.0)], fill=False)
ops.mesh.select_all()
for setting, value, want in (("stretchLength", "50", 10.0), ("stretchLength", "0", 0.01), ("stretchLength", "1.5", 1.5),
                             ("grainPlace", "7", 2), ("grainPlace", "-2", 0), ("grainPlace", "1", 1),
                             ("animEnds", "9", 2), ("stretchFit", "1", 1), ("grainMatchPicture", "1", 1), ("stretchAlong", "1", 1)):
    assert ops.brush.setting_set(setting=setting, value=value) == {"FINISHED"}
    assert close(float(art.shape_brush(0)[setting]), want, 1e-5), (setting, value, art.shape_brush(0)[setting])
saved = pathlib.Path(tempfile.mkdtemp(prefix="oanim_stretched_file_")) / "stretched.oanim"
assert ops.wm.save_as_mainfile(filepath=str(saved)) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=str(saved), confirmed="1") == {"FINISHED"}
kept = [l for l in oanim.data.layers if l.shape_count][0].shape_brush(0)
assert close(kept["stretchLength"], 1.5) and kept["stretchFit"] and kept["grainPlace"] == 1 and \
    kept["grainMatchPicture"] and kept["animEnds"] == 2 and kept["stretchAlong"], kept

# --- Length: a copy's length a share of the picture's own (10 pixels here) ---------------------------------------------
layer, ps = raster(stretchLength=2.0)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
s = slices()
assert s and all(t["axis"] == 1 for t in s), s[:2]
assert close(s[0]["slice1"], 0.2, 1e-4), ("4 pixels of a 20-pixel copy", s[0])
assert 4 <= len(copies(s)) <= 6, len(copies(s))

# --- Thickness Along the Line: a tip half as thick is drawn half as long, the strip as wide as its size; off, half as wide
for on, wide, many in ((0, 5.0, 10), (1, 10.0, 20)):
    layer, ps = raster(roundness=0.5, stretchAlong=on)
    stroke([(0.0, 0.0), (100.0, 0.0)], ps)
    s = slices()
    assert all(close(t["rx"], wide, 0.01) for t in s), (on, s[0])
    assert abs(len(copies(s)) - many) <= 1, (on, len(copies(s)))

# --- Edge Inside: squashed however thin, the strip is 2 pixels wide at the least ---------------------------------------
for inside, half in ((1, 1.0), (0, 0.3)):
    layer, ps = raster(width_px=60.0, roundness=0.01, stretchAlong=0, edgeInside=inside)
    stroke([(0.0, 0.0), (100.0, 0.0)], ps)
    s = slices()
    assert s and all(close(t["rx"], half, 0.01) for t in s), ("squashed, Edge Inside", inside, s[0])

# --- Whole slices only, no slice past the line's end: 103 long, 10 copies of 4, 4 and 2 pixels ----------------------------------------------------------
layer, ps = raster()
stroke([(0.0, 0.0), (103.0, 0.0)], ps)
s = slices()
assert close(sum(2.0 * t["ry"] for t in s), 100.0, 0.05), sum(2.0 * t["ry"] for t in s)
assert close(s[-1]["x"] + s[-1]["ry"], 100.0, 0.05), (s[-1]["x"], s[-1]["ry"])
layer, ps = raster()
stroke([(0.0, 0.0), (105.0, 0.0)], ps)
s = slices()
assert close(s[-1]["slice1"], 0.4, 0.01), ("one whole slice into its copy", s[-1])
# A dot and a line shorter than a slice paint nothing.
for x in (0.0, 3.0):
    layer, ps = raster()
    assert ops.draw.stroke(samples="0.0,0.0,1.0,0.0;%r,0.0,1.0,0.01" % (x * ps), pixel=ps, live="0") == {"CANCELLED"}, x
    assert not layer.raster_tiles, x

# --- Fit to Line: a whole number of copies, each a little longer ---------------------------------------------------------
layer, ps = raster(stretchFit=1)
stroke([(0.0, 0.0), (104.0, 0.0)], ps)
groups = copies(slices())
assert len(groups) == 10, len(groups)
assert close(groups[-1][-1]["slice1"], 1.0, 1e-3), ("the last copy whole", groups[-1][-1])
for g in groups:
    assert close(sum(2.0 * t["ry"] for t in g), 10.4, 0.02), [2.0 * t["ry"] for t in g]
# Shorter than one copy: one squashed copy.
layer, ps = raster(stretchFit=1)
stroke([(0.0, 0.0), (6.0, 0.0)], ps)
groups = copies(slices())
assert len(groups) == 1 and close(groups[0][-1]["slice1"], 1.0, 1e-3), groups

# --- Stretched wins over Scattering: the strip stays on the line ------------------------------------------------------
layer, ps = raster(scattering=1, scatter=2.0, count=3)
stroke([(0.0, 0.0), (100.0, 0.0)], ps)
s = slices()
assert s and all(t["axis"] == 1 and close(t["y"], 0.0, 1e-3) for t in s), [(t["axis"], t["y"]) for t in s[:4]]
assert close(sum(2.0 * t["ry"] for t in s), 100.0, 0.05)

# --- Grain placement on the CPU ----------------------------------------------------------------------------------------
# The Solid picture stretched: a copy 20 pixels along. The grain's tile 13 pixels, so a copy is no whole number of
# tiles: carried by each copy the grain repeats every copy; on the canvas or run along the line it doesn't.


def grained(place, match=0, y0=0.0):
    layer, ps = raster(name="Solid", grain=1, grainName="Noise",
                       grainDepth=1.0, grainMode=0, grainPlace=place, grainMatchPicture=match, grainOffset=0)
    tool("grainScale", 13.0 * layer.raster_info["pixel_size"] / 2.0)
    stroke([(0.0, y0), (200.0, y0)], ps)
    return layer, ps


def row(layer, ps, y, x0=30, x1=150):
    return [alpha(layer, ps, x, y) for x in range(x0, x1)]


def same_share(a, b):
    return sum(1 for p, q in zip(a, b) if abs(p - q) <= 1.01 * Q) / len(a)


for place in (0, 1, 2):
    layer, ps = grained(place)
    r = row(layer, ps, 3.5)
    assert max(r) - min(r) > 0.2, ("the grain shows", place, min(r), max(r))
    repeat = same_share(r[:100], row(layer, ps, 3.5, 50, 150))
    if place == 1:
        assert repeat > 0.9, ("Per Stamp: every copy carries the same grain", repeat)
    else:
        assert repeat < 0.6, ("not repeating every copy", place, repeat)
    # Moved: a grain the line carries moves with it, the canvas's doesn't.
    moved, mps = grained(place, y0=40.0)
    follows = same_share(r, row(moved, mps, 43.5))
    if place == 0:
        assert follows < 0.6, ("Canvas: the line moves over the paper", follows)
    else:
        # (a pixel or two on a cell's edge may round the other way once moved)
        assert follows > 0.9, ("the grain moves with the line", place, follows)
# Match Picture: run along the line, a whole number of tiles a copy, so every copy alike.
layer, ps = grained(2, match=1)
r = row(layer, ps, 3.5)
assert same_share(r[:100], row(layer, ps, 3.5, 50, 150)) > 0.9, "Match Picture: every copy alike"
print("grain placement on the CPU checked")

# --- Animated: vector lines ---------------------------------------------------------------------------------------------
STRAIGHT = [(-200.0 + 8.0 * i, 0.0) for i in range(51)]
ANIM = {"animMiddle": 3, "animFollow": 1.0, "animFrom": 0, "animEnds": 2, "boilMode": 0, "boilEvery": 2,
        "boilVariants": 0, "boilAmount": 1.0, "boilShift": 0.15, "boilSeed": 0}


def vector(**extra):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    ps = 2.0 / doc.height
    assert ops.layer.new() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    wm.set_draw(line_width=20.0 * ps, line_color=(1.0, 0.2, 0.2, 1.0), weld=False, trim=False, fill=False)
    base = dict(PLAIN)
    base.update(ANIM)
    base.update(extra)
    for k, v in base.items():
        tool(k, v)
    rows = ";".join("%r,%r,1.0,%r,0.0,0.0" % (x * ps, y * ps, 0.012 * i) for i, (x, y) in enumerate(STRAIGHT))
    assert ops.draw.stroke(samples=rows, pixel=ps) == {"FINISHED"}
    return doc, oanim.data.layers.active, ps


def keyed_move(doc, layer, pick, offset, frame=10):
    doc.auto_key = True
    doc.frame_current = frame
    ops.mesh.select_none()
    layer.select_points(pick)
    assert layer.move_points(offset)
    doc.frame_current = frame + 1
    doc.frame_current = frame
    doc.auto_key = False


def line(layer, frame):
    oanim.data.document.frame_current = frame
    got = _oanim.traced_line_stamps(layer.id, 0)
    return [dict(zip(SLICED, t)) for t in got["stamps"]], [tuple(d) for d in got["dabs"]]


def grow_end(doc, layer, ps, by=37.0):
    keyed_move(doc, layer, [i for i, p in enumerate(layer.points) if p[0] > 150.0 * ps], (by * ps, 0.0))


def grow_start(doc, layer, ps, by=37.0):
    keyed_move(doc, layer, [i for i, p in enumerate(layer.points) if p[0] < -150.0 * ps], (-by * ps, 0.0))


# New Copies: the line grown 37 pixels at its end is 43.7 copies long, and shows 43.4: its last whole slice.
counts = {}
for ends in (2, 0, 1):
    doc, layer, ps = vector(animEnds=ends)
    grow_end(doc, layer, ps)
    stamps, dabs = line(layer, 10)
    groups = copies(stamps)
    assert len(groups) == 44 and close(groups[-1][-1]["slice1"], 0.4, 0.02), (len(groups), groups[-1][-1])
    counts[ends] = dabs
assert len(counts[2]) == len(counts[1]) == len(counts[0]) + 1, ("Pop hides the part copy's one slice",
                                                                [len(counts[k]) for k in (2, 0, 1)])
assert all(close(d[5], 1.0, 1e-3) for d in counts[2]), "Grow: shown as far as it is"
assert all(close(d[5], 0.4, 0.02) for d in counts[1][-1:]) and close(counts[1][0][5], 1.0, 1e-3), \
    ("Fade In: the part copy by how much of it is there", [d[5] for d in counts[1][-3:]])
# Fitted, the copies whole; the newest fading in from half a copy short of fitting (43.5) to fitting (44): 43.7 is 40%.
doc, layer, ps = vector(animEnds=1, stretchFit=1)
grow_end(doc, layer, ps)
stamps, dabs = line(layer, 10)
groups = copies(stamps)
assert len(groups) == 44 and close(groups[-1][-1]["slice1"], 1.0, 1e-3), (len(groups), groups[-1][-1])
assert close(dabs[-1][5], 0.4, 0.03) and close(dabs[0][5], 1.0, 1e-3), (dabs[-1][5], dabs[0][5])

# From: the pattern pinned where the line doesn't change. Each copy its own colour (a random hue once per copy).
HUE = {"colorDynamics": 1, "hueDrift": 0.2, "dynamics": json.dumps({"hue": {"random": {"min": 0, "max": 1}}})}


def copy_colors(stamps):
    return [(round(g[0]["r"], 4), round(g[0]["g"], 4), round(g[0]["b"], 4)) for g in copies(stamps)]


doc, layer, ps = vector(animFrom=1, **HUE)
before, _ = line(layer, 0)
grow_start(doc, layer, ps)
after, _ = line(layer, 10)
assert close(before[-1]["slice1"], 1.0, 1e-3) and close(after[-1]["slice1"], 1.0, 1e-3), "a copy ends at the end"
assert len(set(copy_colors(before))) > 10, "each copy its own colour"
assert copy_colors(before)[-30:] == copy_colors(after)[-30:], "From End: the copies near the end keep their look"
doc, layer, ps = vector(animFrom=0, **HUE)
before, _ = line(layer, 0)
grow_end(doc, layer, ps)
after, _ = line(layer, 10)
assert copy_colors(before)[:30] == copy_colors(after)[:30], "From Start: the copies near the start keep theirs"
doc, layer, ps = vector(animFrom=2, **HUE)
before, _ = line(layer, 0)
grow_end(doc, layer, ps, 23.0)
grow_start(doc, layer, ps, 23.0)
after, _ = line(layer, 10)
# Grown evenly both ways, the middle stays put: a copy starts there (x = 0), and the copies round it keep their look.
mid_before = [i for i, t in enumerate(before) if t["slice0"] <= 1e-5 and abs(t["x"] - t["ry"]) < 0.02]
mid_after = [i for i, t in enumerate(after) if t["slice0"] <= 1e-5 and abs(t["x"] - t["ry"]) < 0.02]
assert mid_before and mid_after, ("From Middle: a copy starts at the middle", [round(t["x"], 2) for t in before[95:105]])
cb, ca = copy_colors(before), copy_colors(after)
k_before = len(copies(before[:mid_before[0]])) if mid_before[0] > 0 else 0
k_after = len(copies(after[:mid_after[0]])) if mid_after[0] > 0 else 0
assert cb[k_before - 5:k_before + 5] == ca[k_after - 5:k_after + 5], "From Middle: the copies round it keep theirs"

# Boil: the whole pattern slides along (its first copy starting part way in), never torn; held for its N frames.
doc, layer, ps = vector(animMiddle=0, boilMode=1, boilEvery=2, boilShift=0.8)
s0, d0 = line(layer, 0)
s2, d2 = line(layer, 2)
assert line(layer, 1)[0] == s0, "held for its N frames"
assert not close(s0[0]["slice0"], s2[0]["slice0"], 1e-3), ("the pattern slid", s0[0]["slice0"], s2[0]["slice0"])
for s in (s0, s2):
    whole = sum(2.0 * t["ry"] for t in s)
    assert 396.0 < whole < 400.1, ("the strip still runs the line, to its last whole slice", whole)
    assert all(close(b["x"] - a["x"], a["ry"] + b["ry"], 1e-3) for a, b in zip(s, s[1:])), "no gaps"
# Carried with Follow Points: a strip spreads along a stretch as stamps do.
doc, layer, ps = vector(animMiddle=0, animFollow=1.0)
grow_end(doc, layer, ps, 100.0)
_, stuck = line(layer, 10)
doc, layer, ps = vector(animMiddle=0, animFollow=0.0)
grow_end(doc, layer, ps, 100.0)
_, even = line(layer, 10)
assert len(stuck) == len(even) and max(abs(a[0] - b[0]) for a, b in zip(stuck, even)) > 5.0 * ps, \
    "Follow Points spreads a carried strip"

# --- Grain placement on the GPU's stamps: a vector line's grain places -------------------------------------------------


def grain_places(place, match=0, shift=0.0):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    gps = 2.0 / doc.height
    ops.layer.new()
    art = oanim.data.layers.active
    ops.draw.preset_load(name="Ink")
    art.add_curve([((-100.0 + shift) * gps, 0.0), ((100.0 + shift) * gps, 0.0)], fill=False)
    art.set_shape_style(0, line_width=20.0 * gps, line=(0.0, 0.0, 0.0, 1.0))
    ops.mesh.select_all()
    settings = dict(PLAIN, name="Solid", grain=1, grainName="Noise", grainScale=13.0 * gps / 2.0,
                    grainPlace=place, grainMatchPicture=match, grainOffset=0)
    for k, v in settings.items():
        assert ops.brush.setting_set(setting=k, value=str(v)) == {"FINISHED"}, k
    got = _oanim.traced_line_stamps(art.id, 0)
    return got["grain"]


for place in (0, 1, 2):
    here, moved = grain_places(place), grain_places(place, shift=37.0)
    assert len(here) == len(moved) > 40
    same = all(close(a[2], b[2], 1e-4) and close(a[3], b[3], 1e-4) for a, b in zip(here, moved))
    assert same == (place != 0), ("the grain moves with the line unless on the canvas", place)
    # Five slices a copy: Per Stamp's places repeat every copy, Stretched's run on.
    again = all(close(a[2], b[2], 1e-4) and close(a[3], b[3], 1e-4) for a, b in zip(here[5:30], here[10:35]))
    assert again == (place == 1), ("Per Stamp repeats every copy", place)
matched = grain_places(2, match=1)
assert all(close(a[2], b[2], 1e-4) and close(a[3], b[3], 1e-4) for a, b in zip(matched[5:30], matched[10:35])), \
    "Match Picture repeats every copy"


def turned_grain(place):
    """A line's grain places on the setup frame and on frame 10, where its ends are keyed turned 30 degrees round its
    middle. Its stamps turn with it (Shape Dynamics' Align), as they are carried onto the line shown."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    gps = 2.0 / doc.height
    ops.layer.new()
    art = oanim.data.layers.active
    ops.draw.preset_load(name="Ink")
    art.add_curve([(-100.0 * gps, 0.0), (100.0 * gps, 0.0)], fill=False)
    art.set_shape_style(0, line_width=20.0 * gps, line=(0.0, 0.0, 0.0, 1.0))
    ops.mesh.select_all()
    settings = dict(PLAIN, name="Solid", grain=1, grainName="Noise", grainScale=13.0 * gps / 2.0, grainPlace=place,
                    grainMatchPicture=0, grainOffset=0, animMiddle=0, shapeDynamics=1, align=1,
                    antiAliasPx=0.0)  # (With it a slice's corner lies up to half a pixel back, by the way the line runs.)
    for k, v in settings.items():
        assert ops.brush.setting_set(setting=k, value=str(v)) == {"FINISHED"}, k
    rest = _oanim.traced_line_stamps(art.id, 0)
    turn = math.radians(30.0)
    doc.auto_key = True
    doc.frame_current = 10
    for i, side in ((0, -1.0), (1, 1.0)):
        ops.mesh.select_none()
        art.select_points([i])
        assert art.move_points((side * 100.0 * (math.cos(turn) - 1.0) * gps, side * 100.0 * math.sin(turn) * gps))
    doc.frame_current = 11
    doc.frame_current = 10
    doc.auto_key = False
    return rest, _oanim.traced_line_stamps(art.id, 0)


# The checks above are all on the setup frame, where a stamp is shown as it was laid. Carried onto a turned line, each
# stamp turns too, and a grain that moves with the line is placed by the stamp as shown: its corners keep the grain
# places they had (by the stamp as laid, unturned, they slid round by the turn: up to 0.3 of the paper off).
for place in (1, 2):
    rest, now = turned_grain(place)
    assert len(rest["grain"]) == len(now["grain"]) > 40, (len(rest["grain"]), len(now["grain"]))
    assert max(abs(a[0] - b[0]) + abs(a[1] - b[1]) for a, b in zip(rest["grain"], now["grain"])) > 0.01, \
        "the corners moved with the line"
    worst = max(max(abs(a[2] - b[2]), abs(a[3] - b[3])) for a, b in zip(rest["grain"], now["grain"]))
    assert worst < 1e-4, ("a turned stamp keeps its grain places", place, worst)
print("grain placement on the GPU's stamps checked")

print("test_stretched_tip: OK")
