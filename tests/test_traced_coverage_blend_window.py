"""The GPU's half of tests/test_traced_coverage_blend.py: a Traced vector line drawn by the brush shader's dabs (traced_tip
in gpu/gpu_device_gl.cc) against the same line painted on the CPU (stamp_cover in gpu/raster_traced.cc), at one render
pixel to a document pixel: the Round tip hard, soft and thin, and a picture tip read sharp, smooth and softened. The two
must agree to within a few 255ths at almost every pixel (the GPU's blender rounds a glaze's steps its own way, and a hard
edge through a pixel's middle may fall either way by a float's rounding).

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_traced_coverage_blend_window.py   (or run_python over remote control)
It sets no preferences (the asset library stays the user's): its picture tip is one that comes with the app.
"""

import math

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
W, H = 256, 96


def line(width_px, **settings):
    """A Traced line across the middle, a little slanted: its layer and the document's pixel size."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    vps = 2.0 / doc.height
    ops.layer.new()
    art = oanim.data.layers.active
    ops.draw.preset_load(name="Ink")
    art.add_curve([(-100.0 * vps, -6.3 * vps), (100.0 * vps, 9.7 * vps)], fill=False)
    art.set_shape_style(0, line_width=width_px * vps, line=(0.0, 0.0, 0.0, 1.0))
    ops.mesh.select_all()
    base = {"dynamics": "{}", "spacing": 0.15, "falloff": 0, "antiAliasPx": 1.0, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "taperOn": 0, "fadeOn": 0, "shapeDynamics": 0,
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
            off += d > 3
            covered += max(a, b) > 0
            total += d
    assert covered > 100, (what, "the line is there", covered)
    # A hard edge's pixel whose middle lies on the edge within a float's rounding may go either way: few such.
    mean = total / covered
    assert off <= 0.02 * covered and mean < 1.0, (what, "GPU and CPU agree", worst, off, covered, mean)
    print("  %s: worst %d of 255, %d of %d pixels more than 3 off, %.3f off on average" %
          (what, worst, off, covered, mean))
    return True


# (A render of an empty document gives nothing back even with GL: the first line asks.)
if not compare("Round, hard", 12.0, antiAliasPx=0.0):
    print("traced coverage on the GPU: no OpenGL here, skipped")
else:
    compare("Round, 1 px", 12.0, antiAliasPx=1.0)
    compare("Round, 4 px", 12.0, antiAliasPx=4.0)
    compare("Round, thin", 1.3, antiAliasPx=1.0)
    compare("Round, Light Glaze", 6.0, antiAliasPx=2.5, rendering=1)
    for aa in (0.0, 1.0, 5.0):
        compare("picture tip, %g px" % aa, 14.0, antiAliasPx=aa, name="Soft Lead")
    # The grain's Brightness added after its Contrast (brush_grain_taken, the shader's grain_taken), lighter and darker.
    paper = {"grain": 1, "grainName": "Charcoal", "grainScale": 0.1, "grainDepth": 1.0, "grainMode": 1,
             "grainEachStamp": 0, "grainPlace": 0}
    compare("grain, Brightness +0.6, Contrast +0.3", 14.0, grainBrightness=0.6, grainContrast=0.3, **paper)
    compare("grain, Brightness -0.5, Contrast -0.4", 14.0, grainBrightness=-0.5, grainContrast=-0.4, **paper)
    print("traced coverage on the GPU ok")
