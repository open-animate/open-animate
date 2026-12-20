"""The Traced engine's stabilizer (data/traced_stabilizer.cc): a moving average over the pen's newest samples, the
line's points the middles between successive averages. These check what it does: the points' shape unsmoothed, lag
growing steadily with Stabilization, the line starting on the touch-down point and running on toward the lift point,
ending at no pressure, Settle's start and its pressure, nothing already output ever changing, Speed Scaling's two modes,
the tail, the output interval, a tap, a real tablet stroke end to end, and a stabilized line painted on a raster layer
through the operators, which trails the pen and catches up (and creeps up to a pen held still). A few outputs are kept
as a regression guard.

Run with:  OpenAnimate --background --python tests/test_traced_stabilizer.py
"""

import json
import math
import os
import random

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
stabilize = _oanim.traced_stabilize


def line(speed, count=400, dt=5.0, pressure=1.0, y=0.0):
    """A straight line along x at `speed` px/s, a sample every `dt` ms (200 a second)."""
    v = speed / 1000.0
    return [(v * i * dt, y, pressure, i * dt) for i in range(count)]


def circle(radius, speed, count=400, dt=5.0):
    w = speed / 1000.0 / radius
    return [(radius * math.cos(w * i * dt), radius * math.sin(w * i * dt), 1.0, i * dt) for i in range(count)]


def jittered(samples, size=0.3, seed=1):
    rnd = random.Random(seed)
    return [(x + rnd.gauss(0.0, size), y + rnd.gauss(0.0, size), p, t) for x, y, p, t in samples]


def dist(a, b):
    return math.hypot(a[0] - b[0], a[1] - b[1])


def lag_ms(samples, outputs, speed):
    """How far the output for the last sample trails it along a straight line, in milliseconds."""
    i = len(samples) - 1
    return (samples[i][0] - outputs[i][0]) / (speed / 1000.0)


def middles(points):
    """The first point, the middle of each step, the last point (its pressure 0): the line through `points`."""
    out = [tuple(points[0])]
    for a, b in zip(points, points[1:]):
        out.append(((a[0] + b[0]) / 2, (a[1] + b[1]) / 2, (a[2] + b[2]) / 2, b[3]))
    return out


def averages(outputs):
    """The averages the points were made from (each point the middle of the last average and its own)."""
    got = [outputs[0]]
    for o in outputs[1:]:
        got.append(tuple(2.0 * o[j] - got[-1][j] for j in range(3)) + (o[3],))
    return got


# --- 0 (and 1) is no smoothing: the points are the first sample, the middle of each step and the last sample ------------
wavy = [(10.0 * i + 3.0 * math.sin(i), 5.0 * math.cos(0.7 * i), 0.2 + 0.6 * abs(math.sin(0.3 * i)), 5.0 * i)
        for i in range(60)]
for amount in (0, 1):
    for by_speed in (0, 1, 2):
        got = stabilize(wavy, window=amount, settle=60, by_speed=by_speed, lifted=True)
        out = [tuple(o) for o in got["outputs"]]
        want = middles(wavy)
        assert len(out) == len(wavy) + 1, (amount, by_speed, len(out))
        for o, w in zip(out, want):
            assert all(abs(a - b) < 1e-9 for a, b in zip(o[:3], w[:3])), (amount, by_speed, o, w)
        # The last point is where the pen lifted, a pen's at no pressure (a mouse keeps its own).
        assert out[-1][:2] == wavy[-1][:2] and out[-1][2] == 0.0, out[-1]
        mouse = stabilize(wavy, window=amount, by_speed=by_speed, pen=False)["outputs"]
        assert tuple(mouse[-1][:3]) == wavy[-1][:3], mouse[-1]
        # Before the lift the tail is just that end.
        ahead = stabilize(wavy, window=amount, by_speed=by_speed, lifted=False)
        assert [tuple(o) for o in ahead["outputs"]] == out[:-1] and len(ahead["tail"]) == 1, (amount, ahead["tail"])

