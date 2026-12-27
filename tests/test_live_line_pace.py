"""A line being drawn keeps up with the pen: each frame of the window is a sixtieth of a second, and a frame that takes
longer shows the line growing in jumps, choppy next to the pen.

What once made a long line choppy, checked here without a window:
- The Draw shelf drew every one of its tiles' pictures every frame, even the ones scrolled out of sight (a library of
  a hundred and more brushes cost half a frame). Only the rows in view are drawn now (shelf_tiles_seen in
  src/editors/draw_shelf.cc).
- The line still being drawn, a Traced line restamped each frame, kept its stamps in a mesh made for drawing again
  (SceneRenderer::set_stream_stamps). That one needs the GPU, which background runs don't have: it was timed in the
  window (oanim.wm.profile), as was the shelf.
- The viewport read its canvas back for the overlays' colours every 0.15 s while it changed, so a line being drawn
  hitched two frames in every nine. Now it is read once the canvas holds still (canvas_read_due in
  src/editors/overlay_contrast.cc).

Here a recorded spiral (tests/data/live/spiral.json: drawn with a pen at 133 samples a second, each null row a frame's
wait) is drawn again a frame at a time, as the window draws it, and every frame's CPU work on the line stays well
inside a frame.

Run with:  OpenAnimate --background --python tests/test_live_line_pace.py
"""

import json
import os
import time

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
seen = _oanim.draw_shelf_tiles_seen

# The shelf's tiles a frame draws: the rows in view, and none of the rest.
assert seen(171, 34, 80.0, 0.0, 70.0) == (0, 34), seen(171, 34, 80.0, 0.0, 70.0)
assert seen(171, 34, 80.0, 0.0, 170.0) == (0, 102)
assert seen(171, 34, 80.0, 100.0, 70.0) == (34, 102)  # rows 1 and 2 show
assert seen(171, 34, 80.0, 330.0, 70.0) == (136, 171)  # the last row, short
assert seen(171, 34, 80.0, 0.0, 10000.0) == (0, 171)
assert seen(5, 34, 80.0, 0.0, 70.0) == (0, 5)
assert seen(0, 34, 80.0, 0.0, 70.0) == (0, 0)
assert seen(171, 0, 80.0, 0.0, 70.0) == (0, 0)
assert seen(171, 34, 80.0, 0.0, 0.0) == (0, 0)  # a shelf folded shut draws nothing
assert seen(171, 34, 80.0, -50.0, 70.0) == (0, 34)  # scrolled past the top (a bounce) still draws the first row


# A line being drawn changes nothing in the document until the pen lifts: its frames give no layer a new revision, so
# the view keeps its picture and lays the line over it, rather than drawing the whole scene again each frame.
unknown = _oanim.ui_changes_unknown
assert not unknown(item_active=True, mouse_down=True, modal_running=False, precise=False, navigating=False, stroke=True)
# Anything else with the mouse down may change anything, as before.
assert unknown(item_active=True, mouse_down=True, modal_running=False, precise=False, navigating=False, stroke=False)
assert unknown(item_active=False, mouse_down=True, modal_running=False, precise=False, navigating=False, stroke=False)
assert not unknown(item_active=False, mouse_down=True, modal_running=True, precise=True, navigating=False,
                   stroke=False)
assert not unknown(item_active=False, mouse_down=True, modal_running=False, precise=False, navigating=True,
                   stroke=False)
assert unknown(item_active=False, mouse_down=False, modal_running=True, precise=False, navigating=False, stroke=True)

# The canvas read back for the overlays' colours (a picture the size of the view copied and looked over, two frames'
# hitch): never while a line is drawn, however long; once it holds still, read.
due = _oanim.canvas_read_due
FRAME = 1.0 / 60.0
read_at, reads = -10.0, []
for k in range(180):  # three seconds of a line growing every frame, pen down
    now = 5.0 + k * FRAME
    if due(now, now, read_at, True):
        read_at = now
        reads.append(k)
