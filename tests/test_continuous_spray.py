"""Continuous Spraying (BrushSettings::continuous_spray; gpu/raster_traced.cc, traced_stamps_on): on a raster layer each
report from the pen lays a stamp at least. A pen held still keeps painting, a stamp a report; a pen going faster than the
spacing lays one a report; a slower one's stamps are the spacing's alone. Off, or on a vector layer, nothing changes.

Run with:  OpenAnimate --background --python tests/test_continuous_spray.py
"""

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(raster=True, **settings):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    if raster:
        assert ops.layer.new_raster() == {"FINISHED"}
        ops.raster.match_camera()
    else:
        assert ops.layer.new() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    ps = 2.0 / doc.height
    wm.set_draw(line_width=20.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0), weld=False, fill=False, trim=False)
    base = {"dynamics": "{}", "spacing": 1.0, "flow": 0.1, "rendering": 2, "drawStartTaper": 0.0, "drawEndTaper": 0.0, "taperKind": 0,
            "taperBySpeed": 0, "fadeOn": 0, "scattering": 0, "ribbon": 0, "stabilizeWindow": 0, "stabilizeSettle": 0,
            "stabilizeBySpeed": 0, "sharpenCorners": 0, "postCorrection": 0, "animMiddle": 0, "antiAliasPx": 1.0,
            "continuousSpray": 1}
    base.update(settings)
    for k, v in base.items():
        tool(k, v)
    return oanim.data.layers.active, ps


def draw(points, ps, live=False):
    """(x, y) pixels, a report every 10 milliseconds; ("hold", ms) a wait with no report."""
    rows, ms = [], 0.0
    for p in points:
        if p[0] == "hold":
            ms += p[1]
            rows.append("hold,%r" % (ms / 1000.0))
        else:
            ms += 10.0
            rows.append("%r,%r,0.7,%r" % (p[0] * ps, p[1] * ps, ms / 1000.0))
    assert ops.draw.stroke(samples=";".join(rows), pixel=ps, live="1" if live else "0") == {"FINISHED"}


def stamps(points, live=False, **settings):
    layer, ps = fresh(**settings)
    draw(points, ps, live)
    return [(s[0], s[1]) for s in _oanim.raster_traced_stamps()[0]], layer.raster_pixel(0.0, 0.0)[3]


# Held still: a stamp for every report, piling up; off, a dot is one stamp.
held = [(0.0, 0.0)] * 40
got, ink = stamps(held)
off, off_ink = stamps(held, continuousSpray=0)
assert len(off) == 1 and 40 <= len(got) <= 41 and all(abs(x) + abs(y) < 1e-3 for x, y in got), (len(off), len(got))
assert ink > 0.9 and off_ink < 0.15, (ink, off_ink)
more, _ink = stamps(held * 2)
assert 80 <= len(more) <= 81, len(more)
# Whatever the spacing, and painted as it goes it comes to the same.
assert len(stamps(held, spacing=8.0)[0]) == len(got)
assert stamps(held, live=True) == (got, ink)
# A tablet that says nothing while the pen rests: the waits count as the reports that would have come.
silent, _ink = stamps([(0.0, 0.0)] * 6 + [("hold", 100.0)] * 5)
assert 30 <= len(silent) <= 60, len(silent)

# Held in the middle of a line: they pile up there, and the line goes on as it did.
line = [(-90.0 + 6.0 * i, 0.0) for i in range(31)]
stopped = line[:16] + [(0.0, 0.0)] * 30 + line[16:]
plain, _ink = stamps(line)
paused, _ink = stamps(stopped)
near = [x for x, _y in paused if abs(x) < 6.0]
assert len(paused) - len(plain) in (29, 30, 31) and len(near) > 29, (len(plain), len(paused), len(near))

# Moving 30 pixels a report: a spacing of 120 lays one a report, one of 20 only its own.
fast = [(30.0 * i, 0.0) for i in range(21)]
assert len(stamps(fast, spacing=6.0, continuousSpray=0)[0]) == 6
assert 20 <= len(stamps(fast, spacing=6.0)[0]) <= 22, len(stamps(fast, spacing=6.0)[0])
close = stamps(fast, spacing=1.0)[0]
assert close[:-1] == stamps(fast, spacing=1.0, continuousSpray=0)[0][: len(close) - 1], "the spacing's own"
print("held, stopped and fast lines ok")

# On a vector layer the line is a line, its stamps the spacing's. (Its points are the pen's reports, every one.)
counts = []
for on in (0, 1):
    layer, ps = fresh(raster=False, continuousSpray=on)
    draw(stopped, ps)
    counts.append((len(_oanim.traced_line_stamps(layer.id, 0)["stamps"]), len(layer.points)))
assert counts[0][0] == counts[1][0] and counts[1][1] > 30 > counts[0][1], counts
print("test_continuous_spray: OK")
