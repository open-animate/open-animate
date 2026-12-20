"""A vector line painted on the CPU while it is drawn (a dual tip, a water edge) keeps its paint from frame to
frame: the viewport's live renderer (SceneRenderer::set_stream_stamps) paints only the tiles its new end reaches, into
the picture it made the frame before (traced_paint_memo_new in gpu/raster_traced.cc), as a raster layer's stroke does.
Painted that way a few samples at a time, the line's picture must be the one painting it whole makes, pixel for pixel.
And once the pen lifts, the canvas finishes the line from what the live line painted (SceneRenderer::set_paint_memo_from),
painting again only the tiles where the finished line differs, the same picture as painting it whole.

Run with:  OpenAnimate --background --python tests/test_live_line_paint_memo.py
"""

import json
import math
import struct

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
ORANGE = (0.9, 0.6, 0.1, 1.0)
BLUE = (0.0, 0.2, 1.0, 1.0)


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh():
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    return 2.0 / doc.height


def brush(ps, color, width=60.0, **extra):
    ops.draw.preset_load(name="Ink")
    tool("stabilizeWindow", 0)
    wm.set_draw(line_width=width * ps, line_color=color, sub_color=(0.8, 0.1, 0.1, 1.0))
    base = {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "antiAliasPx": 1.5, "flow": 0.6, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0,
            "drawPressure": 1, "drawOpacityPressure": 1, "stabilizeWindow": 0, "stabilizeSettle": 0,
            "rasterMode": 0, "waterEdge": 0, "dual": ""}
    base.update(extra)
    for k, v in base.items():
        tool(k, v)


def samples(ps, n=90):
    """A loop that crosses itself, its pressure rising and falling: its new end keeps reaching tiles painted before."""
    out = []
    for i in range(n):
        t = i / (n - 1) * 2.4 * math.pi
        x, y = -150.0 + 260.0 * math.cos(t) + 70.0 * t, 180.0 * math.sin(t)
        out.append((x * ps, y * ps, 0.2 + 0.8 * abs(math.sin(1.3 * t)), 0.012 * i))
    return out


def same(name, ps, grow):
    """Painted a few samples at a time, the same as whole; its last frame (a sample or a few more) painting only the
    tiles its new end reaches, not every one."""
    whole, _ = _oanim.draw_live_pictures(samples(ps), ps, contents=True)
    grown, _ = _oanim.draw_live_pictures(samples(ps), ps, grow=grow, contents=True)
    painted = _oanim.traced_line_painted_tiles()
    assert len(whole) == 1 and len(grown) == 1, (name, len(whole), len(grown))
    a, b = whole[0], grown[0]
    assert len(a) > 4, (name, "too few tiles to tell", len(a))
    differ = sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))
    assert not differ, (name, grow, "tiles differ", differ[:8], len(a), len(b))
    assert 0 < painted <= len(a) // 2, (name, grow, "the last frame painted", painted, "of", len(a))
    print("%-22s grow %d: %d tiles the same, the last frame painted %d" % (name, grow, len(a), painted))


def drawn_back(name, ps):
    """A frame with fewer samples than the one before (a predicted end drawn back): the tiles only its end reached go,
    as painting it whole has them."""
    whole, _ = _oanim.draw_live_pictures(samples(ps)[:50], ps, contents=True)
    back, _ = _oanim.draw_live_pictures(samples(ps), ps, contents=True, frames=[20, 50, 90, 50])
    a, b = whole[0], back[0]
    differ = sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))
    assert not differ, (name, "drawn back: tiles differ", differ[:8], len(a), len(b))
    print("%-22s drawn back: %d tiles the same" % (name, len(a)))


def handed_over(name, ps):
    """The line drawn live, then finished (the pen lifted): the canvas's picture of it, painted from what the live line
    painted, is the one painting it whole makes, and paints only a few of its tiles again."""
    _oanim.draw_live_pictures(samples(ps), ps, grow=4)
    rows = ["%r,%r,%r,%r" % s for s in samples(ps)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
    layer = oanim.data.layers.active
    handed = _oanim.traced_line_pictures(layer.id, handover=True, contents=True)
    painted = _oanim.traced_line_painted_tiles()
    whole = _oanim.traced_line_pictures(layer.id, contents=True)
    assert len(handed) == len(whole) and handed, (name, len(handed), len(whole))
    a, b = whole[-1], handed[-1]
    differ = sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))
    assert not differ, (name, "handed over: tiles differ", differ[:8], len(a), len(b))
    for i in range(len(whole) - 1):
        assert whole[i] == handed[i], (name, "a line under it differs", i)
    assert 0 <= painted <= len(a) // 2, (name, "finishing it painted", painted, "of", len(a))
    print("%-22s handed over: %d tiles the same, %d painted again" % (name, len(a), painted))


DUAL = {"name": "Round (built-in)", "drawSize": 0.3, "spacing": 0.2, "falloff": 1, "antiAliasPx": 1.5, "flow": 0.8,
        "rendering": 2, "jitter": 0.0, "dynamics": "{}", "scattering": True, "scatter": 2.0,
        "count": 3, "dualMode": 12, "layerAffects": 0}
GRAIN = {"grain": 1, "grainName": "Charcoal", "grainScale": 0.1, "grainDepth": 0.7, "grainOffset": False,
         "grainMode": 1}

