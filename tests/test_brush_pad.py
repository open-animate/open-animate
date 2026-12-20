"""Brush previews drawn as a pen draws them, and the Brush Settings window's scratch pad (editors/brush_pad.cc): the
made-up stroke every preview draws goes through the Stroke Pen's engine with the brush's Drawing settings, light at its
ends and pressed in the middle, so pressure, tapers and the rest show; a stroke drawn on the pad takes its place there,
drawn again as the settings change, its waits kept (a stabilized line catches up with a pen held still); reset, the
made-up one shows again.

Run with:  OpenAnimate --background --python tests/test_brush_pad.py
"""

import json
import math

import _oanim
import oanim

wm, ops = oanim.wm, oanim.ops
WIDTH, HEIGHT = 600, 92
NAN = float("nan")


def points(pad=True):
    got = _oanim.brush_pad_points(WIDTH, HEIGHT, pad)
    assert len(got) >= 2, got
    return got


PRESSED = json.dumps({"size": {"pressure": {"min": 0.0, "max": 1.0}}})
TAPERED = json.dumps({"size": {"pressure": {"min": 0.0, "max": 1.0}, "taper": {"min": 0.0, "max": 1.0}}})


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


def plain(**settings):
    """The Ink pen with nothing but what's asked for: no stabilization, no tapers, its size by pressure."""
    ops.draw.preset_load(name="Ink")
    for k, v in dict(dict(stabilizeWindow=0, stabilizeSettle=0, antiAliasPx=0.0, drawStartTaper=0.0, drawEndTaper=0.0,
                          dynamics=PRESSED), **settings).items():
        tool(k, v)


ops.wm.read_homefile(confirmed="1")
_oanim.brush_pad_reset()

# --- The made-up stroke: light at its ends, pressed in the middle, as pressure makes it ------------------------------
plain()
line = points()
widest = max(p[2] for p in line)
assert widest > 0.9, widest
assert line[0][2] < 0.35 * widest and line[-1][2] < 0.35 * widest, (line[0][2], line[-1][2], widest)
# An S across most of the preview: a frame 2 tall, so the preview runs +-WIDTH / HEIGHT across.
half = WIDTH / HEIGHT
assert line[0][0] < -0.8 * half and line[-1][0] > 0.8 * half, (line[0][0], line[-1][0])
# Without pressure, one width throughout.
plain(dynamics="{}")
assert all(abs(p[2] - 1.0) < 0.02 for p in points()), [p[2] for p in points()]
# The brush's settings show: a stabilized line cuts its corners, and still reaches the S's end, no further.
plain()
steady = points()
plain(stabilizeWindow=20)
smoothed = points()
assert smoothed != steady and smoothed[-1][0] > 0.8 * half, (len(smoothed), len(steady), smoothed[-1])
assert abs(smoothed[-1][0] - steady[-1][0]) < 0.02 * half, ("ends where the S does", smoothed[-1], steady[-1])
# The pad's own stroke none yet: it draws the made-up one too.
plain()
assert points(pad=True) == points(pad=False)

# --- A stroke drawn on the pad takes its place, drawn again as the settings change -----------------------------------
revision = _oanim.brush_pad_revision()
drawn = [(-2.0 + 0.04 * i, 0.2, 1.0, i / 100.0) for i in range(101)]
_oanim.brush_pad_set(drawn)
assert _oanim.brush_pad_revision() > revision
line = points()
assert abs(line[0][0] + 2.0) < 0.01 and abs(line[-1][0] - 2.0) < 0.01, (line[0], line[-1])
assert all(abs(p[1] - 0.2) < 1e-3 for p in line), line
# Pressed fully all along, as a mouse: full from end to end (a mouse draws hard, never eased in or out).
assert all(abs(p[2] - 1.0) < 0.02 for p in line), line
assert points(pad=False) != line, "the other previews keep the made-up stroke"
plain(drawStartTaper=0.05, dynamics=TAPERED)
tapered = points()
# A width of its own (a share of 20): narrowing steadily into its start, full in the middle.
start = [round(p[2], 3) for p in tapered[:10]]
assert start[0] < 0.1 and all(b >= a - 1e-3 for a, b in zip(start, start[1:])), start
assert abs(tapered[len(tapered) // 2][2] - 1.0) < 0.02, tapered[len(tapered) // 2]
assert min(p[2] for p in tapered[2:5]) < 0.9 * min(p[2] for p in line[2:5]), "tapered further in than the press eases"
# Drawn as the pen lifted where the samples end: its end tapers too.
plain(drawEndTaper=0.05, dynamics=TAPERED)
ending = points()
assert ending[-4][2] < 0.8 * line[-4][2], ("tapered further in than the press eases", ending[-4], line[-4])
# Another stroke takes the first one's place.
_oanim.brush_pad_set([(0.0, -0.5 + 0.01 * i, 0.5, i / 100.0) for i in range(101)])
line = points()
assert all(abs(p[0]) < 1e-3 for p in line) and abs(line[-1][1] - 0.5) < 0.01, (line[0], line[-1])

# --- Its waits are kept: lifted at once or after a wait, a stabilized line runs on to where the pen left --------------
plain(stabilizeWindow=20)
quick = [(-2.0 + 0.08 * i, 0.0, 1.0, i / 200.0) for i in range(51)]
_oanim.brush_pad_set(quick)
lifted = points()[-1]
_oanim.brush_pad_set(quick + [(NAN, NAN, 0.0, 0.25 + 0.016 * k) for k in range(1, 60)])
waited = points()[-1]
assert abs(lifted[0] - 2.0) < 0.01 and abs(waited[0] - 2.0) < 0.01, ("both end at the pen", lifted, waited)
assert all(math.isnan(s[0]) for s in _oanim.brush_pad_samples()[51:]), "kept as waits"

# --- Its grain as big next to the line as in a drawing ----------------------------------------------------------------
# The pad draws the line a set width, whatever the brush's; its grain (a share of the frame's height) goes with it.
plain()
for setting, value in (("grain", "1"), ("grainName", "Charcoal"), ("grainScale", "0.1")):
    assert ops.brush.setting_set(setting=setting, value=value, target="TOOL") == {"FINISHED"}, setting
for size in (0.01, 0.04):
    assert ops.brush.setting_set(setting="drawSize", value=str(size), target="TOOL") == {"FINISHED"}
    width, scale = _oanim.brush_pad_line(WIDTH, HEIGHT)
    assert abs(scale * 2.0 / width - 0.1 * 2.0 / size) < 1e-3 * (0.2 / size), (size, width, scale)
# Following the line's size, the grain goes with the line already: its Scale as it is.
assert ops.brush.setting_set(setting="grainFollowSize", value="1", target="TOOL") == {"FINISHED"}
assert abs(_oanim.brush_pad_line(WIDTH, HEIGHT)[1] - 0.1) < 1e-6

# --- Reset: the made-up stroke again ---------------------------------------------------------------------------------
_oanim.brush_pad_reset()
assert _oanim.brush_pad_samples() == []
plain()
assert points(pad=True) == points(pad=False)

print("brush pad: ok")
