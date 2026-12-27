"""Makes the 6B Pencil brush's stamps (data/brushes/Brush Shapes/Soft Lead): four tall blocks of soft lead, about half
as wide as they are tall, their edges dragged and streaky as a dry pencil's, the inside solid but flecked with small
holes (specks, a few larger blots and short scratches) where the lead skipped. Each is from its own seed. The paper's
tooth comes from the brush's grain (Pencil Paper, tools/make_grain.py).

  python tools/make_soft_lead_brush.py [out_folder] [--preview]

--preview also writes preview.png there: strokes stamped along a wave, each stamp turned with the line. Needs numpy
and Pillow."""
import math
import os
import random
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

SIZE = 256
HERE = os.path.dirname(os.path.abspath(__file__))
args = [a for a in sys.argv[1:] if not a.startswith("--")]
OUT = args[0] if args else os.path.join(HERE, "..", "data", "brushes", "Brush Shapes", "Soft Lead")


def blur(a, r):
    return np.asarray(Image.fromarray((np.clip(a, 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(r)),
                      np.float32) / 255


def streaks(rng, along_y, length, across=1.0):
    """Noise drawn out into streaks: blurred `length` pixels one way and `across` the other (a dry edge dragged
    along), by a Gaussian in frequency space."""
    f = np.fft.fftfreq(SIZE)
    fx, fy = np.meshgrid(f, f)
    sy, sx = (length, across) if along_y else (across, length)
    kernel = np.exp(-2 * np.pi ** 2 * ((fx * sx) ** 2 + (fy * sy) ** 2))
    s = np.fft.ifft2(np.fft.fft2(rng.standard_normal((SIZE, SIZE))) * kernel).real
    return (s - s.mean()) / (s.std() + 1e-6)


def holes(rng):
    """Where the lead skipped (1: a hole): specks, a few blots, short scratches and one spray of fine dots."""
    img = Image.new("L", (SIZE, SIZE), 0)
    d = ImageDraw.Draw(img)
    for _ in range(int(rng.integers(260, 360))):
        x, y = rng.uniform(0, SIZE, 2)
        r = rng.choice([0.6, 0.9, 1.2, 1.6, 2.2], p=[0.35, 0.3, 0.2, 0.1, 0.05])
        d.ellipse((x - r, y - r, x + r, y + r), fill=int(rng.uniform(150, 255)))
    for _ in range(int(rng.integers(5, 10))):
        x, y = rng.uniform(0, SIZE, 2)
        r = rng.uniform(2.5, 4.5)
        d.ellipse((x - r, y - r * rng.uniform(0.6, 1.0), x + r, y + r), fill=255)
        if rng.random() < 0.4:  # a blot with a run off it
            a = rng.uniform(0, 2 * math.pi)
            ln = rng.uniform(8, 20)
            d.line((x, y, x + ln * math.cos(a), y + ln * math.sin(a)), fill=230, width=2)
    for _ in range(int(rng.integers(50, 80))):
        x, y = rng.uniform(0, SIZE, 2)
        a = rng.uniform(0, 2 * math.pi)
        ln = rng.uniform(3, 10)
        d.line((x, y, x + ln * math.cos(a), y + ln * math.sin(a)), fill=int(rng.uniform(70, 160)), width=1)
    cx, cy = rng.uniform(0.25, 0.75) * SIZE, rng.uniform(0.25, 0.75) * SIZE
    for _ in range(140):
        x, y = cx + rng.normal(0, 9), cy + rng.normal(0, 9)
        d.point((x, y), fill=int(rng.uniform(120, 230)))
    return blur(np.asarray(img, np.float32) / 255, 0.5)


def dab(seed):
    """Coverage 0..1."""
    rng = np.random.default_rng(seed)
    y, x = np.mgrid[0:SIZE, 0:SIZE].astype(np.float32)
    c = (SIZE - 1) / 2
    u, v = np.abs(x - c) / (SIZE / 2), np.abs(y - c) / (SIZE / 2)
    # How far inside each pair of sides (fractions of the half size): the block is 0.47 wide and 0.82 tall.
    side = 0.47 - u
    end = 0.82 - v
    rough = streaks(rng, True, 3, 3)
    side = side + 0.03 * streaks(rng, True, 14, 1.2) + 0.012 * rough
    end = end + 0.025 * streaks(rng, False, 12, 1.2) + 0.012 * rough
    edge = np.minimum(side, end)
    # A frayed rim: solid inside, broken into streaks over its last few hundredths.
    fray = np.clip((edge + 0.02) / 0.06, 0, 1)
    rim = np.clip(0.5 + 0.6 * streaks(rng, True, 10, 1.0), 0, 1)
    cov = np.where(edge > 0.04, 1.0, fray * np.where(edge > 0.0, 0.6 + 0.4 * rim, rim))
    return np.clip(cov * (1 - holes(rng)), 0, 1)


def main():
    dabs = [dab(s) for s in range(4)]
    os.makedirs(OUT, exist_ok=True)
    for i, d in enumerate(dabs):
        Image.fromarray(((1 - d) * 255).astype(np.uint8), "L").save(os.path.join(OUT, f"Soft Lead {i + 1}.png"))
    if "--preview" in sys.argv:
        W, H = 900, 160
        rows = []
        for width_px in (10, 18, 32):
            canvas = np.zeros((H, W), np.float32)
            rng = random.Random(1)
            for i, x0 in enumerate(np.arange(40, W - 40, 0.12 * width_px)):
                yy = H / 2 + 40 * math.sin(x0 / 140)
                turn = math.degrees(math.atan(40 / 140 * math.cos(x0 / 140)))
                size = max(2, int(width_px))
                img = Image.fromarray((dabs[i % 4] * 255).astype(np.uint8)).rotate(turn + rng.uniform(-23, 23))
                d = np.asarray(img.resize((size, size), Image.BILINEAR), np.float32) / 255 * 0.3
                x1, y1 = int(x0 - size / 2), int(yy - size / 2)
                sub = canvas[y1:y1 + size, x1:x1 + size]
                canvas[y1:y1 + size, x1:x1 + size] = 1 - (1 - sub) * (1 - d)
            rows.append(canvas)
        img = np.vstack(rows)
        ink, paper = np.array([45, 45, 50], np.float32), np.array([245, 243, 236], np.float32)
        rgb = paper * (1 - img[..., None]) + ink * img[..., None]
        Image.fromarray(rgb.astype(np.uint8)).save(os.path.join(OUT, "preview.png"))


if __name__ == "__main__":
    main()
