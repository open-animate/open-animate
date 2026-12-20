"""The Draw tool's header as a description (editors/draw_header_items.hh): the one the viewport draws and the iPad's
page draws too. For every pen: its items' ids are unique, each item that changes a setting changes the setting its key
names (draw_settings' own, size_px and opacity as ipad.py reads them) when the iPad sets it through
_oanim.draw_header_apply, the header shows the new value, wrong values are refused, and Stay Inside Line Art set from
the iPad reaches the selected lines as the PC's checkbox does. The state the iPad gets carries the header and the
icons it shows.

Run with:  OpenAnimate --background --python tests/test_draw_header_items.py
"""

import json
import math

import oanim
from oanim import ipad

ops = oanim.ops
_oanim = oanim._oanim
wm = oanim.wm

ops.wm.read_homefile(confirmed="1")
ops.layer.new()
ops.draw.preset_reset(name="Ink")
ops.draw.preset_load(name="Ink")
wm.set_draw(size_view=False, fill=False)


def header():
    return json.loads(_oanim.draw_header())


def walk(items):
    for it in items:
        yield it
        yield from walk(it.get("children", []))


def items():
    h = header()
    return list(walk(h["left"] + h["right"]))


def find(id):
    return next((it for it in items() if it["id"] == id), None)


def apply(id, value):
    _oanim.draw_header_apply(id, json.dumps(value))


def read(key):
    """What the setting a header key names is now, as draw_settings (and ipad.py) read it."""
    s = wm.draw_settings()
    if key == "size_px":
        return ipad._size_field(s, oanim.data.document.height)[0]
    if key == "opacity":
        return s["fill_color"][3] if s["mode"] == "FILL_PEN" else s["line_color"][3]
    v = s[key]
    return list(v) if isinstance(v, tuple) else v


def close(a, b):
    if isinstance(a, (list, tuple)):
        return len(a) == len(b) and all(close(x, y) for x, y in zip(a, b))
    if isinstance(a, bool) or isinstance(b, bool) or isinstance(a, str):
        return a == b
    return abs(a - b) <= 1e-4 * max(1.0, abs(b))


def refused(id, value):
    try:
        apply(id, value)
    except ValueError:
        return True
    return False


PENS = ["FREEHAND", "PEN", "FILL_PEN", "STROKE_ERASER", "FILL_ERASER", "TRIMMER"]
covered = {}


def cover(mode, done):
    ids = [it["id"] for it in items()]
    assert len(ids) == len(set(ids)), (mode, [i for i in ids if ids.count(i) > 1])
    # Each item as it is after the last change (a change can add or take items: Close and Fill shows the fill's
    # colour, an eraser's Fills takes its Line).
    for id in ids:
        it = find(id)
        if it is None or "key" not in it:
            continue
        key, kind = it["key"], it["kind"]
        if it.get("enabled") is False:
            assert refused(id, not it.get("on")), "a disabled item takes nothing"
            continue
        if kind in ("size", "number", "bar"):
            lo, hi = it["min"], it["max"]
            v = lo + (hi - lo) * (0.37 if abs(it["value"] - (lo + (hi - lo) * 0.37)) > 1e-3 else 0.61)
            if it["integer"]:
                v = round(v)
            apply(id, v)
            assert close(read(key), v / it["scale"]), (mode, id, read(key), v)
            assert close(find(id)["value"], v), (mode, id, "the header shows it", find(id)["value"], v)
            assert refused(id, float("nan")), (mode, id, "nan refused")
            assert refused(id, "big"), (mode, id, "a word isn't a number")
            apply(id, hi * 10 + 10)
            assert close(find(id)["value"], hi), (mode, id, "held to its range")
            if "pressure" in it:
                on = it["pressure"]["on"]
                apply(id + ".pressure", not on)
                assert read(it["pressure"]["key"]) == (not on), (mode, id, "its pressure toggle")
                apply(id + ".pressure", on)
                done.add(it["pressure"]["key"])
        elif kind == "toggle":
            if not it["on"]:
                apply(id, True)
                assert read(key) == it["send"], (mode, id, read(key), it["send"])
                assert find(id)["on"], (mode, id, "lit now")
        elif kind in ("check", "pressure"):
            on = it["on"]
            apply(id, not on)
            assert read(key) == (not on), (mode, id)
            assert find(id)["on"] == (not on), (mode, id)
            apply(id, on)
            assert read(key) == on, (mode, id, "and back")
        elif kind == "choice":
            current = it["current"]
            for i, option in enumerate(it["options"]):
                apply(id, i)
                assert read(key) == option["value"], (mode, id, i, read(key), option["value"])
                if find(id) is not None:
                    assert find(id)["current"] == i, (mode, id, i)
            apply(id, current)
            assert refused(id, len(it["options"])), (mode, id, "past the options")
        elif kind in ("curve", "swatch"):
            v = [0.2, 0.6, 0.7, 0.9]
            apply(id, v)
            assert close(read(key), v), (mode, id, read(key))
            if it.get("linear"):
                apply(id, it["linear"])
                assert close(read(key), it["linear"]), (mode, id, "Linear")
            assert refused(id, [0.2, 0.6]), (mode, id, "four numbers")
        else:
            raise AssertionError((mode, id, kind, "an item with a key no part of this test sets"))
        done.add(key)
    assert refused("no_such_item", 1)