# --- Lag grows with Stabilization, steadily -------------------------------------------------------------------------------
speed = 500.0
fast = line(speed, count=600)
lags = [lag_ms(fast, stabilize(fast, window=a, lifted=False)["outputs"], speed) for a in range(0, 101)]
# Unsmoothed the line's point for a sample is the middle of its step: half a sample (2.5 ms) behind.
assert abs(lags[0] - 2.5) < 1e-9 and abs(lags[1] - 2.5) < 1e-9, lags[:2]
steps = [b - a for a, b in zip(lags[1:], lags[2:])]
assert min(steps) > 0.0, "more Stabilization, more lag"
# No jumps between neighbouring values: every step about the same size (half a sample, 2.5 ms).
assert max(steps) < 1.5 * min(steps), (min(steps), max(steps))
# Heavy at 100 but still usable at 200 samples a second.
assert 100.0 < lags[100] < 400.0, lags[100]
# Steadier: a 10 Hz tremor across the line is smaller the higher the amount.
tremor = [(0.5 * i * 5.0, 2.0 * math.sin(2.0 * math.pi * 10.0 * i / 200.0), 1.0, i * 5.0) for i in range(600)]
sizes = []
for amount in (0, 10, 25, 50):
    out = stabilize(tremor, window=amount, lifted=False)["outputs"]
    sizes.append(max(abs(o[1]) for o in out[300:]))
assert all(b < a for a, b in zip(sizes, sizes[1:])), sizes
assert sizes[-1] < 0.25 * sizes[0], sizes
# The smoothing grows in from the touch-down: half a sample a sample up to halfway to the amount, then ever more
# slowly toward it, never past it.
w = stabilize(fast, window=60, lifted=False)["windows"]
assert all(b >= a for a, b in zip(w, w[1:])) and max(w) <= 60.0, max(w)
rise = [b - a for a, b in zip(w[1:], w[2:])]
assert all(abs(r - 0.5) < 1e-9 for r in rise[:25]), rise[:25]
assert rise[70] < 0.5 and rise[200] < rise[70] and w[-1] > 59.0, (rise[70], rise[200], w[-1])

# --- The start is the touch-down point; the end where the run-on stops, at no pressure -------------------------------
cases = []
for amount in (2, 10, 50, 100):
    for settle in (0, 50, 100):
        for by_speed in (0, 1, 2):
            for interval in (0.0, 12.0):
                cases.append((amount, settle, by_speed, interval))
strokes = {"line": jittered(line(800.0, count=200)), "circle": jittered(circle(60.0, 600.0, count=300)),
           "short": line(300.0, count=6)}
for name, samples in strokes.items():
    for amount, settle, by_speed, interval in cases:
        got = stabilize(samples, window=amount, settle=settle, by_speed=by_speed, interval=interval, lifted=False)
        out = stabilize(samples, window=amount, settle=settle, by_speed=by_speed, interval=interval)["outputs"]
        what = (name, amount, settle, by_speed, interval)
        assert tuple(out[0]) == samples[0], ("starts on the touch-down point", what, out[0])
        # The run-on goes toward the lift point: it ends nearer it than the line was at the lift.
        at_lift = got["outputs"][-1]
        assert dist(out[-1], samples[-1]) <= dist(at_lift, samples[-1]) + 1e-9, ("toward the lift point", what)
        assert out[-1][2] == 0.0, ("a pen's line ends at no pressure", what)
        assert all(0.0 <= o[2] <= 1.0 for o in out), what
        times = [o[3] for o in out]
        assert all(b > a for a, b in zip(times, times[1:])), ("one output a moment, in order", what)
        if interval > 0.0:
            # --- At most one output every interval ---
            assert min(b - a for a, b in zip(times, times[1:])) >= interval - 1e-9, ("interval", what)
# A small window, grown to its amount, runs on until it holds only copies of the lift point: the line ends on it.
for name, samples in strokes.items():
    if name == "short":
        continue
    for amount in (2, 5, 10):
        out = stabilize(samples, window=amount)["outputs"]
        assert dist(out[-1], samples[-1]) < 1e-9, (name, amount, out[-1], samples[-1])
