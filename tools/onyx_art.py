"""Draws Onyx's pictures: the app icon (apps/onyx/icon.png, 128 x 128) and the big stone for its
start screen (apps/onyx/data/cube.png, 512 x 512, see-through).

The stone: a cube of black onyx -- polished, a little light on its top, soft bands in the stone,
bright fine edges, a cool light from the side. It hints at a block without being anyone's logo.
Drawn 2-4 times larger and then shrunk, so every edge is smooth.

    python3 tools/onyx_art.py
"""
import math
import os

import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter

import icons                       # the plate (squircle) of the other app icons: tools/icons.py

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def cube_faces(cx, cy, size):
    """An isometric cube: the corners of its three visible faces (top, left, right)."""
    h = size / 2                    # half the width of the top rhombus
    q = size * 0.29                 # its half height (a little flatter than true isometric: calmer)
    d = size * 0.56                 # the height of the sides
    top = [(cx, cy - q * 2), (cx + h, cy - q), (cx, cy), (cx - h, cy - q)]
    left = [(cx - h, cy - q), (cx, cy), (cx, cy + d), (cx - h, cy + d - q)]
    right = [(cx, cy), (cx + h, cy - q), (cx + h, cy + d - q), (cx, cy + d)]
    return top, left, right


def poly_mask(n, pts):
    m = Image.new("L", (n, n), 0)
    ImageDraw.Draw(m).polygon(pts, fill=255)
    return m


def shade(n, pts, colour_at):
    """A face filled pixel by pixel: colour_at(x, y) -> (r, g, b) arrays over the whole picture."""
    ys, xs = np.mgrid[0:n, 0:n].astype(np.float32)
    rgb = np.clip(np.stack(colour_at(xs, ys), axis=-1), 0, 255).astype(np.uint8)
    face = Image.fromarray(rgb).convert("RGBA")
    face.putalpha(poly_mask(n, pts))
    return face


def bands(xs, ys, cx, cy, scale, strength):
    """The soft bands of onyx: wavy rings around a point, very faint."""
    r = np.hypot((xs - cx) / scale, (ys - cy) / scale * 1.3)
    wave = np.sin(r * 9.0 + np.sin(xs / scale * 3.1) * 0.9) * 0.5 + 0.5
    return wave ** 3 * strength


def stone(n, cx, cy, size):
    """The cube alone, see-through around it."""
    top, left, right = cube_faces(cx, cy, size)
    tx, ty = cx - size * 0.18, cy - size * 0.5          # where the light falls on the top

    def top_col(xs, ys):
        glow = np.exp(-(((xs - tx) / (size * 0.42)) ** 2 + ((ys - ty) / (size * 0.22)) ** 2))
        b = bands(xs, ys, cx + size * 0.3, cy - size * 0.9, size, 10)
        glint = np.exp(-(((xs - cx) / (size * 0.10)) ** 2 + ((ys - cy) / (size * 0.05)) ** 2)) * 30   # the near corner
        base = 26 + glow * 72 + glint + b
        return base * 0.97, base * 0.98, base * 1.08

    def left_col(xs, ys):
        t = np.clip((ys - (cy - size * 0.29)) / (size * 0.85), 0, 1)
        b = bands(xs, ys, cx - size * 0.9, cy + size * 0.2, size, 7)
        base = 22 - t * 12 + b
        return base * 0.95, base * 0.96, base * 1.12

    def right_col(xs, ys):
        t = np.clip((ys - (cy - size * 0.29)) / (size * 0.85), 0, 1)
        u = np.clip((xs - cx) / (size / 2), 0, 1)
        sheen = np.exp(-((u - 0.62) / 0.11) ** 2) * (1 - t * 0.6) * 34     # a stripe of reflected light
        b = bands(xs, ys, cx + size * 0.8, cy + size * 0.5, size, 8)
        base = 15 - t * 8 + sheen + b
        return base * 0.96, base * 1.0, base * 1.14

    img = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    for pts, fn in ((left, left_col), (right, right_col), (top, top_col)):
        img = Image.alpha_composite(img, shade(n, pts, fn))

    # polished edges: fine bright lines where faces meet, brightest on top
    edges = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    d = ImageDraw.Draw(edges)
    w = max(2, round(size * 0.012))
    d.line(top + [top[0]], fill=(225, 230, 255, 150), width=w, joint="curve")
    d.line([left[1], left[2]], fill=(200, 210, 245, 110), width=w)        # the front edge
    d.line([left[0], left[3], left[2]], fill=(150, 160, 200, 45), width=w)
    d.line([right[1], right[2], right[3]], fill=(150, 160, 200, 45), width=w)
    edges = edges.filter(ImageFilter.GaussianBlur(w * 0.6))
    img = Image.alpha_composite(img, edges)

    # a cool rim of light along the bottom (the stone stands on something bright)
    rim = Image.new("RGBA", (n, n), (120, 140, 255, 0))
    rm = Image.new("L", (n, n), 0)
    ImageDraw.Draw(rm).line([left[3], left[2], right[2]], fill=90, width=max(3, round(size * 0.03)))
    rim.putalpha(ImageChops.multiply(rm.filter(ImageFilter.GaussianBlur(size * 0.02)),
                                     ImageChops.add(poly_mask(n, left), poly_mask(n, right))))
    img = Image.alpha_composite(img, rim)

    # round the corners a little: a polished stone has no razor edges
    a = img.split()[3].filter(ImageFilter.GaussianBlur(size * 0.012)).point(lambda v: 255 if v > 128 else v * 2)
    img.putalpha(ImageChops.multiply(img.split()[3], a))
    return img


