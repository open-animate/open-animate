"""Icons on a display with several pixels to a unit of the interface (a Mac's windows are measured in points): each is
made at the pixels it covers and put on whole ones, so it is as sharp as the text, while its size in the interface and its
rim's width stay as on any other display.

Run with:  OpenAnimate --background --python tests/test_icon_density.py
"""

import json

import _oanim

start = json.loads(_oanim.preferences_json())
_oanim.theme_preset_set("Grey")
images = _oanim.icon_images

PLAIN = ("editor_layers", False)
PICTURE = ("toolbar/button_vector_select", True)


def pixel_for_pixel(image, density):
    x0, y0, x1, y1, w, h = image
    near = lambda a, b: abs(a - b) < 0.01
    return near((x1 - x0) * density, w) and near((y1 - y0) * density, h) and \
        near(x0 * density, round(x0 * density)) and near(y0 * density, round(y0 * density))


if not images("editor_layers", 10, 10, 16, 1.0):
    print("icon_density: no GL, the icons skipped")
else:
    for name, layered in (PLAIN, PICTURE):
        # --- one pixel to a unit: as it always was
        (one,) = images(name, 10.4, 20.0, 16, 1.0, layered, 0x101010)
        assert one == (10, 20, 26, 36, 16, 16), (name, one)

        # --- two: the same size, made of twice the pixels, on the nearest of them
        (two,) = images(name, 10.4, 20.0, 16, 2.0, layered, 0x101010)
        assert two == (10.5, 20, 26.5, 36, 32, 32), (name, two)

        # --- a part of a pixel more to a unit: still pixel for pixel
        for density in (1.25, 1.5, 1.75, 3.0):
            for size in (15, 16, 17, 21):
                (image,) = images(name, 10.4, 20.3, size, density, layered, 0x101010)
                assert pixel_for_pixel(image, density), (name, density, size, image)
                assert abs(image[2] - image[0] - size) <= 0.5 / density + 0.01, (name, density, size, image)

        # --- its rim, where it is hard to see: as wide in the interface, pixel for pixel too
        rims = {}
        for density in (1.0, 2.0):
            shown = images(name, 10, 20, 16, density, layered, 0xE6E6E6)
            assert len(shown) == 2, (name, density, shown)
            rim, icon = shown
            assert pixel_for_pixel(rim, density) and pixel_for_pixel(icon, density), (name, density, shown)
            rims[density] = icon[0] - rim[0]
        assert rims[1.0] >= 1 and rims[2.0] == rims[1.0], (name, rims)

    # --- a large one on such a display is still drawn
    assert images("editor_layers", 0, 0, 400, 2.0)[0][4:] == (800, 800)

_oanim.preferences_load_json(json.dumps(start))
print("icon_density: OK")