# A large one stops a few copies past its length at the lift, once its steps are short: a long run-on is cut short of
# the lift point rather than creeping into it.
long_lag = line(2000.0, count=80)
got = stabilize(long_lag, window=100)
run = got["outputs"][len(long_lag) - 1:]
copies = len(run) - 1
assert dist(run[-1], long_lag[-1]) > 20.0, dist(run[-1], long_lag[-1])
assert copies <= int(got["windows"][-1]) + 3, (copies, got["windows"][-1])
# Cut short, the line still thins into its end: its last middle's pressure is scaled by 8 r / (5 + r), r the last
# step's share of the last two (a mouse's pressure is the same all along, so the scale is the pressure itself).
assert run[-2][2] < 0.6 * run[-3][2] and run[-1][2] == 0.0, [o[2] for o in run[-3:]]
mouse = stabilize(long_lag, window=100, pen=False)["outputs"]
d1, d2 = dist(mouse[-3], mouse[-2]), dist(mouse[-2], mouse[-1])
r = d2 / (d1 + d2)
assert abs(mouse[-2][2] - 8.0 * r / (5.0 + r)) < 1e-9 and 0.25 < r < 1.0 / 3.0, (mouse[-2], r)
assert mouse[-3][2] == 1.0 and mouse[-1][2] == 1.0, (mouse[-3], mouse[-1])
# So does a light pen's run-on whose pressure runs out between two averages (at Settle 0, where it crosses 0): the last
# middle is the middle of the last kept average and the crossing, scaled the same way.
light = stabilize(line(400.0, count=80, pressure=0.1), window=30)["outputs"]
kept = averages(light[:-2])[-1]
d1, d2 = dist(light[-3], light[-2]), dist(light[-2], light[-1])
r = d2 / (d1 + d2)
assert r < 0.3 and abs(light[-2][2] - 0.5 * kept[2] * 8.0 * r / (5.0 + r)) < 1e-9 * kept[2], (light[-3:], kept, r)
# With Settle the run-on goes on, at any copy, until a step between averages is under half a pixel: longer than at
# Settle 0, and creeping nearer the lift point.
for settle in (0, 25, 100):
    out = stabilize(long_lag, window=100, settle=settle)["outputs"]
    places = averages(out[:-1])[len(long_lag) - 1:]
    steps = [dist(a, b) for a, b in zip(places, places[1:])]
    if settle == 0:
        settle_0 = out
        assert 0.5 < steps[-1] < 2.0, steps[-3:]
    else:
        assert steps[-1] < 0.5 <= min(steps[:-1]), (settle, steps[-3:])
        assert len(out) > len(settle_0) and dist(out[-1], long_lag[-1]) < dist(settle_0[-1], long_lag[-1])
# ...though while it still moves fast it goes on.
quick_end = line(400.0, count=60) + [(120.0 + 30.0 * i, 0.0, 1.0, 300.0 + 5.0 * i) for i in range(1, 21)]
longer = stabilize(quick_end, window=100)["outputs"]
assert len(longer) - len(quick_end) > int(stabilize(quick_end, window=100)["windows"][-1]) + 3, len(longer)
# With Settle a run-on also stops where its step is under 17 pixels for each unit the pressure fell in it: Settle 25
# lets the pressure fall 0.04 a step, so a step under 0.68 pixels ends it; Settle 50 (0.02 a step) goes on to half a
# pixel.
slowing, x = [], 0.0
for i in range(60):
    x += 6.0 if i < 48 else 6.0 * (60 - i) / 12.0
    slowing.append((x, 0.0, 0.5, 8.0 * i))
for settle, last_step in ((25, (0.5, 0.68)), (50, (0.0, 0.5))):
    out = stabilize(slowing, window=8, settle=settle)["outputs"]
    places = averages(out[:-1])[len(slowing) - 1:]
    steps = [dist(a, b) for a, b in zip(places, places[1:])]
    falls = [a[2] - b[2] for a, b in zip(places[:-2], places[1:-1])]
    assert all(f <= 1.0 / settle + 1e-9 for f in falls), (settle, falls)
    assert last_step[0] <= steps[-1] < last_step[1], (settle, steps)
    assert all(s >= max(0.5, 17.0 * f) for s, f in zip(steps[:-1], falls)), (settle, steps, falls)
assert len(stabilize(slowing, window=8, settle=25)["outputs"]) < len(out), "Settle 50 runs on a step further"
# Where Settle can't hold a light pen's pressure up (it is already under 1 / Settle), the line ends where the pressure
# crosses 0, as at Settle 0, and thins into it as a line cut short.
for settle in (25, 100):
    light = stabilize(line(400.0, count=80, pressure=0.02), window=30, settle=settle)["outputs"]
    kept = averages(light[:-2])[-1]
    d1, d2 = dist(light[-3], light[-2]), dist(light[-2], light[-1])
    r = d2 / (d1 + d2)
    assert abs(light[-2][2] - 0.5 * kept[2] * 8.0 * r / (5.0 + r)) < 1e-9 * kept[2], (settle, light[-3:], kept, r)
    assert 0.0 < light[-1][0] - kept[0] < dist(light[-3], light[-2]), (settle, light[-3:], kept)

