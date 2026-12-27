"""Writes the app's icons (scripts/icons) as plain SVGs that any SVG reader draws as the app does, for design programs
that import SVG and for previews outside the app.

  python tools/icons_plain_svg.py <out_folder>

writes <out_folder>/plain (scripts/icons/*.svg) and <out_folder>/toolbar (scripts/icons/toolbar/*.svg).

The app reads its icons in two ways of its own (ui_icon and the toolbar's layered pictures, src/ui/icons.cc), which an
ordinary SVG reader doesn't know:
- A plain icon is white where it draws and black where it cuts out what was drawn before it. One with black in it is
  written as its whole picture made a luminance mask over a white square, so the black parts are holes; the others are
  written as they are. Comments are left out.
- A toolbar icon is a stack of layers, one `<g data-layer=...>` a line: "colour" layers drawn as they are, "mono" layers
  whose white and black are how much they cover, tinted by their `data-mono` colour, and a `data-mask` naming a
  `<mask>` line whose brightness the layer is multiplied by. Each mono layer is written as its tint over a square under
  a luminance mask of the layer, and each data-mask as a luminance mask round the layer.
The theme's colours aren't applied: white stays white and each part keeps the colour it is drawn with in its file."""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
ICONS = ROOT / "scripts" / "icons"


def view_box(head):
    m = re.search(r'viewBox="([^"]+)"', head)
    return [float(v) for v in m.group(1).replace(",", " ").split()]


def luminance_mask(id_, body, vb):
    x, y, w, h = vb
    return (f'<mask id="{id_}" maskUnits="userSpaceOnUse" maskContentUnits="userSpaceOnUse" '
            f'style="mask-type:luminance" x="{x}" y="{y}" width="{w}" height="{h}">{body}</mask>')


def square(vb, fill, extra=""):
    x, y, w, h = vb
    return f'<rect x="{x}" y="{y}" width="{w}" height="{h}" fill="{fill}"{extra}/>'


def plain_icon(text):
    """A plain icon, its black parts made holes."""
    text = re.sub(r"<!--.*?-->", "", text, flags=re.S)
    if not re.search(r"#000\b|#000000\b", text):
        return text
    head = re.match(r"\s*(<svg[^>]*>)", text).group(1)
    body = text[text.index(head) + len(head):text.rindex("</svg>")]
    vb = view_box(head)
    # Black behind it all: where nothing is drawn nothing shows.
    cut = luminance_mask("cut", square(vb, "#000") + body, vb)
    return f'{head}<defs>{cut}</defs>{square(vb, "#fff", " mask=\"url(#cut)\"")}</svg>'


def toolbar_icon(text):
    """A toolbar icon's layers, each made plain."""
    head, defs, masks, layers = "", [], {}, []
    for line in text.splitlines():
        line = line.rstrip("\r")
        if line.startswith("<svg"):
            head = line
        elif line.startswith("<defs>"):
            defs.append(line[len("<defs>"):line.rindex("</defs>")])
        elif line.startswith('<mask id="'):
            end = line.index(">")
            masks[re.search(r'id="([^"]+)"', line[:end]).group(1)] = line[end + 1:line.rindex("</mask>")]
        elif line.startswith('<g data-layer="'):
            end = line.index(">")
            tag = line[:end]

            def attr(name):
                m = re.search(fr' {name}="([^"]*)"', tag)
                return m.group(1) if m else ""

            layers.append((attr("data-layer") == "mono", attr("data-mono"), attr("data-mask"),
                           line[end + 1:line.rindex("</g>")]))
    vb = view_box(head)
    out_defs = "".join(defs) + "".join(luminance_mask(k, v, vb) for k, v in masks.items())
    parts = []
    for i, (mono, tint, mask, body) in enumerate(layers):
        if mono:
            out_defs += luminance_mask(f"mono{i}", body, vb)
            layer = square(vb, tint or "#ffffff", f' mask="url(#mono{i})"')
        else:
            layer = f"<g>{body}</g>"
        parts.append(f'<g mask="url(#{mask})">{layer}</g>' if mask else layer)
    return f'{head}<defs>{out_defs}</defs>{"".join(parts)}</svg>'


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    out = pathlib.Path(sys.argv[1])
    counts = {}
    for kind, folder, make in (("plain", ICONS, plain_icon), ("toolbar", ICONS / "toolbar", toolbar_icon)):
        (out / kind).mkdir(parents=True, exist_ok=True)
        files = sorted(folder.glob("*.svg"))
        for f in files:
            (out / kind / f.name).write_text(make(f.read_text(encoding="utf-8")), encoding="utf-8", newline="\n")
        counts[kind] = len(files)
    print(f"{counts['plain']} plain icons and {counts['toolbar']} toolbar icons written to {out}")


if __name__ == "__main__":
    main()