assert reads == [], reads
# The scene under the line holds still while it is drawn (the line is laid over it), so the canvas settles a moment
# into every stroke: still never read with the pen down.
for k in range(180):
    now = 5.0 + k * FRAME
    if due(now, 5.0 - FRAME, read_at, True):
        read_at = now
        reads.append(k)
assert reads == [], reads
lifted = 5.0 + 180 * FRAME
changed = lifted - FRAME
for k in range(30):  # the pen up, the line left as it is (a picture is read once)
    now = lifted + k * FRAME
    if due(now, changed, read_at, False):
        read_at = now
        reads.append(k)
        break
assert len(reads) == 1 and reads[0] * FRAME <= 0.2, reads
# Read last just before the pen lifted, it waits for the line to hold still.
read_at = lifted - 0.5
reads = [k for k in range(30) if due(lifted + k * FRAME, changed, read_at, False)]
assert reads and abs(reads[0] * FRAME - (0.15 - FRAME)) < FRAME, reads
# Something changing on its own with nothing pressed (a clip playing in the view) is still read now and then, a
# second apart.
read_at, reads = -10.0, []
for k in range(180):
    now = 5.0 + k * FRAME
    if due(now, now, read_at, False):
        read_at = now
        reads.append(k)
assert len(reads) == 3 and all(b - a >= 59 for a, b in zip(reads, reads[1:])), reads


def tool(setting, value):
    assert ops.brush.setting_set(setting=setting, value=str(value), target="TOOL") == {"FINISHED"}, (setting, value)


with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "live", "spiral.json")) as f:
    recorded = json.load(f)
pixel = recorded["pixel"]

ops.wm.read_homefile(confirmed="1")
doc = oanim.data.document
doc.frame_current = 0
# A document pixel the size of the screen's, so the line is stamped as finely as the window stamps it zoomed in.
doc.height = round(2.0 / pixel)
doc.width = round(doc.height * 16 / 9)
ops.layer.new()
ops.draw.preset_load(name="Ink")
tool("stabilizeWindow", 0)
wm.set_draw(line_width=2.0 * recorded["half_width"], line_color=(0.0, 0.0, 0.0, 1.0))
# A pen brush stamped by the Traced engine, its size by pressure.
for k, v in {"spacing": 0.08, "falloff": 0, "antiAliasPx": 2.5, "flow": 1.0, "jitter": 0.0, "roundness": 1.0,
             "rendering": 2, "blend": 0, "drawStartTaper": 0.0, "drawEndTaper": 0.0, "stabilizeWindow": 0,
             "stabilizeSettle": 0, "stabilizeBySpeed": 0, "sharpenCorners": 0, "postCorrection": 0}.items():
    tool(k, v)

samples, frames = [], []
for row in recorded["samples"]:
    if row[0] is None:
        if samples and (not frames or frames[-1] != len(samples)):
            frames.append(len(samples))
        continue
    x, y, p, _tx, _ty, t = row
    samples.append((x, y, p, t))
if frames[-1] != len(samples):
    frames.append(len(samples))
assert len(samples) > 140 and len(frames) > 40, (len(samples), len(frames))


def grown_matches(what, carried=False):
    """The line laid on from the frame before's stamps, as the window lays it, is the line laid whole, every frame
    (carried: laid on its setup line and carried onto the one shown, as the window's are)."""
    grown_counts, whole_counts = {}, {}

    def counted(into, **grow):
        before = _oanim.traced_line_counts()
        dabs = _oanim.draw_live_dabs(samples, pixel, upto, carried=carried, **grow)
        after = _oanim.traced_line_counts()
        for k in after:
            into[k] = into.get(k, 0) + after[k] - before[k]
        return dabs

    for upto in frames:
        grown = counted(grown_counts, grow=True)
        whole = counted(whole_counts)
        assert grown == whole, (what, upto, len(grown or []), len(whole or []),
                                next((i for i, (a, b) in enumerate(zip(grown, whole)) if a != b), None))
    return grown_counts, whole_counts