for grow in (1, 4):
    # A scattering dual tip over a grained line (Wet blotting ink's kind).
    ps = fresh()
    brush(ps, BLUE, scattering=1, scatter=1.5, count=3, dual=json.dumps(DUAL), **GRAIN)
    same("dual tip", ps, grow)
    drawn_back("dual tip", ps)

    # A water edge, which reaches past the stamps that changed.
    ps = fresh()
    brush(ps, BLUE, waterEdge=1, waterEdgeSize=0.3)
    same("water edge", ps, grow)

# A stroke unpicks every point; a painted line it didn't touch, picked before, is kept, not painted again.
ps = fresh()
brush(ps, BLUE, scattering=1, scatter=1.5, count=3, dual=json.dumps(DUAL), **GRAIN)
rows = ["%r,%r,%r,%r" % s for s in samples(ps)]
assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
assert ops.mesh.select_all() == {"FINISHED"}
layer = oanim.data.layers.active
layer.select_handle(0, 1, "IN")
before = _oanim.traced_line_pictures(layer.id)
rows = ["%r,%r,1.0,%r" % ((-300.0 + 6.0 * i) * ps, -260.0 * ps, 0.012 * i) for i in range(101)]
assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
after = _oanim.traced_line_pictures(layer.id)
assert len(before) == 1 and len(after) == 2 and after[0] == before[0], ("picked line painted again", len(before),
                                                                         len(after))
print("picked line kept through a stroke")

# Painted lines over one that moved: each the picture painting them fresh makes (none takes anything up from the
# lines under it: vector lines don't mix).
ps = fresh()
layer = oanim.data.layers.active
brush(ps, ORANGE, width=40.0, waterEdge=1)
rows = ["%r,%r,1.0,%r" % ((-300.0 + 6.0 * i) * ps, 20.0 * ps, 0.012 * i) for i in range(101)]
assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
moved = len(layer.points)
brush(ps, BLUE, scattering=1, scatter=1.5, count=3, dual=json.dumps(DUAL), **GRAIN)
rows = ["%r,%r,1.0,%r" % ((-300.0 + 6.0 * i) * ps, -20.0 * ps, 0.012 * i) for i in range(101)]
assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
brush(ps, BLUE, waterEdge=1, waterEdgeSize=0.3)
rows = ["%r,%r,%r,%r" % s for s in samples(ps)]
assert ops.draw.stroke(samples=";".join(rows), pixel=ps) == {"FINISHED"}
_oanim.traced_line_pictures(layer.id)
assert ops.mesh.select_none() == {"FINISHED"}
layer.select_points(range(moved))
assert ops.mesh.translate(move_x=str(30.0 * ps), move_y=str(15.0 * ps)) == {"FINISHED"}
kept = _oanim.traced_line_pictures(layer.id, contents=True)
whole = _oanim.traced_line_pictures(layer.id, contents=True, fresh=True)
assert len(kept) == len(whole) == 3, (len(kept), len(whole))
for i in range(3):
    differ = sorted(k for k in set(kept[i]) | set(whole[i]) if kept[i].get(k) != whole[i].get(k))
    assert not differ, ("over a moved line: line", i, "differs", differ[:8])
print("painted lines over a moved one as painted fresh")

# Laid over each other (traced_picture_over, which copies the pixels it can), the pictures are the sum the painter
# lays them by: the top one plus what its alpha leaves of the one under it.
pictures = _oanim.traced_line_pictures(layer.id, contents=True)
halves = [{k: struct.unpack("<%de" % (len(v) // 2), v) for k, v in p.items()} for p in pictures]
keys = set().union(*halves)
x0, y0 = min(k[0] for k in keys) * 256, min(k[1] for k in keys) * 256
w, h = (max(k[0] for k in keys) + 1) * 256 - x0, (max(k[1] for k in keys) + 1) * 256 - y0
image = _oanim.traced_line_pictures_image(x0, y0, w, h)
counted = {"over half covered": 0, "under half covered": 0, "uncovered": 0}
for key in sorted(keys):
    tx, ty = key
    for i in range(0, 256 * 256, 5):
        want = (0.0, 0.0, 0.0, 0.0)
        for p in halves:
            if key in p:
                top = p[key][4 * i:4 * i + 4]
                if want[3] > 0.0:
                    name = ("uncovered" if top[3] == 0.0 else "over half covered" if 0.5 <= top[3] < 1.0 else
                            "under half covered" if top[3] < 0.5 else None)
                    if name:
                        counted[name] += 1
                want = tuple(struct.unpack("<e", struct.pack("<e", top[c] + (1.0 - top[3]) * want[c]))[0]
                             for c in range(4))
        x, y = tx * 256 + i % 256, ty * 256 + i // 256
        o = ((y - y0) * w + (x - x0)) * 4
        got = image[o:o + 4]
        assert all(abs(g - min(max(v, 0.0), 1.0) * 255.0) <= 0.51 for g, v in zip(got, want)), ("laid over", x, y,
                                                                                                tuple(got), want)
assert all(n > 0 for n in counted.values()), counted
print("pictures laid over each other as their sum", counted)

# Finished from the live line's paint.
ps = fresh()
brush(ps, BLUE, scattering=1, scatter=1.5, count=3, dual=json.dumps(DUAL), **GRAIN)
handed_over("dual tip", ps)
ps = fresh()
brush(ps, BLUE, waterEdge=1, waterEdgeSize=0.3)
handed_over("water edge", ps)

print("test_live_line_paint_memo: all passed")
