#!/usr/bin/env python3
"""Paints the first Colibri wallpaper: system/wallpapers/1-colibri.png (2560 x 1600).
Soft colour clouds like the glass look, with a big, quiet hummingbird
(from the Colibri font) flying towards a flower, and its flight path.

No grain: the system adds it when it unpacks the picture (see tools/wallpapers.py,
which also paints the other wallpapers).

Usage:  python3 tools/wallpaper.py [system/fonts/Colibri.ttf system/wallpapers/1-colibri.png]"""
import os
import math
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

W, H = 2560, 1600


def main():
    y, x = np.mgrid[0:H, 0:W].astype(np.float32)
    # base: deep teal top left -> violet -> rose bottom right
    t = (x / W * 0.6 + y / H * 0.4)
    stops = [(0.0, (16, 92, 110)), (0.45, (74, 52, 150)), (0.75, (120, 60, 150)), (1.0, (160, 70, 110))]
    img = np.zeros((H, W, 3), np.float32)
    for (t0, c0), (t1, c1) in zip(stops, stops[1:]):
        m = np.clip((t - t0) / (t1 - t0), 0, 1)
        sel = (t >= t0) & (t <= t1)
        for k in range(3):
            img[..., k] = np.where(sel, c0[k] + (c1[k] - c0[k]) * m, img[..., k])
    # colour clouds
    for cx, cy, r, c, a in ((0.18, 0.30, 0.42, (40, 200, 190), 0.55), (0.70, 0.18, 0.38, (130, 110, 255), 0.45),
                            (0.85, 0.85, 0.45, (255, 110, 150), 0.40), (0.30, 0.95, 0.40, (60, 110, 230), 0.45),
                            (0.55, 0.55, 0.30, (200, 140, 255), 0.25)):
        d = np.hypot(x - cx * W, y - cy * H) / (r * W)
        k = np.clip(1 - d, 0, 1) ** 2 * a
        for i in range(3):
            img[..., i] = img[..., i] * (1 - k) + c[i] * k
    base = Image.fromarray(np.clip(img, 0, 255).astype(np.uint8))

    # the hummingbird, its flight path and a flower -- white, very quiet
    layer = Image.new("L", (W, H), 0)
    d = ImageDraw.Draw(layer)
    # flight path: a soft arc that ends at the bird's tail
    p0, p1, p2 = (260, 1300), (950, 280), (1650, 790)
    path = [tuple((1 - t) ** 2 * p0[k] + 2 * (1 - t) * t * p1[k] + t * t * p2[k] for k in range(2))
            for t in (i / 80 for i in range(81))]
    for i in range(len(path) - 1):
        if i % 3 != 2:                                    # dotted line
            d.line([path[i], path[i + 1]], fill=70, width=5)
    font = ImageFont.truetype(sys.argv[1], 620)
    d.text((1560, 330), "", font=font, fill=120)
    font2 = ImageFont.truetype(sys.argv[1], 300)
    d.text((2180, 980), "", font=font2, fill=80)
    glow = layer.filter(ImageFilter.GaussianBlur(26))
    sharp = layer.filter(ImageFilter.GaussianBlur(1.2))
    white = Image.new("RGB", (W, H), (255, 255, 255))
    base = Image.composite(white, base, glow.point(lambda v: v * 0.35))
    base = Image.composite(white, base, sharp.point(lambda v: v * 0.55))
    base.save(sys.argv[2], optimize=True)
    print("  Wallpaper  %s" % sys.argv[2])


if __name__ == "__main__":
    if len(sys.argv) < 3:
        here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        sys.argv[1:] = [os.path.join(here, "system", "fonts", "Colibri.ttf"), os.path.join(here, "system", "wallpapers", "1-colibri.png")]
    main()
