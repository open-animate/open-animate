"""The Stroke Pen's engine (data/ink_stroke): stabilization and pressure, on strokes made up here. It gathers the pen's
samples for every draw mode; a line's own stabilizer, tapers and stamps are the Traced engine's.

The Draw tool using it (the preview at real width, the line creeping up to a pen held still) needs the window: checked
live on a private copy.

Run with:  OpenAnimate --background --python tests/test_ink_stroke.py
"""

import math
import random

import oanim

wm = oanim.wm
random.seed(7)
RATE = 200.0


def sample(path, seconds, pressure=lambda u: 0.6, tilt=(0.0, 0.0)):
    """A pen following path(u) for u 0-1 over `seconds`, at the tablet's rate."""
    count = int(seconds * RATE) + 1
    out = []
    for i in range(count):
        u = i / (count - 1)
        x, y = path(u)
        out.append((x, y, pressure(u), tilt[0], tilt[1], i / RATE))
    return out


def worst_off(points, places):
    """How far the furthest point of `points` is from the line through `places`."""

    def off(p, a, b):
        dx, dy = b[0] - a[0], b[1] - a[1]
        t = max(0.0, min(1.0, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / max(dx * dx + dy * dy, 1e-12)))
        return math.hypot(p[0] - a[0] - dx * t, p[1] - a[1] - dy * t)

    return max(min(off(p, a, b) for a, b in zip(places, places[1:])) for p in points[::4])


plain = lambda u: (100.0 + 400.0 * u, 100.0)
full = lambda u: 1.0

# --- Stabilization: the line trails the pen by the amount squared, in seconds -------------------------------------
straight = sample(lambda u: (400.0 * u, 0.0), 1.0)
for amount in (0.15, 0.3, 0.5):
    line = wm.ink_stroke(straight, stabilization=amount)
    behind = (400.0 - line["live"][-1][0]) / 400.0
    assert abs(behind - amount * amount) < 0.012, (amount, behind)
# 0%: the pen's samples, as they came, the line at the pen.
line = wm.ink_stroke(straight, stabilization=0.0)
assert len(line["points"]) == len(straight) and line["tail"] == [], (len(line["points"]), len(straight))
assert all(math.dist(p[:2], s[:2]) < 1e-4 for p, s in zip(line["points"], straight))
# One point a sample (a straight line needs nothing between them), not one each step the stabilizer takes.
line = wm.ink_stroke(straight, stabilization=0.5)
assert len(straight) - 20 < len(line["live"]) <= len(straight), (len(line["live"]), len(straight))
# A mouse's few samples a second still give a smooth line: curved places between them, not a polygon.
mouse = [(100.0 + 60.0 * math.cos(a * 0.3), 300.0 + 60.0 * math.sin(a * 0.3), 1.0, 0.0, 0.0, a / 60.0) for a in range(20)]
line = wm.ink_stroke(mouse, line_width=4.0, stabilization=0.2, holds=[20 / 60.0 + 0.01 * i for i in range(40)])
assert len(line["points"]) > 2 * len(mouse), len(line["points"])

# A slow line with a hand's wobble of 2 pixels, each way, comes out with a fraction of it.
slow = sample(lambda u: (100.0 + 300.0 * u, 200.0 + 2.0 * math.sin(u * 300.0)), 3.0)
line = wm.ink_stroke(slow, line_width=4.0, stabilization=0.3)
assert max(abs(p[1] - 200.0) for p in line["points"][40:-40]) < 0.3
assert max(abs(p[1] - 200.0) for p in wm.ink_stroke(slow, stabilization=0.0)["points"]) > 1.9, "0%: as drawn"

