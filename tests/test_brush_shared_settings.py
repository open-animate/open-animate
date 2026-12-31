"""The shared brush settings and point data (the brush plan's stage 3): every setting's dynamics, Blend Mode, Sub Colour,
the grain's modes, the colour changes and their target, the tip's order and flips, Tip Colour, Scattering, the dual tip
and the taper kinds, each saved; a brush saved with Spray, Tint, Transfer or Line Boil opening as today's; a brush's dynamics its own to set; the older Random Order and Flip settings kept in step with the new ones; and a line's points keeping what the pen did
there, its seed and its sub colour.

Run with:  OpenAnimate --background --python tests/test_brush_shared_settings.py
"""

import json
import os
import tempfile
import zipfile

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
root = tempfile.mkdtemp(prefix="oanim_shared_")


def close(a, b, tolerance=1e-4):
    return abs(a - b) < tolerance


def setting(name, value):
    assert ops.brush.setting_set(setting=name, value=str(value)) == {"FINISHED"}, (name, value)


def fresh():
    ops.wm.read_homefile(confirmed="1")
    ops.layer.new()
    oanim.data.document.frame_current = 0
    layer = oanim.data.layers.active
    layer.add_curve([(-0.5, 0.0), (0.0, 0.2), (0.5, 0.0)])
    layer.select_points([0, 1, 2])
    return layer


def save_open(name):
    path = os.path.join(root, name)
    assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
    assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
    return path, oanim.data.layers.active


# --- A new brush: what it always was -----------------------------------------------------------------------------------
layer = fresh()
b = layer.shape_brush(0)
assert b["blend"] == 0 and b["subColor"] == 0.0, b
# Its dynamics are the tool's Ink: the size by pressure, from Ink's Drawing settings.
assert list(b["dynamics"]) == ["size", "pickup"] and list(b["dynamics"]["size"]) == ["pressure"], b["dynamics"]
assert b["dual"] is None, b["dual"]
assert b["tipOrder"] == (3 if b["randomOrder"] else 0), (b["tipOrder"], b["randomOrder"])
assert b["flipXMode"] == 0 and b["flipYMode"] == 0 and b["scatter"] == 0 and b["count"] == 1 and b["taperKind"] == 0
assert b["tipColor"] == 0 and "spray" not in b and "tint" not in b and "transfer" not in b and "randomize" not in b
pen = {k: v for k, v in _oanim.layer_point_pen_data(layer._id, 1).items() if k not in ("pressure", "opacity", "stamp_turn")}
assert pen == {"tilt": 0.0, "speed": 0.0, "azimuth": 0.0, "taper": 1.0, "size_scale": 1.0, "flow_scale": 1.0,
               "size_fixed": False, "flow_fixed": False, "stamp_carry": 0.0, "stamp_random": 0, "stamp_count": 0}, pen
style = layer.shape_style(0)
assert style["seed"] == 0 and tuple(style["sub"]) == (1.0, 1.0, 1.0, 1.0), style

# --- The older settings kept in step ------------------------------------------------------------------------------------
setting("randomOrder", 1)
assert layer.shape_brush(0)["tipOrder"] == 3, "Random Order on is the Random order"
setting("tipOrder", 0)
assert not layer.shape_brush(0)["randomOrder"], "In Turn turns Random Order off"
setting("tipOrder", 2)
b = layer.shape_brush(0)
assert b["tipOrder"] == 2 and not b["randomOrder"], "an order the old setting can't say leaves it off"
setting("randomOrder", 1)
assert layer.shape_brush(0)["tipOrder"] == 3, "turning Random Order on picks Random"
setting("flipXMode", 1)
b = layer.shape_brush(0)
assert b["flipX"] and b["flipXMode"] == 1, b
setting("flipXMode", 2)
b = layer.shape_brush(0)
assert not b["flipX"] and b["flipXMode"] == 2, "At Random isn't Always"
setting("flipY", 1)
assert layer.shape_brush(0)["flipYMode"] == 1, "Flip Y on is Always"
setting("flipY", 0)
assert layer.shape_brush(0)["flipYMode"] == 0

# --- A brush's dynamics are its own to set ----------------------------------------------------------------------------
# Traced, a brush's size dynamics are its own to set.
setting("dynamics", json.dumps({"size": {"pressure": {"min": 0.1, "max": 1.0,
                                                      "curve": [[0, 0, 0, 0, 0.3, 0.0, True], [1, 1, -0.3, 0, 0, 0, True]]}}}))
