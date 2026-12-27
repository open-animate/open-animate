"""A glaze's stamps that read the line so far, now that a line's image is drawn straight into the one read.

A brushed line's image has one sample a pixel: resolving it only copied it whole into a second image, the one read. Now
the image read is the one drawn in (gpu_device_gl.cc's GLTarget::direct). A stamp that must leave a stronger part of the
line be reads the line so far, so it reads a copy of the pixels it lands on (scene_renderer.cc's line_copy, copy_line):
without the copy, or with a stale one, it lays itself on the wrong paint.

Here a glaze whose stamps go from strong to faint crosses back over itself. Rendered lays such stamps exactly: through
one ordered draw where the GPU can, and one at a time, to the same picture (a level or so off here and there: the
rounding), and the strong part stays as strong under the faint one. Solid lays them all by the plain blend, which takes
the strong part down: so the two differ, which shows the exact way was taken.

The pictures need GL: a background run only loads this. Run it in a window (a private copy, over remote control):
    OpenAnimate --python tests/test_one_sample_direct.py
"""
import oanim
from oanim import _oanim

ops = oanim.ops
W, H, ZOOM = 640, 480, 100.0


def tool(**settings):
    for k, v in settings.items():
        assert ops.brush.setting_set(setting=k, value=str(v), target="TOOL") == {"FINISHED"}, (k, v)


def render(zoom=ZOOM, x=0.0, y=0.0, solid=False):
    return _oanim.render_kept(W, H, zoom, x, y, fresh=True, solid=solid, plain=solid)[0]


def apart(a, b):
    """(pixels that differ, the most a channel does)"""
    gaps = [max(abs(a[i + k] - b[i + k]) for k in range(4)) for i in range(0, len(a), 4) if a[i:i + 4] != b[i:i + 4]]
    return len(gaps), max(gaps, default=0)


def alpha(picture, x, y):
    return picture[((H // 2 - 1 - round(y * ZOOM)) * W + W // 2 + round(x * ZOOM)) * 4 + 3]


assert ops.wm.read_homefile(confirmed="1") == {"FINISHED"}
if _oanim.render_kept(64, 48, ZOOM, 0.0, 0.0) is None:
    print("one-sample images direct: no OpenGL here, pictures skipped")
else:
    ops.layer.new()
    ops.wm.tool_draw()
    assert ops.draw.preset_load(name="Ink") == {"FINISHED"}
    # The pen's pressure is each stamp's opacity, not its size.
    tool(dynamics='{"opacity": {"pressure": {"min": 0.0, "max": 1.0}}}', rendering=2, spacing=0.1, flow=1.0, taperOn=0, fadeOn=0,
         stabilizeWindow=0)
    oanim.wm.set_draw(line_width=0.5, line_color=(0.7, 0.2, 0.1, 1.0))
    # Across at full pressure, round, and back down through it faintly.
    path = [(-2.0 + 0.08 * i, 0.0, 1.0) for i in range(50)] + [(2.0 - 0.08 * i, 0.04 * i, 0.5) for i in range(26)]
    path += [(0.0, 1.0 - 0.06 * i, 0.3) for i in range(42)]
    rows = ["%.4f,%.4f,%.3f,%.4f" % (x, y, p, 0.008 * i) for i, (x, y, p) in enumerate(path)]
    assert ops.draw.stroke(samples=";".join(rows), pixel=1.0 / ZOOM) == {"FINISHED"}

    plain = render(solid=True)
    for zoom, x, y in ((ZOOM, 0.0, 0.0), (230.0, 0.1, 0.1)):
        _oanim.glaze_ordered(True)
        at_once = render(zoom, x, y)
        found = _oanim.glaze_ordered()[1]
        _oanim.glaze_ordered(False)
        alone = render(zoom, x, y)
        _oanim.glaze_ordered(True)
        count, most = apart(at_once, alone)
        assert most <= 2 and count < W * H // 100, ("one draw and one by one", found, zoom, count, most)
        if zoom == ZOOM:
            strong, faint = alpha(alone, -1.0, 0.0), alpha(alone, 0.0, -1.0)
            print("strong", strong, "faint", faint, "crossing", alpha(alone, 0.0, 0.0), "plain", alpha(plain, 0.0, 0.0))
            assert strong > faint + 60 > 60, ("pressure is opacity", strong, faint)
            for picture in (at_once, alone):
                assert abs(alpha(picture, 0.0, 0.0) - strong) <= 2, ("the faint stamps leave the strong part be",
                                                                     strong, alpha(picture, 0.0, 0.0))
            assert alpha(plain, 0.0, 0.0) < strong - 30, ("Solid's plain blend takes it down: the exact way was taken",
                                                          alpha(plain, 0.0, 0.0), strong)
print("one-sample images direct ok")
