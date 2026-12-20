"""The GPU's half of tests/test_tip_taps.py: picture tips on a Traced vector line drawn by the brush shader's dabs
(traced_tip in gpu/gpu_device_gl.cc) against the same line painted on the CPU (stamp_cover's tip_level and tip_sample in
gpu/raster_traced.cc), at one render pixel to a document pixel, over the sizes that pick each copy of the picture and
Anti-aliasing from 0 to 5 px. The two must agree to within 2 255ths at almost every pixel. Not at all of them: a tap
within a few thousandths of a pixel of a texel's edge may fall either way, the GPU's places on the stamp being
interpolated from corners its rasterizer snaps to a 256th of a pixel or so (measured here: every pixel off had a tap
within 0.002-0.008 texels of an edge), and its copies of the picture rounded to 255ths. So the more texels a pixel
spans and the more stamps overlap, the more pixels differ: up to 1% at 40 px and wider, up to 4% below (3.2% seen,
Graphite Pencil at 6 px), and Anti-aliasing 0 (the picture itself, 40 or more texels a pixel when narrow) checked only
from 40 px. Taps exactly on edges are rare in a line drawn by hand, common in one whose stamps sit on whole pixels, so
the line here is placed off the grid.

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_tip_taps_window.py   (or run_python over remote control)
It sets no preferences (the asset library stays the user's): its picture tips come with the app.
"""

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
W, H = 320, 128


def line(width_px, **settings):
    """A Traced line across the middle, a little slanted: its layer and the document's pixel size."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    vps = 2.0 / doc.height
    ops.layer.new()
    art = oanim.data.layers.active
    ops.draw.preset_load(name="Ink")
    # Its ends off the pixel grid by odd fractions, so its stamps' middles are too: a middle on a whole or half pixel
    # puts whole rows of taps exactly on texel edges, where either side is as right (see above).
    art.add_curve([(-129.629 * vps, -5.083 * vps), (130.371 * vps, 9.117 * vps)], fill=False)
    art.set_shape_style(0, line_width=width_px * vps, line=(0.0, 0.0, 0.0, 1.0))
    ops.mesh.select_all()
    base = {"dynamics": "{}", "spacing": 0.6, "falloff": 0, "antiAliasPx": 1.0, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 1, "blend": 0, "taperOn": 0, "fadeOn": 0, "shapeDynamics": 0,
            "colorDynamics": 0, "scattering": 0, "ribbon": 0, "tipColor": 0, "minWidthPx": 0.0, "grain": 0}
    base.update(settings)
    for k, v in base.items():
        assert ops.brush.setting_set(setting=k, value=str(v)) == {"FINISHED"}, k
    return art, vps


def compare(what, width_px, **settings):
    art, vps = line(width_px, **settings)
    got = _oanim.render_kept(W, H, 1.0 / vps, 0.0, 0.0, fresh=True)
    if got is None:
        return False
    gpu = got[0]
    _oanim.traced_line_pictures(art.id, every=True, fresh=True)
    cpu = _oanim.traced_line_pictures_image(-W // 2, -H // 2, W, H)
    worst, off, covered, total = 0, 0, 0, 0
    for r in range(H):
        y = H // 2 - 1 - r  # render rows run down, the picture's rows up
        for i in range(W):
            a = gpu[(r * W + i) * 4 + 3]
            b = cpu[((y + H // 2) * W + i) * 4 + 3]
            d = abs(a - b)
            worst = max(worst, d)
            off += d > 2
            covered += max(a, b) > 0
            total += d
    assert covered > 200, (what, "the line is there", covered)
    mean = total / covered
    share = 0.01 if width_px >= 40.0 else 0.04
    assert off <= share * covered and mean < 1.0, (what, "GPU and CPU agree", worst, off, covered, mean)
    print("  %s: worst %d of 255, %d of %d pixels more than 2 off, %.3f off on average" %
          (what, worst, off, covered, mean))
    return True


# (A render of an empty document gives nothing back even with GL: the first line asks.)
if not compare("Soft Lead, 40 px, 1 px", 40.0, antiAliasPx=1.0, name="Soft Lead"):
    print("picture tip taps on the GPU: no OpenGL here, skipped")
else:
    for name in ("Soft Lead", "Graphite Pencil"):
        for width in (6.0, 18.0, 40.0, 90.0):
            for aa in (0.0, 1.6, 2.5, 5.0) if width >= 40.0 else (1.6, 2.5, 5.0):
                compare("%s, %g px, %g px" % (name, width, aa), width, antiAliasPx=aa, name=name)
    print("picture tip taps on the GPU ok")