d = layer.shape_brush(0)["dynamics"]
assert close(d["size"]["pressure"]["min"], 0.1) and len(d["size"]["pressure"]["curve"]) == 2, d
assert "thickness" not in d, "the text is the whole set"
# Out of range, kept in range.
setting("dynamics", json.dumps({"flow": {"random": {"min": -19, "max": 19}}}))
d = layer.shape_brush(0)["dynamics"]
assert close(d["flow"]["random"]["min"], -10) and close(d["flow"]["random"]["max"], 10), d
assert ops.brush.setting_set(setting="dynamics", value="not json") == {"CANCELLED"}

# --- Everything new saved and opened -------------------------------------------------------------------------------------
layer = fresh()
values = {"blend": 28, "layerColorOn": 1, "layerColorStrength": 0.4, "layerColorBlend": 3, "layerColorG": 0.25, "grainMode": 3, "grainBrightness": 0.25, "grainEmphasize": 1,
          "grainEachStamp": 1, "colorTarget": 2, "colorPerLine": 1, "tipOrder": 5, "tipList": "1,3,2",
          "flipXMode": 3, "flipYMode": 2, "scatter": 2.5, "scatterBoth": 1, "count": 25, "countJitter": 0.25,
          "sprayBias": 0.5, "tipColor": 2, "opacityJitter": 0.3, "dualMode": 4, "taperKind": 1, "taperStartLength": 0.2, "taperEndLength": 0.4,
          "taperStartShare": 0.1, "taperEndShare": 0.3, "taperBySpeed": 1}
for k, v in values.items():
    setting(k, v)
setting("dynamics", json.dumps({"scatter": {"pressure": {"min": 0.25, "max": 1}}, "count": {"tilt": {"min": 0, "max": 1}},
                                "hue": {"random": {"min": 0, "max": 1}, "taper": {"min": 0.5, "max": 1}}}))
setting("dual", json.dumps({"name": "Round (built-in)", "spacing": 0.5, "drawSize": 0.02, "dual": {"spacing": 2}}))
_oanim.layer_point_pen_data_set(layer._id, 1, {"tilt": 0.5, "speed": 0.25, "azimuth": 1.5, "taper": 0.75,
                                               "size_scale": 1.5, "flow_scale": 0.5, "size_fixed": True,
                                               "flow_fixed": True, "stamp_carry": 0.125, "stamp_random": 3000000000,
                                               "stamp_count": 7})
_oanim.layer_shape_line_set(layer._id, 0, sub=(0.1, 0.2, 0.3, 1.0), seed=2 ** 40 + 5)
before = layer.shape_brush(0)
assert before["dual"]["dual"] is None, "a dual tip has no dual tip of its own"
assert close(before["dual"]["spacing"], 0.5)

path, layer = save_open("shared.oanim")
b = layer.shape_brush(0)
for k, v in values.items():
    got = b[k]
    assert (close(got, v) if isinstance(v, float) else got == v), (k, got, v)
assert b == before, [k for k in b if b[k] != before.get(k)]
assert close(b["dynamics"]["scatter"]["pressure"]["min"], 0.25) and "taper" in b["dynamics"]["hue"], b["dynamics"]
assert "tilt" in b["dynamics"]["count"], b["dynamics"]
pen = {k: v for k, v in _oanim.layer_point_pen_data(layer._id, 1).items() if k not in ("pressure", "opacity", "stamp_turn")}
assert pen == {"tilt": 0.5, "speed": 0.25, "azimuth": 1.5, "taper": 0.75, "size_scale": 1.5, "flow_scale": 0.5,
               "size_fixed": True, "flow_fixed": True, "stamp_carry": 0.125, "stamp_random": 3000000000,
               "stamp_count": 7}, pen
assert _oanim.layer_point_pen_data(layer._id, 0)["taper"] == 1.0, "the other points as they were"
style = layer.shape_style(0)
assert style["seed"] == 2 ** 40 + 5 and all(close(a, c) for a, c in zip(style["sub"], (0.1, 0.2, 0.3, 1.0))), style
# Saved only where they say something.
with zipfile.ZipFile(path) as archive:
    stored = archive.read("document.json").decode("utf-8")