for mode in PENS:
    ops.wm.tool_draw(mode=mode)
    assert wm.draw_settings()["mode"] == mode
    covered[mode] = set()
    # An eraser's Crossings shows only with To Crossings, its Ends only with Touched.
    for line in (["TOUCHED", "TO_CROSSINGS"] if mode.endswith("ERASER") or mode == "TRIMMER" else [None]):
        if line:
            wm.set_draw(erase="LINES", erase_line=line)
        cover(mode, covered[mode])

# What each pen's header holds, by the settings its items change.
assert covered["FREEHAND"] >= {"size_px", "opacity", "stabilize_window", "tool_pressure", "tool_pressure_curve",
                               "mouse_pressure", "fill", "weld", "trim", "hold_shape", "stay_inside_line_art",
                               "cursor_circle", "size_view", "line_color"}, covered["FREEHAND"]
# The Bezier Pen has no Use Pressure, stabilizer or Size Unit, as the PC's.
assert covered["PEN"] >= {"size_px", "opacity", "fill", "line_color"} and \
    not covered["PEN"] & {"tool_pressure", "stabilization", "size_view"}, covered["PEN"]
assert covered["FILL_PEN"] >= {"size_px", "opacity", "stabilization", "use_pressure", "pressure_curve", "min_size",
                               "speed_width", "tilt_width", "nib_angle", "nib_direction", "fidelity", "fill_color"}, \
    covered["FILL_PEN"]
for eraser in ("STROKE_ERASER", "FILL_ERASER", "TRIMMER"):
    assert covered[eraser] >= {"size_px", "use_pressure", "stabilization", "erase", "erase_line", "erase_ends",
                               "erase_crossings_all_layers", "erase_selected"}, (eraser, covered[eraser])
    assert "opacity" not in covered[eraser], eraser

# Each pen's header as the PC's: the erasers' Line choice by icons, the Stroke Pen's brush button first.
ops.wm.tool_draw(mode="STROKE_ERASER")
wm.set_draw(erase="LINES", erase_line="TOUCHED")
h = header()
kinds = [it["kind"] for it in h["left"]]
assert kinds[:2] == ["size", "number"] and "brush" not in kinds, kinds
wm.set_draw(erase="FILLS")
assert find("erase_line") is None and find("erase_ends") is None, "erasing fills only, no Line or Ends"
wm.set_draw(erase="LINES")
line = next(it for it in h["left"] if it["id"] == "erase_line")
assert [o["icon"] for o in line["options"]] == ["erase_touched", "erase_whole", "erase_crossings"]
st = ipad.state()
assert st["header"]["left"] == h["left"]
assert set(st["header"]["icons"]) == {"erase_touched", "erase_whole", "erase_crossings"}
assert all("<svg" in svg for svg in st["header"]["icons"].values()), "each icon's SVG"
ops.wm.tool_draw(mode="FREEHAND")
h = header()
assert h["left"][0]["kind"] == "brush" and h["right"][0]["kind"] == "pressure", h["right"][0]
assert [it["id"] for it in h["right"]][1:] == ["draw_options", "line_color"] + (["fill_color"] if read("fill") else [])
fmt = find("stabilize_window")
assert fmt["label"] == "Stabilization %d" and fmt["integer"], fmt

# Stay Inside Line Art from the iPad reaches the selected lines, as the PC's checkbox does.
ops.wm.tool_draw(mode="FREEHAND")
assert ops.brush.setting_set(setting="stabilizeWindow", value="0", target="TOOL") == {"FINISHED"}
wm.set_draw(stay_inside_line_art=False)
ps = 2.0 / oanim.data.document.height
rows = ["%r,%r,1.0,%r" % (x * ps, 0.0, 0.012 * i) for i, x in enumerate(range(0, 200, 10))]
assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live="0") == {"FINISHED"}
layer = oanim.data.layers.active
assert layer.shape_brush(0)["stayInsideLineArt"] is False
assert ops.mesh.select_all() == {"FINISHED"}
assert find("stay_inside_line_art")["on"] is False and "selected lines" in find("stay_inside_line_art")["tip"]
apply("stay_inside_line_art", True)
assert layer.shape_brush(0)["stayInsideLineArt"] is True, "the selected line takes it"
assert read("stay_inside_line_art") is True, "and the tool"
ops.ed.undo()
assert layer.shape_brush(0)["stayInsideLineArt"] is False, "one undo step, as the PC's"

print("draw_header_items: all passed")
