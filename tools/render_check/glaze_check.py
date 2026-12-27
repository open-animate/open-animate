"""A Traced line's glaze in one draw (Program::BrushOrdered) against the stamps laid in runs and one at a time.

    python tools/render_check/glaze_check.py [EXE]      # default build/bin/RelWithDebInfo/OpenAnimate.exe

Background runs have no GL, so this runs a private copy (its own LOCALAPPDATA, never the user's running app) over
remote control. It draws three strokes with Watery ink, whose Opacity Jitter lays most of its stamps alone (a fainter
stamp over a stronger one): a line whose end fades out by pressure, a loop crossing itself as the pressure changes, and
a line whose pressure climbs and drops again and again. It renders the frame with the one draw (_oanim.glaze_ordered)
off and on, at 1920 by 1080 and twice that, and with Ink, which has no stamps alone, once each way (Light Glaze: the
Round tip's edge cap, laid by the one draw for a glaze, isn't its).

In the viewport, Rendered lays it exactly and Solid by the blend alone (no one-draw glazes), and a switch between them
draws the view anew even with layer caching and the frame cache on.

Passes when no pixel is more than a 255th apart, and no more than one in ten thousand is (on an RTX 3060 Ti, 60 at
1080p and 366 at 2160p: the blender's rounding, matched in the shader, leaves a few the other way), and the one draw was
taken with it on and not with it off. Exits 1 otherwise, or when the GPU has no fragment shader interlock (nothing to
check).
"""
import glob
import json
import math
import os
import sys
import tempfile
import time

import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools", "remote"))
import oa_remote  # noqa: E402
import render_check  # noqa: E402

EXE = sys.argv[1] if len(sys.argv) > 1 else oa_remote.built_exe(ROOT)
# The asset library the check renders with: OANIM_ASSET_LIBRARY, else the one set in Preferences.
PREFERENCES = max(glob.glob(os.path.join(oa_remote.data_dir(), "OpenAnimate", "*", "preferences.json")),
                  key=os.path.getmtime, default="")
LIBRARY = os.environ.get("OANIM_ASSET_LIBRARY") or (
    json.load(open(PREFERENCES, encoding="utf-8")).get("asset_library", "") if PREFERENCES else "")
WORK = tempfile.mkdtemp(prefix="glaze_check_")
c = render_check.Copy(EXE, os.path.join(WORK, "copy"), {})
failed = []


def run(code):
    return c.run("import oanim, json\nfrom oanim import _oanim\n" + code)


def render(on, size, name):
    """The frame rendered with the one draw on or off: (RGBA pixels, ordered draws)."""
    path = os.path.join(WORK, "%s_%s.png" % (name, "on" if on else "off")).replace("\\", "/")
    run("_oanim.glaze_ordered(%r)\noanim.wm.set_render_stats(True)\noanim.wm.render_stats()" % on)
    run("oanim.wm.render_png(%r, %d, %d)" % (path, size[0], size[1]))
    for _ in range(300):
        c.pump(1)
        if os.path.exists(path) and os.path.getsize(path) > 0:
            break
    time.sleep(0.1)
    stats = oa_remote.run_json(c.session, "import oanim, json\nprint(json.dumps(oanim.wm.render_stats(), default=str))")
    run("oanim.wm.set_render_stats(False)")
    return (np.asarray(Image.open(path).convert("RGBA")).astype(np.int32),
            sum(r["calls"].get("ordered stamps", 0) for r in stats))


def compare(name, size, alone):
    (a, off_draws), (b, on_draws) = render(False, size, name), render(True, size, name)
    d = np.abs(a - b).max(axis=-1)
    apart, most = int((d > 0).sum()), int(d.max())
    allowed = d.size // 10000
    ok = most <= 1 and apart <= allowed and off_draws == 0 and (on_draws > 0) == alone
    print("%-12s %4dx%-4d  %6d pixels apart (allowed %d), most %d; one-draw glazes off %d, on %d  %s"
          % (name, size[0], size[1], apart, allowed, most, off_draws, on_draws, "ok" if ok else "FAILED"), flush=True)
    if not ok:
        failed.append(name)


