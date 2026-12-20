"""A line being drawn keeps its settled stamps from frame to frame on the GPU: the viewport's live renderer (and the
iPad's) draws only the stamps still changing at its new end, over an image holding those that stopped changing
(SceneRenderer::live_kept_draw in src/gpu/scene_renderer.cc), so a long line costs a frame no more than a short one.
Each frame it must be the picture drawing every stamp again gives, in the same images, to the byte:
- grown a sample a frame, checked partway and at the end;
- a stroke started after another one inside the room the kept image left (the first frame of a stroke draws it whole,
  and the next must not keep the last stroke's stamps: it once showed them under the new line);
- zoomed out, where a Traced line is drawn in an image of its own size.

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_live_line_kept.py   (or run_python over remote control)

Run with:  OpenAnimate --background --python tests/test_live_line_kept.py
"""

import math

import oanim
from oanim import _oanim

ops = oanim.ops
W, H = 480, 270


def fresh(preset):
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    assert ops.layer.new() == {"FINISHED"}
    ops.draw.preset_load(name=preset)
    return 2.0 / doc.height


def wave(ps, n, x0, y0, length, rise=60.0):
    """n samples from (x0, y0) along a wave `length` pixels long, its pressure rising and falling."""
    out = []
    for i in range(n):
        u = i / (n - 1)
        x, y = x0 + length * u, y0 + rise * math.sin(u * 3.0 * math.pi)
        out.append((x * ps, y * ps, 0.3 + 0.6 * abs(math.sin(4.0 * u)), 0.012 * i))
    return out


def check(name, ps, samples, checks, zoom, fresh_renderer=True):
    got = _oanim.live_line_kept_check(samples, ps, list(range(1, len(samples) + 1)), checks, W, H, zoom,
                                      fresh=fresh_renderer)
    if got is None:
        return None
    assert [g[0] for g in got] == checks, (name, "frames checked", got)
    for frame, most, differ, kept, drawn, begun in got:
        assert most == 0, (name, "frame", frame, "differs from the line drawn whole", most, differ)
    return got


def line(preset, zoom):
    ps = fresh(preset)
    name = "%s at zoom %g" % (preset, zoom)
    long_one = wave(ps, 150, -500.0, -100.0, 1000.0)
    got = check(name, ps, long_one, [70, 150], zoom)
    if got is None:
        return False
    # Most of a long line kept: the frames checked drew only its end.
    kept = [g[3] for g in got]
    if max(kept) == 0:
        print("%-28s not kept (drawn whole each frame)" % name)
        return False
    assert got[-1][3] > got[-1][4], (name, "kept fewer than drawn at the end", got)
    # A short stroke across the middle, then one starting away from it whose box takes it in.
    check(name + ", short", ps, wave(ps, 30, -120.0, 40.0, 240.0, rise=-40.0), [], zoom, False)
    after = wave(ps, 120, -600.0, 120.0, 1200.0, rise=-200.0)
    check(name + ", the stroke after", ps, after, [20, 40, 70], zoom, False)
    print("%-28s same as drawn whole: %s" % (name, got))
    return True


if _oanim.live_line_kept_check([], 1.0, [], [], W, H, 1.0) is None:
    print("live_line_kept: skipped (no GPU in a background run)")
else:
    ran = 0
    for preset in ("Pencil", "Ink", "6B Pencil", "Graphite Pencil"):
        for zoom in (H / 2.0, H / 12.0):
            ran += line(preset, zoom)
    assert ran >= 4, ("too few lines kept to tell", ran)
    print("live_line_kept: OK")