# Settle: higher, the line starts with more smoothing (so its start trails the pen further), up to a set most.
start = line(500.0, count=60)
early = [lag_ms(start[:11], stabilize(start, window=50, settle=settle, lifted=False)["outputs"][:11], 500.0)
         for settle in (0, 10, 30, 60, 100)]
assert early[0] < early[1] < early[2] < early[3], early
assert abs(early[3] - early[4]) < 1e-9, ("no more past the most", early)
windows = stabilize(start, window=50, settle=100, lifted=False)["windows"]
assert windows[0] > 10.0 and windows[0] < 25.0, windows[0]
# And a pen's pressure falls by at most 1 / Settle a sample (it rises as it will).
drop = line(500.0, count=40, pressure=0.9) + [(100.0 + 2.5 * i, 0.0, 0.1, 200.0 + 5.0 * i) for i in range(40)]
for settle in (10, 50):
    out = stabilize(drop, window=8, settle=settle, lifted=False)["outputs"]
    falls = [a[2] - b[2] for a, b in zip(out[2:], out[3:])]
    assert max(falls) <= 1.0 / settle + 1e-9, (settle, max(falls))
plain_fall = stabilize(drop, window=8, lifted=False)["outputs"]
assert max(a[2] - b[2] for a, b in zip(plain_fall, plain_fall[1:])) > 0.05

# The interval leaves out outputs, but the samples between still count: each point is the middle of the averages at
# its time and the last point's.
every = averages(stabilize(fast, window=40, lifted=False)["outputs"])
spaced = stabilize(fast, window=40, interval=20.0, lifted=False)["outputs"]
assert len(spaced) < len(every) / 3, (len(spaced), len(every))
by_time = {o[3]: o for o in every}
for a, b in zip(spaced, spaced[1:]):
    want = ((by_time[a[3]][0] + by_time[b[3]][0]) / 2, (by_time[a[3]][1] + by_time[b[3]][1]) / 2)
    assert dist(b, want) < 1e-6, (b, want)

# --- The run-on slows into its end -----------------------------------------------------------------------------------------
for name, samples in (("line", line(800.0, count=200)), ("circle", circle(80.0, 700.0, count=300))):
    for settle in (0, 50, 100):
        got = stabilize(samples, window=40, settle=settle)
        run = [got["outputs"][len(samples) - 1]] + got["outputs"][len(samples):]
        gaps = [dist(a, b) for a, b in zip(run, run[1:])]
        assert len(gaps) > 10, (name, settle, len(gaps))
        assert all(b <= a + 0.05 for a, b in zip(gaps, gaps[1:])), ("each step no longer than the last", name, settle)
        assert gaps[-1] < 0.1 * gaps[0], ("slows down into the end, no jump", name, settle, gaps[0], gaps[-1])
        # The run-on starts at the line's own pace, not with a jump.
        before = dist(got["outputs"][len(samples) - 2], got["outputs"][len(samples) - 1])
        assert gaps[0] < 1.2 * before, (name, settle, before, gaps[0])

# --- Nothing already output ever changes ------------------------------------------------------------------------------
for by_speed in (0, 1, 2):
    for interval in (0.0, 9.0):
        samples = jittered(circle(50.0, 900.0, count=240), seed=by_speed)
        whole = stabilize(samples, window=35, settle=30, by_speed=by_speed, interval=interval, lifted=True)["outputs"]
        for upto in range(1, len(samples) + 1, 7):
            got = stabilize(samples[:upto], window=35, settle=30, by_speed=by_speed, interval=interval, lifted=False)
            part = got["outputs"]
            assert whole[:len(part)] == part, ("outputs pushed so far are a prefix of the later list", by_speed, upto)
            # The tail is only a preview: it is never part of what stays ahead of time.
            for t in got["tail"]:
                assert all(map(math.isfinite, t)), t

