"""Opening lines and brushes saved for the Fitted engine, which is gone (brush_from_fitted and drawing_points_from_fitted
in src/data/vector.cc, read by brush_from_json and the drawing loader in src/io/oanim_file.cc): every brush becomes a
Traced one, what its Drawing settings made the line its dynamics, and every line a Traced line with the points it had,
each keeping what the Fitted engine made of the pen there (its width and tapers as the point's fixed size, its opacity,
its flow, the way its stamps turned) so it draws as it did. tests/data/fitted_v14.oanim was drawn by the Fitted engine,
and fitted_v14_stamps.json holds how it laid each line's stamps.

Run with:  OpenAnimate --background --python tests/test_fitted_upgrade.py
"""

import json
import math
import os
import shutil
import tempfile
import zipfile

import oanim
from oanim import _oanim

ops = oanim.ops
DATA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data")


def open_fixture():
    assert ops.wm.open_mainfile(filepath=os.path.join(DATA, "fitted_v14.oanim"), confirmed="1") == {"FINISHED"}
    return [l for l in oanim.data.layers.all() if l.type == "VECTOR"][0]


ref = json.load(open(os.path.join(DATA, "fitted_v14_stamps.json")))
ps = ref["pixel"]
lines = ref["lines"]
layer = open_fixture()

# --- Every line a Traced one, with the points it had -----------------------------------------------------------------
points_before = len(layer.points)