# Laid on, not laid whole: most frames start where the line was the frame before, and lay only its last few pieces,
# where laid whole a frame lays every one.
grown_counts, whole_counts = grown_matches("plain")
assert grown_counts["resumed"] > len(frames) * 0.8, grown_counts
assert whole_counts["laid"] == len(frames) and whole_counts["resumed"] == 0, whole_counts
assert grown_counts["pieces"] * 5 < whole_counts["pieces"], (grown_counts, whole_counts)
# Carried, the same lines laid whole are the ones just laid (kept); laid on, the same few pieces a frame.
carried_counts, whole_carried = grown_matches("carried", carried=True)
assert whole_carried["kept"] == len(frames), whole_carried
assert carried_counts["resumed"] > len(frames) * 0.8, carried_counts
assert carried_counts["pieces"] * 5 < whole_counts["pieces"], (carried_counts, whole_counts)
# What a stamp carries from the ones before it, each kept where the line starts again: its random numbers (jitter,
# scattered stamps), the turn by the line's direction (the first stamp made but not laid), a picture laid as a ribbon of slices (and the tapers, at the end). An end taper by its share of the whole
# line reaches back from the end: laid whole each frame, still the same.
for what, changes in [("jitter", {"jitter": 0.5}), ("direction", {"align": 1}),
                      ("scatter", {"scatter": 2.0, "scatterBoth": 1, "count": 6, "spacing": 0.5})]:
    for k, v in changes.items():
        tool(k, v)
    grown_matches(what)
    for k, v in {"jitter": 0.0, "align": 0, "scatter": 0.0, "count": 1, "spacing": 0.08}.items():
        tool(k, v)


def frame_ms(upto):
    """The quickest of three goes at a frame's line (the others share the machine with other tests), laid on from the
    frame before's as the window lays it."""
    best = None
    for _ in range(3):
        _oanim.draw_live_dabs(samples, pixel, max(upto - 3, 1), grow=True)
        start = time.perf_counter()
        dabs = _oanim.draw_live_dabs(samples, pixel, upto, grow=True)
        took = (time.perf_counter() - start) * 1000.0
        best = took if best is None else min(best, took)
    return best, dabs


times = []
for upto in frames:
    took, dabs = frame_ms(upto)
    assert dabs, upto
    times.append(took)
last_dabs = len(dabs)
# The whole spiral as the window stamps it: thousands of stamps, a long line by the pen's standards.
assert last_dabs > 2000, last_dabs

slowest = max(times)
print("live line: %d frames, %d stamps at the end, slowest frame %.2f ms, last %.2f ms" %
      (len(frames), last_dabs, slowest, times[-1]))
# A frame is 16.7 ms, and the window has the rest of itself to draw in it too.
BUDGET_MS = 8.0
assert slowest < BUDGET_MS, (slowest, times)

# A start taper by length, sizing the stamps through the brush's dynamics, or by its share of the line (longer each
# frame: laid again from the start). Last, as the brush's dynamics stay changed.
plain_line = _oanim.draw_live_dabs(samples, pixel, frames[-1])
TAPERED = json.dumps({"size": {"pressure": {"min": 0.0, "max": 1.0}, "taper": {"min": 0.0, "max": 1.0}}})
for what, changes in [("taper", {"drawStartTaper": 0.4, "dynamics": TAPERED}),
                      ("share", {"drawStartTaper": 0.0, "taperKind": 2, "taperStartShare": 0.3})]:
    for k, v in changes.items():
        tool(k, v)
    grown_matches(what)
tapered = _oanim.draw_live_dabs(samples, pixel, frames[-1])
assert sum(1 for a, b in zip(plain_line, tapered) if a[3] > b[3] * 1.1) > 100, "the taper sizes the stamps"

print("live line pace: ok")
