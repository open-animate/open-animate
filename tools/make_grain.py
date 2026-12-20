"""Makes the grains that come with the app (data/brushes/Grains): pictures that tile seamlessly, white where a brush's
stamps show and dark where the paper's tooth keeps them off (the usual way grain pictures are read).

  python tools/make_grain.py [out_folder]

Charcoal: a rough paper's tooth, coarse pits and a faint fibre running one way, so charcoal skips over the hollows.
Pencil Paper: a soft pencil's paper (the 6B Pencil brush), mid grey all over: a felt of short fibres crossing every
way, lighter and darker ones, over a faint mottle, so the lead takes unevenly everywhere rather than skipping pits.
Noise is shaped in frequency space (FFT), which makes every picture repeat with no seam. Needs numpy and Pillow."""
import os
import sys

import math

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

SIZE = 512
HERE = os.path.dirname(os.path.abspath(__file__))
args = [a for a in sys.argv[1:] if not a.startswith("--")]
OUT = args[0] if args else os.path.join(HERE, "..", "data", "brushes", "Grains")


def periodic_noise(rng, size, low, high, stretch=1.0):
    """White noise kept to wavelengths between size/high and size/low pixels (a band), x frequencies scaled by
    `stretch` (above 1: features drawn out along y)."""
    f = np.fft.fftfreq(size) * size
    fx, fy = np.meshgrid(f * stretch, f)
    r = np.hypot(fx, fy)
    band = np.exp(-((np.log(np.maximum(r, 1e-6)) - np.log((low * high) ** 0.5)) ** 2) / (2 * np.log(high / low) ** 2 / 4))
    band[0, 0] = 0
    n = np.fft.ifft2(np.fft.fft2(rng.standard_normal((size, size))) * band).real
    return (n - n.mean()) / n.std()


def charcoal(seed=7):
    rng = np.random.default_rng(seed)
    pits = periodic_noise(rng, SIZE, 14, 48)
    tooth = periodic_noise(rng, SIZE, 40, 140)
    fibre = periodic_noise(rng, SIZE, 6, 24, stretch=5.0)
    h = 0.55 * pits + 0.3 * tooth + 0.25 * fibre
    h = (h - h.min()) / (h.max() - h.min())
    # High spots catch the charcoal (white), the hollows stay clear (dark), with a soft edge between.
    v = np.clip((h - 0.3) / 0.22, 0, 1) ** 0.7
    return (v * 255).astype(np.uint8)


def fibres(rng, count, length, width):
    """Short, slightly bent strokes at any angle (a little more often upright), each drawn at its eight neighbouring
    tiles' places too, so the picture wraps round with no seam."""
    img = Image.new("L", (SIZE, SIZE), 0)
    d = ImageDraw.Draw(img)
    for _ in range(count):
        x, y = rng.uniform(0, SIZE, 2)
        a = rng.normal(math.pi / 2, 0.9) if rng.random() < 0.4 else rng.uniform(0, math.pi)
        ln = rng.uniform(*length)
        bend = rng.normal(0, 0.25)
        pts = [(x + ln * t * math.cos(a + bend * t), y + ln * t * math.sin(a + bend * t)) for t in (-0.5, 0, 0.5)]
        shade = int(rng.uniform(90, 255))
        for dx in (-SIZE, 0, SIZE):
            for dy in (-SIZE, 0, SIZE):
                d.line([(px + dx, py + dy) for px, py in pts], fill=shade, width=width)
    return np.asarray(img.filter(ImageFilter.GaussianBlur(0.6)), np.float32) / 255


def pencil_paper(seed=11):
    rng = np.random.default_rng(seed)
    mottle = periodic_noise(rng, SIZE, 6, 16)
    fine = periodic_noise(rng, SIZE, 60, 200)
    light = fibres(rng, 5000, (5, 22), 1)
    dark = fibres(rng, 4000, (5, 18), 1)
    v = 0.4 + 0.035 * mottle + 0.04 * fine + 0.36 * light - 0.32 * dark
    return (np.clip(v, 0.04, 0.92) * 255).astype(np.uint8)


def main():
    os.makedirs(OUT, exist_ok=True)
    Image.fromarray(charcoal(), "L").save(os.path.join(OUT, "Charcoal.png"))
    Image.fromarray(pencil_paper(), "L").save(os.path.join(OUT, "Pencil Paper.png"))


if __name__ == "__main__":
    main()