# --- Speed Scaling ------------------------------------------------------------------------------------------------------
# Faster Less: the smoothing grows in more slowly the faster the pen goes (the further apart its samples), and never
# slows on the way, so on a long line it reaches the amount; Off slows past halfway.
for amount in (20, 60, 100):
    crawl = stabilize(line(150.0), window=amount, by_speed=1, lifted=False)["windows"]
    dash = stabilize(line(6000.0), window=amount, by_speed=1, lifted=False)["windows"]
    off = stabilize(line(150.0), window=amount, lifted=False)["windows"]
    k = amount // 2
    assert dash[k] < crawl[k] - 0.5, (amount, dash[k], crawl[k])
    assert crawl[-1] == float(amount) and dash[-1] == float(amount), (amount, crawl[-1], dash[-1])
    assert crawl[3 * amount] >= off[3 * amount], (amount, crawl[3 * amount], off[3 * amount])
    assert max(b - a for a, b in zip(crawl, crawl[1:])) <= 0.5 + 1e-9
# Slow Straight More: under Stabilization 50 the smoothing starts lighter and grows in at half the pace; from 50 it is
# Off's.
for amount in (10, 30, 45):
    more = stabilize(line(150.0), window=amount, by_speed=2, lifted=False)["windows"]
    off = stabilize(line(150.0), window=amount, lifted=False)["windows"]
    assert more[5] < off[5] and abs((more[9] - more[5]) - 1.0) < 1e-9, (amount, more[5], off[5])
    assert more[-1] == float(amount), (amount, more[-1])
for amount in (50, 80):
    assert stabilize(line(150.0), window=amount, by_speed=2)["outputs"] == stabilize(line(150.0), window=amount)["outputs"]

# --- The tail ---------------------------------------------------------------------------------------------------------
samples = line(800.0, count=100)
pen = stabilize(samples, window=40, lifted=False)
assert pen["tail"], "a pen's line shows where it is heading"
assert dist(pen["tail"][-1], samples[-1]) < dist(pen["outputs"][-1], samples[-1]), "the tail runs on toward the pen"
whole = stabilize(samples, window=40, lifted=True)["outputs"]
assert pen["tail"] == whole[len(pen["outputs"]):], "the tail is the run-on the line would take if lifted now"
assert stabilize(samples, window=40, pen=False, lifted=False)["tail"] == [], "no tail for a mouse"
assert stabilize(samples, window=40, lifted=True)["tail"] == [], "nothing after the lift"

# --- A tap: one sample is its one point, at its own place and pressure -----------------------------------------------
for amount in (0, 25, 100):
    for pen in (True, False):
        tap = stabilize([(5.0, 7.0, 0.6, 0.0)], window=amount, pen=pen, lifted=False)
        assert tap["outputs"] == [(5.0, 7.0, 0.6, 0.0)] and tap["tail"] == [], tap
        assert stabilize([(5.0, 7.0, 0.6, 0.0)], window=amount, pen=pen)["outputs"] == [(5.0, 7.0, 0.6, 0.0)]

# --- Pressure ---------------------------------------------------------------------------------------------------------
ramp = [(4.0 * i, 0.0, min(1.0, 0.05 + 0.03 * i, 0.05 + 0.03 * (99 - i)), 5.0 * i) for i in range(100)]
in_step = max(abs(b[2] - a[2]) for a, b in zip(ramp, ramp[1:]))
for amount in (10, 50, 100):
    for settle in (0, 100):
        for by_speed in (0, 1, 2):
            got = stabilize(ramp, window=amount, settle=settle, by_speed=by_speed, lifted=False)["outputs"]
            out = stabilize(ramp, window=amount, settle=settle, by_speed=by_speed)["outputs"]
            assert abs(out[0][2] - ramp[0][2]) < 1e-12, "starts at the pen's own pressure"
            # While drawing, no step bigger than the pen's own...
            steps = [abs(b[2] - a[2]) for a, b in zip(got, got[1:])]
            assert max(steps) <= in_step + 1e-6, (amount, settle, by_speed, max(steps), in_step)
            # ...and after the lift a pen's pressure runs out along the run-on, never rising, to none at the end.
            run = [o[2] for o in out[len(got) - 1:]]
            assert all(b <= a + 1e-9 for a, b in zip(run, run[1:])) and run[-1] == 0.0, (amount, settle, run[:5])
            assert max(o[2] for o in out) <= 1.0 + 1e-9 and min(o[2] for o in out) >= 0.0
