"""Makes the app's icon from data/icon/open_animate.svg: open_animate.ico beside it (the executable, its shortcuts and the
installer), open_animate.png (Linux) and scripts/ipad/icon.png (the iPad's home screen, which rounds the corners itself).

Needs Pillow, and Edge to draw the SVG:  python tools/make_app_icon.py
"""

import io
import os
import re
import sys
import tempfile

from make_file_icons import BROWSERS, ROOT, SIZES, draw

IPAD_SIZE = 180


def main():
    browser = next((b for b in BROWSERS if os.path.exists(b)), None)
    if not browser:
        sys.exit("Needs Edge to draw the SVG")
    icons = os.path.join(ROOT, "data", "icon")
    svg = open(os.path.join(icons, "open_animate.svg"), encoding="utf-8").read()
    svg, sized = re.subn(r' width="1024" height="1024"', ' width="%d" height="%d"', svg, count=1)
    square, squared = re.subn(r' rx="\d+"', "", svg, count=1)
    assert sized == squared == 1
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        images = [draw(browser, svg, size, folder) for size in SIZES]
        ipad = draw(browser, square, IPAD_SIZE, folder).convert("RGB")
    data = io.BytesIO()
    images[-1].save(data, format="ICO", sizes=[(s, s) for s in SIZES], append_images=images[:-1])
    with open(os.path.join(icons, "open_animate.ico"), "wb") as f:
        f.write(data.getvalue())
    images[-1].save(os.path.join(icons, "open_animate.png"), optimize=True)
    ipad.save(os.path.join(ROOT, "scripts", "ipad", "icon.png"), optimize=True)


if __name__ == "__main__":
    main()
