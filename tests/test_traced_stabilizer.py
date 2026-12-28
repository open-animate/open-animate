"""The Traced engine's stabilizer (data/traced_stabilizer.cc): a moving average over the pen's newest samples, the
line's points the middles between successive averages. These check what it does: the points' shape unsmoothed, lag
growing steadily with Stabilization, the line starting on the touch-down point with a share of the pen's pressure and
running on toward the lift point, ending at its last average's pressure, Settle's start and its pressure, nothing
already output ever changing, Speed Scaling's two modes,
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


def start_length(amount, settle):
    """The samples the touch-down's average holds, a whole number: the ones before the pen came down at no pressure."""
    return min(max(2, min(settle // 2, 15, amount // 2)), max(amount, 1))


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

# --- The start is the touch-down point; the end where the run-on stops -------------------------------------------------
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
        assert out[0][:2] == samples[0][:2] and out[0][3] == samples[0][3], ("starts on the touch-down point", what)
        # Its pressure is shared with the samples before the pen came down, which had none. (Slow Straight More under 40
        # starts with the touch-down alone.)
        held = 1 if by_speed == 2 and amount < 40 else start_length(amount, settle)
        assert abs(out[0][2] - samples[0][2] / held) < 1e-12, ("the touch-down's share", what, out[0][2], held)
        # The run-on goes toward the lift point: it ends nearer it than the line was at the lift.
        at_lift = got["outputs"][-1]
        assert dist(out[-1], samples[-1]) <= dist(at_lift, samples[-1]) + 1e-9, ("toward the lift point", what)
        # A pen's line eases off to its end (one of a few samples may still be gaining its pressure there).
        assert name == "short" or out[-1][2] <= out[-2][2] + 1e-9, ("eases off to its end", what, out[-2:])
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
        assert dist(out[-1], samples[-1]) < 1e-9 and out[-1][2] < 0.05, (name, amount, out[-1], samples[-1])
# A large one stops a few copies past its length at the lift, once its steps are short: a long run-on is cut short of
# the lift point rather than creeping into it.
long_lag = line(2000.0, count=80)
got = stabilize(long_lag, window=100)
run = got["outputs"][len(long_lag) - 1:]
copies = len(run) - 1
assert dist(run[-1], long_lag[-1]) > 20.0, dist(run[-1], long_lag[-1])
assert copies <= int(got["windows"][-1]) + 3, (copies, got["windows"][-1])
# Cut short, the line keeps its pressure to its end: the last average's own (a mouse's the same all along).
assert abs(run[-1][2] - averages(got["outputs"][:-1])[-1][2]) < 1e-9 and run[-1][2] > 0.2, [o[2] for o in run[-3:]]
mouse = stabilize(long_lag, window=100, pen=False)["outputs"]
assert all(o[2] == 1.0 for o in mouse[-3:]), mouse[-3:]
# A light pen's run-on whose pressure runs out between two averages (at Settle 0, where it crosses 0) ends there, at none.
light = stabilize(line(400.0, count=80, pressure=0.1), window=30)["outputs"]
kept = averages(light[:-2])[-1]
assert light[-1][2] < 1e-9 and abs(light[-2][2] - 0.5 * kept[2]) < 1e-9, (light[-3:], kept)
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
# The run-on stops at the first step under 2 - Settle / 10 pixels (half a one at the least) once it has gone on for
# floor(n) + 2 - Settle copies, n the average's length at the lift: a low Settle runs on nearly to the lift. Where Settle
# holds the pressure up, a step under 15 pixels for each unit the pressure fell in it stops it too.
slowing, x = [], 0.0
for i in range(60):
    x += 6.1 if i < 48 else 6.1 * (60 - i) / 12.0
    slowing.append((x, 0.0, 1.0, 8.0 * i))
for settle in (4, 10, 25, 30, 50):
    out = stabilize(slowing, window=15, settle=settle)["outputs"]
    places = averages(out[:-1])[len(slowing) - 1:]
    steps = [dist(a, b) for a, b in zip(places, places[1:])]
    falls = [a[2] - b[2] for a, b in zip(places[:-2], places[1:-1])]
    assert all(f <= 1.0 / settle + 1e-9 for f in falls), (settle, falls)
    least, past = max(2.0 - settle / 10.0, 0.5, 15.0 / settle if 1.0 / settle < 1.0 / 15.0 else 0.0), 15 + 2 - settle
    ends = [i for i, s in enumerate(steps) if i + 1 >= past and s < least]
    assert ends == [len(steps) - 1], (settle, least, past, steps)
low, ten = (stabilize(slowing, window=15, settle=settle)["outputs"] for settle in (4, 10))
assert dist(low[-1], slowing[-1]) < 0.05 < dist(ten[-1], slowing[-1]), (low[-1], ten[-1], slowing[-1])
# Where Settle can't hold a light pen's pressure up (it is already under 1 / Settle), the line ends where the pressure
# crosses 0, as at Settle 0.
for settle in (25, 100):
    light = stabilize(line(400.0, count=80, pressure=0.02), window=30, settle=settle)["outputs"]
    kept = averages(light[:-2])[-1]
    assert light[-1][2] < 1e-9 and abs(light[-2][2] - 0.5 * kept[2]) < 1e-9, (settle, light[-3:], kept)
    assert 0.0 < light[-1][0] - kept[0] < dist(light[-3], light[-2]), (settle, light[-3:], kept)

# Settle: higher, the line starts with more smoothing (so its start trails the pen further), up to a set most.
start = line(500.0, count=60)
early = [lag_ms(start[:11], stabilize(start, window=50, settle=settle, lifted=False)["outputs"][:11], 500.0)
         for settle in (0, 10, 20, 30, 100)]
assert early[0] < early[1] < early[2] < early[3], early
assert abs(early[3] - early[4]) < 1e-9, ("no more past the most", early)
# How many samples the touch-down's average holds, as measured: read back from its pressure, a share of the pen's.
for amount, settle, held in ((15, 0, 2), (30, 0, 2), (14, 30, 7), (8, 50, 4), (30, 40, 15), (40, 10, 5), (40, 30, 15),
                             (60, 100, 15)):
    got = stabilize(line(500.0, count=60, pressure=0.7), window=amount, settle=settle, lifted=False)
    assert abs(got["outputs"][0][2] - 0.7 / held) < 1e-12 and start_length(amount, settle) == held, (amount, settle)
    assert abs(got["windows"][0] - (held + 0.5)) < 1e-9, (amount, settle, got["windows"][:3])
# A pen resting where it came down presses the line's start harder and harder, until it is all the pen's.
resting = [(0.0, 0.0, 0.7, 5.0 * i) for i in range(12)]
shares = [stabilize(resting[:n], window=15, lifted=False)["outputs"] for n in range(1, 13)]
assert all(len(s) == 1 for s in shares), shares
shares = [s[0][2] for s in shares]
assert all(b >= a - 1e-9 for a, b in zip(shares, shares[1:])) and abs(shares[0] - 0.35) < 1e-12, shares
assert abs(shares[-1] - 0.7) < 1e-12, shares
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
# Slow Straight More: under Stabilization 40 a slow pen is smoothed over a length of its own, whatever the amount (26.5
# less 4.8 times its step squared, in samples and pixels), growing in a quarter sample a sample; from 40 it is Off's.
def even(step, count):
    return [(step * i, 0.0, 1.0, 5.0 * i) for i in range(count)]


for amount in (6, 15):
    for step in (0.5, 1.0, 1.5):
        got = stabilize(even(step, 200), window=amount, by_speed=2, lifted=False)["windows"]
        assert abs(got[-1] - max(26.5 - 4.8 * step * step, amount)) < 1e-6, (amount, step, got[-1])
        assert abs((got[12] - got[8]) - 1.0) < 1e-9 and got[2] == 1.0, (amount, step, got[:13])
    # A pen past two and a bit pixels a sample gets the amount alone.
    quick = stabilize(even(3.0, 200), window=amount, by_speed=2, lifted=False)["windows"]
    assert quick[-1] == float(amount) and max(quick) == float(amount), (amount, max(quick))
# It goes by the step, not by the time: the same places reported half as often in time smooth alike.
late = [(x, y, p, 2.0 * ms) for x, y, p, ms in even(1.5, 200)]
assert stabilize(late, window=6, by_speed=2, lifted=False)["windows"] == \
    stabilize(even(1.5, 200), window=6, by_speed=2, lifted=False)["windows"]
# Speeding up, the length falls again, half as fast as it grows.
both = even(0.8, 150)
both += [(both[-1][0] + 4.0 * i, 0.0, 1.0, both[-1][3] + 5.0 * i) for i in range(1, 200)]
got = stabilize(both, window=6, by_speed=2, lifted=False)["windows"]
assert got[149] > 23.0 and got[-1] == 6.0, (got[149], got[-1])
assert abs((got[190] - got[198]) - 1.0) < 1e-9, (got[190], got[198])
for amount in (40, 80):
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
        # (Until the pen lifts, a line's start as light as one that goes on.)
        share = 0.6 / (start_length(amount, 0) if pen and amount else 1)
        assert dist(tap["outputs"][0], (5.0, 7.0)) == 0.0 and abs(tap["outputs"][0][2] - share) < 1e-12, tap
        assert len(tap["outputs"]) == 1 and tap["tail"] == [], tap
        assert stabilize([(5.0, 7.0, 0.6, 0.0)], window=amount, pen=pen)["outputs"] == [(5.0, 7.0, 0.6, 0.0)]

# --- Pressure ---------------------------------------------------------------------------------------------------------
ramp = [(4.0 * i, 0.0, min(1.0, 0.05 + 0.03 * i, 0.05 + 0.03 * (99 - i)), 5.0 * i) for i in range(100)]
in_step = max(abs(b[2] - a[2]) for a, b in zip(ramp, ramp[1:]))
for amount in (10, 50, 100):
    for settle in (0, 100):
        for by_speed in (0, 1, 2):
            got = stabilize(ramp, window=amount, settle=settle, by_speed=by_speed, lifted=False)["outputs"]
            out = stabilize(ramp, window=amount, settle=settle, by_speed=by_speed)["outputs"]
            # While drawing, no step bigger than the pen's own...
            steps = [abs(b[2] - a[2]) for a, b in zip(got, got[1:])]
            assert max(steps) <= in_step + 1e-6, (amount, settle, by_speed, max(steps), in_step)
            # ...and after the lift a pen's pressure runs out along the run-on, never rising.
            run = [o[2] for o in out[len(got) - 1:]]
            assert all(b <= a + 1e-9 for a, b in zip(run, run[1:])) and (settle or run[-1] < 0.2), \
                (amount, settle, run[:5], run[-1])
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
            assert out[0][:2] == samples[0][:2], (number, amount, by_speed)
            # The line never strays outside where the pen went.
            xs, ys = [s[0] for s in samples], [s[1] for s in samples]
            assert all(min(xs) - 1e-6 <= o[0] <= max(xs) + 1e-6 and min(ys) - 1e-6 <= o[1] <= max(ys) + 1e-6 for o in out)
            most = 26.5 if by_speed == 2 and amount < 40 else amount
            assert all(1.0 <= w <= most for w in got["windows"])

# --- A regression guard: a few outputs of this version's own -------------------------------------------------------------
guard_in = jittered(circle(40.0, 700.0, count=120), seed=7)
guard_in = [(x, y, 0.3 + 0.5 * i / 119.0, t) for i, (x, y, p, t) in enumerate(guard_in)]
SNAPSHOT = {
    # (window, settle, by_speed, interval): [(output index, x, y, pressure, ms)]
    (12, 0, 0, 0.0): [(1, 39.894417495, 0.802946570, 0.195840336, 5.0),
                      (5, 38.600639597, 9.869447593, 0.312021475, 25.0),
                      (20, 10.476745864, 37.220539875, 0.362198373, 100.0),
                      (66, 19.637353709, -32.778021800, 0.552100840, 330.0),
                      (124, -27.061006364, -28.165536353, 0.458088235, 620.0),
                      (131, -22.000031261, -32.993000210, 0.000000000, 655.0)],
    (30, 40, 1, 0.0): [(1, 39.918587782, 0.258190279, 0.029490377, 5.0),
                       (5, 39.591107258, 2.611057109, 0.098806712, 25.0),
                       (20, 25.677179417, 21.978822197, 0.284742336, 100.0),
                       (73, 10.493012070, -27.506612030, 0.543697479, 365.0),
                       (139, -25.662703313, -28.712504310, 0.259922969, 695.0),
                       (146, -22.558576383, -32.580535341, 0.097422969, 730.0)],
    (20, 100, 2, 0.0): [(1, 39.851189868, 1.777222245, 0.302100840, 5.0),
                        (5, 37.271974634, 15.075409184, 0.318487395, 25.0),
                        (20, 1.305090879, 39.663511234, 0.373750553, 100.0),
                        (76, 32.026137355, -15.769937743, 0.579663866, 380.0),
                        (131, -25.820622253, -29.090835047, 0.645084034, 655.0),
                        (138, -22.143045735, -32.897790664, 0.580084034, 690.0)],
    (25, 20, 0, 11.0): [(1, 39.839881031, 1.038130951, 0.068270004, 15.0),
                        (5, 31.892574964, 18.424608685, 0.289888088, 75.0),
                        (20, -18.922140626, -26.415739639, 0.496470969, 300.0),
                        (24, 12.793939715, -29.560818266, 0.545798319, 360.0),
                        (41, -32.490267787, -4.597381287, 0.671159664, 615.0),
                        (48, -22.330676121, -32.766305179, 0.079495798, 716.0)],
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

# --- A pen that touches down at full pressure is known for a pen only by its next samples: painted as it is drawn, its
# line starts as it does painted at once.
def pressed(live):
    layer, ps = fresh(6)
    tool("dynamics", '{"size": {"pressure": {"min": 0.0, "max": 1.0}}}')
    text = ";".join("%r,%r,%r,%r" % (x * ps, y * ps, p, i * .009) for i, (x, y, p) in enumerate(
        [(0., 27., 1.), (0., 25., .9), (-1., 21., .8), (-3., 14., .7), (-5., 6., .5), (-7., -2., .3), (-9., -10., .2)]))
    assert ops.draw.stroke(samples=text, pixel=ps, live=live) == {"FINISHED"}
    return [tuple(s[:3]) for s in _oanim.raster_traced_stamps()[0]]


at_once, live = pressed("0"), pressed("1")
assert at_once[-1][2] < 1.5 < max(s[2] for s in at_once), at_once
assert len(at_once) == len(live) and all(abs(p - q) < 1e-3 for a, b in zip(at_once, live) for p, q in zip(a, b)), (at_once[:3], live[:3])

print("traced stabilizer: ok")
