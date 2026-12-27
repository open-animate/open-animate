"""Makes the icons Explorer shows for Open Animate's files: data/icon/oanim_file.ico (drawings) and
data/icon/oabrushes_file.ico (brush packs). Both are the page of scripts/icons/file_oanim.svg, in a grey and a green
that show on a light and a dark Explorer alike; a brush pack has a brush where the mark is. The executable holds them
(src/app.rc).

Needs Pillow, and Edge to draw the SVGs:  python tools/make_file_icons.py
"""

import io
import os
import re
import subprocess
import sys
import tempfile

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PAGE, MARK = "#8b929d", "#32b78d"
SIZES = (16, 20, 24, 32, 40, 48, 64, 128, 256)
BROWSERS = (r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
            r"C:\Program Files\Microsoft\Edge\Application\msedge.exe")

# A brush lying to the upper right: its handle, and its tip with a curl of paint at the lower left.
BRUSH = ('<path d="M14.7 6.6 L10.9 10.4" stroke="%s" stroke-width="1.9" stroke-linecap="round"/>'
         '<path d="M9.9 10.2 L11.4 11.7 C11.6 13.7 10.2 14.9 8.3 14.9 C7.3 14.9 6.5 14.6 5.9 14.1 '
         'C7 13.9 7.2 13.2 7.4 12.3 C7.7 11 8.6 10.2 9.9 10.2 Z" fill="%s"/>' % (MARK, MARK))


def pages():
    """The two icons as SVG text."""
    svg = open(os.path.join(ROOT, "scripts", "icons", "file_oanim.svg"), encoding="utf-8").read()
    groups = re.findall(r"<g .*?</g>", svg, re.S)
    page, mark, cut = groups
    page = page.replace('opacity="0.6"', "").replace("#fff", PAGE)
    mark = mark.replace("#fff", MARK)
    head = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16" width="%d" height="%d">'
    # Black cuts out in the app's icons; here a mask does.
    cut = ('<mask id="cut" maskUnits="userSpaceOnUse" x="0" y="0" width="16" height="16">'
           '<rect width="16" height="16" fill="#fff"/>%s</mask>' % cut)
    return {"oanim_file": head + page + cut + '<g mask="url(#cut)">' + mark + "</g></svg>",
            "oabrushes_file": head + page + '<g transform="translate(1.1 0.7) scale(0.93)">' + BRUSH + "</g></svg>"}


def draw(browser, svg, size, folder):
    """The SVG at `size` pixels, drawn four times as big and brought down."""
    big = size * 4
    page = os.path.join(folder, "icon.html")
    shot = os.path.join(folder, "icon.png")
    side = max(big, 600)
    with open(page, "w", encoding="utf-8") as f:
        f.write("<body style='margin:0;overflow:hidden'>" + svg.replace("<svg ", "<svg style='display:block' ") % (big, big))
    subprocess.run([browser, "--headless=new", "--disable-gpu", "--hide-scrollbars", "--force-device-scale-factor=1",
                    "--default-background-color=00000000", "--user-data-dir=" + os.path.join(folder, "profile"),
                    "--window-size=%d,%d" % (side, side), "--screenshot=" + shot, page], check=True, capture_output=True)
    im = Image.open(shot).convert("RGBA").crop((0, 0, big, big))
    return im.convert("RGBa").resize((size, size), Image.BOX).convert("RGBA")


def main():
    browser = next((b for b in BROWSERS if os.path.exists(b)), None)
    if not browser:
        sys.exit("Needs Edge to draw the SVGs")
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        for name, svg in pages().items():
            images = [draw(browser, svg, size, folder) for size in SIZES]
            data = io.BytesIO()
            images[-1].save(data, format="ICO", sizes=[(s, s) for s in SIZES], append_images=images[:-1])
            path = os.path.join(ROOT, "data", "icon", name + ".ico")
            with open(path, "wb") as f:
                f.write(data.getvalue())
            print(path)


if __name__ == "__main__":
    main()
