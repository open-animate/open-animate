"""Camera detail's quality (Viewport Shading > Detail > Camera: Fast, Default, High Quality): how the camera's pixels are shown on the screen (camera_image_draw in src/gpu/camera_image.cc).

Fast: zoomed in each camera pixel a hard square, so at a zoom between whole steps some come out a screen pixel wider
than others (what made lines look uneven zoomed in); zoomed out, read smoothly from the nearest. Default: each screen
pixel the average of the camera pixels under it, so every camera pixel covers as much of the screen as the next, and
zoomed out none is skipped. High Quality: zoomed in blended linearly between pixel centres, zoomed out averaged down from
camera pixels twice as fine.

Run with:  OpenAnimate --background --python tests/test_camera_quality.py
"""
import math
import os
import tempfile

import _oanim
import oanim

shown = _oanim.camera_image_shown


def picture(width, height, at):
    """A premultiplied RGBA picture, `at(x, y)` its (grey, alpha) at each pixel, its first row the bottom."""
    out = bytearray()
    for y in range(height):
        for x in range(width):
            g, a = at(x, y)
            out += bytes((round(g * a * 255), round(g * a * 255), round(g * a * 255), round(a * 255)))
    return bytes(out)


def show(pic, width, height, scale, offset, out_w, out_h, quality):
    image = shown(pic, width, height, (scale, 0.0, 0.0, scale, offset, 0.0), out_w, out_h, quality)
    assert image is not None, "OpenGL to show the picture"
    return image


def row(image, out_w, y=0, channel=0):
    return [image[(y * out_w + x) * 4 + channel] / 255.0 for x in range(out_w)]


# --- The setting: Default in a new project, saved with it ---------------------------------------------------------------
assert oanim.wm.shading()["camera_quality"] == "DEFAULT"
for q in ("FAST", "HIGH", "DEFAULT"):
    oanim.wm.set_shading("camera_quality", q)
    assert oanim.wm.shading()["camera_quality"] == q
try:
    oanim.wm.set_shading("camera_quality", "SHARP")
    raise AssertionError("an unknown quality taken")
except ValueError:
    pass
oanim.wm.set_shading("camera_detail", True)
oanim.wm.set_shading("camera_quality", "HIGH")
assert oanim.wm.shading()["frame_cache"] is True, "Frame Cache on in a new project"
oanim.wm.set_shading("frame_cache", False)
path = os.path.join(tempfile.mkdtemp(prefix="oanim_camera_quality_"), "q.oanim")
oanim.wm.set_shading("camera_quality", "FAST")
assert oanim.ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
oanim.ops.wm.read_homefile(confirmed="1")
assert oanim.ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
assert oanim.wm.shading()["camera_quality"] == "FAST"
oanim.wm.set_shading("camera_quality", "HIGH")
assert oanim.ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
oanim.ops.wm.read_homefile(confirmed="1")
assert oanim.wm.shading()["camera_quality"] == "DEFAULT"
assert oanim.wm.shading()["frame_cache"] is True
assert oanim.ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
assert oanim.wm.shading() == {"layer_caching": True, "frame_cache": False, "mode": "RENDERED", "solid_line_art": True,
                              "random_wire_colors": False,
                              "gpu_geometry": True, "camera_quality": "HIGH"}, oanim.wm.shading()

# --- Zoomed out, High Quality reads a level twice as fine (to average down); the others one as sharp as the view --------
doc = oanim.data.document
DENSITY = doc.height / 2.0
W, H = 1200, 800
for zoom in (DENSITY * 0.4, DENSITY * 0.3, DENSITY * 0.1):
    densities = {}
    for q in ("FAST", "DEFAULT", "HIGH"):
        oanim.wm.set_shading("camera_quality", q)
        camera, w, h, t = _oanim.viewport_detail_image(W, H, zoom, 0.0, 0.0)
        assert camera
        densities[q] = math.hypot(t[0], t[1])
    assert densities["FAST"] == densities["DEFAULT"] and zoom * 0.999 <= densities["DEFAULT"] < zoom * 2.0, densities
    assert densities["HIGH"] == densities["DEFAULT"] * 2.0, ("twice as fine", densities)
