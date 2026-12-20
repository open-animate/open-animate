"""The Draw tool's last line can be drawn again exactly (oanim.wm.draw_last, InkStroke::inputs in
src/data/ink_stroke.cc): every sample the engine took and every frame's wait for the pen (hold), with the settings and
view it began with, so a line that came out wrong can be replayed and looked into.

Run with:  OpenAnimate --background --python tests/test_draw_last.py
"""

import math

import oanim

wm = oanim.wm
ops = oanim.ops


def same(a, b):
    """Samples alike (kept as 32-bit floats); a wait only by its moment."""
    def alike(p, q):
        if math.isnan(p[0]) or math.isnan(q[0]):
            return math.isnan(p[0]) and math.isnan(q[0]) and p[5] == q[5]
        return all(abs(x - y) < 1e-4 for x, y in zip(p, q))
    return len(a) == len(b) and all(alike(p, q) for p, q in zip(a, b))


# --- The engine keeps what it was given: samples as taken, each wait a sample whose x is nan --------------------------
INK = dict(stabilization=0.25, taper_end=0.1, taper_time=True, line_width=12.0)
samples = [(100.0 + 9.0 * i, 200.0 + 3.0 * math.sin(i / 4), 0.4 + 0.02 * i, 0.0, 0.0, i / 133.0) for i in range(30)]
waits = [samples[-1][5] + 0.007 * k for k in range(1, 12)]
heard = samples[:20] + [(float("nan"), 0, 0, 0, 0, samples[19][5] + 0.004)] + samples[20:]
first = wm.ink_stroke(heard, holds=waits, **INK)
inputs = first["inputs"]
assert len(inputs) == len(heard) + 1 + len(waits), len(inputs)
assert same(inputs[:len(heard)], heard), "the samples and the wait, as given"
assert all(math.isnan(s[0]) for s in inputs[len(heard):]) and inputs[-1][5] == waits[-1], "then the holds"
# Drawn again from its inputs alone (the holds among them), the same line.
again = wm.ink_stroke(inputs, **INK)
assert first["points"] == again["points"], "the same line again"
assert len(first["points"]) > 10

# --- draw_last: the Draw tool's last line, with its settings and view ------------------------------------------------
ops.wm.read_homefile(confirmed="1")
assert wm.draw_last() is None, "nothing drawn yet"
ops.layer.new()
ops.draw.preset_load(name="Ink")
wm.set_draw(stabilization=0.25, taper_time=True, taper_end=0.2)
pixel = 2.0 / oanim.data.document.height
rows = [(-0.5 + i / 40, 0.1 + 0.05 * math.sin(i / 5), 0.3 + 0.015 * i, i / 120) for i in range(41)]
assert ops.draw.stroke(samples=";".join("%f,%f,%f,%f" % r for r in rows), pixel=pixel) == {"FINISHED"}
last = wm.draw_last()
for key in ("settings", "pixel", "half_width", "document_pixel", "closed", "samples", "points", "end_time"):
    assert key in last, key
assert last["settings"]["stabilization"] == 0.25 and last["settings"]["taper_time"], last["settings"]
assert abs(last["pixel"] - pixel) < 1e-9 and last["half_width"] > 0.0 and not last["closed"]
assert len(last["samples"]) == len(rows) and abs(last["samples"][-1][0] - rows[-1][0]) < 1e-6
replay = wm.ink_stroke(last["samples"], pixel=last["pixel"], line_width=2.0 * last["half_width"],
                       document_pixel=last["document_pixel"], **last["settings"])["points"]
assert len(replay) == len(last["points"]) > 10, (len(replay), len(last["points"]))
for got, want in zip(replay, last["points"]):
    assert abs(got[0] - want[0]) < 1e-6 and abs(got[1] - want[1]) < 1e-6 and abs(got[2] - want[2]) < 1e-6, (got, want)
assert all(b[3] >= a[3] for a, b in zip(last["points"], last["points"][1:])), "each point's moment, in order"

print("draw last: ok")