# A pen's run-on copies carry its pressure's trend on: each twice the one before less the one before that (from the
# last two samples), kept within -0.2..0, until together they come to -0.4. Lifted at an even pressure they are 0,
# -0.2, -0.2; easing off (0.3 then 0.1) -0.1, -0.2, -0.2; falling fast (0.5 then 0.1) -0.2, -0.2, 0. Read back from the
# run-on's averages, Stabilization 7 having grown to its whole 7 samples by the lift.
for pressures, want in (((1.0, 1.0), (0.0, -0.2, -0.2, 0.0)), ((0.3, 0.1), (-0.1, -0.2, -0.2)),
                        ((0.5, 0.1), (-0.2, -0.2, 0.0, 0.0))):
    lifting = line(400.0, count=58) + [(116.0 + 2.0 * i, 0.0, p, 290.0 + 5.0 * i) for i, p in enumerate(pressures, 1)]
    got = stabilize(lifting, window=7)
    assert got["windows"][-1] == 7.0, got["windows"][-1]
    places = averages(got["outputs"][:-1])
    last = len(lifting) - 1
    copies = []
    for j in range(1, len(want) + 1):
        copies.append(7.0 * places[last + j][2] - sum(copies) - sum(s[2] for s in lifting[last - 6 + j:]))
    assert all(abs(c - w) < 1e-9 for c, w in zip(copies, want)), (pressures, copies)

# --- A real stroke runs end to end ----------------------------------------------------------------------------------------
with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "pen_lines.json")) as f:
    pen_lines = json.load(f)
for number, recorded in enumerate(pen_lines):
    samples = [(x, y, 1.0, t * 1000.0) for x, y, t in recorded["samples"]]
    for amount in (10, 50, 100):
        for by_speed in (0, 1, 2):
            got = stabilize(samples, window=amount, settle=40, by_speed=by_speed)
            out = got["outputs"]
            # A point for about every sample (those that add nothing to the line, the pen still, left out).
            assert 0.9 * len(samples) < len(out) < len(samples) + 3 * amount, (number, amount, by_speed, len(out))
            assert all(all(map(math.isfinite, o)) for o in out)
            assert tuple(out[0]) == samples[0], (number, amount, by_speed)
            # The line never strays outside where the pen went.
            xs, ys = [s[0] for s in samples], [s[1] for s in samples]
            assert all(min(xs) - 1e-6 <= o[0] <= max(xs) + 1e-6 and min(ys) - 1e-6 <= o[1] <= max(ys) + 1e-6 for o in out)
            assert all(1.0 <= w <= amount for w in got["windows"])

# --- A regression guard: a few outputs of this version's own -------------------------------------------------------------
guard_in = jittered(circle(40.0, 700.0, count=120), seed=7)
guard_in = [(x, y, 0.3 + 0.5 * i / 119.0, t) for i, (x, y, p, t) in enumerate(guard_in)]
SNAPSHOT = {
    # (window, settle, by_speed, interval): [(output index, x, y, pressure, ms)]
    (12, 0, 0, 0.0): [(1, 39.851189868, 1.777222245, 0.302100840, 5.0),
                      (5, 38.600639597, 9.869447593, 0.312021475, 25.0),
                      (20, 10.476745864, 37.220539875, 0.362198373, 100.0),
                      (66, 19.637353709, -32.778021800, 0.552100840, 330.0),
                      (123, -28.367682914, -26.489391605, 0.522128852, 615.0),
                      (130, -22.119209989, -32.913658921, 0.066491597, 650.0)],
    (30, 40, 1, 0.0): [(1, 39.851189868, 1.777222245, 0.302100840, 5.0),
                       (5, 39.484637232, 5.010706662, 0.306148135, 25.0),
                       (20, 25.647542820, 22.646779654, 0.335086525, 100.0),
                       (73, 10.493012070, -27.506612030, 0.543697479, 365.0),
                       (138, -26.248770843, -27.707590414, 0.284922969, 690.0),
                       (145, -22.739028863, -32.429499127, 0.051994633, 725.0)],
    (45, 100, 2, 0.0): [(1, 39.851189868, 1.777222245, 0.302100840, 5.0),
                        (5, 37.626964733, 14.161064310, 0.317306923, 25.0),
                        (20, 2.201828829, 39.539879073, 0.372656335, 100.0),
                        (76, 31.454480865, -16.363426221, 0.578600251, 380.0),
                        (143, -26.086965390, -27.547253470, 0.503537398, 715.0),
                        (150, -23.553072122, -31.524397838, 0.211272551, 750.0)],
    (25, 20, 0, 11.0): [(1, 39.786629606, 2.238325623, 0.302648886, 15.0),
                        (5, 31.866809306, 19.005321901, 0.325962040, 75.0),
                        (20, -18.922140626, -26.415739639, 0.496470969, 300.0),
                        (24, 12.793939715, -29.560818266, 0.545798319, 360.0),
                        (40, -32.059519497, 3.468787483, 0.731394958, 600.0),
                        (47, -22.950404583, -32.210952139, 0.051766310, 705.0)],
}
for (amount, settle, by_speed, interval), expected in SNAPSHOT.items():
    out = stabilize(guard_in, window=amount, settle=settle, by_speed=by_speed, interval=interval)["outputs"]
    for i, x, y, p, t in expected:
        o = out[i]
        assert abs(o[0] - x) < 1e-6 and abs(o[1] - y) < 1e-6 and abs(o[2] - p) < 1e-8 and abs(o[3] - t) < 1e-6, \
            ((amount, settle, by_speed, interval), i, o, (x, y, p, t))


