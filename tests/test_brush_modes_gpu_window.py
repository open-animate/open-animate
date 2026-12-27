"""The GPU's twins of the brush modes against the CPU's rules (brush_dynamics.hh): a vector line's Blend Mode laid by the
LineBlend program (LINE_BLEND_FRAGMENT_SHADER in gpu/gpu_device_gl.cc) against brush_put_down, and the grain's modes
drawn by the brush shader's grain_amount against the same line painted on the CPU (brush_grain_amount through
stamp_cover in gpu/raster_traced.cc).

Blend modes: one layer with three bands of fill under a soft line down through them, opaque, half see-through and
clear (the cases where the modes part ways: some paint over see-through paint as over white, some keep the pixel's
alpha and lay nothing on clear). The layer is rendered without the line (what is under it), with only the line laid
Normally (its coverage), and with the line in each mode; each pixel of the last must be brush_put_down's of the first
two to within 2 255ths.

Layer blend modes: a layer's Blend Mode (LAYER_BLEND) takes the same colour rules as a line's (the shaders' shared
channel and blend_color): an opaque square over another by each of the 28, against brush_blend_color, with colours
where Hard Mix's channels add up to exactly 1 and Divide divides by 0, and 0 by 0.

Grain modes: a line with its grain printed once through it in each mode, against brush_grain_amount of the line's own
amount and the paper's there, both read from the GPU's renders of the same line without grain and in Multiply (so the
paper lies as the GPU lays it). The stamps' own grain (Each Stamp) goes through the same grain_amount.

Background runs have no GL: there this only says it was skipped. Run it in a window (a private copy, over remote
control) for the real check:
    OpenAnimate --python tests/test_brush_modes_gpu_window.py   (or run_python over remote control)
It sets no preferences: its paper is one that comes with the app.
"""

import oanim
from oanim import _oanim

wm, ops = oanim.wm, oanim.ops
W, H = 120, 96
# (Each channel a whole 255th, far from halfway between two: there a float's rounding picks either, and Vivid Light's
# dodge or Color Burn makes several 255ths of one.)
COLOR = (232 / 255, 133 / 255, 54 / 255)
BANDS = [((0.2, 0.6, 0.9, 1.0), 16.0), ((0.8, 0.3, 0.1, 0.5), -16.0), ((0.95, 0.9, 0.85, 0.3), -40.0)]
MODES = 35
COMPARE_DENSITY = 33


def setting(key, value):
    assert ops.brush.setting_set(setting=key, value=str(value)) == {"FINISHED"}, key


