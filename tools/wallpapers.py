#!/usr/bin/env python3
"""Paints the extra Colibri wallpapers into system/wallpapers/ (2560 x 1600 each):

    2-night.png     deep night sky, a big moon, the hummingbird as a silhouette
    3-morning.png   light morning: soft sky, sun haze, a coloured hummingbird at a flower
    4-waves.png     abstract layered waves in the Colibri colours

(1-colibri.png, the first wallpaper, comes from tools/wallpaper.py.)
The number in front is what Settings stores (system.wallpaper); build.py packs
every picture for the stick and makes the small previews for Settings.

Usage:  python3 tools/wallpapers.py [night|morning|waves ...]   (default: all)"""
import math
import os
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

W, H = 2560, 1600
HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONT = os.path.join(HERE, "system", "fonts", "Colibri.ttf")
OUT = os.path.join(HERE, "system", "wallpapers")
BIRD, FLOWER = "", ""

Y, X = np.mgrid[0:H, 0:W].astype(np.float32)


# --- little helpers -----------------------------------------------------------
def gradient(t, stops):
    """t (array, 0..1) through colour stops [(pos, (r, g, b)), ...] -> H x W x 3"""
    pos = [s[0] for s in stops]
    return np.stack([np.interp(t, pos, [s[1][k] for s in stops]) for k in range(3)], -1).astype(np.float32)


def over(img, colour, alpha):
    """paint colour (rgb tuple or H x W x 3) over img with alpha (H x W, 0..1)"""
    a = np.clip(alpha, 0, 1)[..., None]
    c = np.asarray(colour, np.float32)
    img *= 1 - a
    img += c * a


def glow(cx, cy, r, power=2.0):
    """soft round light: 1 in the middle, 0 at radius r"""
    return np.clip(1 - np.hypot(X - cx, Y - cy) / r, 0, 1) ** power


def glyph(ch, size, x, y, blur=0.0):
    """a character of the Colibri font as a mask 0..1"""
    m = Image.new("L", (W, H), 0)
    ImageDraw.Draw(m).text((x, y), ch, font=ImageFont.truetype(FONT, size), fill=255)
    if blur:
        m = m.filter(ImageFilter.GaussianBlur(blur))
    return np.asarray(m, np.float32) / 255


def smoothstep(e0, e1, v):
    t = np.clip((v - e0) / (e1 - e0), 0, 1)
    return t * t * (3 - 2 * t)


def finish(img, name):
    """save -- without grain: the system adds it when it unpacks the picture
    (with grain baked in, the packed picture would be five times bigger)"""
    out = np.clip(img + 0.5, 0, 255).astype(np.uint8)
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, name)
    Image.fromarray(out).save(path, optimize=True)
    print("  Wallpaper  %s" % os.path.relpath(path, HERE))


# --- For the stick (build.py) -------------------------------------------------------
THUMB_W, THUMB_H = 320, 200          # the preview in Settings (scaled down there)


def qoi_encode(img):
    """RGB picture -> QOI bytes (qoiformat.org). Only the ops RUN, DIFF, LUMA and RGB:
    each depends only on the pixel before, so numpy does it all at once."""
    h, w, _ = img.shape
    p = img.reshape(-1, 3).astype(np.int16)
    prev = np.vstack([np.zeros((1, 3), np.int16), p[:-1]])
    d = (p - prev + 128) % 256 - 128
    dr, dg, db = d[:, 0], d[:, 1], d[:, 2]
    same = (dr == 0) & (dg == 0) & (db == 0)
    diff = ~same & (dr >= -2) & (dr <= 1) & (dg >= -2) & (dg <= 1) & (db >= -2) & (db <= 1)
    drg, dbg = dr - dg, db - dg
    luma = ~same & ~diff & (dg >= -32) & (dg <= 31) & (drg >= -8) & (drg <= 7) & (dbg >= -8) & (dbg <= 7)
    rgb = ~same & ~diff & ~luma
    # runs: one byte per 62 equal pixels, and one at the end of each run
    n = len(p)
    idx = np.arange(n)
    start = same & ~np.concatenate([[False], same[:-1]])
    run_start = np.maximum.accumulate(np.where(start, idx, 0))
    pos = idx - run_start                                   # place inside its run
    last = same & ~np.concatenate([same[1:], [False]])
    run_byte = same & ((pos % 62 == 61) | last)
    size = np.where(run_byte, 1, 0) + np.where(diff, 1, 0) + np.where(luma, 2, 0) + np.where(rgb, 4, 0)
    off = np.cumsum(size) - size
    out = np.zeros(int(size.sum()), np.uint8)
    out[off[run_byte]] = (0xC0 | (pos[run_byte] % 62)).astype(np.uint8)
    out[off[diff]] = (0x40 | (dr[diff] + 2) << 4 | (dg[diff] + 2) << 2 | (db[diff] + 2)).astype(np.uint8)
    out[off[luma]] = (0x80 | (dg[luma] + 32)).astype(np.uint8)
    out[off[luma] + 1] = ((drg[luma] + 8) << 4 | (dbg[luma] + 8)).astype(np.uint8)
    o = off[rgb]
    out[o] = 0xFE
    for k in range(3):
        out[o + 1 + k] = p[rgb, k].astype(np.uint8)
    head = b"qoif" + w.to_bytes(4, "big") + h.to_bytes(4, "big") + bytes((3, 0))
    return head + out.tobytes() + bytes(7) + b"\x01"