# --- Through the operators: a stabilized line on a raster layer trails the pen and catches up ---------------------------
def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def fresh(window):
    ops.wm.read_homefile(confirmed="1")
    oanim.data.document.frame_current = 0
    assert ops.layer.new_raster() == {"FINISHED"}
    ops.draw.preset_load(name="Ink")
    layer = oanim.data.layers.active
    ps = layer.raster_info["pixel_size"]
    wm.set_draw(line_width=6.0 * ps, line_color=(0.0, 0.0, 0.0, 1.0))
    for k, v in {"dynamics": "{}", "spacing": 0.1, "falloff": 0, "flow": 1.0, "jitter": 0.0, "taperOn": 0,
                 "fadeOn": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0, "postCorrection": 0, "sharpenCorners": 0,
                 "stabilizeWindow": window, "stabilizeSettle": 0, "stabilizeBySpeed": 0}.items():
        tool(k, v)
    return layer, ps


def corner_path(hold=0.0):
    """Raster pixels and seconds: right 150 px, (held still `hold` seconds), then down 150 px, at 200 samples a
    second; a hold every 16 ms while held, as each frame's wait is."""
    rows, t = [], 0.0
    for i in range(76):
        rows.append((float(2 * i), 0.0, t))
        t += 0.005
    end = t + hold
    while t < end:
        rows.append(("hold", t))
        t += 0.016
    for i in range(1, 76):
        rows.append((150.0, float(2 * i), t))
        t += 0.005
    return rows


def paint(window, rows, live):
    layer, ps = fresh(window)
    text = ";".join("hold,%r" % r[1] if r[0] == "hold" else "%r,%r,1.0,%r" % (r[0] * ps, r[1] * ps, r[2]) for r in rows)
    assert ops.draw.stroke(samples=text, pixel=ps, live="1" if live else "0") == {"FINISHED"}
    stamps = _oanim.raster_traced_stamps()[0]
    assert stamps
    return [(s[0], s[1]) for s in stamps], layer, ps


rows = corner_path()
plain, _, _ = paint(0, rows, False)
smooth, layer, ps = paint(40, rows, False)
corner, end = (150.0, 0.0), (150.0, 150.0)
near = lambda stamps, at: min(dist(s, at) for s in stamps)
assert near(plain, corner) < 1.0, near(plain, corner)
# Trailing the pen, the stabilized line cuts the corner...
assert near(smooth, corner) > 5.0, near(smooth, corner)
# ...and once the pen lifts it catches up, ending where the pen left.
assert dist(smooth[-1], end) < 1.0 and dist(plain[-1], end) < 1.0, (smooth[-1], plain[-1])
# Painted as it is drawn, the same line (what was painted never moves).
live, live_layer, _ = paint(40, rows, True)
assert len(live) == len(smooth) and max(dist(a, b) for a, b in zip(live, smooth)) < 1e-3
# A pen held still at the corner: the line creeps up to it while it waits, so the corner is kept.
held, _, _ = paint(40, corner_path(hold=1.0), False)
assert near(held, corner) < 1.0, near(held, corner)
assert dist(held[-1], end) < 1.0

print("traced stabilizer: ok")
