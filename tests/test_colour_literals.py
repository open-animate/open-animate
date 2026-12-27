"""Every colour the interface draws is a named colour (src/ui/ui_colors_list.hh), so a theme can change it: no colour is
written into the drawing code as a number. Allowed are colours worked out from others (any channel not a plain
number), fully see-through ones (nothing drawn), the white tint that draws an image as it is, and the black and white
of the iPad's QR code, which a camera must read.

The forms looked for: IM_COL32 with three plain numbers, IM_COL32_WHITE and IM_COL32_BLACK, shades of the accent
picked by number (theme_accent_shade(0x...)), and ImVec4 colours of four plain numbers.

Run with:  OpenAnimate --background --python tests/test_colour_literals.py
"""

import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src")

NUM = r"\s*(?:0x[0-9A-Fa-f]+|\d+(?:\.\d*)?f?)\s*"
IM_COL32 = re.compile(r"IM_COL32\(" + NUM + "," + NUM + "," + NUM + r",\s*([^;]*?)\)")
NAMED = re.compile(r"IM_COL32_(WHITE|BLACK)\b")
SHADE = re.compile(r"theme_accent_shade\(0x")
VEC4 = re.compile(r"ImVec4\((" + NUM + "),(" + NUM + "),(" + NUM + "),(" + NUM + r")\)")

# Files whose numbers are data, not colours drawn: the default theme's own values and the presets built from them.
SKIP_FILES = {"ui/theme_colors.hh", "ui/ui_colors_list.hh"}
# (file, text on the line or the two before it) that may draw a fixed colour, and why.
ALLOWED = [
    ("wm/ipad_link.cc", "AddRectFilled(at, ImVec2(at.x + side, at.y + side), IM_COL32_WHITE"),  # the QR code's paper
    ("wm/ipad_link.cc", "IM_COL32_BLACK"),  # the QR code's modules
]


def plain_zero(text):
    return text.strip().rstrip("f").strip() in ("0", "0.0", "0.", "0x0", "0x00")


def image_tint(lines, i):
    """A white tint passed to a draw of a picture: the picture as it is."""
    window = "".join(lines[max(0, i - 2): i + 1])
    return any(k in window for k in ("AddImage", "ui_icon(", "PrimQuadUV", "PrimRectUV"))


def problems():
    found = []
    for folder, _dirs, files in os.walk(SRC):
        for name in files:
            if not name.endswith((".cc", ".hh", ".h", ".cpp")):
                continue
            path = os.path.join(folder, name)
            rel = os.path.relpath(path, SRC).replace("\\", "/")
            if rel in SKIP_FILES or rel.startswith("web/"):
                continue
            with open(path, encoding="utf-8", errors="replace") as f:
                lines = f.readlines()
            for i, line in enumerate(lines):
                code = line.split("//")[0]
                window = "".join(lines[max(0, i - 2): i + 1])
                if any(rel == a and text in window for a, text in ALLOWED):
                    continue
                for m in IM_COL32.finditer(code):
                    alpha = m.group(1)
                    if plain_zero(alpha):
                        continue  # see-through: nothing drawn
                    white = re.match(r"IM_COL32\(\s*(255|0xff|0xFF)\s*,\s*(255|0xff|0xFF)\s*,\s*(255|0xff|0xFF)", m.group(0))
                    if white and image_tint(lines, i):
                        continue
                    found.append(f"{rel}:{i + 1}: {m.group(0)[:60]}")
                for m in NAMED.finditer(code):
                    if m.group(1) == "WHITE" and image_tint(lines, i):
                        continue
                    found.append(f"{rel}:{i + 1}: {m.group(0)}")
                if SHADE.search(code):
                    found.append(f"{rel}:{i + 1}: theme_accent_shade by number")
                for m in VEC4.finditer(code):
                    if all(plain_zero(m.group(k)) for k in range(1, 5)):
                        continue
                    found.append(f"{rel}:{i + 1}: {m.group(0)[:60]}")
    return found


found = problems()
assert not found, "colours drawn as numbers, not named colours:\n  " + "\n  ".join(found)
print("no colour literals: OK")

# The scan finds what it is meant to: each form, written as the drawing code would.
probe = [
    "dl->AddLine(a, b, IM_COL32(0x20, 0x20, 0x20, 170));",
    "dl->AddText(at, IM_COL32_WHITE, text);",
    "const ImU32 c = theme_accent_shade(0x6FB8FF);",
    "ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), \"x\");",
]
assert IM_COL32.search(probe[0]) and NAMED.search(probe[1]) and SHADE.search(probe[2]) and VEC4.search(probe[3])
assert not IM_COL32.search("IM_COL32(r, g, b, 255)")
assert plain_zero(IM_COL32.search("IM_COL32(0, 0, 0, 0)").group(1))
print("scan finds each form: OK")
