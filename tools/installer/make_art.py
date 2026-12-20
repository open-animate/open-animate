"""Draws the installer's pictures (tools/installer/art/*.svg, at twice their size) as PNGs at each display scale the
installer comes with: <name>_<percent>.png. tools/package_windows.py calls it. Needs Edge, and Pillow."""

import base64
import os
import re
import subprocess
import sys
import tempfile

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
PERCENTS = (100, 125, 150, 175, 200, 250, 300)
BROWSERS = (r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
            r"C:\Program Files\Microsoft\Edge\Application\msedge.exe")

# Under the pointer a button is lighter: the app's button.hover, and the green brought up as much.
HOVER = {"#414248": "#4C4D53", "#32B78D": "#45C79E"}
RAINBOW = ("#44C79A", "#51C1BB", "#6B9AD6", "#7A76DF", "#8B56DD", "#A34EC8", "#AF4DBC", "#E95781", "#F8657F")
BACK, TRACK = "#25262B", "#18191E"


# The messages' buttons, written in the app's font (dark on green a little heavier, as the drawn ones are): name,
# words, width, colours.
GREY, GREEN = ("#414248", "#E6E6E6"), ("#32B78D", "#1D1E23")
WRITTEN = (("ok", "OK", 168, GREEN), ("retry", "Try Again", 192, GREEN), ("stop", "Stop", 168, GREY),
           ("continue", "Continue", 184, GREEN))


def written(words, width, colours):
    return ('<svg width="%d" height="64" viewBox="0 0 %d 64" xmlns="http://www.w3.org/2000/svg">'
            '<rect width="%d" height="64" rx="8" fill="%s"/><text x="%d" y="41.5" text-anchor="middle" '
            'font-family="OAInter" font-size="26" fill="%s" stroke="%s" stroke-width="%g">%s</text></svg>'
            % (width, width, width, colours[0], width // 2, colours[1], colours[1],
               0.3 if colours is GREEN else 0, words))


def svgs():
    """Every picture as SVG text."""
    out = {}
    drawn = [(name[:-4], open(os.path.join(HERE, "art", name), encoding="utf-8").read())
             for name in sorted(os.listdir(os.path.join(HERE, "art")))]
    drawn += [("button_" + name, written(words, width, colours)) for name, words, width, colours in WRITTEN]
    for stem, svg in drawn:
        out[stem] = svg
        if stem.startswith("button_"):
            over = svg
            for plain, hover in HOVER.items():
                over = re.sub(plain, hover, over, flags=re.I)
            assert over != svg, stem
            out[stem + "_hover"] = over
    # Reached with Tab, each has a light ring inside its round corners.
    for stem, svg in list(out.items()):
        if stem.startswith(("button_", "check_")) and not stem.endswith("_hover"):
            w, h = (int(v) for v in re.search(r'width="(\d+)" height="(\d+)"', svg).groups())
            out[stem + "_focus"] = svg.replace("</svg>", (
                '<rect x="1.5" y="1.5" width="%d" height="%d" rx="6.5" fill="none" stroke="#E6E6E6" stroke-width="3"/>'
                '</svg>') % (w - 3, h - 3))
    # The progress bar is a stretched rainbow between rounded ends: each end is the corner outside it, in what is
    # behind (the window at the bar's own ends, the empty bar at the end of what is done).
    stops = "".join('<stop offset="%g" stop-color="%s"/>' % (i / (len(RAINBOW) - 1), c) for i, c in enumerate(RAINBOW))
    out["rainbow"] = ('<svg width="1104" height="16" viewBox="0 0 1104 16" xmlns="http://www.w3.org/2000/svg"><defs>'
                      '<linearGradient id="r">%s</linearGradient></defs><rect width="1104" height="16" fill="url(#r)"/>'
                      '</svg>' % stops)
    end = ('<svg width="8" height="16" viewBox="0 0 8 16" xmlns="http://www.w3.org/2000/svg">'
           '<path d="%s" fill="%s"/></svg>')
    out["bar_left"] = end % ("M0 0H8A8 8 0 0 0 8 16H0Z", BACK)
    out["bar_right"] = end % ("M8 0H0A8 8 0 0 1 0 16H8Z", BACK)
    out["bar_done"] = end % ("M8 0H0A8 8 0 0 1 0 16H8Z", TRACK)
    return out


def make(folder):
    browser = next((b for b in BROWSERS if os.path.exists(b)), None)
    if not browser:
        sys.exit("Needs Edge to draw the installer's pictures")
    os.makedirs(folder, exist_ok=True)
    pictures = svgs()
    font = base64.b64encode(open(os.path.join(HERE, "..", "..", "data", "fonts", "Inter-Regular.ttf"), "rb").read())
    style = ("<style>@font-face{font-family:OAInter;src:url(data:font/ttf;base64,%s)}</style>" % font.decode())
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as work:
        jobs = []
        for percent in PERCENTS:
            # One page per scale with every picture under the last, cut apart afterwards.
            html, places, y = [style + "<body style='margin:0'>"], [], 0
            for name, svg in pictures.items():
                w, h = (int(v) for v in re.search(r'width="(\d+)" height="(\d+)"', svg).groups())
                pw, ph = round(w * percent / 200), round(h * percent / 200)
                svg = re.sub(r'width="\d+" height="\d+"', 'width="%d" height="%d" preserveAspectRatio="none"' % (pw, ph),
                             svg, count=1)
                # Ids are the page's, not each picture's.
                svg = re.sub(r'(id="|url\(#|href="#)', lambda m: m.group(1) + name + "_", svg)
                html.append("<div style='position:absolute;left:0;top:%dpx;line-height:0'>%s</div>" % (y, svg))
                places.append((name, y, pw, ph))
                y += ph + 4
            page = os.path.join(work, "%d.html" % percent)
            shot = os.path.join(work, "%d.png" % percent)
            with open(page, "w", encoding="utf-8") as f:
                f.write("".join(html))
            run = subprocess.Popen([browser, "--headless=new", "--disable-gpu", "--hide-scrollbars",
                                    "--force-device-scale-factor=1", "--default-background-color=00000000",
                                    "--user-data-dir=" + os.path.join(work, "profile%d" % percent),
                                    "--window-size=%d,%d" % (max(600, 6 * percent), y + 100), "--screenshot=" + shot, page],
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            jobs.append((percent, run, shot, places))
        for percent, run, shot, places in jobs:
            run.wait(60)
            sheet = Image.open(shot).convert("RGBA")
            for name, y, w, h in places:
                sheet.crop((0, y, w, y + h)).save(os.path.join(folder, "%s_%d.png" % (name, percent)), optimize=True)


if __name__ == "__main__":
    make(sys.argv[1])
