"""Each size taper has a shape, as Hardness has (taper_at in src/gpu/raster_traced.cc, taper_shape_at in
src/data/vector.cc): the falloffs read from the stamp's edge in, Inverse Square the eased point tapers always had, or a
Custom curve from the point to the line's width whose point can be raised for a blunt end. Start and End each take their
own; Same Start and End tapers the end as the start. Length, Percentage and Fade take the shapes too (Fade its End
Shape), checked in tests/test_raster_traced.py; brushes saved before they did draw as they did. Read here on the Taper panel's bar (traced_taper_bar), a line's
widths as the Traced engine tapers it; a drawn line's stamps are checked in tests/test_traced_vector.py. Brushes and pens
saved with Thins (what one taper thinned) open with the same tapers. The settings travel with the brush and the pens.

Run with:  OpenAnimate --background --python tests/test_taper_shapes.py
"""

import json
import os
import pathlib
import tempfile
import math

import oanim

wm = oanim.wm
ops = oanim.ops
SMOOTH, SPHERE, ROOT, INVERSE_SQUARE, SHARP, LINEAR, CUSTOM, SINE = 1, 2, 3, 4, 5, 6, 8, 9

ops.draw.preset_load(name="Ink")
# 8 pixels wide: a start of 0.25 is 40 pixels (5 widths of 20, its share), an end of 0.5 is 80 (10 widths).
LINE = dict(taper_start=0.25, taper_end=0.5, taper_same=False, taper_start_shape=INVERSE_SQUARE,
            taper_end_shape=INVERSE_SQUARE, taper_start_curve="", taper_end_curve="")


def tapered(**settings):
    """The bar's widths, 600 pixels long and 8 across, with these tapers."""
    wm.set_draw(**dict(LINE, **settings))
    return oanim._oanim.taper_bar(600.0, 8.0)[0]


def width_at(widths, x):
    """The width `x` pixels along (each column's at its middle)."""
    i = min(max(x - 0.5, 0.0), len(widths) - 1.0)
    j = min(int(i), len(widths) - 2)
    return widths[j] + (widths[j + 1] - widths[j]) * (i - j)


# --- Each shape, at the start and (read from the line's end) at the end -----------------------------------------------
shapes = {
    SMOOTH: lambda f: 3 * f * f - 2 * f ** 3,
    SPHERE: lambda f: math.sqrt(max(0.0, 2 * f - f * f)),
    ROOT: lambda f: math.sqrt(f),
    INVERSE_SQUARE: lambda f: f * (2 - f),
    SHARP: lambda f: f * f,
    LINEAR: lambda f: f,
    SINE: lambda f: math.sin(f * math.pi / 2),
}
for shape, width in shapes.items():
    line = tapered(taper_start_shape=shape, taper_end_shape=shape)
    assert len(line) == 600
    for f in (0.25, 0.5, 0.75):
        got = width_at(line, 40.0 * f)
        assert abs(got - width(f)) < 0.03, ("start", shape, f, got, width(f))
        got = width_at(line, 600.0 - 80.0 * f)
        assert abs(got - width(f)) < 0.03, ("end", shape, f, got, width(f))
    assert abs(width_at(line, 300.0) - 1.0) < 1e-3, ("the middle full", shape)
# Each end its own: a round start and a needle end.
mixed = tapered(taper_start_shape=SPHERE, taper_end_shape=SHARP)
assert width_at(mixed, 10.0) > 0.6 and width_at(mixed, 580.0) < 0.1, (width_at(mixed, 10.0), width_at(mixed, 580.0))

# --- Custom: the curve from the point to the line's width; its point raised, a blunt end ------------------------------
BLUNT = "0,0.4,0,0,0.333333,0.2,1;1,1,-0.333333,0,0,0,1"
line = tapered(taper_start_shape=CUSTOM, taper_start_curve=BLUNT, taper_end_shape=CUSTOM, taper_end_curve=BLUNT)
assert abs(line[0] - 0.4) < 0.02 and abs(line[-1] - 0.4) < 0.02, (line[0], line[-1])
assert abs(width_at(line, 300.0) - 1.0) < 1e-3
# With no curve of its own Custom draws as Inverse Square.
assert tapered(taper_start_shape=CUSTOM) == tapered()
for bad in ("0.2,0,0,0,0.1,0,1;1,1,-0.1,0,0,0,1", "0,0;1,1", "0,0,0,0,0.1,0,1;nan,1,0,0,0,0,1"):
    try:
        wm.set_draw(taper_start_curve=bad)
    except ValueError:
        pass
    else:
        raise AssertionError(("a bad curve refused", bad))
