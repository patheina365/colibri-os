"""Draws the icons of the built-in apps (apps/*/icon.png, 128 x 128).

Everything is drawn 8 times larger (1024 x 1024) and then shrunk, so all
edges come out smooth. Style: "flat & colourful" -- a
"squircle" (softer than a rounded square) with a bright gradient and one
simple white symbol.
"""
import math
import os

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
S = 1024                    # drawing size
OUT = 128                   # stored size (= C_ICON_SIZE)
INSET = 64                  # free border around the body (room for its shadow)
SEMIBOLD = os.path.join(HERE, "tools", "fonts", "Inter-SemiBold.ttf")


# --- helpers ----------------------------------------------------------------
def squircle_mask(inset=INSET, n=5.0):
    """Superellipse |x|^n + |y|^n = 1 -- the soft icon shape."""
    m = Image.new("L", (S, S), 0)
    c, r = S / 2, S / 2 - inset
    pts = []
    for i in range(720):
        t = i / 720 * 2 * math.pi
        ct, st = math.cos(t), math.sin(t)
        pts.append((c + r * math.copysign(abs(ct) ** (2 / n), ct), c + r * math.copysign(abs(st) ** (2 / n), st)))
    ImageDraw.Draw(m).polygon(pts, fill=255)
    return m


def vertical_gradient(top, bottom, size=(S, S)):
    w, h = size
    g = Image.new("RGBA", size)
    d = ImageDraw.Draw(g)
    for y in range(h):
        t = y / (h - 1)
        d.line([(0, y), (w, y)], fill=tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3)) + (255,))
    return g


