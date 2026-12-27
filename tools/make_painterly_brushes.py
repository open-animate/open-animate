"""Makes the pictures of the brushes in the Dry Media, Painterly and Texture groups (data/brushes/Brush Shapes) and the
papers Rough Canvas, Rough Paper, Drawn Dots and Cross Hatch (data/brushes/Grains) from two packs David Revoy released
as CC0 (public domain):

  python tools/make_painterly_brushes.py <brush bundle> <texture pack folder>

The bundle is Deevad_25.01.bundle from https://www.davidrevoy.com/article1060, a zip; the texture pack is
https://www.davidrevoy.com/article156, unpacked. The pictures are his: they are only read out of their files, trimmed,
padded square, made 256 pixels at most and saved as grey PNGs, dark where paint goes. data/brushes/CREDITS.md says
where each came from. Needs Pillow."""
import io
import os
import struct
import sys
import zipfile

from PIL import Image, ImageChops, ImageOps

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "data", "brushes")
SIZE = 256

# The shape's name: the bundle's file.
SHAPES = {
    "Chalk": "chalk.png",
    "Chalk Block": "chalk_chisel_random.gih",
    "Charcoal Rock": "rock_pitted-fixed.gih",
    "Sparse Chalk": "chalk_sparse.png",
    "Bristle Dab": "impressionism_brush.gih",
    "Flat Bristles": "chisel_streaks.png",
    "Dry Paint": "deevad-painterly-brush-tip_2023C.png",
    "Dabbed Paint": "deevad-202210C_compact-fix.gih",
    "Splats": "splats_large.gih",
    "Speckles": "bristles_circle_medium.png",
    "Scratches": "scratches_rough.gih",
    "Sponge": "square_rough_lightgrey.png",
    "Leaves": "vegetal_stylised.gih",
}
BUNDLE_GRAINS = {"Rough Canvas": "02_rough-canvas.png", "Rough Paper": "2022-04_paper-grain_B.png"}
PACK_GRAINS = {"Drawn Dots": "deevad_10_drawed_dotted.png", "Cross Hatch": "deevad_09_drawed_crosshatched.png"}


def on_white(image):
    """Grey, what is see-through white."""
    image = image.convert("RGBA")
    page = Image.new("RGBA", image.size, "white")
    page.alpha_composite(image)
    return page.convert("L")


def stamp(data, at):
    """One picture of a .gih at `at`, and where the next starts: a big-endian header, then its pixels."""
    header, _, w, h, depth = struct.unpack(">5I", data[at:at + 20])
    start, end = at + header, at + header + w * h * depth
    if depth == 1:  # how much paint: 255 is full
        return ImageOps.invert(Image.frombytes("L", (w, h), data[start:end])), end
    return on_white(Image.frombytes("RGBA", (w, h), data[start:end])), end


def pictures(name, data):
    if name.endswith(".png"):
        return [on_white(Image.open(io.BytesIO(data)))]
    count, at = 1, 0
    if name.endswith(".gih"):  # a line for its name, a line starting with how many there are, then each
        first = data.index(b"\n")
        second = data.index(b"\n", first + 1)
        count, at = int(data[first + 1:second].split()[0]), second + 1
    found = []
    for _ in range(count):
        image, at = stamp(data, at)
        found.append(image)
    return found


def squared(images):
    """All trimmed to the same box (what any of them paints), so they stay in step, and centred on a white square."""
    ink = Image.new("L", images[0].size, 0)
    for image in images:
        ink = ImageChops.lighter(ink, ImageOps.invert(image).point(lambda v: v if v > 8 else 0))
    box = ink.getbbox()
    w, h = box[2] - box[0], box[3] - box[1]
    side = max(w, h) + 4
    for image in images:
        page = Image.new("L", (side, side), 255)
        page.paste(image.crop(box), ((side - w) // 2, (side - h) // 2))
        yield page if side <= SIZE else page.resize((SIZE, SIZE), Image.LANCZOS)


def main(bundle, pack):
    with zipfile.ZipFile(bundle) as z:
        for name, file in SHAPES.items():
            folder = os.path.join(OUT, "Brush Shapes", name)
            os.makedirs(folder, exist_ok=True)
            for i, image in enumerate(squared(pictures(file, z.read("brushes/" + file))), 1):
                image.save(os.path.join(folder, f"{name} {i}.png"), optimize=True)
        papers = {n: z.read("patterns/" + f) for n, f in BUNDLE_GRAINS.items()}
    for name, file in PACK_GRAINS.items():
        with open(os.path.join(pack, file), "rb") as f:
            papers[name] = f.read()
    for name, data in papers.items():
        # Their greys spread over the whole range, so each prints as strongly as the app's own papers.
        paper = ImageOps.autocontrast(on_white(Image.open(io.BytesIO(data))), cutoff=1)
        paper.save(os.path.join(OUT, "Grains", name + ".png"), optimize=True)


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
