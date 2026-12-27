"""The Stroke Pen sweep's fixes (data/ink_stroke, assets/draw_presets): a pen preset keeps Taper By Time; a closed
line at a low Fidelity closes round; times or holds that are not numbers leave the line where it was; a line heard late
still creeps up to the pen; a tablet falling behind or sending its samples in bursts still times the line's places
steadily; a dot draws live; a tapered tip's stamps still overlap.

Run with:  OpenAnimate --background --python tests/test_pen_sweep_fixes.py
"""

import math
import tempfile

import oanim

wm = oanim.wm
ops = oanim.ops
RATE = 200.0

# --- A pen preset keeps Taper By Time -----------------------------------------------------------------------------------
lib = tempfile.mkdtemp(prefix="oanim_pen_sweep_")
ops.wm.read_homefile(confirmed="1")
ops.preferences.asset_library_set(directory=lib)
ops.draw.preset_load(name="Fill Pen")
wm.set_draw(taper_time=True, taper_start=0.5, taper_end=0.5)
assert ops.draw.preset_save(name="TimedFill") == {"FINISHED"}
ops.preferences.asset_library_set(directory=lib)
saved = {d["name"]: d for d in wm.draw_presets()}["TimedFill"]
wm.set_draw(taper_time=False)
ops.draw.preset_reset(name="TimedFill")
assert saved["taper_time"] and wm.draw_settings()["taper_time"], (saved["taper_time"], wm.draw_settings()["taper_time"])
assert abs(wm.draw_settings()["taper_start"] - 0.5) < 1e-6

# --- A closed line at Fidelity 0 keeps three points at least, and closes -------------------------------------------
ops.wm.read_homefile(confirmed="1")
ops.layer.new()
ops.draw.preset_load(name="Ink")
wm.set_draw(stabilization=0.0, fidelity=0.0, fill=True)
assert ops.brush.setting_set(setting="stabilizeWindow", value="0", target="TOOL") == {"FINISHED"}
pixel = 0.002
layer = oanim.data.layers.active
assert ops.draw.stroke(samples=";".join("%f,%f,1.0,%f" % (100 * pixel * math.cos(i / 200 * 2 * math.pi),
                                                          100 * pixel * math.sin(i / 200 * 2 * math.pi), i / RATE)
                                        for i in range(201)), pixel=pixel) == {"FINISHED"}
outline, closed = layer.shape_outline(layer.shape_count - 1, 16)
xs, ys = [p[0] for p in outline], [p[1] for p in outline]
assert closed and min(max(xs) - min(xs), max(ys) - min(ys)) > 190 * pixel, (closed, max(xs) - min(xs), max(ys) - min(ys))
# A circle's three points are smooth: within a hair of a circle all the way round.
worst = max(abs(math.hypot(x, y) - 100 * pixel) for x, y in outline)
assert worst < 3 * pixel, worst

# --- Times and holds that are not numbers leave the line where it was ------------------------------------------------
line = [(100.0 + 2.0 * i, 100.0, 1.0, 0.0, 0.0, i / 200.0) for i in range(201)]
l = wm.ink_stroke(line, stabilization=0.3, holds=[float("nan")])
assert all(math.isfinite(v) for p in l["points"] for v in p[:3]), l["points"][-1]
timed = [s if i != 100 else s[:5] + (float("inf"),) for i, s in enumerate(line)]
l = wm.ink_stroke(timed, stabilization=0.3)
assert all(math.isfinite(v) for p in l["points"] for v in p[:3]), l["points"][-1]

# --- Heard late and then held still, the line still creeps up to the pen ----------------------------------------------
# A tablet's samples carry the moment the pen was there and reach us a little later; each frame waits for the pen
# (InkStroke::hold) as if it were held still.
def heard(samples, late, frame=1.0 / 144.0, until=None, varying=0.004):
    """The samples as frames take them: every `frame` seconds those made `late` (plus up to twice `varying`) before,
    then a wait for the pen; on to `until`."""
    out, i, f, k = [], 0, 0.0, 0
    until = samples[-1][3] + late + 0.01 if until is None else until
    while f <= until:
        lag = late + varying * ((k * 7) % 3)
        while i < len(samples) and samples[i][3] <= f - lag:
            x, y, p, t = samples[i]
            out.append((x, y, p, 0.0, 0.0, t))
            i += 1
        if i:
            out.append((float("nan"), 0.0, 0.0, 0.0, 0.0, f))
        f, k = f + frame, k + 1
    return out


still = [(100.0 + 4.0 * i, 200.0, 0.6, i / RATE) for i in range(40)]
crept = wm.ink_stroke(heard(still, 0.02, until=still[-1][3] + 0.5), stabilization=0.3, line_width=8.0)
assert abs(crept["live"][-1][0] - still[-1][0]) < 1.0, crept["live"][-1]