def viewport_glazes(mode):
    """The one-draw glazes in the viewport's renders in a shading mode (Solid lays every stamp by the blend: none)."""
    # Every layer drawn at each render (none kept from the last), so the render lays the line again.
    run("oanim.wm.set_shading('layer_caching', False)\noanim.wm.set_shading('frame_cache', False)\n"
        "oanim.wm.set_shading('mode', %r)" % mode)
    c.pump(6)
    run("oanim.wm.set_render_stats(True)\noanim.wm.render_stats()")
    # A Python run counts as an edit: the viewport renders again.
    run("pass")
    c.pump(6)
    stats = oa_remote.run_json(c.session, "import oanim, json\nprint(json.dumps(oanim.wm.render_stats(), default=str))")
    run("oanim.wm.set_render_stats(False)")
    return len(stats), sum(r["calls"].get("ordered stamps", 0) for r in stats)


def switch_redraws():
    """Solid to Rendered and back with layer caching and the frame cache on, zoomed out (both at the camera's pixels):
    each switch draws the view anew (Rendered with one-draw glazes). The renderer once took the switch for no change and
    kept the last picture, redrawing nothing until something else (Enable Overlays) changed."""
    run("oanim.wm.set_shading('layer_caching', True)\noanim.wm.set_shading('frame_cache', True)\n"
        "oanim.wm.set_shading('mode', 'SOLID')")
    c.pump(6)
    run("pass")
    c.pump(6)
    run("oanim.wm.set_render_stats(True)\noanim.wm.render_stats()")
    results = []
    for mode in ("RENDERED", "SOLID"):
        run("oanim.wm.render_stats()\noanim.wm.set_shading('mode', %r)" % mode)
        c.pump(6)
        stats = oa_remote.run_json(c.session, "import oanim, json\nprint(json.dumps(oanim.wm.render_stats(), default=str))")
        draws = sum(sum(r["calls"].values()) for r in stats)
        glazes = sum(r["calls"].get("ordered stamps", 0) for r in stats)
        ok = draws > 0 and (glazes > 0) == (mode == "RENDERED")
        print("switch to %-9s %d renders, %d draws, one-draw glazes %d  %s"
              % (mode, len(stats), draws, glazes, "ok" if ok else "FAILED"))
        results.append(ok)
    run("oanim.wm.set_render_stats(False)")
    return all(results)


def strokes(preset):
    # (A library brush imported again is named with a number after it, "Watery ink.001".)
    run("oanim.ops.wm.read_homefile(confirmed='1')\noanim.ops.layer.new()\n"
        "assert oanim.ops.draw.preset_load(name=%r) == {'FINISHED'} or "
        "oanim.ops.draw.preset_load(name=%r) == {'FINISHED'}, 'no brush %s'" % (preset, preset + ".001", preset))
    ps = 2.0 / 1080.0
    fade = [(-600 + 8 * i, 300.0, 1.0 if i < 60 else max(0.0, 1.0 - (i - 60) / 40.0)) for i in range(100)]
    loop = []
    for i in range(160):
        t = i / 159.0 * 2.2 * math.pi
        loop.append((200 + 220 * math.cos(t) + 120 * t, -100 + 220 * math.sin(t), 0.15 + 0.85 * abs(math.sin(t * 1.7))))
    climbing = [(-500 + 7 * i, -350 + 3 * i, 0.3 + 0.7 * (i % 40) / 40.0) for i in range(120)]
    for pts in (fade, loop, climbing):
        rows = ["%r,%r,%r,%r" % (x * ps, y * ps, p, 0.012 * k) for k, (x, y, p) in enumerate(pts)]
        run("assert oanim.ops.draw.stroke(samples=%r, pixel=%r) == {'FINISHED'}" % (";".join(rows), ps))
    c.pump(4)


try:
    run("oanim.ops.preferences.asset_library_set(directory=%r)" % LIBRARY)
    c.pump(8)
    strokes("Watery ink")
    compare("Watery ink", (1920, 1080), True)
    found = run("print(_oanim.glaze_ordered()[1])").strip()
    if found != "True":
        print("This GPU has no fragment shader interlock: nothing to check.")
        failed.append("no interlock")
    else:
        compare("Watery ink", (3840, 2160), True)
        if not switch_redraws():
            failed.append("shading switch")
        # The viewport: exact in Rendered, by the blend alone in Solid (SceneRenderer::set_glaze_plain).
        for mode, want in (("RENDERED", True), ("SOLID", False)):
            renders, glazes = viewport_glazes(mode)
            ok = renders > 0 and (glazes > 0) == want
            print("viewport %-9s %d renders, one-draw glazes %d  %s" % (mode, renders, glazes, "ok" if ok else "FAILED"))
            if not ok:
                failed.append("viewport " + mode)
        strokes("Ink")
        compare("Ink", (1920, 1080), False)
finally:
    c.stop()
print("FAILED: " + ", ".join(failed) if failed else "all the same")
sys.exit(1 if failed else 0)