for bad in (0, 7, 10, -1):
    try:
        wm.set_draw(taper_end_shape=bad)
    except ValueError:
        pass
    else:
        raise AssertionError(("a shape a taper doesn't take refused", bad))

# --- Same Start and End: the end tapers as the start, its length and its shape -----------------------------------------
same = tapered(taper_same=True, taper_end=0.0, taper_start_shape=SHARP, taper_end_shape=SPHERE)
for f in (0.25, 0.5, 0.75):
    assert abs(width_at(same, 40.0 * f) - f * f) < 0.03 and abs(width_at(same, 600.0 - 40.0 * f) - f * f) < 0.03,         ("as the start", f, width_at(same, 40.0 * f), width_at(same, 600.0 - 40.0 * f))

# --- Too short for its tapers: both shortened alike to fit ---------------------------------------------------------
wm.set_draw(**LINE)
short = oanim._oanim.taper_bar(60.0, 8.0)[0]
assert short[0] < 0.1 and short[-1] < 0.1 and max(short) < 1.0, (short[0], short[-1], max(short))
widest = max(range(len(short)), key=lambda i: short[i])
assert 15 <= widest <= 25, ("a third of the way, as the start is half the end", widest)

# --- Brushes saved with Thins open with the same tapers ---------------------------------------------------------------
lib = pathlib.Path(tempfile.mkdtemp(prefix="oanim_taper_thins_"))
(lib / "Brushes").mkdir(parents=True)
for name, thins, pressure in (("Old Size", 1, False), ("Old Opacity", 2, True), ("Old Both", 3, False),
                              ("Old Pressure", -1, True), ("Old No Pressure", -1, False)):
    brush = {"name": "Round (built-in)", "drawStartTaper": 0.2, "drawEndTaper": 0.4, "drawPressure": pressure,
             "drawOpacityPressure": False}
    if thins != -1:
        brush["drawTaperThins"] = thins
    (lib / "Brushes" / (name + ".oabrush")).write_text(json.dumps({"version": 1, "name": name, "brush": brush}))
ops.preferences.asset_library_set(directory=str(lib))
old = {p["name"]: p["brush"] for p in oanim.assets.brush_presets(True)}
# Opened as Traced brushes: the tapers' lengths, and what they taper (the size, the opacity, both) as dynamics.
for name, want, size, opacity in (("Old Size", (0.2, 0.4), True, False), ("Old Opacity", (0.2, 0.4), False, True),
                                  ("Old Both", (0.2, 0.4), True, True), ("Old Pressure", (0.2, 0.4), True, False),
                                  ("Old No Pressure", (0.0, 0.0), False, False)):
    b = old[name]
    got = (b["drawStartTaper"], b["drawEndTaper"], b["drawStartOpacityTaper"], b["drawEndOpacityTaper"])
    assert all(abs(g - w) < 1e-6 for g, w in zip(got, want + (0.0, 0.0))), (name, got, want)
    tapers = {k for k, d in b["dynamics"].items() if "taper" in d}
    assert tapers == {k for k, on in (("size", size), ("opacity", opacity)) if on}, (name, b["dynamics"])
# A pen saved with Thins too (one from before pens kept a brush: its own settings).
(lib / "Draw Presets").mkdir(exist_ok=True)
(lib / "Draw Presets" / "Old Pen.oadraw").write_text(json.dumps(
    {"version": 3, "name": "Old Pen", "mode": "FREEHAND", "lineWidth": 0.01, "usePressure": True, "startTaper": 0.2,
     "endTaper": 0.4, "taperThins": 2}))
ops.preferences.asset_library_set(directory=str(lib))
pen = next(p for p in wm.draw_presets() if p["name"] == "Old Pen")
got = (pen["taper_start"], pen["taper_end"], pen["opacity_taper_start"], pen["opacity_taper_end"])
assert all(abs(g - w) < 1e-6 for g, w in zip(got, (0.0, 0.0, 0.2, 0.4))), got

# --- By Length and Percentage the shapes start as a quarter sine ------------------------------------------------------
def kind_set(kind):
    assert ops.brush.setting_set(setting="taperKind", value=str(kind), target="TOOL") == {"FINISHED"}
    d = wm.draw_settings()
    return d["taper_start_shape"], d["taper_end_shape"]