# --- A tablet falling behind partway: the line's places still timed steadily, never one before the last -------------
# On time, and then every sample heard `late` after it was made: the first frames after it fell behind wait as if the
# pen were held still (InkStroke::hold), and the samples heard then were made before the moment the last hold took.
# Their places once carried on from that later moment, a few sharing it (a taper by time flat across them), or
# timed before the place laid at it.
def fell_behind(samples, late_from, late, frame=1.0 / 144.0):
    out, i, f = [], 0, 0.0
    while f <= samples[-1][3] + late + 0.05:
        lag = 0.0 if f < late_from else late
        while i < len(samples) and samples[i][3] <= f - lag:
            x, y, p, t = samples[i]
            out.append((x, y, p, 0.0, 0.0, t))
            i += 1
        if i:
            out.append((float("nan"), 0.0, 0.0, 0.0, 0.0, f))
        f += frame
    return out


WAVY = [(100.0 + 3.0 * i, 200.0 + 40.0 * math.sin(i * 0.15), 0.5 + 0.4 * math.sin(i * 0.07), i / 200.0)
        for i in range(120)]
for stab in (0.25, 0.4):
    kw = dict(stabilization=stab, taper_time=True, taper_start=0.3, taper_end=0.3, line_width=20.0, use_pressure=True)
    for late_from in (0.05, 0.1):
        for late in (0.02, 0.04):
            d = wm.ink_stroke(fell_behind(WAVY, late_from, late), **kw)
            pts, times = d["points"], d["times"]
            assert all(b >= a for a, b in zip(times, times[1:])), ("never timed before the last", stab, late_from, late)
            rates = sorted((times[k] - times[k - 1]) / math.dist(pts[k - 1][:2], pts[k][:2])
                           for k in range(1, len(pts)) if times[k - 1] > 0.08 and math.dist(pts[k - 1][:2], pts[k][:2]) > 0.5)
            assert len(rates) > 20 and rates[0] > 0.2 * rates[len(rates) // 2], (
                "timed steadily after falling behind", stab, late_from, late, rates[:4], rates[len(rates) // 2])

# --- A pen's samples in bursts: the line's places timed as steadily as they are laid, its time taper steady ----------
# A steady line whose samples come in pairs, two 0.8 ms apart and the next pair 14.8 ms on, as a tablet's may: the
# stabilized line lays its places evenly, and by each sample's own moment a pair's would share one, the end's taper
# flat across them (a neck before the tip).
ops.wm.read_homefile(confirmed="1")
ops.layer.new()
ops.draw.preset_load(name="Ink")
wm.set_draw(stabilization=0.16, taper_time=True, taper_end=0.15)
PAIRED, t = [], 0.0
while t < 0.35:
    for dt in (0.0, 0.0008):
        PAIRED.append((-0.5 + 0.6 * (t + dt), 0.1, 0.6, t + dt))
    t += 0.0148
assert ops.draw.stroke(samples=";".join("%f,%f,%f,%f" % r for r in PAIRED),
                       pixel=2.0 / oanim.data.document.height) == {"FINISHED"}
placed = wm.draw_last()["points"]
rates = [(b[3] - a[3]) / math.dist(a[:2], b[:2]) for a, b in zip(placed, placed[1:])
         if a[3] > 0.08 and math.dist(a[:2], b[:2]) > 1e-6]
# The pen went 0.6 units a second: 1.67 seconds a unit.
assert len(rates) > 20 and 1.2 < min(rates) and max(rates) < 2.2, ("timed as steadily as laid", min(rates), max(rates))
# --- A pen held where it went down: a dot, drawn live with the brush as the stroke will end ------------------------
ops.wm.read_homefile(confirmed="1")
ops.layer.new()
ops.draw.preset_load(name="Ink")
wm.set_draw(taper_time=False, taper_start=0.3, taper_end=0.3)
assert oanim._oanim.draw_live_dabs([(0.1, 0.1, 0.8, 0.0)], 2.0 / oanim.data.document.height, 1), "a dot, live"

# --- A brushed line's thin tapered tip keeps its stamps overlapping: no separate dots, zoomed in ----------------------
# (Traced spaces them by the line's width, so near the tip they are further apart for their size.)
ops.wm.read_homefile(confirmed="1")
ops.layer.new()
ops.draw.preset_load(name="Ink")
wm.set_draw(stabilization=0.0, taper_time=False, taper_start=0.2, taper_end=0.2, line_width=0.03)
rows = [(-0.6 + i / 100, 0.1, 0.8, i / 120) for i in range(121)]
pix = 2.0 / oanim.data.document.height
assert ops.draw.stroke(samples=";".join("%f,%f,%f,%f" % r for r in rows), pixel=pix) == {"FINISHED"}
stamps = oanim.data.layers.active.shape_dabs(0)
for least, most in ((0.2, 0.5), (1.0, 0.5)):
    # Each stamp's width from its middle to its corner (document pixels), and the step to the next as a share of it.
    worst = max(math.dist(a[:2], b[:2]) / (math.dist(a[:2], a[2:4]) * math.sqrt(2))
                for a, b in zip(stamps, stamps[1:]) if math.dist(a[:2], a[2:4]) * math.sqrt(2) / pix >= least)
    assert worst < most, ("stamps this wide overlapping", least, worst)

print("pen sweep fixes: ok")