# --- What's drawn while the pen is down is what stays, and it ends at the pen: a stabilized line runs on from where it
# got to, to where the pen is (on lifting) ---------------------------------------------------------------------------
fast = sample(lambda u: (100.0 + 800.0 * u, 300.0 + 150.0 * math.sin(u * math.pi * 2.0)), 0.3)
for amount in (0.0, 0.25, 0.6):
    line = wm.ink_stroke(fast, line_width=4.0, stabilization=amount)
    live, points = line["live"], line["points"]
    assert points == live + line["tail"], ("lifting changes nothing", amount)
    assert math.dist(points[0][:2], fast[0][:2]) < 1e-3, ("starts at the pen", amount)
    gap = math.dist(points[-1][:2], fast[-1][:2])
    assert gap < 0.05, ("ends where the pen lifted", amount, gap)
    if amount == 0.0:
        continue
    run = points[len(live) - 1 :]
    assert math.dist(live[-1][:2], fast[-1][:2]) > 20.0, ("the line was behind", amount)
    # It carries on the way the line was going, without a corner, slowing into the pen's place.
    steps = [(b[0] - a[0], b[1] - a[1]) for a, b in zip(run, run[1:]) if math.dist(a[:2], b[:2]) > 0.5]
    turns = [abs(math.atan2(u[0] * v[1] - u[1] * v[0], u[0] * v[0] + u[1] * v[1])) for u, v in zip(steps, steps[1:])]
    assert max(turns) < math.radians(25.0), ("no corner on the way", amount, math.degrees(max(turns)))
    # Its moments spread over the way there, never past the pen's last, so a taper by time narrows along it.
    times = line["times"][len(live) - 1 :]
    assert all(b >= a for a, b in zip(times, times[1:])), ("times only go on", amount)
    assert times[0] + 0.01 < times[-1] <= fast[-1][5] + 1e-6, ("ends by the pen's moment", amount, times[0], times[-1])
    halfway = next(t for p, t in zip(run, times) if math.dist(p[:2], fast[-1][:2]) < 0.5 * math.dist(run[0][:2], fast[-1][:2]))
    assert times[0] + 0.2 * (times[-1] - times[0]) < halfway < times[-1] - 0.2 * (times[-1] - times[0]), (amount, halfway)
# A tap stays a dot; a mouse's line (no pressure) runs on too.
assert len(wm.ink_stroke([(50.0, 50.0, 0.5, 0.0, 0.0, 0.0)], stabilization=0.4)["points"]) == 1
mouse_fast = [(x, y, 1.0, tx, ty, t) for (x, y, _, tx, ty, t) in fast]
assert math.dist(wm.ink_stroke(mouse_fast, stabilization=0.4)["points"][-1][:2], fast[-1][:2]) < 0.05
# A fast curve (3000 pixels a second) at a little stabilization is rounded only a little: its lag is in time.
line = wm.ink_stroke(fast, line_width=4.0, stabilization=0.1)
assert worst_off([s[:2] for s in fast][5:-30], [p[:2] for p in line["points"]]) < 4.0

# --- Held still: the line creeps up to the pen ----------------------------------------------------------------------
quiet = [1.0 + 0.008 * i for i in range(1, 80)]
line = wm.ink_stroke(straight, stabilization=0.3, holds=quiet)
assert line["held"] > 20 and 400.0 - line["live"][-1][0] < 0.5, (line["held"], line["live"][-1])
# Not while samples keep coming at their usual pace: a hold only counts once the pen has been quiet a while.
line = wm.ink_stroke(straight, stabilization=0.3, holds=[1.002, 1.004])
assert line["held"] == 0, line["held"]
assert wm.ink_stroke(straight, stabilization=0.0, holds=quiet)["held"] == 0, "0%: already there"

# --- Pressure ------------------------------------------------------------------------------------------------------
# A follower along the line: jitter in a steady pressure is filtered out; a press still comes through; the first
# point has the pressure the pen came down with.
level = lambda u: 0.5 + 0.08 * math.sin(u * 900.0)
smooth = wm.ink_stroke(sample(plain, 2.0, level), stabilization=0.0, min_size=0.0)
spread = max(p[2] for p in smooth["points"][40:]) - min(p[2] for p in smooth["points"][40:])
assert spread < 0.02, spread
pressed = wm.ink_stroke(sample(plain, 1.0, lambda u: 0.2 if u < 0.5 else 0.9), stabilization=0.0, min_size=0.0)
assert pressed["points"][-1][2] > 0.85, "a real press isn't held back"
assert abs(pressed["points"][0][2] - 0.2) < 1e-3, pressed["points"][0]
# No corner where it changes (a jump of 0.7 here): the follower carries a rate, so the width eases into a press.
widths = [p[2] for p in pressed["points"]]
steps = [b - a for a, b in zip(widths, widths[1:])]
assert max(abs(b - a) for a, b in zip(steps, steps[1:])) < 0.1, max(abs(b - a) for a, b in zip(steps, steps[1:]))
# Pressure goes through the stabilizer with its place, so a press lands where it was made.
lagged = wm.ink_stroke(sample(plain, 1.0, lambda u: 0.2 if u < 0.5 else 0.9), stabilization=0.4, min_size=0.0)
rise = next(p[0] for p in lagged["points"] if p[2] > 0.55)
assert abs(rise - next(p[0] for p in pressed["points"] if p[2] > 0.55)) < 12.0, rise