ops.wm.read_homefile(confirmed="1")
ops.draw.preset_load(name="Ink")
kind_set(0)
wm.set_draw(taper_start_shape=INVERSE_SQUARE, taper_end_shape=INVERSE_SQUARE)
assert kind_set(1) == (SINE, SINE), "Length starts in Sine"
assert kind_set(2) == (SINE, SINE), "and Percentage"
assert kind_set(0) == (INVERSE_SQUARE, INVERSE_SQUARE), "back in Sizes, its own start"
# A shape picked stays whatever the way; only one still in the old way's own goes to the new way's.
wm.set_draw(taper_start_shape=SHARP)
assert kind_set(1) == (SHARP, SINE)
# The tool's brush outlives read_homefile: back as it was.
kind_set(0)
wm.set_draw(taper_start_shape=INVERSE_SQUARE, taper_end_shape=INVERSE_SQUARE)

# --- Brushes saved before Length, Percentage and Fade took the shapes draw as they did -------------------------------
# Engine 2: shapes taken only in Sizes. Length and Percentage drew a quarter sine (Sine), Fade a straight fade (its End
# Shape Linear); Sizes kept its own. Engine 3, as saved now, keeps them all. A Fade one opens as Fade Out, its shape
# the fade's, the tapers back in Sizes and switched off (it had none).
for name, engine, kind, want in (("Old Length", 2, 1, (SINE, SINE)), ("Old Share", 2, 2, (SINE, SINE)),
                                 ("Old Fade", 2, 3, (SINE, LINEAR)), ("Old Sizes", 2, 0, (SHARP, SPHERE)),
                                 ("Older Fade", 1, 3, (SINE, LINEAR)), ("New Length", 3, 1, (SHARP, SPHERE)),
                                 ("New Fade", 3, 3, None)):
    brush = {"name": "Round (built-in)", "engine": engine, "taperKind": kind, "drawStartTaperShape": SHARP,
             "drawEndTaperShape": SPHERE, "taperStartLength": 0.2}
    (lib / "Brushes" / (name + ".oabrush")).write_text(json.dumps({"version": 1, "name": name, "brush": brush}))
ops.preferences.asset_library_set(directory=str(lib))
saved = {p["name"]: p["brush"] for p in oanim.assets.brush_presets(True)}
for name, want in (("Old Length", (SINE, SINE)), ("Old Share", (SINE, SINE)), ("Old Sizes", (SHARP, SPHERE)),
                   ("New Length", (SHARP, SPHERE))):
    b = saved[name]
    assert (b["drawStartTaperShape"], b["drawEndTaperShape"]) == want, (name, b["drawStartTaperShape"], b["drawEndTaperShape"])
for name in ("Old Fade", "Older Fade"):
    b = saved[name]
    assert b["fadeOn"] is True and b["fadeShape"] == LINEAR and b["taperKind"] == 0, (name, b)
    assert abs(b["fadeLength"] - 0.2) < 1e-6, (name, b["fadeLength"])
    assert b["taperStartOn"] is False and b["taperEndOn"] is False, (name, b)
    assert (b["drawStartTaperShape"], b["drawEndTaperShape"]) == (INVERSE_SQUARE, INVERSE_SQUARE), (name, b)
assert saved["New Length"]["engine"] == 5, saved["New Length"].get("engine")
# Saved with Fade and its own End Shape (engine 3): Fade Out takes that shape.
assert saved["New Fade"]["fadeOn"] is True and saved["New Fade"]["fadeShape"] == SPHERE, saved["New Fade"]

# --- The settings travel with the pens -------------------------------------------------------------------------------
lib = tempfile.mkdtemp(prefix="oanim_taper_shapes_")
ops.wm.read_homefile(confirmed="1")
ops.preferences.asset_library_set(directory=lib)
ops.draw.preset_load(name="Fill Pen")
wm.set_draw(taper_start=0.3, taper_start_shape=SHARP, taper_end_shape=CUSTOM, taper_end_curve=BLUNT,
            opacity_taper_start=0.1, opacity_taper_end=0.35, taper_same=True)
assert ops.draw.preset_save(name="ShapedFill") == {"FINISHED"}
wm.set_draw(taper_start_shape=INVERSE_SQUARE, taper_end_shape=LINEAR, taper_end_curve="", opacity_taper_start=0.0,
            opacity_taper_end=0.0, taper_same=False)
ops.preferences.asset_library_set(directory=lib)
ops.draw.preset_reset(name="ShapedFill")
d = wm.draw_settings()
assert (d["taper_start_shape"], d["taper_end_shape"], d["taper_same"]) == (SHARP, CUSTOM, True), d
assert abs(d["opacity_taper_start"] - 0.1) < 1e-6 and abs(d["opacity_taper_end"] - 0.35) < 1e-6, d
assert d["taper_end_curve"] == BLUNT, d["taper_end_curve"]