def shadow(layer, blur=18, offset=14, opacity=110):
    """Soft shadow of everything drawn in 'layer'."""
    a = layer.split()[3].point(lambda v: v * opacity // 255)
    sh = Image.new("RGBA", layer.size, (0, 0, 0, 0))
    sh.putalpha(a)
    sh = sh.filter(ImageFilter.GaussianBlur(blur))
    out = Image.new("RGBA", layer.size, (0, 0, 0, 0))
    out.paste(sh, (0, offset), sh)
    return out


def compose(*layers):
    out = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    for l in layers:
        out = Image.alpha_composite(out, l)
    return out


def body(top, bottom):
    """The icon plate: gradient, light top edge, soft shadow under it."""
    mask = squircle_mask()
    plate = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    plate.paste(vertical_gradient(top, bottom), (0, 0), mask)
    # gloss: a faint lighter area in the upper half
    gloss = Image.new("RGBA", (S, S), (255, 255, 255, 0))
    gm = Image.new("L", (S, S), 0)
    ImageDraw.Draw(gm).ellipse([-S * 0.2, -S * 0.75, S * 1.2, S * 0.42], fill=34)
    gloss.putalpha(ImageChops.multiply(gm, mask))
    # light edge on top, darker on the bottom (1.5 % of the size)
    inner = squircle_mask(INSET + 10)
    ring = ImageChops.subtract(mask, inner)
    top_half = Image.new("L", (S, S), 0)
    ImageDraw.Draw(top_half).rectangle([0, 0, S, S * 0.5], fill=255)
    edge_light = Image.new("RGBA", (S, S), (255, 255, 255, 0))
    edge_light.putalpha(ImageChops.multiply(ring, top_half).point(lambda v: v * 60 // 255))
    edge_dark = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    edge_dark.putalpha(ImageChops.multiply(ring, ImageChops.invert(top_half)).point(lambda v: v * 30 // 255))
    drop = shadow(plate, blur=22, offset=16, opacity=90)
    return compose(drop, plate, gloss, edge_light, edge_dark)


def layer():
    return Image.new("RGBA", (S, S), (0, 0, 0, 0))


def save(img, name):
    target = os.path.join(HERE, "apps", name, "icon.png")
    img.resize((OUT, OUT), Image.LANCZOS).save(target)
    print("  Icon", name)


# --- the icons: style "flat & colourful" ----------------------------------------
# A bright gradient plate with one simple white symbol on it. No 3D effects:
# calm, clear, readable even when small.
def centered(symbol):
    """Move the symbol so its box sits exactly in the middle of the plate."""
    box = symbol.getbbox()
    if not box:
        return symbol
    dx = round(S / 2 - (box[0] + box[2]) / 2)
    dy = round(S / 2 - (box[1] + box[3]) / 2)
    return ImageChops.offset(symbol, dx, dy) if (dx or dy) else symbol


def flat(top, bottom, symbol):
    symbol = centered(symbol)
    mask = squircle_mask()
    plate = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    plate.paste(vertical_gradient(top, bottom), (0, 0), mask)
    white = Image.new("RGBA", (S, S), (255, 255, 255, 0))
    white.putalpha(symbol)
    soft = shadow(white, blur=10, offset=6, opacity=40)        # barely visible, lifts the symbol
    return compose(plate, soft, white)


def new_mask():
    m = Image.new("L", (S, S), 0)
    return m, ImageDraw.Draw(m)


def calculator():
    """+ - x = in a 2 x 2 grid (not a grid of dots: that is the start button)"""
    m, d = new_mask()
    t, L = 54, 150                                   # stroke width, symbol size
    def bar(cx, cy, angle):
        dx, dy = math.cos(angle) * L / 2, math.sin(angle) * L / 2
        d.line([(cx - dx, cy - dy), (cx + dx, cy + dy)], fill=255, width=t)
        for x, y in ((cx - dx, cy - dy), (cx + dx, cy + dy)):
            d.ellipse([x - t / 2, y - t / 2, x + t / 2, y + t / 2], fill=255)
    bar(372, 372, 0); bar(372, 372, math.pi / 2)                        # +
    bar(652, 372, 0)                                                    # -
    bar(372, 652, math.pi / 4); bar(372, 652, -math.pi / 4)             # x
    bar(652, 612, 0); bar(652, 692, 0)                                  # =
    save(flat((255, 170, 60), (240, 110, 30), m), "calculator")


def files():
    m, d = new_mask()
    d.rounded_rectangle([240, 300, 470, 400], radius=34, fill=255)
    d.rounded_rectangle([240, 350, 784, 730], radius=46, fill=255)
    save(flat((96, 180, 255), (28, 110, 230), m), "files")


def settings():
    m, d = new_mask()
    c = S / 2
    pts = []
    for i in range(480):
        t = i / 480 * 2 * math.pi
        k = min(1, max(0, ((math.cos(t * 8) + 1) / 2 - .3) * 2.4))   # 8 teeth with flat tops
        r = 210 + 70 * k
        pts.append((c + r * math.cos(t), c + r * math.sin(t)))
    d.polygon(pts, fill=255)
    d.ellipse([c - 95, c - 95, c + 95, c + 95], fill=0)
    save(flat((142, 146, 160), (98, 102, 116), m), "settings")


def terminal():
    m, d = new_mask()
    d.line([(300, 370), (450, 512), (300, 654)], fill=255, width=70, joint="curve")
    for x, y in ((300, 370), (300, 654), (450, 512)):
        d.ellipse([x - 35, y - 35, x + 35, y + 35], fill=255)
    d.rounded_rectangle([510, 620, 730, 690], radius=35, fill=255)
    save(flat((70, 74, 86), (22, 24, 30), m), "terminal")


def texteditor():
    m, d = new_mask()
    for i, w in enumerate([420, 360, 420, 260]):
        d.rounded_rectangle([300, 330 + i * 100, 300 + w, 380 + i * 100], radius=25, fill=255)
    save(flat((255, 206, 80), (245, 160, 20), m), "texteditor")


def powerbird():
    """A presentation screen on its stand, the hummingbird in the middle of it."""
    m, d = new_mask()
    sx0, sy0, sx1, sy1 = 236, 268, 788, 640                  # the screen
    d.rounded_rectangle([sx0, sy0, sx1, sy1], radius=40, fill=255)
    d.rounded_rectangle([497, sy1 - 10, 527, 735], radius=15, fill=255)   # stand
    d.rounded_rectangle([400, 720, 624, 756], radius=18, fill=255)        # foot
    symbol = centered(m)
    dy = round(S / 2 - (sy0 + 756) / 2)                      # how far centered() moved it
    mask = squircle_mask()
    top, bottom = (253, 117, 73), (227, 61, 38)
    plate = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    plate.paste(vertical_gradient(top, bottom), (0, 0), mask)
    white = Image.new("RGBA", (S, S), (255, 255, 255, 0))
    white.putalpha(symbol)
    soft = shadow(white, blur=10, offset=6, opacity=40)
    # the bird: cut to its own size, in the middle of the screen
    bird = Image.open(os.path.join(HERE, "apps", "powerbird", "data", "hummingbird.png")).convert("RGBA")
    bird = bird.crop(bird.getbbox())
    bh = int((sy1 - sy0) * 0.74)
    bird = bird.resize((round(bird.width * bh / bird.height), bh), Image.LANCZOS)
    tint = Image.new("RGBA", bird.size, (240, 89, 55, 255))
    tint.putalpha(bird.split()[3])
    birdl = layer()
    birdl.alpha_composite(tint, ((sx0 + sx1 - bird.width) // 2, (sy0 + sy1 - bird.height) // 2 + dy))
    save(compose(plate, soft, white, birdl), "powerbird")


def pagebird():
    """A page with a folded corner and lines of text, the hummingbird cut out at the top."""
    m, d = new_mask()
    x0, y0, x1, y1, fold = 300, 220, 724, 804, 110
    d.polygon([(x0, y0 + 40), (x0, y1 - 40), (x0 + 40, y1), (x1 - 40, y1), (x1, y1 - 40),
               (x1, y0 + fold), (x1 - fold, y0), (x0 + 40, y0)], fill=255)
    for cx, cy in ((x0 + 40, y0 + 40), (x0 + 40, y1 - 40), (x1 - 40, y1 - 40)):    # round corners
        d.ellipse([cx - 40, cy - 40, cx + 40, cy + 40], fill=255)
    d.polygon([(x1 - fold, y0), (x1 - fold, y0 + fold), (x1, y0 + fold)], fill=0)  # the fold
    d.polygon([(x1 - fold + 22, y0 + 22), (x1 - fold + 22, y0 + fold - 22 + 4), (x1 - 26, y0 + fold - 22 + 4)], fill=255)
    for i, w in enumerate([330, 330, 250]):                                       # lines of text
        y = 580 + i * 70
        d.rounded_rectangle([x0 + 48, y, x0 + 48 + w, y + 34], radius=17, fill=0)
    # the hummingbird (PowerBird's picture), cut out of the page above the lines
    bird = Image.open(os.path.join(HERE, "apps", "powerbird", "data", "hummingbird.png")).convert("RGBA")
    bird = bird.crop(bird.getbbox())
    bh = 250
    bird = bird.resize((round(bird.width * bh / bird.height), bh), Image.LANCZOS)
    hole = Image.new("L", (S, S), 0)
    hole.paste(bird.split()[3], (x0 + 48, y0 + 70))
    m = ImageChops.subtract(m, hole)
    save(flat((86, 156, 255), (30, 92, 222), m), "pagebird")


def browser():
    """A globe: ring, equator, two lines of latitude and a curved meridian (the web browser)."""
    m, d = new_mask()
    c, r, t = S / 2, 250, 44                              # centre, radius, stroke width
    d.ellipse([c - r, c - r, c + r, c + r], fill=255)
    d.ellipse([c - r + t, c - r + t, c + r - t, c + r - t], fill=0)
    for w in (r * 0.42,):                                 # the meridian: an ellipse, upright
        d.ellipse([c - w, c - r + 6, c + w, c + r - 6], fill=255)
        d.ellipse([c - w + t, c - r + 6 + t * 0.6, c + w - t, c + r - 6 - t * 0.6], fill=0)
    d.rectangle([c - t / 2, c - r + 10, c + t / 2, c + r - 10], fill=255)            # the axis
    for y, half in ((c, r - 10), (c - r * 0.5, math.sqrt(r * r - (r * 0.5) ** 2) - 18),
                    (c + r * 0.5, math.sqrt(r * r - (r * 0.5) ** 2) - 18)):
        d.rounded_rectangle([c - half, y - t / 2 + 4, c + half, y + t / 2 - 4], radius=t / 2, fill=255)
    save(flat((52, 211, 186), (12, 138, 170), m), "browser")


def birdwatcher():
    """A heartbeat line: calm, one peak (what the PC is doing right now)"""
    m, d = new_mask()
    pts = [(250, 560), (400, 560), (460, 420), (540, 690), (610, 470), (650, 560), (774, 560)]
    d.line(pts, fill=255, width=58, joint="curve")
    for x, y in pts:
        d.ellipse([x - 29, y - 29, x + 29, y + 29], fill=255)
    save(flat((60, 210, 120), (20, 140, 90), m), "birdwatcher")


def preview():
    """An eye: just looking"""
    m, d = new_mask()
    outer = Image.new("L", (S, S), 0)
    a, b = Image.new("L", (S, S), 0), Image.new("L", (S, S), 0)
    ImageDraw.Draw(a).ellipse([512 - 360, 600 - 360, 512 + 360, 600 + 360], fill=255)      # where two circles overlap: the eye's shape
    ImageDraw.Draw(b).ellipse([512 - 360, 424 - 360, 512 + 360, 424 + 360], fill=255)
    outer = ImageChops.darker(a, b)
    m.paste(outer)
    d.ellipse([512 - 128, 512 - 128, 512 + 128, 512 + 128], fill=0)
    d.ellipse([512 - 74, 512 - 74, 512 + 74, 512 + 74], fill=255)
    save(flat((255, 128, 120), (214, 52, 108), m), "preview")


def streamer():
    """A screen that sends: waves above its corner"""
    m, d = new_mask()
    d.rounded_rectangle([236, 420, 700, 730], radius=50, outline=255, width=54)
    d.rounded_rectangle([348, 776, 588, 826], radius=25, fill=255)
    cx, cy = 640, 470
    d.rectangle([cx - 40, 400, 720, cy + 40], fill=0)                   # room for the waves
    d.ellipse([cx - 36, cy - 36, cx + 36, cy + 36], fill=255)
    for r in (130, 226):
        d.arc([cx - r, cy - r, cx + r, cy + r], 270, 360, fill=255, width=54)
        for x, y in ((cx, cy - r + 27), (cx + r - 27, cy)):
            d.ellipse([x - 27, y - 27, x + 27, y + 27], fill=255)
    save(flat((158, 122, 255), (92, 62, 214), m), "streamer")


if __name__ == "__main__":
    calculator(); files(); settings(); terminal(); texteditor(); powerbird(); pagebird(); countbird(); browser(); birdwatcher(); preview(); streamer()