assert stored.count('"sizeScale"') == 1 and '"stampCount"' in stored and stored.count('"seed"') == 1

# --- An older file opens the same: without the new keys, nothing changes ----------------------------------------------
layer = fresh()
setting("randomOrder", 0)
setting("flipX", 1)
setting("drawPressure", 1)
before = layer.shape_brush(0)
path = os.path.join(root, "older.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
with zipfile.ZipFile(path) as archive:
    entries = {n: archive.read(n) for n in archive.namelist()}
doc = json.loads(entries["document.json"])
NEW = {"engine", "dynamics", "blend", "subColor", "grainMode", "grainBrightness", "grainEmphasize", "grainEachStamp",
       "colorTarget", "colorPerLine", "tipOrder", "tipList", "flipXMode", "flipYMode", "tipColor", "sprayBias", "dual", "dualMode", "taperKind", "taperStartLength",
       "taperEndLength", "taperStartShare", "taperEndShare", "taperBySpeed", "seed", "sub"}
found = set()


def strip(v):
    if isinstance(v, dict):
        found.update(NEW & v.keys())
        return {k: strip(x) for k, x in v.items() if k not in NEW}
    if isinstance(v, list):
        return [strip(x) for x in v]
    return v


doc = dict(strip(doc), version=13)
assert {"tipOrder", "flipXMode"} <= found, "the new keys say In Turn and Always"
entries["document.json"] = json.dumps(doc).encode("utf-8")
older = os.path.join(root, "older13.oanim")
with zipfile.ZipFile(older, "w") as archive:
    for n, data in entries.items():
        archive.writestr(n, data)
assert ops.wm.open_mainfile(filepath=older) == {"FINISHED"}
after = oanim.data.layers.active.shape_brush(0)
assert after == before, [(k, before[k], after.get(k)) for k in before if after.get(k) != before[k]]
assert after["tipOrder"] == 0 and after["flipXMode"] == 1

# --- Spray, Tint, Transfer and Line Boil, from before they went (2026-11-26) ------------------------------------------
# Spray became Scattering's Spray mode, as it was: Follow Size off is Particle Size in Pixels (its share of the size it
# was saved at), Density the Particle Density (the Count), the particles' and the density's dynamics their own, the
# brush's size, its dynamics and tapers the circle's, unchanged. Tint with line colour became Tip Colour's Replace;
# Opacity Jitter went with Transfer off; Line Boil is gone.
layer = fresh()
path = os.path.join(root, "spray.oanim")
assert ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
with zipfile.ZipFile(path) as archive:
    entries = {n: archive.read(n) for n in archive.namelist()}
doc = json.loads(entries["document.json"])
shape = [l for l in doc["document"]["layers"] if l.get("name") == layer.name][0]["drawing"]["shapes"][0]
shape["style"]["line_width"] = 0.1
shape["style"]["brush"] = {"name": "Round (built-in)", "engine": 2, "spacing": 0.1, "drawSize": 0.1, "spray": True,
                           "spraySize": 0.2, "spraySizeFollows": False, "sprayDensity": 6, "sprayBias": 0.5,
                           "align": True, "tipAngle": 0.4,
                           "drawStartTaper": 0.1, "waterEdgeSize": 0.2,
                           "dynamics": {"size": {"pressure": {"min": 0.25, "max": 1}},
                                        "spraySize": {"random": {"min": 0.5, "max": 1}},
                                        "sprayDensity": {"tilt": {"min": 0, "max": 1}}},
                           "tint": True, "transfer": False, "opacityJitter": 0.5, "randomize": True,
                           "randomInterval": 3}
entries["document.json"] = json.dumps(doc).encode("utf-8")
with zipfile.ZipFile(path, "w") as archive:
    for n, data in entries.items():
        archive.writestr(n, data)
assert ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
layer = oanim.data.layers.active
b = layer.shape_brush(0)
assert close(b["drawSize"], 0.1) and close(layer.shape_style(0)["line_width"], 0.1), (b["drawSize"],
                                                                                     layer.shape_style(0))
assert b["scatterMode"] == 1 and b["particleUnit"] == 0 and close(b["particleSize"], 0.02), b
assert b["count"] == 6 and b["scattering"], b
assert b["particleDirection"] == 1 and close(b["particleAngle"], 0.4), "its particles faced the line, as its stamps"
assert close(b["sprayBias"], 0.5) and close(b["drawStartTaper"], 0.1) and close(b["waterEdgeSize"], 0.2), b
d = b["dynamics"]
assert set(d) == {"size", "particleSize", "count", "pickup"}, d
assert list(d["size"]) == ["pressure"] and close(d["size"]["pressure"]["min"], 0.25), d
assert list(d["particleSize"]) == ["random"] and close(d["particleSize"]["random"]["min"], 0.5), d
assert list(d["count"]) == ["tilt"], d
assert b["tipColor"] == 1 and b["opacityJitter"] == 0.0, b

print("test_brush_shared_settings: OK")

# --- A change made to several lines' brushes at once: that one setting, each keeping what else is its own (its dynamics, its
# Brush Layers) ---------------------------------------------------------------------------------------------------------
start = json.loads(_oanim.brush_changes_apply("{}", "{}", "{}"))


def brush(**changes):
    out = json.loads(json.dumps(start))
    out.update(changes)
    return out


def applied(before, after, target):
    return json.loads(_oanim.brush_changes_apply(*(json.dumps(b) for b in (before, after, target))))


on = lambda **more: dict({"min": 0.2, "max": 1.0}, **more)
marker = brush(dynamics={}, spacing=0.1)
ink = brush(dynamics={"size": {"pressure": on()}}, spacing=0.4)
now = applied(marker, brush(dynamics={"thickness": {"pressure": on(min=0.5)}}, spacing=0.1), ink)
assert {"size", "thickness"} <= set(now["dynamics"]), now["dynamics"]
assert close(now["dynamics"]["size"]["pressure"]["min"], 0.2) and close(now["dynamics"]["thickness"]["pressure"]["min"], 0.5)
assert close(now["spacing"], 0.4), now["spacing"]
# (An end of a range alone; the input stays off where it was.)
tilt = brush(dynamics={"size": {"pressure": on(min=0.7), "tilt": on()}})
now = applied(ink, brush(dynamics={"size": {"pressure": on(min=0.6)}}, spacing=0.4), tilt)
assert close(now["dynamics"]["size"]["pressure"]["min"], 0.6) and "tilt" in now["dynamics"]["size"], now["dynamics"]
# (One end of a line's range changed leaves its other end its own.)
now = applied(ink, brush(dynamics={"size": {"pressure": on(min=0.6)}}, spacing=0.4), brush(dynamics={"size": {"pressure": on(max=0.8)}}))
assert close(now["dynamics"]["size"]["pressure"]["min"], 0.6), now["dynamics"]
assert close(now["dynamics"]["size"]["pressure"]["max"], 0.8), now["dynamics"]


def layers_of(b):
    dual = b.get("dual")
    return dual if isinstance(dual, list) else [dual] if dual else []


def coated(*spacings):
    return brush(dual=[brush(spacing=s) for s in spacings])


def spacings(b):
    return [round(l["spacing"], 3) for l in layers_of(b)]


two = coated(0.1, 0.2)
other = two["dual"][1]
changed = json.loads(json.dumps(two))
changed["dual"][1]["flow"] = 0.35
for own in (brush(), coated(0.7), coated(0.7, 0.8), coated(0.7, 0.8, 0.9)):
    now = applied(two, changed, own)
    assert spacings(now) == spacings(own), ("its layers stay", spacings(own), spacings(now))
    assert [close(l.get("flow", 1.0), 0.35) for l in layers_of(now)] == [i == 1 for i in range(len(layers_of(own)))], now["dual"]
# One added is added there too, with room; one deleted goes where it was the same
assert spacings(applied(two, coated(0.1, 0.5, 0.2), coated(0.7))) == [0.7, 0.5]
assert spacings(applied(two, coated(0.1, 0.5, 0.2), coated(0.7, 0.8, 0.9))) == [0.7, 0.8, 0.9]
assert spacings(applied(two, coated(0.1, 0.5, 0.2), two)) == [0.1, 0.5, 0.2]
assert spacings(applied(two, coated(0.1), coated(0.7, 0.8))) == [0.7, 0.8]
assert spacings(applied(two, coated(0.1), coated(0.7, 0.2, 0.9))) == [0.7, 0.9]
print("one change to several brushes: ok")