# Size: from min_size to the full width, and the pressure's curve.
calm = dict(stabilization=0.0)
even = sample(plain, 0.5, lambda u: 0.0)
assert abs(wm.ink_stroke(even, min_size=0.25, **calm)["points"][10][2] - 0.25) < 1e-3
assert abs(wm.ink_stroke(sample(plain, 0.5, lambda u: 1.0), **calm)["points"][10][2] - 1.0) < 1e-3
half = sample(plain, 0.5, lambda u: 0.5)
assert abs(wm.ink_stroke(half, min_size=0.0, **calm)["points"][10][2] - 0.5) < 0.01
soft = wm.ink_stroke(half, min_size=0.0, pressure_curve=(0.0, 0.8, 0.2, 1.0), **calm)["points"][10][2]
assert soft > 0.8, soft
hard = wm.ink_stroke(half, min_size=0.0, pressure_curve=(0.8, 0.0, 1.0, 0.2), **calm)["points"][10][2]
assert hard < 0.2, hard
assert abs(wm.ink_stroke(half, use_pressure=False, **calm)["points"][10][2] - 1.0) < 1e-3

# Speed and tilt.
quick = wm.ink_stroke(sample(plain, 0.05, lambda u: 1.0), speed_width=1.0, min_size=0.1, **calm)
assert quick["points"][-1][2] < 0.2, quick["points"][-1]
upright = wm.ink_stroke(sample(plain, 0.5, lambda u: 1.0), tilt_width=1.0, min_size=0.2, **calm)
leaning = wm.ink_stroke(sample(plain, 0.5, lambda u: 1.0, tilt=(60.0, 0.0)), tilt_width=1.0, min_size=0.2, **calm)
assert abs(upright["points"][10][2] - 0.2) < 1e-3 and abs(leaning["points"][10][2] - 1.0) < 1e-3

# Zoomed out, a pen (pressure under 1) gets a little more smoothing than a mouse, the same hand's wobble sending the line
# further; at 100% the two are the same.
jitter = random.Random(3)
noise = [jitter.gauss(0.0, 1.0) for _ in range(201)]


def wobbled(pressure, out):
    return [(out * x, out * (y + noise[i]), pressure, a, b, t)
            for i, (x, y, _, a, b, t) in enumerate(sample(plain, 1.0))]


def roughness(line):
    ps = line["points"]
    return math.sqrt(sum((ps[i - 1][1] - 2 * ps[i][1] + ps[i + 1][1]) ** 2 for i in range(1, len(ps) - 1)) / len(ps))


calm_pen = dict(stabilization=0.05, use_pressure=False)
pen_out = roughness(wm.ink_stroke(wobbled(0.6, 2.0), pixel=2.0, line_width=8.0, **calm_pen))
mouse_out = roughness(wm.ink_stroke(wobbled(1.0, 2.0), pixel=2.0, line_width=8.0, **calm_pen))
assert pen_out < 0.85 * mouse_out, ("a pen zoomed out is smoothed more", pen_out, mouse_out)
pen_in = roughness(wm.ink_stroke(wobbled(0.6, 1.0), line_width=4.0, **calm_pen))
mouse_in = roughness(wm.ink_stroke(wobbled(1.0, 1.0), line_width=4.0, **calm_pen))
assert abs(pen_in - mouse_in) < 1e-6 * mouse_in, ("at 100% alike", pen_in, mouse_in)

# --- The settings --------------------------------------------------------------------------------------------------
settings = wm.draw_settings()
assert settings["preset"] == "Ink" and settings["fidelity"] == 0.5 and abs(settings["min_size"]) < 1e-6, settings
assert abs(settings["stabilization"] - 0.25) < 1e-6 and settings["taper_start"] == 0.0, settings
wm.set_draw(stabilization=0.4, taper_end=0.5, pressure_curve=(0.1, 0.2, 0.3, 0.4))
settings = wm.draw_settings()
assert abs(settings["stabilization"] - 0.4) < 1e-6 and settings["taper_end"] == 0.5
assert settings["taper_time"] is False
wm.set_draw(taper_time=True)
assert wm.draw_settings()["taper_time"] is True
wm.set_draw(taper_time=False)
assert abs(settings["pressure_curve"][2] - 0.3) < 1e-6
wm.set_draw(stabilization=5.0)
assert wm.draw_settings()["stabilization"] == 1.0, "kept to 1 at most"
for gone in ("stabilizer", "smoothing", "pressure_smoothing", "taper_pen"):
    try:
        wm.set_draw(**{gone: 1})
    except ValueError:
        pass
    else:
        raise AssertionError(gone + " is gone")
wm.set_draw(stabilization=0.25, taper_end=0, pressure_curve=(1 / 3, 1 / 3, 2 / 3, 2 / 3))

print("ink stroke: ok")
