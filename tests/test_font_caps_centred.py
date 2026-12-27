"""Every interface font is fitted to Inter's: its lowercase as tall as Inter's (each font fills its line its own
way, so loaded at one size Segoe UI's letters were small and Consolas' big; sized by the capitals, Google Sans
Flex's shorter lowercase still looked small), and its letters moved so the capitals' middle is the line's middle,
as Inter's is (Consolas' and Calibri's sat a pixel high in buttons, Segoe UI's low). Read from the file's own
tables: hhea's ascent and descent, OS/2's lowercase and capital heights (the capitals where a font gives no
lowercase height). The line, and so each row, keeps the interface's height.

Run with:  OpenAnimate --background --python tests/test_font_caps_centred.py
"""

import os
import struct

import _oanim

HERE = os.path.dirname(os.path.abspath(__file__))
INTER = os.path.join(HERE, "..", "data", "fonts", "Inter-Regular.ttf")
WINDOWS = "C:/Windows/Fonts"
# Linux's, wherever its distribution keeps them.
LINUX = ("DejaVuSans.ttf", "DejaVuSansMono.ttf", "LiberationSans-Regular.ttf", "LiberationMono-Regular.ttf")
MAC = ("Arial.ttf", "Verdana.ttf", "Georgia.ttf")


def metrics(path):
    data = open(path, "rb").read()
    n = struct.unpack(">H", data[4:6])[0]
    t = {}
    for i in range(n):
        tag, _, at, _ = struct.unpack(">4sIII", data[12 + i * 16:28 + i * 16])
        t[tag] = at
    ascent, descent = struct.unpack(">hh", data[t[b"hhea"] + 4:t[b"hhea"] + 8])
    x_height, cap = struct.unpack(">hh", data[t[b"OS/2"] + 86:t[b"OS/2"] + 90])
    return ascent, descent, x_height, cap


ia, idsc, ix, icap = metrics(INTER)
INTER_X = ix / (ia - idsc)

# Inter is left as it is, and its capitals' middle is its line's.
assert _oanim.font_fit(INTER) == (1.0, 0.0), _oanim.font_fit(INTER)
assert abs((ia - icap / 2) / (ia - idsc) - 0.5) < 1e-4

seen = 0
paths = [os.path.join(WINDOWS, n) for n in ("consola.ttf", "calibri.ttf", "segoeui.ttf", "arial.ttf", "tahoma.ttf",
                                            "georgia.ttf")]
if os.name != "nt":
    roots = ("/usr/share/fonts", "/System/Library/Fonts")
    paths = [os.path.join(folder, n) for root in roots for folder, _, names in os.walk(root) for n in names
             if n in LINUX + MAC]
for path in paths:
    name = os.path.basename(path)
    if not os.path.exists(path):
        continue
    a, d, x, cap = metrics(path)
    if os.name != "nt" and x <= 0:
        continue  # an older table, without the lowercase's height
    seen += 1
    scale, shift = _oanim.font_fit(path)
    # The lowercase, scaled, is Inter's share of the line.
    assert x > 0
    assert abs(x * scale / (a - d) - INTER_X) < 1e-4, (name, scale)
    # Their middle, moved, is the line's middle (the line's ascent is not scaled).
    assert abs((a - cap * scale / 2) / (a - d) + shift - 0.5) < 1e-4, (name, shift)
assert seen > 0, "no fonts to measure"
# Consolas' letters were big and sat high: smaller and lower. Segoe UI's were small: bigger (which centres them).
if os.path.exists(os.path.join(WINDOWS, "consola.ttf")):
    scale, shift = _oanim.font_fit(os.path.join(WINDOWS, "consola.ttf"))
    assert scale < 0.94 and shift > 0.04, (scale, shift)
if os.path.exists(os.path.join(WINDOWS, "segoeui.ttf")):
    scale, shift = _oanim.font_fit(os.path.join(WINDOWS, "segoeui.ttf"))
    assert scale > 1.15 and abs(shift) < 0.02, (scale, shift)

# A file that isn't a font is left as it is.
assert _oanim.font_fit(os.path.join(HERE, "test_font_caps_centred.py")) == (1.0, 0.0)
assert _oanim.font_fit("no such file.ttf") == (1.0, 0.0)
print("font_caps_centred: OK")
