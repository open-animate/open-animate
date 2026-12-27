"""The timeline's keys are SVGs on the 16 grid in scripts/icons, with round corners: a diamond for Linear, a square for
Step, a circle for every other mode, each with its rim and its hole (a key only some of a folded row's channels have),
and breakdowns a small diamond with its rim. No hand-drawn shapes are left for them.

Run with:  OpenAnimate --background --python tests/test_timeline_key_pictures.py
"""

import os
import re
import xml.etree.ElementTree as ET

import _oanim

HERE = os.path.dirname(os.path.abspath(__file__))
ICONS = os.path.join(HERE, "..", "scripts", "icons")
pic = _oanim.timeline_key_picture

# --- Linear a diamond, Step a square, every other mode the circle
assert pic("LINEAR") == "timeline_keyframe_linear", pic("LINEAR")
assert pic("STEP") == "timeline_keyframe_step", pic("STEP")
for mode in ["SMOOTH", "EASE_IN_OUT", "EASE_IN", "EASE_OUT", "BEZIER", "BACK", "BOUNCE", "ELASTIC", "NOISY", "CYCLE",
             "POSE", "CUSTOM"]:
    assert pic(mode) == "timeline_keyframe", (mode, pic(mode))
assert pic("NOT_A_MODE") == ""

# --- each picture, its rim and its hole, and the breakdown's: 16 grid SVGs in white (black only cutting the rims out)
names = []
for base in ["timeline_keyframe", "timeline_keyframe_linear", "timeline_keyframe_step"]:
    names += [base, base + "_rim", base + "_hole"]
names += ["timeline_breakdown", "timeline_breakdown_rim"]
SVG = "{http://www.w3.org/2000/svg}"


def extent(el):
    """How far the shape reaches from the middle (8, 8), on the grid."""
    if el.tag == SVG + "circle":
        return float(el.get("r"))
    nums = [float(v) for v in re.split(r"[ ,]+", el.get("points").strip())]
    half = float(el.get("stroke-width", "0")) / 2
    return max(max(abs(nums[i] - 8), abs(nums[i + 1] - 8)) for i in range(0, len(nums), 2)) + half


reach = {}
for name in names:
    path = os.path.join(ICONS, name + ".svg")
    assert os.path.exists(path), name
    root = ET.parse(path).getroot()
    assert root.get("viewBox") == "0 0 16 16", name
    shapes = [el for el in root.iter() if el.tag in (SVG + "polygon", SVG + "circle")]
    assert shapes, name
    fills = [el.get("fill") for el in shapes]
    assert fills[0] == "#fff", (name, fills)
    if name.endswith("_rim"):
        # the shape grown, with the shape (a hair smaller, so the key laid on covers the edge) cut out
        assert fills == ["#fff", "#000"], (name, fills)
    else:
        assert fills == ["#fff"] * len(fills), (name, fills)
    reach[name] = extent(shapes[0])
    assert reach[name] <= 8.0, (name, reach[name])

# rims reach past their keys, holes sit inside them, and the cut-out stays inside the key
for base in ["timeline_keyframe", "timeline_keyframe_linear", "timeline_keyframe_step", "timeline_breakdown"]:
    assert reach[base + "_rim"] > reach[base] + 0.5, base
    if base != "timeline_breakdown":
        assert reach[base + "_hole"] < reach[base] * 0.6, base
    rim = ET.parse(os.path.join(ICONS, base + "_rim.svg")).getroot()
    cut = [el for el in rim.iter() if el.get("fill") == "#000"][0]
    assert extent(cut) < reach[base], base
# a breakdown smaller than a key; Linear the diamond, every other mode the circle
assert reach["timeline_breakdown"] < reach["timeline_keyframe_linear"] * 0.8
assert [el.tag for el in ET.parse(os.path.join(ICONS, "timeline_keyframe.svg")).getroot() if el.tag.startswith(SVG)] == [SVG + "circle"]
assert [el.tag for el in ET.parse(os.path.join(ICONS, "timeline_keyframe_linear.svg")).getroot() if el.tag.startswith(SVG)] == [SVG + "polygon"]

# --- none of the old hand-drawn shapes are left
src = open(os.path.join(HERE, "..", "src", "editors", "timeline.cc"), encoding="utf-8").read()
start = src.index("static const char *key_picture(KeyShape shape)")
end = src.index("static void key_summary_draw")
body = src[start:end]
for old in ["AddCircleFilled", "AddConvexPolyFilled", "AddConcavePolyFilled", "AddRectFilled", "AddPolyline"]:
    assert old not in body, old

print("timeline key pictures ok:", len(names), "pictures")