def pack_for_stick(src, dst):
    """system/wallpapers/<nr>-<name>.png -> <dst>/<nr>-<name>.qoi (the picture, packed) and
    <dst>/<nr>-<name>.png (the small preview for Settings)"""
    os.makedirs(dst, exist_ok=True)
    for name in sorted(os.listdir(src)):
        if not name.endswith(".png") or not name.split("-")[0].isdigit():
            continue
        img = Image.open(os.path.join(src, name)).convert("RGB")
        if img.width > 2560:
            img = img.resize((2560, img.height * 2560 // img.width), Image.LANCZOS)
        data = qoi_encode(np.asarray(img))
        open(os.path.join(dst, name[:-4] + ".qoi"), "wb").write(data)
        img.resize((THUMB_W, THUMB_H), Image.LANCZOS).save(os.path.join(dst, name), optimize=True)
        print("  Wallpaper  %-14s %d KB" % (name[:-4], len(data) // 1024))


# --- Night ----------------------------------------------------------------------
def night():
    rng = np.random.default_rng(11)
    t = Y / H
    img = gradient(t, [(0.0, (5, 8, 24)), (0.55, (13, 17, 48)), (0.85, (30, 22, 72)), (1.0, (44, 26, 86))])
    # haze of colour, very quiet: teal on the left, violet low on the right
    over(img, (24, 120, 140), glow(0.10 * W, 0.95 * H, 0.55 * W, 2.2) * 0.45)
    over(img, (110, 60, 190), glow(0.92 * W, 1.05 * H, 0.60 * W, 2.0) * 0.40)
    # aurora: two ribbons that curve across the sky; soft rays reach upwards,
    # brighter and weaker along the way (smoothed random numbers, not a pattern)
    def noise1d(sigma, seed):
        n = np.random.default_rng(seed).normal(0, 1, W + 8 * sigma)
        k = np.exp(-0.5 * (np.arange(-4 * sigma, 4 * sigma + 1) / sigma) ** 2)
        n = np.convolve(n, k / k.sum(), "same")[4 * sigma:4 * sigma + W]
        return (n / n.std()).astype(np.float32)[None, :]
    for base, amp, f, ph, col, a, seed in ((0.27, 0.10, 4.2, 0.4, (40, 220, 190), 0.42, 21),
                                           (0.36, 0.07, 3.4, 2.4, (130, 110, 255), 0.26, 22)):
        cy = H * (base + amp * np.sin(X / W * f + ph) + 0.025 * np.sin(X / W * 9.1 + ph * 2))
        d = (Y - cy) / (0.045 * H)
        band = np.exp(-np.where(d < 0, d * d * 0.10, d * d * 1.4))       # long upwards, short downwards
        rays = np.clip(0.80 + 0.22 * noise1d(9, seed), 0.4, 1.2)
        along = np.clip(0.55 + 0.35 * noise1d(160, seed + 10), 0.1, 1.0)
        over(img, col, band * rays * along * a * smoothstep(0.0, 0.22, X / W) * smoothstep(1.0, 0.72, X / W))
    # stars: many tiny, a few bright ones with a soft glow; fewer near the hills
    stars = Image.new("L", (W, H), 0)
    sd = ImageDraw.Draw(stars)
    for _ in range(900):
        x, y = rng.uniform(0, W), rng.uniform(0, H) ** 1.0
        if rng.uniform() < y / H * 1.4:
            continue
        b = rng.uniform(40, 200)
        r = rng.choice([0.9, 1.2, 1.6, 2.2], p=[0.5, 0.3, 0.15, 0.05])
        sd.ellipse((x - r, y - r, x + r, y + r), fill=int(b))
    s = np.asarray(stars.filter(ImageFilter.GaussianBlur(0.7)), np.float32) / 255
    sg = np.asarray(stars.filter(ImageFilter.GaussianBlur(5)), np.float32) / 255
    over(img, (235, 240, 255), np.clip(s * 1.6 + sg * 0.8, 0, 1) * 0.85)
    # the moon: a big warm disc with a wide glow
    mx, my, mr = 0.69 * W, 0.40 * H, 270
    over(img, (180, 170, 255), glow(mx, my, mr * 4.2, 2.6) * 0.30)
    over(img, (255, 236, 210), glow(mx, my, mr * 1.8, 3.0) * 0.55)
    dist = np.hypot(X - mx, Y - my)
    disc = smoothstep(mr + 1.5, mr - 1.5, dist)
    moon = gradient(np.clip((Y - (my - mr)) / (2 * mr), 0, 1), [(0, (255, 248, 236)), (1, (246, 222, 200))])
    # faint "seas" on the moon
    for sx, sy, sr in ((-0.30, -0.20, 0.32), (0.25, 0.10, 0.26), (-0.05, 0.38, 0.22)):
        over(moon, (226, 206, 192), glow(mx + sx * mr, my + sy * mr, sr * mr, 1.2) * 0.30)
    over(img, moon, disc)
    # the hummingbird in front of the moon: a dark silhouette with a thin moonlit rim
    b = glyph(BIRD, 640, mx - 410, my - 400)
    rim = np.clip(glyph(BIRD, 640, mx - 410 - 3, my - 400 - 3, 1.2) - b, 0, 1)
    over(img, (255, 240, 220), rim * 0.5 * glow(mx, my, mr * 2.2, 1.0))
    over(img, (7, 9, 26), b)
    # soft hills at the bottom with a few flowers as silhouettes
    hill1 = H * (0.86 + 0.035 * np.sin(X / W * 3.1 + 0.6) + 0.015 * np.sin(X / W * 9.0))
    hill2 = H * (0.92 + 0.03 * np.sin(X / W * 2.3 + 2.0) + 0.012 * np.sin(X / W * 7.0 + 1.0))
    over(img, (14, 14, 42), smoothstep(hill1 - 1.5, hill1 + 1.5, Y))
    for fx, fs in ((0.12, 210), (0.175, 150), (0.86, 180)):           # standing on the hill
        x0, y0, x1, y1 = ImageFont.truetype(FONT, fs).getbbox(FLOWER)
        foot = H * (0.86 + 0.035 * math.sin(fx * 3.1 + 0.6) + 0.015 * math.sin(fx * 9.0))
        over(img, (14, 14, 42), glyph(FLOWER, fs, fx * W - (x0 + x1) / 2, foot - y1 + 12))
    over(img, (6, 7, 22), smoothstep(hill2 - 1.5, hill2 + 1.5, Y))
    finish(img, "2-night.png")


# --- Morning --------------------------------------------------------------------
def morning():
    t = Y / H
    img = gradient(t, [(0.0, (132, 182, 236)), (0.38, (196, 214, 244)), (0.62, (246, 218, 226)), (0.82, (255, 214, 196)),
                       (1.0, (252, 198, 176))])
    # the sun low on the left, a wide warm haze
    sx, sy = 0.24 * W, 0.70 * H
    over(img, (255, 236, 205), glow(sx, sy, 0.75 * W, 1.6) * 0.65)
    over(img, (255, 250, 236), glow(sx, sy, 0.22 * W, 2.0) * 0.85)
    over(img, (255, 255, 250), glow(sx, sy, 90, 1.2) * 0.9)
    # clouds: long soft streaks, lit warm from below
    rng = np.random.default_rng(5)
    for _ in range(14):
        cx, cy = rng.uniform(-0.1, 1.1) * W, rng.uniform(0.12, 0.62) * H
        lw, lh = rng.uniform(0.18, 0.42) * W, rng.uniform(0.018, 0.04) * H
        d = ((X - cx) / lw) ** 2 + ((Y - cy) / lh) ** 2
        a = np.exp(-d * 2.2) * rng.uniform(0.25, 0.5)
        col = (255, 247, 244) if cy > 0.4 * H else (250, 252, 255)
        over(img, col, a)
    # a light veil of colour on the right (the Colibri violet, very pale)
    over(img, (196, 170, 255), glow(1.0 * W, 0.15 * H, 0.65 * W, 2.0) * 0.30)
    # flower and hummingbird: brand colours, soft shadow
    fx, fy, fsz = 0.75 * W, 0.62 * H, 360
    bx, by, bsz = 0.47 * W, 0.20 * H, 620
    shadow = glyph(BIRD, bsz, bx + 18, by + 30, 22) * 0.20 + glyph(FLOWER, fsz, fx + 12, fy + 20, 18) * 0.16
    over(img, (120, 80, 130), shadow)
    fm = glyph(FLOWER, fsz, fx, fy)
    fcol = gradient(np.clip((Y - fy) / (fsz * 1.2), 0, 1), [(0, (240, 112, 150)), (0.55, (226, 96, 150)), (1, (80, 170, 140))])
    over(img, fcol, fm * 0.92)
    bm = glyph(BIRD, bsz, bx, by)
    bt = np.clip(((X - bx) / (bsz * 1.0)) * 0.7 + ((Y - by) / (bsz * 1.0)) * 0.5, 0, 1)
    bcol = gradient(bt, [(0, (20, 150, 160)), (0.45, (60, 110, 210)), (1, (120, 72, 200))])
    over(img, bcol, bm * 0.94)
    # a gentle highlight along the top of the bird
    hi = np.clip(bm - glyph(BIRD, bsz, bx + 4, by + 6), 0, 1)
    over(img, (255, 255, 255), hi * 0.35)
    # its path: a dotted, airy curve from the bottom left
    path = Image.new("L", (W, H), 0)
    pd = ImageDraw.Draw(path)
    p0, p1, p2 = (330, 1360), (720, 420), (bx + 40, by + 470)
    pts = [tuple((1 - u) ** 2 * p0[k] + 2 * (1 - u) * u * p1[k] + u * u * p2[k] for k in range(2)) for u in (i / 70 for i in range(71))]
    for i in range(len(pts) - 1):
        if i % 3 != 2:
            pd.line([pts[i], pts[i + 1]], fill=255, width=5)
    over(img, (255, 255, 255), np.asarray(path.filter(ImageFilter.GaussianBlur(1.0)), np.float32) / 255 * 0.55)
    finish(img, "3-morning.png")


# --- Waves ----------------------------------------------------------------------
def waves():
    t = Y / H
    img = gradient(t, [(0.0, (14, 16, 44)), (0.5, (26, 24, 74)), (1.0, (40, 26, 90))])
    over(img, (60, 40, 150), glow(0.75 * W, 0.1 * H, 0.7 * W, 2) * 0.5)
    u = X / W
    # back to front: (height, amplitude, waves, phase, colours left -> right)
    layers = [
        (0.30, 0.060, 1.10, 0.3, [(20, 120, 150), (60, 70, 170), (110, 60, 170)]),
        (0.42, 0.070, 1.35, 1.6, [(26, 150, 165), (64, 92, 210), (150, 70, 180)]),
        (0.54, 0.065, 1.20, 3.1, [(30, 175, 170), (80, 110, 230), (190, 80, 170)]),
        (0.66, 0.060, 1.50, 4.4, [(40, 196, 178), (100, 120, 240), (225, 96, 150)]),
        (0.78, 0.055, 1.30, 5.6, [(60, 210, 190), (130, 130, 245), (245, 120, 140)]),
        (0.90, 0.045, 1.60, 0.9, [(110, 225, 205), (170, 150, 250), (255, 150, 150)]),
    ]
    for i, (base, amp, k, ph, cols) in enumerate(layers):
        edge = H * (base + amp * np.sin(u * math.pi * 2 * k * 0.5 + ph) + amp * 0.35 * np.sin(u * math.pi * 2 * k * 1.3 + ph * 1.7))
        below = Y - edge
        # the shadow this layer throws on the one behind it
        over(img, (4, 4, 20), np.exp(-np.clip(-below, 0, None) / 60.0) * (below < 0) * 0.35)
        col = gradient(np.clip(u * 0.9 + (Y / H) * 0.15, 0, 1), [(0, cols[0]), (0.5, cols[1]), (1, cols[2])])
        # darker deeper down, a bright rim at the top edge
        depth = np.clip(below / (0.35 * H), 0, 1)
        col *= (1 - 0.45 * depth)[..., None]
        rim = np.exp(-np.clip(below, 0, None) / 10.0) * 0.55 + np.exp(-np.clip(below, 0, None) / 120.0) * 0.18
        col += (np.asarray((255, 255, 255), np.float32) - col) * rim[..., None] * (0.6 + 0.4 * i / len(layers))
        over(img, col, smoothstep(-1.2, 1.2, below))
    # a small white hummingbird above the waves, top right
    bm = glyph(BIRD, 300, 0.70 * W, 0.08 * H)
    over(img, (255, 255, 255), glyph(BIRD, 300, 0.70 * W, 0.08 * H, 20) * 0.30)
    over(img, (255, 255, 255), bm * 0.80)
    finish(img, "4-waves.png")


if __name__ == "__main__":
    which = sys.argv[1:] or ["night", "morning", "waves"]
    for w in which:
        {"night": night, "morning": morning, "waves": waves}[w]()
