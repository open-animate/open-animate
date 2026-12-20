"""Makes the Graphite Pencil brush's stamps (data/brushes/Brush Shapes/Graphite Pencil): four soft, ragged rounds of
graphite grain, dark on white, each from its own seed so the brush (random order, any turn) never shows a repeat.

  python tools/make_graphite_brush.py [out_folder] [--preview]

--preview also writes preview.png there: strokes stamped as the app does (dabs building up, 20% spacing), to judge the
grain before trying it in the app. Needs numpy and Pillow."""
import math
import os
import random
import sys

import numpy as np
from PIL import Image, ImageFilter

SIZE = 128
HERE = os.path.dirname(os.path.abspath(__file__))
args = [a for a in sys.argv[1:] if not a.startswith("--")]
OUT = args[0] if args else os.path.join(HERE, "..", "data", "brushes", "Brush Shapes", "Graphite Pencil")


def blur(a, r):
    return np.asarray(Image.fromarray((a * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(r)), np.float32) / 255


def dab(seed):
    """Coverage 0..1: a round whose edge wobbles with the angle, holding grain that catches graphite only on its high
    spots (paper tooth), the white of the paper showing between."""
    rng = np.random.default_rng(seed)
    y, x = np.mgrid[0:SIZE, 0:SIZE].astype(np.float32)
    c = (SIZE - 1) / 2
    r = np.hypot(x - c, y - c) / (SIZE / 2)
    ang = np.arctan2(y - c, x - c)
    wob = sum(rng.uniform(0.02, 0.05) * np.sin(k * ang + rng.uniform(0, 6.28)) for k in (3, 5, 9, 14))
    body = np.clip((0.86 + wob - r) / 0.16, 0, 1)
    fine = blur(rng.random((SIZE, SIZE)).astype(np.float32), 0.6)
    coarse = blur(rng.random((SIZE, SIZE)).astype(np.float32), 2.0)
    g = 0.65 * fine + 0.35 * coarse
    g = (g - g.min()) / (g.max() - g.min())
    density = 0.5 * body
    cov = np.clip((g - (1 - density)) / 0.12, 0, 1) * (0.72 + 0.28 * g)
    return np.clip(cov * body, 0, 1)


dabs = [dab(s) for s in range(4)]
os.makedirs(OUT, exist_ok=True)
for i, d in enumerate(dabs):
    Image.fromarray(((1 - d) * 255).astype(np.uint8), "L").save(os.path.join(OUT, f"Graphite {i + 1}.png"))

if "--preview" in sys.argv:
    def stroke(width_px, spacing=0.2):
        W, H = 900, 160
        canvas = np.zeros((H, W), np.float32)
        rng = random.Random(1)
        xs = np.arange(40, W - 40, spacing * width_px)
        for i, x0 in enumerate(xs):
            yy = H / 2 + 40 * math.sin(x0 / 140)
            p = 0.4 + 0.6 * math.sin(math.pi * i / len(xs))
            size = max(2, int(width_px * (0.5 + 0.5 * p)))
            d = Image.fromarray((dabs[rng.randrange(4)] * 255).astype(np.uint8)).rotate(rng.uniform(0, 360))
            d = np.asarray(d.resize((size, size), Image.BILINEAR), np.float32) / 255 * p
            x1, y1 = int(x0 - size / 2), int(yy - size / 2)
            sub = canvas[y1:y1 + size, x1:x1 + size]
            canvas[y1:y1 + size, x1:x1 + size] = 1 - (1 - sub) * (1 - d)
        return canvas

    img = np.vstack([stroke(w) for w in (14, 22, 40)])
    ink, paper = np.array([45, 45, 50], np.float32), np.array([245, 243, 236], np.float32)
    rgb = paper * (1 - img[..., None]) + ink * img[..., None]
    Image.fromarray(rgb.astype(np.uint8)).save(os.path.join(OUT, "preview.png"))