# Never finer than the camera's own pixels.
camera, w, h, t = _oanim.viewport_detail_image(W, H, DENSITY * 0.7, 0.0, 0.0)
assert abs(math.hypot(t[0], t[1]) - DENSITY) < 1e-3 * DENSITY, "the camera's pixels at most"
oanim.wm.set_shading("camera_quality", "DEFAULT")

# --- Zoomed in at a zoom between whole steps: under Default every camera pixel covers as much of the screen as the
# next (one pixel-wide white line moved along, each showing 1.5 screen pixels of white); Fast gives some 1, some 2 -------
PW, SCALE, OUT = 12, 1.5, 18
for quality, even in (("DEFAULT", True), ("HIGH", True), ("FAST", False)):
    amounts = []
    for i in range(2, PW - 2):
        pic = picture(PW, 1, lambda x, y: (1.0 if x == i else 0.0, 1.0))
        image = show(pic, PW, 1, SCALE, 0.0, OUT, 1, quality)
        amounts.append(sum(row(image, OUT)))
    spread = max(amounts) - min(amounts)
    if even:
        assert spread < 0.03 and all(abs(a - SCALE) < 0.03 for a in amounts), (quality, amounts)
    else:
        assert spread > 0.9, ("Fast's hard squares: some a pixel wider", amounts)

# Default stays crisp: zoomed in 4 times, a camera pixel is a solid square, only its edge pixel blended (half a screen
# pixel off the grid: two edge pixels at half, the rest black or white). High Quality blends between the pixels'
# centres instead: a ramp about as wide as a camera pixel, rising steadily.
pic = picture(8, 1, lambda x, y: (1.0 if x >= 4 else 0.0, 1.0))
crisp = row(show(pic, 8, 1, 4.0, 0.5, 32, 1, "DEFAULT"), 32)
between = [v for v in crisp if 0.02 < v < 0.98]
assert len(between) == 1 and abs(between[0] - 0.5) < 0.02, ("one blended pixel at the edge", crisp)
smooth = row(show(pic, 8, 1, 4.0, 0.5, 32, 1, "HIGH"), 32)
ramp = [v for v in smooth if 0.02 < v < 0.98]
assert 3 <= len(ramp) <= 5 and ramp == sorted(ramp), ("High Quality zoomed in: a smooth ramp", smooth)

# A see-through colour is shown as it is (premultiplied in, premultiplied out).
pic = picture(4, 4, lambda x, y: (0.6, 0.5))
image = show(pic, 4, 4, 2.0, 0.0, 8, 8, "DEFAULT")
assert all(abs(image[(4 * 8 + 4) * 4 + c] - [77, 77, 77, 128][c]) <= 1 for c in range(4)), image[(4 * 8 + 4) * 4:][:4]

# --- Zoomed out: Default averages every camera pixel under a screen pixel, so each shows as much as the next (one white
# pixel moved along, shrunk by 1.8: each adds 1/1.8 of a screen pixel's white); Fast's smooth reading from the nearest
# all but skips some and shows others whole ------------------------------------------------------------------------------
SHRINK = 1.8
for quality, even in (("DEFAULT", True), ("HIGH", True), ("FAST", False)):
    amounts = []
    for i in range(4, 22):
        pic = picture(27, 1, lambda x, y: (1.0 if x == i else 0.0, 1.0))
        amounts.append(sum(row(show(pic, 27, 1, 1.0 / SHRINK, 0.0, 15, 1, quality), 15)))
    spread = max(amounts) - min(amounts)
    if even:
        assert spread < 0.03 and all(abs(a - 1.0 / SHRINK) < 0.03 for a in amounts), (quality, amounts)
    else:
        assert spread > 0.5, ("Fast skips some", amounts)

# Nothing outside the picture.
pic = picture(4, 4, lambda x, y: (1.0, 1.0))
image = show(pic, 4, 4, 2.0, 0.0, 12, 8, "DEFAULT")
assert row(image, 12, 3, 3)[:8] == [1.0] * 8 and row(image, 12, 3, 3)[8:] == [0.0] * 4

print("camera quality: ok")