def glow(n, cx, cy, radius, colour, strength):
    ys, xs = np.mgrid[0:n, 0:n].astype(np.float32)
    a = np.exp(-(((xs - cx) ** 2 + (ys - cy) ** 2) / (radius ** 2))) * strength
    g = Image.new("RGBA", (n, n), colour + (0,))
    g.putalpha(Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)))
    return g


def plate(S):
    """A deep, dark plate: smooth light from above, no hard gloss line (it would cut through the stone)"""
    mask = icons.squircle_mask()
    ys, xs = np.mgrid[0:S, 0:S].astype(np.float32)
    r = np.hypot((xs - S * 0.5) / S, (ys - S * 0.30) / S)
    v = np.clip(1 - r * 1.25, 0, 1) ** 1.6
    rgb = np.stack([16 + v * 34, 17 + v * 34, 24 + v * 46], axis=-1)
    p = Image.fromarray(np.clip(rgb, 0, 255).astype(np.uint8)).convert("RGBA")
    out = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    out.paste(p, (0, 0), mask)
    inner = icons.squircle_mask(icons.INSET + 6)                       # a fine light edge all around
    ring = Image.new("RGBA", (S, S), (255, 255, 255, 0))
    ring.putalpha(ImageChops.subtract(mask, inner).point(lambda a: a * 38 // 255))
    return icons.compose(icons.shadow(out, blur=22, offset=16, opacity=90), out, ring), mask


def icon():
    S = icons.S
    plate_img, mask = plate(S)
    light = glow(S, S * 0.5, S * 0.60, S * 0.30, (120, 105, 255), 95)       # violet light behind the stone
    light.putalpha(ImageChops.multiply(light.split()[3], mask))
    cube = stone(S, S * 0.5, S * 0.47, S * 0.5)
    drop = icons.shadow(cube, blur=26, offset=22, opacity=150)
    img = icons.compose(plate_img, light, drop, cube)
    target = os.path.join(HERE, "apps", "onyx", "icon.png")
    img.resize((icons.OUT, icons.OUT), Image.LANCZOS).save(target)
    print("  Icon onyx")


def hero():
    n = 1536
    cube = stone(n, n * 0.5, n * 0.42, n * 0.56)
    light = glow(n, n * 0.5, n * 0.52, n * 0.26, (120, 105, 255), 75)
    reflection = cube.transpose(Image.FLIP_TOP_BOTTOM)                       # faint mirror on a glossy floor
    fade = Image.linear_gradient("L").resize((n, n)).point(lambda v: max(0, 90 - v * 90 // 110))
    reflection.putalpha(ImageChops.multiply(reflection.split()[3], fade))
    floor = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    floor.paste(reflection, (0, round(n * 0.37)), reflection)
    drop = icons.shadow(cube, blur=40, offset=30, opacity=120)
    img = light
    for layer in (floor, drop, cube):
        img = Image.alpha_composite(img, layer)
    os.makedirs(os.path.join(HERE, "apps", "onyx", "data"), exist_ok=True)
    img.resize((512, 512), Image.LANCZOS).save(os.path.join(HERE, "apps", "onyx", "data", "cube.png"))
    print("  Picture onyx/data/cube.png")


if __name__ == "__main__":
    import sys
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    icon()
    hero()