# --- Drawn as it was: each Fitted stamp's size by a converted stamp's beside it ---------------------------------------
def size_errors(name):
    line = lines[name]
    got = _oanim.traced_line_stamps(layer.id, line["index"], 0.0)["stamps"]
    stamps = [(s[0] * ps, s[1] * ps, max(s[2], s[3]) * ps) for s in got]
    errors = []
    for cx, cy, hx, hy, _strength, _a in line["stamps"]:
        want = max(hx, hy)
        if want <= 1.5 * ps:
            continue
        near = min(stamps, key=lambda p: (p[0] - cx) ** 2 + (p[1] - cy) ** 2)
        errors.append(abs(near[2] - want) / want)
    errors.sort()
    return errors[len(errors) // 2], errors[int(len(errors) * 0.9)]


for name in lines:
    median, p90 = size_errors(name)
    assert median < 0.1 and p90 < 0.2, (name, median, p90)

# Its taper shapes kept: a Sphere start fuller than a Sharp end at the same share of the taper.
shaped = layer.shape_brush(lines["taper_shapes"]["index"])
assert shaped["drawStartTaperShape"] == 2 and shaped["drawEndTaperShape"] == 5, shaped

# --- The brushes: what the Drawing settings made them, the dynamics -------------------------------------------------
ink = layer.shape_brush(lines["ink"]["index"])
dynamics = json.loads(ink["dynamics"]) if isinstance(ink["dynamics"], str) else ink["dynamics"]
assert "pressure" in dynamics.get("size", {}), ("Ink's size by pressure", dynamics)
by_time = layer.shape_brush(lines["by_time"]["index"])
assert by_time["taperBySpeed"] in (True, 1) and by_time.get("drawTaperTime", 0) in (False, 0), by_time

# --- Points kept, their pen data what the Fitted engine made of it ----------------------------------------------------
data = [_oanim.layer_point_pen_data(layer.id, i) for i in range(len(layer.points))]
assert all(d["size_fixed"] for d in data), "every Fitted line's point has its own fixed size"
# Upright, except that a Follow Pen line's points lean the least there is, so they are still turned (a line with no lean
# isn't); the stamps' turns are checked against the fixture above.
assert all(d["pressure"] == 1.0 and d["tilt"] < 1e-5 and d["stamp_turn"] == 0.0 for d in data)
leaning = {i for i, d in enumerate(data) if d["tilt"] > 0.0}
following = {i for line in lines.values() if layer.shape_brush(line["index"]).get("drawFollowPen")
             for i in layer.curve_points(line["index"])}
assert leaning and leaning == following, ("the Follow Pen lines' points lean, no others", leaning, following)
# Follow Pen's turn is now the pen's lean: the Traced engine turns the stamps by Amount times it plus the Offset, which
# comes to the turn the Fitted line saved at each point (the offset alone: the fixture's pen did not lean).
with zipfile.ZipFile(os.path.join(DATA, "fitted_v14.oanim")) as z:
    saved = json.loads(z.read("document.json"))["document"]["layers"][0]["drawing"]["points"]
follow = layer.curve_points(lines["follow_pen"]["index"])
pen = layer.shape_brush(lines["follow_pen"]["index"])
turned = [i for i in follow if saved[i].get("stampTurn", 0.0) != 0.0]
assert turned, "the fixture's Follow Pen points turned"
for i in turned:
    turn = pen["drawPenAmount"] * data[i]["azimuth"] + math.radians(pen["drawPenOffset"])
    assert abs(turn - saved[i]["stampTurn"]) < 1e-5, (i, turn, saved[i]["stampTurn"])
# Flow by pressure is its points' fixed flow.
flowed = layer.curve_points(lines["flow_bleed"]["index"])
assert all(data[i]["flow_fixed"] for i in flowed) and min(data[i]["flow_scale"] for i in flowed) < 0.9

# --- Saved again, nothing changes: a file of format 15 is Traced throughout --------------------------------------------
folder = tempfile.mkdtemp()
again = os.path.join(folder, "again.oanim")
before = {name: _oanim.traced_line_stamps(layer.id, line["index"], 0.0)["stamps"] for name, line in lines.items()}
assert ops.wm.save_as_mainfile(filepath=again) == {"FINISHED"}
assert ops.wm.open_mainfile(filepath=again, confirmed="1") == {"FINISHED"}
layer = [l for l in oanim.data.layers.all() if l.type == "VECTOR"][0]
assert len(layer.points) == points_before
for name, line in lines.items():
    assert _oanim.traced_line_stamps(layer.id, line["index"], 0.0)["stamps"] == before[name], name
with zipfile.ZipFile(again) as z:
    text = "".join(z.read(n).decode("utf-8", "replace") for n in z.namelist() if n.endswith(".json"))
assert '"engine":1' not in text.replace(" ", "") and '"engine":0' not in text.replace(" ", "")

# --- Saved at format 15, each fixed size holding its point's width too: taken out on opening, so it draws the same ---
with zipfile.ZipFile(again) as z:
    root = json.loads(z.read("document.json"))
assert root["version"] == 18, root["version"]
root["version"] = 15
for p in root["document"]["layers"][0]["drawing"]["points"]:
    if p.get("sizeFixed"):
        p["sizeScale"] = p.get("sizeScale", 1.0) * p.get("radius", 1.0)
old15 = os.path.join(folder, "format15.oanim")
with zipfile.ZipFile(old15, "w") as z:
    z.writestr("document.json", json.dumps(root))
assert ops.wm.open_mainfile(filepath=old15, confirmed="1") == {"FINISHED"}
layer = [l for l in oanim.data.layers.all() if l.type == "VECTOR"][0]
for name, line in lines.items():
    got = _oanim.traced_line_stamps(layer.id, line["index"], 0.0)["stamps"]
    assert len(got) == len(before[name]), (name, len(got), len(before[name]))
    worst = max(abs(a[2] - b[2]) / max(b[2], 1e-6) for a, b in zip(got, before[name]))
    assert worst < 1e-3, ("a format 15 Fitted line drawn as it was", name, worst)

# --- A brush file saved for the Fitted engine opens as a Traced brush --------------------------------------------------
library = tempfile.mkdtemp()
os.makedirs(os.path.join(library, "Brushes", "Old"))
shutil.copy(os.path.join(DATA, "fitted_tapered.oabrush"), os.path.join(library, "Brushes", "Old", "Tapered.oabrush"))
# A grained one: Grain Pressure and Follow Size, which the Traced engine says another way.
with open(os.path.join(library, "Brushes", "Old", "Grained.oabrush"), "w") as f:
    json.dump({"version": 1, "name": "Grained", "brush": {
        "name": "Round (built-in)", "drawSize": 0.02, "drawPressure": True, "drawMinSize": 0.2, "grain": True,
        "grainName": "Charcoal", "grainScale": 3.0, "grainFollowSize": True, "grainRolling": True, "grainPressure": 0.5,
        "grainDepth": 0.8}}, f)
assert ops.preferences.asset_library_set(directory=library) == {"FINISHED"}
assert ops.preferences.brushes_reload() == {"FINISHED"}
presets = oanim.assets.brush_presets(True)
old = [p for p in presets if p["group"] == "Old" and p["name"] == "Tapered"]
assert old, [(p["group"], p["name"]) for p in presets]
old = old[0]["brush"]
assert old["taperBySpeed"] in (True, 1) and old["drawTaperTime"] in (False, 0), "its By Time tapers By Speed"
grained = [p for p in presets if p["group"] == "Old" and p["name"] == "Grained"][0]["brush"]
assert not grained["grainFollowSize"] and abs(grained["grainScale"] - 3.0 * 0.02 / 2.0) < 1e-6, "a tile 3 widths big"
assert not grained["grainRolling"] and grained["grainPressure"] == 0.0, grained
depth = grained["dynamics"]["grainDepth"]["pressure"]
assert abs(depth["min"] - (1.0 - 0.5 * 0.2)) < 1e-6 and abs(depth["max"] - 0.5) < 1e-6, depth

# --- The brushes that come with the app ------------------------------------------------------------------------------
assert len(presets) > 5
# The pens: each one's line drawn and its brush read.
ops.wm.read_homefile(confirmed="1")
ops.layer.new()
oanim.data.document.frame_current = 0
pens = oanim.data.layers.active
by_speed = {}
for pen in ("Ink", "Pencil", "Marker", "Tapered", "Mouse"):
    assert ops.draw.preset_load(name=pen) == {"FINISHED"}, pen
    samples = ";".join("%r,%r,0.8,%r" % (-0.5 + 0.05 * i, 0.1 * (i % 3), 0.01 * i) for i in range(20))
    assert ops.draw.stroke(samples=samples, pixel=0.002) == {"FINISHED"}, pen
    brush = pens.shape_brush(pens.shape_count - 1)
    by_speed[pen] = bool(brush["taperBySpeed"])
assert by_speed == {"Ink": False, "Pencil": False, "Marker": False, "Tapered": True, "Mouse": True}, by_speed

# --- Fixture variants: a Follow Pen line's points, its turns kept through odd cases ----------------------------------
# (Shape 11 is the fixture's Follow Pen line, points 64-69; shape 12 a later line without Follow Pen.)
def variant_open(name, change):
    j = json.loads(zipfile.ZipFile(os.path.join(DATA, "fitted_v14.oanim")).read("document.json"))
    change(j["document"]["layers"][0]["drawing"])
    path = os.path.join(tempfile.mkdtemp(prefix="oanim_fitted_"), name + ".oanim")
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("document.json", json.dumps(j))
    assert ops.wm.open_mainfile(filepath=path, confirmed="1") == {"FINISHED"}
    return [l for l in oanim.data.layers.all() if l.type == "VECTOR"][0]


def turn_wrap(a):
    return a - 2.0 * math.pi * math.floor((a + math.pi) / (2.0 * math.pi))


def follow_angles(layer):
    return [s[4] for s in _oanim.traced_line_stamps(layer.id, 11, 0.0)["stamps"]]


def quarter_turned(d, weld=False):
    d["shapes"][11]["style"]["brush"]["drawPenOffset"] = 90.0
    for k in range(64, 70):
        d["points"][k]["stampTurn"] = math.radians(90.0)
    if weld:
        d["curves"][12]["points"][0]["point"] = 69


# A point the Follow Pen line shares with a later line that doesn't follow the pen keeps the Follow line's turn.
alone = follow_angles(variant_open("alone", quarter_turned))
welded = follow_angles(variant_open("welded", lambda d: quarter_turned(d, weld=True)))
worst = max(abs(turn_wrap(a - b)) for a, b in zip(alone, welded))
assert len(alone) == len(welded) and worst < math.radians(0.5), ("shared with a line not following", math.degrees(worst))


# A small Amount with a turn far from the Offset: drawn at its saved turn, and saved and opened again, turned as it was.
# (Past what a point's lean holds, 1e-5's, it can't be drawn at its turn, but still opens again as it was.)
def small_amount_check(amount, drawn_as_saved, turn=3.0):
    def change(d):
        d["shapes"][11]["style"]["brush"]["drawPenAmount"] = amount
        d["shapes"][11]["style"]["brush"]["drawPenOffset"] = 0.0
        for k in range(64, 70):
            d["points"][k]["stampTurn"] = turn

    first = follow_angles(variant_open("small", change))
    if drawn_as_saved:
        assert all(abs(turn_wrap(a - turn)) < 1e-3 for a in first), ("drawn at its saved turn", amount, turn)
    again = os.path.join(tempfile.mkdtemp(prefix="oanim_fitted_"), "small_again.oanim")
    assert ops.wm.save_as_mainfile(filepath=again) == {"FINISHED"}
    assert ops.wm.open_mainfile(filepath=again, confirmed="1") == {"FINISHED"}
    second = follow_angles([l for l in oanim.data.layers.all() if l.type == "VECTOR"][0])
    worst = max(abs(turn_wrap(a - b)) for a, b in zip(first, second))
    assert len(first) == len(second) and worst < 1e-4, ("saved and opened again, turned differently", amount, worst)


small_amount_check(0.02, True)
small_amount_check(1e-5, False)
# A turn past half a turn from the Offset is leaned to the nearest way round (5 rad as -1.28), in reach of the lean.
small_amount_check(4e-4, True, turn=5.0)

print("test_fitted_upgrade: all passed")