# --- And with the brush, in the file ---------------------------------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
ops.layer.new()
layer = oanim.data.layers.active
layer.add_curve([(-1.0, 0.5), (1.0, 0.5)])
ops.mesh.select_all()
assert ops.mesh.brush_set(brush="Round (built-in)") == {"FINISHED"}
b = layer.shape_brush(0)
assert (b["drawStartTaperShape"], b["drawEndTaperShape"], b["drawTaperSame"]) == (INVERSE_SQUARE, INVERSE_SQUARE, False), b
for setting, value in (("drawStartTaperShape", str(SPHERE)), ("drawEndTaperShape", str(CUSTOM)),
                       ("drawEndTaperCurve", BLUNT), ("drawEndOpacityTaper", "0.3"), ("drawTaperSame", "1")):
    assert ops.brush.setting_set(setting=setting, value=value) == {"FINISHED"}, setting
assert ops.brush.setting_set(setting="drawEndTaperCurve", value="0,0;1,1") == {"CANCELLED"}
path = os.path.join(tempfile.mkdtemp(prefix="oanim_taper_file_"), "tapers.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
b = oanim.data.layers.active.shape_brush(0)
assert (b["drawStartTaperShape"], b["drawEndTaperShape"], b["drawTaperSame"]) == (SPHERE, CUSTOM, True), b
assert abs(b["drawEndOpacityTaper"] - 0.3) < 1e-6, b["drawEndOpacityTaper"]
assert b["drawEndTaperCurve"] == BLUNT, b["drawEndTaperCurve"]

# --- The bar's tapers as long, against its width, as a line's ---------------------------------------------------------
ops.wm.read_homefile(confirmed="1")
ops.draw.preset_load(name="Ink")
# 4 sizes of a 16 pixel line: 64 pixels, Sharp a quarter of the width half way along.
wm.set_draw(taper_start=0.2, taper_end=0.15, taper_start_shape=SHARP, taper_same=False)
widths, opacities = oanim._oanim.taper_bar(300.0, 16.0)
assert abs(widths[32] - 0.25) < 0.03 and widths[70] > 0.99, (widths[32], widths[70])
assert all(o == 1.0 for o in opacities), "the opacity left alone"

# --- And however the tapers are given: the bar is the brush's line at its width --------------------------------------
# A brush 0.02 units wide on a bar 16 pixels thick: a pixel of the bar is 0.00125 units.
assert ops.brush.setting_set(setting="drawSize", value="0.02", target="TOOL") == {"FINISHED"}


def bar(kind, **settings):
    kind_set(kind)
    for k, v in settings.items():
        assert ops.brush.setting_set(setting=k, value=str(v), target="TOOL") == {"FINISHED"}, k
    return oanim._oanim.taper_bar(300.0, 16.0)[0]


# Length: 0.04 units at the start is 32 pixels of the bar (Sharp, a quarter half way), 0.02 at the end 16 (Linear).
line = bar(1, taperStartLength=0.04, taperEndLength=0.02, drawStartTaperShape=SHARP, drawEndTaperShape=LINEAR)
assert abs(width_at(line, 16.0) - 0.25) < 0.03 and abs(width_at(line, 300.0 - 8.0) - 0.5) < 0.03,     (width_at(line, 16.0), width_at(line, 292.0))
assert width_at(line, 150.0) > 0.999
# Percentage: a tenth of the bar at each end.
line = bar(2, taperStartShare=0.1, taperEndShare=0.1, drawStartTaperShape=LINEAR, drawEndTaperShape=LINEAR)
assert abs(width_at(line, 15.0) - 0.5) < 0.03 and abs(width_at(line, 285.0) - 0.5) < 0.03,     (width_at(line, 15.0), width_at(line, 285.0))
# Fade: 0.04 units, 32 pixels, from the line's width to nothing in its End Shape, and nothing past it.
line = bar(3, taperStartLength=0.04, drawEndTaperShape=LINEAR)
assert abs(width_at(line, 16.0) - 0.5) < 0.03 and max(line[40:]) < 1e-6, (width_at(line, 16.0), max(line[40:]))
kind_set(0)
wm.set_draw(taper_start_shape=INVERSE_SQUARE, taper_end_shape=INVERSE_SQUARE)

print("taper shapes: ok")