def blend_scene(rendering=2, color=COLOR, bands=BANDS):
    """The bands (fills only, each 24 pixels tall, from their top edge down; clear above the first and below the
    last) and the line down through them, the last shape; its layer and the document's pixel size."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    vps = 2.0 / doc.height
    ops.layer.new()
    art = oanim.data.layers.active
    for i, (fill, top) in enumerate(bands):
        art.add_curve([(-60.0 * vps, top * vps), (60.0 * vps, top * vps), (60.0 * vps, (top - 24.0) * vps),
                       (-60.0 * vps, (top - 24.0) * vps)], closed=True, fill=True)
        art.set_shape_style(i, fill=fill, has_outline=False)
    ops.draw.preset_load(name="Ink")
    art.add_curve([(-3.3 * vps, 46.0 * vps), (3.7 * vps, -46.0 * vps)], fill=False)
    line = len(bands)
    art.set_shape_style(line, line_width=22.0 * vps, line=color + (1.0,))
    ops.mesh.select_all()
    for k, v in {"dynamics": "{}", "spacing": 0.1, "falloff": 2, "antiAliasPx": 4.0, "flow": 1.0, "jitter": 0.0,
                 "roundness": 1.0, "rendering": rendering, "blend": 0, "taperOn": 0, "fadeOn": 0,
                 "shapeDynamics": 0, "colorDynamics": 0, "scattering": 0, "ribbon": 0, "tipColor": 0,
                 "minWidthPx": 0.0, "grain": 0}.items():
        setting(k, v)
    return art, vps, line


def render(vps):
    got = _oanim.render_kept(W, H, 1.0 / vps, 0.0, 0.0, fresh=True)
    return None if got is None else got[0]


def blend_modes(rendering=2, color=COLOR, bands=BANDS):
    art, vps, line = blend_scene(rendering, color, bands)
    art.set_shape_style(line, has_outline=False)
    under = render(vps)
    if under is None:
        return False
    art.set_shape_style(line, has_outline=True)
    for i in range(len(bands)):
        art.set_shape_style(i, has_fill=False)
    alone = render(vps)
    for i in range(len(bands)):
        art.set_shape_style(i, has_fill=True)
    ops.mesh.select_all()
    # Inside the bands (their edges are anti-aliased each render's own way: the layer is drawn into an image of its own
    # when a line in it blends), so where what is under the line is the same two rows up and down.
    flat = lambda i: all(0 <= i + k * W * 4 < W * H * 4 and under[i + k * W * 4:i + k * W * 4 + 4] == under[i:i + 4]
                         for k in (-2, -1, 1, 2))
    covered = [i for i in range(0, W * H * 4, 4) if alone[i + 3] > 0 and flat(i)]
    assert len(covered) > 1000, ("the line is there", len(covered))
    assert len({under[i + 3] for i in covered}) >= 3, "over opaque, see-through and clear paint"
    assert len({alone[i + 3] for i in covered}) > 20, "a soft line: many coverages"
    worst_all = []
    for mode in range(MODES):
        setting("blend", mode)
        got = render(vps)
        worst, at = 0.0, None
        for i in covered:
            # The denser wins whole: where the two are within a 255th, the coverage read back can't say which.
            if mode == COMPARE_DENSITY and abs(alone[i + 3] - under[i + 3]) <= 1:
                continue
            px = [v / 255.0 for v in under[i:i + 4]]
            want = _oanim.brush_put_down(mode, alone[i + 3] / 255.0, 1.0, color, px)
            d = max(abs(got[i + k] / 255.0 - want[k]) for k in range(4)) * 255.0
            if d > worst:
                worst, at = d, (i // 4, px, tuple(alone[i:i + 4]), tuple(got[i:i + 4]), [round(w * 255) for w in want])
        worst_all.append(worst)
        assert worst <= 2.0 + 1e-3, ("LineBlend agrees with brush_put_down", mode, worst, at)
    print("  blend modes (rendering %d): GPU within %.2f of 255 of brush_put_down at worst (%d pixels, %d modes)" %
          (rendering, max(worst_all), len(covered), MODES))
    return True


LAYER_MODES = ["NORMAL", "DARKEN", "MULTIPLY", "COLOR_BURN", "LINEAR_BURN", "SUBTRACT", "DARKER_COLOR", "LIGHTEN",
               "SCREEN", "COLOR_DODGE", "GLOW_DODGE", "ADD", "ADD_GLOW", "LIGHTER_COLOR", "OVERLAY", "SOFT_LIGHT",
               "HARD_LIGHT", "VIVID_LIGHT", "LINEAR_LIGHT", "PIN_LIGHT", "HARD_MIX", "DIFFERENCE", "EXCLUSION", "HUE",
               "SATURATION", "COLOR", "BRIGHTNESS", "DIVIDE"]


def layer_modes():
    """Each layer Blend Mode of an opaque square over another: its middle pixel brush_blend_color's to 2 255ths."""
    pairs = [((128, 40, 0), (127, 0, 0)), ((51, 153, 230), (232, 133, 54)), ((10, 250, 128), (200, 30, 128)),
             ((20, 60, 100), (30, 50, 70))]
    worst = 0.0
    for under, over in pairs:
        cb, cs = [v / 255.0 for v in under], [v / 255.0 for v in over]
        ops.wm.read_homefile(confirmed="1")
        doc = oanim.data.document
        doc.frame_current = 0
        vps = 2.0 / doc.height
        square = [(-30.0 * vps, 30.0 * vps), (30.0 * vps, 30.0 * vps), (30.0 * vps, -30.0 * vps),
                  (-30.0 * vps, -30.0 * vps)]
        ops.layer.new()
        bottom = oanim.data.layers.active
        bottom.add_curve(square, closed=True, fill=True)
        bottom.set_shape_style(0, fill=tuple(cb) + (1.0,), has_outline=False)
        ops.layer.new()
        top = oanim.data.layers.active
        top.add_curve(square, closed=True, fill=True)
        top.set_shape_style(0, fill=tuple(cs) + (1.0,), has_outline=False)
        for mode, name in enumerate(LAYER_MODES):
            top.blend_mode = name
            got = render(vps)
            i = ((H // 2) * W + W // 2) * 4
            px = [v / 255.0 for v in got[i:i + 4]]
            want = [min(1.0, max(0.0, c)) for c in _oanim.brush_blend_color(mode, cb, cs)]
            d = max(abs(a - b) for a, b in zip(px[:3], want)) * 255.0
            worst = max(worst, d)
            assert px[3] > 0.99 and d <= 2.0 + 1e-3, ("a layer's blend is a line's colour", name, under, over, px, want)
    print("  layer blend modes: GPU within %.2f of 255 of brush_blend_color (%d modes)" % (worst, len(LAYER_MODES)))


def grain_line(**settings):
    """A wide soft line, a little slanted, as `settings` (over its own): its layer and the document's pixel size."""
    ops.wm.read_homefile(confirmed="1")
    doc = oanim.data.document
    doc.frame_current = 0
    vps = 2.0 / doc.height
    ops.layer.new()
    art = oanim.data.layers.active
    ops.draw.preset_load(name="Ink")
    art.add_curve([(-50.0 * vps, -6.3 * vps), (50.0 * vps, 9.7 * vps)], fill=False)
    art.set_shape_style(0, line_width=40.0 * vps, line=(0.0, 0.0, 0.0, 1.0))
    ops.mesh.select_all()
    base = {"dynamics": "{}", "spacing": 0.15, "falloff": 2, "antiAliasPx": 1.0, "flow": 1.0, "jitter": 0.0,
            "roundness": 1.0, "rendering": 2, "blend": 0, "taperOn": 0, "fadeOn": 0, "shapeDynamics": 0,
            "colorDynamics": 0, "scattering": 0, "ribbon": 0, "tipColor": 0, "minWidthPx": 0.0, "grain": 0}
    base.update(settings)
    for k, v in base.items():
        setting(k, v)
    return art, vps


def grain_modes():
    """The grain printed once through the whole line (Whole Stroke, full depth), each mode on the GPU against
    brush_grain_amount of the line's own amount there and the paper's: the amount from the line drawn without grain,
    what the paper takes from Multiply's (the amount times 1 - t), all three rendered alike, so the paper lies the same
    in each. Within 2 255ths of what brush_grain_amount makes of any amount and paper the 255ths read back could be."""
    names = ["Normal", "Multiply", "Subtract", "Compare", "Outline", "Overlay", "Color Dodge", "Color Burn",
             "Hard Mix", "Height"]
    paper = {"grain": 1, "grainName": "Charcoal", "grainScale": 0.1, "grainDepth": 1.0, "grainOffset": 0,
             "grainEachStamp": 0, "grainPlace": 0}
    art, vps = grain_line()
    plain = render(vps)
    for k, v in dict(paper, grainMode=1).items():
        setting(k, v)
    mul = render(vps)
    places = [i for i in range(3, W * H * 4, 4) if plain[i] >= 128]
    assert len(places) > 500, ("the line is there", len(places))
    assert len({mul[i] for i in places}) > 30, "the paper shows"
    amount = _oanim.brush_grain_amount
    wrong = []
    for mode, name in enumerate(names):
        setting("grainMode", mode)
        got = render(vps)
        worst = 0.0
        for i in places:
            a, m = plain[i] / 255.0, mul[i] / 255.0
            lows, highs = [], []
            for da in (-0.5, 0.0, 0.5):
                for dm in (-0.5, 0.0, 0.5):
                    aa = min(1.0, a + da / 255.0)
                    t = min(1.0, max(0.0, 1.0 - (m + dm / 255.0) / aa))
                    lows.append(amount(mode, aa, t, 1.0, 1.0, False, 0.5))
            lo, hi = min(lows), max(lows)
            g = got[i] / 255.0
            off = max(lo - g, g - hi, 0.0) * 255.0
            worst = max(worst, off)
        print("  grain %s: GPU within %.2f of 255 of brush_grain_amount's range (%d pixels)" % (name, worst, len(places)))
        if worst > 2.0:
            wrong.append((name, worst))
    assert not wrong, ("the brush shader's grain_amount agrees with brush_grain_amount", wrong)

    # Boost Contrast (grainEmphasize) pushes the paper away from its picture's mean by 10 times the depth
    # (brush_grain_amount's BRUSH_GRAIN_EMPHASIZE): in Multiply the grain takes k = mean + 10 (t - mean). The mean
    # isn't read back, so it is worked out from each pixel the push doesn't clamp, mean = (10 t - k) / 9: one mean
    # for all of them. Pushed by any other amount, the mean each pixel gives moves with its paper.
    setting("grainMode", 1)
    setting("grainEmphasize", 1)
    boosted = render(vps)
    setting("grainEmphasize", 0)
    means = []
    for i in places:
        a = plain[i] / 255.0
        if a < 0.7:
            continue
        t = 1.0 - mul[i] / 255.0 / a
        k = 1.0 - boosted[i] / 255.0 / a
        if 0.1 < k < 0.9:
            means.append((10.0 * t - k) / 9.0)
    assert len(means) > 100, ("Boost Contrast: pixels it pushes but doesn't clamp", len(means))
    means.sort()
    mean = means[len(means) // 2]
    near = sum(abs(m - mean) <= 0.02 for m in means) / len(means)
    print("  grain Boost Contrast: mean %.3f, %.0f%% of %d pixels within 0.02 of it" % (mean, 100 * near, len(means)))
    assert near >= 0.9, ("the brush shader's Boost Contrast pushes the grain by brush_grain_amount's 10", mean, near,
                         means[::max(1, len(means) // 10)])


if not blend_modes():
    print("brush modes on the GPU: no OpenGL here, skipped")
else:
    # A Light Glaze line (Rendering 1) is built up by the stronger of its stamps, not glazed: only its blend mode keeps
    # its own image in half floats (scene_renderer.cc's float_own). In bytes, premultiplied, a faint pixel's colour
    # comes back a level or more off; a line nearly white in red over a band nearly black in red makes Color Dodge and
    # Vivid Light's dodge divide by almost nothing, so that level or two turns into tens.
    blend_modes(1, (250 / 255, 133 / 255, 54 / 255), [((3 / 255, 0.6, 0.9, 1.0), 16.0)] + BANDS[1:])
    layer_modes()
    grain_modes()
    print("brush modes on the GPU ok")
