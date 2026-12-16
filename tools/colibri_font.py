#!/usr/bin/env python3
"""
Draws the Colibri font: system/fonts/Colibri.ttf

Every letter is one round stroke that is a hummingbird at the same time:
at its highest end sits a head with a long beak and an eye, at its lowest
end a forked tail. Capital letters also get a small wing. The letters
stay readable -- the bird is only drawn onto the ends of the strokes.

Special characters (Private Use Area, usable in any program):
    U+E000  a hovering hummingbird (the Colibri logo)
    U+E001  a dead hummingbird (on its back, X eyes) -- for crash screens
    U+E002  a flower

Usage:  python3 colibri_font.py system/fonts/Colibri.ttf [preview.png]
        python3 colibri_font.py --small system/fonts/small/Colibri.ttf    (cut for small sizes)
"""
import math
import sys
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen

EM, ASC, DESC = 1000, 900, -250
CAP, XH, ASCENDER, DESCENDER = 700, 480, 720, -210
SMALL = "--small" in sys.argv   # the simpler cut for small sizes: no hairlines, sturdier
if SMALL:
    sys.argv.remove("--small")
W = 118 if SMALL else 104       # stroke width
R = W / 2

# --- shapes as polygons (lists of points, font units, y up) --------------------

def circle(cx, cy, r, n=28):
    return [(cx + r * math.cos(2 * math.pi * i / n), cy + r * math.sin(2 * math.pi * i / n)) for i in range(n)]


def capsule(a, b, r=R):
    """A straight stroke piece with round ends = quad + the two end circles."""
    (x0, y0), (x1, y1) = a, b
    dx, dy = x1 - x0, y1 - y0
    L = math.hypot(dx, dy) or 1
    nx, ny = -dy / L * r, dx / L * r
    return [[(x0 + nx, y0 + ny), (x1 + nx, y1 + ny), (x1 - nx, y1 - ny), (x0 - nx, y0 - ny)]]


def arc(cx, cy, rx, ry, a0, a1, n=None):
    """Points on an ellipse from angle a0 to a1 (degrees, counter-clockwise if a1 > a0)."""
    n = n or max(4, int(abs(a1 - a0) / 9))
    return [(cx + rx * math.cos(math.radians(a0 + (a1 - a0) * i / n)),
             cy + ry * math.sin(math.radians(a0 + (a1 - a0) * i / n))) for i in range(n + 1)]


def rotate(poly, angle, ox=0, oy=0):
    c, s = math.cos(angle), math.sin(angle)
    return [(ox + (x - ox) * c - (y - oy) * s, oy + (x - ox) * s + (y - oy) * c) for x, y in poly]


def area(poly):
    return sum(poly[i][0] * poly[i - 1][1] - poly[i - 1][0] * poly[i][1] for i in range(len(poly))) / 2


def outer(poly):                # TrueType: filled shapes run clockwise
    return poly if area(poly) < 0 else poly[::-1]


def hole(poly):                 # holes run the other way
    return poly if area(poly) > 0 else poly[::-1]


def norm(dx, dy):
    L = math.hypot(dx, dy) or 1
    return dx / L, dy / L

# --- the bird parts ---------------------------------------------------------------



def beak_dir(angle):
    return math.cos(math.radians(angle)), math.sin(math.radians(angle))


def bird_head(p, d, beak, length=1.0):
    """Head at stroke end p (d = direction out of the stroke); beak points to
    angle `beak` (degrees, 0 = right, 90 = up). Returns fills, holes."""
    hr = R * (1.5 if SMALL else 1.95)
    cx, cy = p[0] + d[0] * hr * 0.3, p[1] + d[1] * hr * 0.3
    bx, by = beak_dir(beak)
    px, py = -by, bx
    base, L = hr * 0.75, (150 if SMALL else 250) * length
    w0, w1 = (34, 9) if SMALL else (27, 3)
    beak_poly = []
    for i in range(9):
        t = i / 8
        bend = -18 * t * t * length if not SMALL else 0          # hummingbird beaks bend a little down
        w = w0 * (1 - t) + w1
        beak_poly.append((cx + bx * (base + L * t) + px * (w + bend), cy + by * (base + L * t) + py * (w + bend)))
    for i in range(8, -1, -1):
        t = i / 8
        bend = -18 * t * t * length if not SMALL else 0
        w = w0 * (1 - t) + w1
        beak_poly.append((cx + bx * (base + L * t) - px * (w - bend), cy + by * (base + L * t) - py * (w - bend)))
    holes = []
    if not SMALL:
        # eye: towards the beak, on the upper side of the head
        ux, uy = (px, py) if py > 0 or (py == 0 and px > 0) else (-px, -py)
        holes.append(circle(cx + bx * hr * 0.3 + ux * hr * 0.28, cy + by * hr * 0.3 + uy * hr * 0.28, 25, 16))
    return [circle(cx, cy, hr, 32), beak_poly], holes


def bird_tail(p, d, scale=1.0):
    """Forked tail at stroke end p, d = direction out of the stroke."""
    if SMALL:
        return []
    fills = []
    for a in (-0.42, 0.42):
        tx, ty = rotate([(d[0], d[1])], a)[0]
        px, py = -ty, tx
        L = 190 * scale
        fills.append([(p[0] + px * 36 * scale - tx * 20, p[1] + py * 36 * scale - ty * 20),
                      (p[0] + tx * L, p[1] + ty * L),
                      (p[0] - px * 36 * scale - tx * 20, p[1] - py * 36 * scale - ty * 20)])
    return fills


def feathers(p, d):
    """Spread wing tip: three feathers fanning out of stroke end p."""
    fills = []
    if SMALL:
        return fills
    for a, L in ((-0.5, 120), (0.0, 165), (0.5, 120)):
        fx, fy = rotate([(d[0], d[1])], a)[0]
        px, py = -fy, fx
        b = (p[0] - d[0] * 25, p[1] - d[1] * 25)
        fills.append([(b[0] + px * 30, b[1] + py * 30), (p[0] + fx * L + px * 6, p[1] + fy * L + py * 6),
                      (p[0] + fx * L - px * 6, p[1] + fy * L - py * 6), (b[0] - px * 30, b[1] - py * 30)])
    return fills


def wing(p, d, length=300):
    """A raised wing (curved leaf shape) at point p, pointing in direction d."""
    px, py = -d[1], d[0]
    pts = []
    for i in range(17):
        t = i / 16
        w = math.sin(t * math.pi) ** 0.8 * length * 0.25
        pts.append((p[0] + d[0] * t * length + px * w, p[1] + d[1] * t * length + py * w))
    for i in range(15, 0, -1):
        t = i / 16
        w = math.sin(t * math.pi) * length * 0.05
        pts.append((p[0] + d[0] * t * length - px * w, p[1] + d[1] * t * length - py * w))
    return pts

# --- the letters: strokes (lists of points) ----------------------------------------

def L(*pts):
    return list(pts)


def o_shape(cx, cy, rx, ry, a0=0, a1=360):
    return arc(cx, cy, rx, ry, a0, a1)


def letters():
    C, X, A, D = CAP, XH, ASCENDER, DESCENDER
    g = {}
    # capitals (advance, strokes, wing?)
    g["A"] = (620, [L((310, C), (560, 0)), L((310, C), (60, 0)), L((150, 230), (470, 230))])
    g["B"] = (600, [L((90, 0), (90, C), (330, C)) + arc(330, 530, 170, 170, 90, -90)[1:] + [(90, 360)],
                    L((90, 360), (350, 360)) + arc(350, 180, 180, 180, 90, -90)[1:] + [(90, 0)]])
    g["C"] = (640, [arc(350, 350, 280, 350, 40, 320)])
    g["D"] = (660, [L((90, 0), (90, C), (280, C)) + arc(280, 350, 290, 350, 90, -90)[1:] + [(90, 0)]])
    g["E"] = (560, [L((480, C), (90, C), (90, 0), (480, 0)), L((90, 360), (400, 360))])
    g["F"] = (540, [L((470, C), (90, C), (90, 0)), L((90, 360), (390, 360))])
    g["G"] = (680, [arc(360, 350, 290, 350, 40, 340) + [(640, 290), (420, 290)]])
    g["H"] = (660, [L((90, C), (90, 0)), L((570, C), (570, 0)), L((90, 360), (570, 360))])
    g["I"] = (240, [L((120, C), (120, 0))])
    g["J"] = (480, [L((380, C), (380, 220)) + arc(230, 220, 150, 200, 0, -180)[1:]])
    g["K"] = (600, [L((90, C), (90, 0)), L((520, C), (100, 300)), L((240, 410), (540, 0))])
    g["L"] = (520, [L((90, C), (90, 0), (470, 0))])
    g["M"] = (780, [L((110, C), (80, 0)), L((110, C), (390, 200), (670, C), (700, 0))])
    g["N"] = (660, [L((90, 0), (90, C), (570, 0), (570, C))])
    g["O"] = (720, [o_shape(360, 350, 300, 350, 90, 450)])
    g["P"] = (580, [L((90, 0), (90, C), (320, C)) + arc(320, 520, 190, 180, 90, -90)[1:] + [(90, 340)]])
    g["Q"] = (720, [o_shape(360, 350, 300, 350, 90, 450), L((420, 170), (640, -40))])
    g["R"] = (600, [L((90, 0), (90, C), (320, C)) + arc(320, 520, 190, 180, 90, -90)[1:] + [(90, 340)],
                    L((300, 340), (540, 0))])
    g["S"] = (580, [arc(290, 530, 210, 170, 20, 270)[:-1] + arc(290, 180, 220, 180, 90, -170)])
    g["T"] = (600, [L((50, C), (550, C)), L((300, C), (300, 0))])
    g["U"] = (640, [L((90, C), (90, 260)) + arc(320, 260, 230, 260, 180, 360)[1:] + [(550, C)]])
    g["V"] = (620, [L((50, C), (310, 0), (570, C))])
    g["W"] = (860, [L((40, C), (220, 0), (430, 520), (640, 0), (820, C))])
    g["X"] = (600, [L((70, C), (530, 0)), L((530, C), (70, 0))])
    g["Y"] = (600, [L((60, C), (300, 360), (540, C)), L((300, 360), (300, 0))])
    g["Z"] = (580, [L((70, C), (510, C), (70, 0), (510, 0))])
    # small letters
    g["a"] = (540, [o_shape(250, 240, 190, 240, 0, 360), L((440, X), (440, 0))])
    g["b"] = (540, [L((90, A), (90, 0)), o_shape(290, 240, 190, 240, 180, 540)])
    g["c"] = (500, [arc(270, 240, 210, 240, 40, 320)])
    g["d"] = (540, [o_shape(250, 240, 190, 240, 0, 360), L((440, A), (440, 0))])
    g["e"] = (530, [L((70, 250), (470, 250)) + arc(270, 240, 200, 240, 0, 320)[1:]])
    g["f"] = (360, [arc(300, 590, 130, 130, 20, 180)[:-1] + [(170, 590), (170, 0)], L((50, X), (320, X))])
    g["g"] = (540, [o_shape(250, 250, 190, 230, 0, 360), L((440, X), (440, 0)) + arc(260, 0, 180, 190, 0, -160)[1:]])
    g["h"] = (540, [L((90, A), (90, 0)), L((90, 300)) + arc(280, 300, 180, 180, 180, 0)[1:] + [(460, 0)]])
    g["i"] = (220, [L((110, X), (110, 0)), [(110, 640), (110, 640.1)]])
    g["j"] = (260, [L((160, X), (160, -60)) + arc(30, -60, 130, 150, 0, -110)[1:], [(160, 640), (160, 640.1)]])
    g["k"] = (500, [L((90, A), (90, 0)), L((430, X), (100, 190)), L((210, 270), (450, 0))])
    g["l"] = (220, [L((110, A), (110, 0))])
    g["m"] = (800, [L((80, X), (80, 0)), L((80, 300)) + arc(240, 300, 160, 180, 180, 0)[1:] + [(400, 0)],
                    L((400, 300)) + arc(560, 300, 160, 180, 180, 0)[1:] + [(720, 0)]])
    g["n"] = (540, [L((90, X), (90, 0)), L((90, 300)) + arc(280, 300, 180, 180, 180, 0)[1:] + [(460, 0)]])
    g["o"] = (550, [o_shape(275, 240, 205, 240, 90, 450)])
    g["p"] = (540, [L((90, X), (90, D)), o_shape(290, 240, 190, 240, 180, 540)])
    g["q"] = (540, [o_shape(250, 240, 190, 240, 0, 360), L((440, X), (440, D))])
    g["r"] = (380, [L((90, X), (90, 0)), L((90, 280)) + arc(270, 280, 180, 200, 180, 60)[1:]])
    g["s"] = (470, [arc(235, 360, 160, 120, 20, 270)[:-1] + arc(235, 120, 170, 120, 90, -170)])
    g["t"] = (360, [L((170, 650), (170, 100)) + arc(280, 100, 110, 100, 180, 300)[1:], L((50, X), (320, X))])
    g["u"] = (540, [L((90, X), (90, 200)) + arc(270, 200, 180, 200, 180, 360)[1:], L((450, X), (450, 0))])
    g["v"] = (500, [L((40, X), (250, 0), (460, X))])
    g["w"] = (720, [L((30, X), (190, 0), (360, 360), (530, 0), (690, X))])
    g["x"] = (500, [L((60, X), (440, 0)), L((440, X), (60, 0))])
    g["y"] = (500, [L((40, X), (250, 0)), L((460, X), (180, -160), (60, D))])
    g["z"] = (480, [L((60, X), (420, X), (60, 0), (420, 0))])
    # digits
    g["0"] = (600, [o_shape(300, 350, 230, 350, 90, 450)])
    g["1"] = (400, [L((90, 560), (260, C), (260, 0))])
    g["2"] = (580, [arc(290, 500, 200, 200, 160, -40)[:-1] + [(80, 0), (500, 0)]])
    g["3"] = (570, [arc(280, 530, 190, 170, 150, -90)[:-1] + [(250, 360)] + arc(280, 180, 210, 180, 90, -150)[1:]])
    g["4"] = (600, [L((420, 0), (420, C), (60, 200), (540, 200))])
    g["5"] = (580, [L((480, C), (130, C), (100, 400)) + arc(290, 230, 210, 220, 125, -150)[1:]])
    g["6"] = (590, [arc(300, 220, 220, 220, 180, 540) + arc(420, 300, 330, 400, 180, 100)[1:]])
    g["7"] = (560, [L((60, C), (500, C), (210, 0))])
    g["8"] = (590, [o_shape(295, 530, 175, 170, 270, 630), o_shape(295, 190, 215, 190, 90, 450)])
    g["9"] = (590, [arc(290, 480, 220, 220, 0, 360) + arc(170, 400, 330, 400, 0, -80)[1:]])
    # punctuation (no bird: too small)
    g["."] = (240, [[(120, 0), (120, 0.1)]])
    g[","] = (240, [L((140, 20), (90, -120))])
    g[":"] = (240, [[(120, 0), (120, 0.1)], [(120, 380), (120, 380.1)]])
    g[";"] = (240, [L((140, 20), (90, -120)), [(130, 380), (130, 380.1)]])
    g["!"] = (260, [L((130, C), (130, 220)), [(130, 0), (130, 0.1)]])
    g["?"] = (500, [arc(250, 520, 180, 180, 160, -80)[:-1] + [(250, 330), (250, 220)], [(250, 0), (250, 0.1)]])
    g["-"] = (420, [L((80, 280), (340, 280))])
    g["'"] = (200, [L((100, C), (100, 520))])
    g['"'] = (340, [L((100, C), (100, 520)), L((240, C), (240, 520))])
    g["("] = (330, [arc(420, 280, 250, 460, 120, 240)])
    g[")"] = (330, [arc(-90, 280, 250, 460, 60, -60)])
    g["/"] = (420, [L((360, C), (60, -60))])
    g["+"] = (520, [L((60, 300), (460, 300)), L((260, 100), (260, 500))])
    g["="] = (520, [L((70, 210), (450, 210)), L((70, 390), (450, 390))])
    return g


GERMAN = {"Ä": "A", "Ö": "O", "Ü": "U", "ä": "a", "ö": "o", "ü": "u"}
NO_BIRD = set(".,:;!?-'\"()/+=")


def terminals(strokes):
    """Ends of open strokes: (point, direction out of the stroke)."""
    out = []
    for s in strokes:
        if len(s) < 2 or math.hypot(s[0][0] - s[-1][0], s[0][1] - s[-1][1]) < 2:
            continue
        a, b = s[0], s[1]
        out.append((a, norm(a[0] - b[0], a[1] - b[1])))
        a, b = s[-1], s[-2]
        out.append((a, norm(a[0] - b[0], a[1] - b[1])))
    return out


# Every letter is a hummingbird in its own pose:
#   head   = (stroke, 0 start / -1 end) | ("pt", x, y) | "dot"
#   beak   = angle in degrees (0 right, 90 up, -90 down); None = keeps the stroke's direction
#   short  = beak length factor
#   tail   = list of (stroke, end) with a forked tail; "auto" = other end of the head stroke if free
#   spread = list of (stroke, end) that end in spread wing feathers
#   fold   = a folded wing along the head stroke
#   body   = (stroke, end) whose stroke gets the round belly when the head is a free point
def P(head, beak=None, tail="auto", spread=(), fold=False, short=1.0, body=None):
    return dict(head=head, beak=beak, tail=tail, spread=list(spread), fold=fold, short=short, body=body)


POSE = {
    # capitals
    "A": P((0, 0), 62, fold=True),
    "B": P(("pt", 90, CAP), 112, tail=[]),
    "C": P((0, 0), 18),
    "D": P(("pt", 90, 0), -108, tail=[], short=0.8),
    "E": P((1, -1), 0, tail=[]),
    "F": P((1, -1), 0, tail=[(0, -1)]),
    "G": P((0, 0), 22),
    "H": P((1, 0), 55, tail=[(0, -1)]),
    "I": P((0, 0), 60, fold=True),
    "J": P((0, -1), 130, tail=[(0, 0)]),
    "K": P((1, 0), None, tail=[(2, -1)]),
    "L": P((0, -1), 0, fold=True),
    "M": P(("pt", 670, CAP), 48, tail=[(0, -1)]),
    "N": P((0, -1), 70, fold=True),
    "O": P(("pt", 553, 618), 36, tail=[]),
    "P": P((0, 0), -95, tail=[], short=0.8),
    "Q": P(("pt", 553, 618), 36, tail=[(1, -1)]),
    "R": P((1, -1), -30, tail=[], short=0.8),
    "S": P((0, 0), 38),
    "T": P(("pt", 300, CAP + 60), 72, tail=[(1, -1)], spread=[(0, 0), (0, -1)], body=(1, 0)),
    "U": P((0, -1), 58, tail=[(0, 0)]),
    "V": P(("pt", 310, 20), -82, tail=[], spread=[(0, 0), (0, -1)], short=0.75),
    "W": P(("pt", 430, 560), 90, tail=[], spread=[(0, 0), (0, -1)], short=0.8),
    "X": P(("pt", 300, 350), 58, tail=[], spread=[(0, 0), (1, 0)], short=0.8),
    "Y": P(("pt", 300, 470), 88, tail=[(1, -1)], spread=[(0, 0), (0, -1)], short=0.8, body=(1, 0)),
    "Z": P((0, -1), 0, tail=[(0, 0)]),
    # small letters
    "a": P((1, 0), 45),
    "b": P((0, 0), 52),
    "c": P((0, 0), 18),
    "d": P((1, 0), 128, tail=[]),
    "e": P((0, -1), None, tail=[]),
    "f": P((0, 0), None),
    "g": P((1, -1), None, tail=[]),
    "h": P((0, 0), 62, tail=[]),
    "i": P("dot", 45),
    "j": P("dot", 135),
    "k": P((1, 0), None, tail=[(2, -1)]),
    "l": P((0, -1), -58, short=0.8),
    "m": P((0, 0), 100, tail=[]),
    "n": P((1, -1), -40, tail=[], short=0.8),
    "o": P(("pt", 377, 448), 22, tail=[]),
    "p": P((0, -1), -90, tail=[], short=0.75),
    "q": P((1, -1), -90, tail=[], short=0.75),
    "r": P((1, -1), 22, tail=[(0, -1)]),
    "s": P((0, 0), 38),
    "t": P((0, 0), 60),
    "u": P((1, 0), 50),
    "v": P(("pt", 250, 20), -82, tail=[], spread=[(0, 0), (0, -1)], short=0.7),
    "w": P(("pt", 360, 400), 90, tail=[], spread=[(0, 0), (0, -1)], short=0.7),
    "x": P(("pt", 250, 240), 58, tail=[], spread=[(0, 0), (1, 0)], short=0.7),
    "y": P((1, -1), None, tail=[], spread=[(0, 0), (1, 0)], short=0.7),
    "z": P((0, -1), 0, tail=[(0, 0)]),
    # digits
    "0": P(("pt", 415, 653), 30, tail=[]),
    "1": P((0, 0), 205, fold=True),
    "2": P((0, -1), 0, tail=[(0, 0)]),
    "3": P((0, 0), None),
    "4": P((0, -1), 0, tail=[(0, 0)]),
    "5": P((0, 0), 10),
    "6": P((0, -1), None, tail=[]),
    "7": P((0, -1), None, tail=[(0, 0)]),
    "8": P(("pt", 420, 650), 32, tail=[]),
    "9": P((0, -1), None, tail=[]),
}


def stroke_len(s):
    return [0] + [sum(math.hypot(s[k + 1][0] - s[k][0], s[k + 1][1] - s[k][1]) for k in range(i + 1)) for i in range(len(s) - 1)]


def point_at(s, dist):
    acc = 0
    for i in range(len(s) - 1):
        l = math.hypot(s[i + 1][0] - s[i][0], s[i + 1][1] - s[i][1])
        if acc + l >= dist and l > 0:
            t = (dist - acc) / l
            return (s[i][0] + (s[i + 1][0] - s[i][0]) * t, s[i][1] + (s[i + 1][1] - s[i][1]) * t)
        acc += l
    return s[-1]


def is_dot(s):
    return len(s) == 2 and math.hypot(s[0][0] - s[1][0], s[0][1] - s[1][1]) < 1


def end_of(s, e):
    """Point and outward direction of stroke end e (0 or -1)."""
    if e == 0:
        a, b = s[0], s[1]
    else:
        a, b = s[-1], s[-2]
    return a, norm(a[0] - b[0], a[1] - b[1])


def seg_dist(p, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    L2 = dx * dx + dy * dy
    t = 0 if L2 == 0 else max(0, min(1, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / L2))
    return math.hypot(p[0] - a[0] - t * dx, p[1] - a[1] - t * dy)


def is_free(strokes, k, e):
    """True if end e of stroke k does not touch any other stroke."""
    p = strokes[k][e]
    for i, s in enumerate(strokes):
        if i == k or is_dot(s):
            continue
        if any(seg_dist(p, s[j], s[j + 1]) < W * 1.2 for j in range(len(s) - 1)):
            return False
    s = strokes[k]
    if math.hypot(s[0][0] - s[-1][0], s[0][1] - s[-1][1]) < 2:
        return False
    return True


def build_glyph(ch, adv, strokes, capital):
    strokes = [list(s) for s in strokes]
    fills, holes, wings = [], [], []
    pose = POSE.get(ch)
    if SMALL and pose and pose["head"][0] == "pt" and ch in "OoQ08":
        pose = None
    body, head = None, None                         # body = stroke index of the bird, head = (point, dir)
    if pose:
        h = pose["head"]
        if h == "dot":
            k = next(i for i, s in enumerate(strokes) if is_dot(s))
            p = strokes.pop(k)[0]
            head = (p, (0.0, 1.0))
            body = 0
        elif h[0] == "pt":
            head = ((h[1], h[2]), beak_dir(pose["beak"]))
            if pose["body"]:
                body = pose["body"][0]
                if pose["body"][1] == -1:
                    strokes[body].reverse()
        else:
            body = h[0]
            head = end_of(strokes[body], h[1])
            if h[1] == -1:
                strokes[body].reverse()             # the body always starts at the head
    spread = set()
    if pose:
        for k, e in pose["spread"]:
            spread.add((k, e if e == 0 else len(strokes[k]) - 1))
    for i, s in enumerate(strokes):
        if is_dot(s):
            fills.append(circle(s[0][0], s[0][1], R * (1.25 if SMALL else 1.15)))
            continue
        if i == body and pose and (pose["head"] != "dot"):
            lens = stroke_len(s)                    # the body: thick at the head, thinner to the tail
            total = lens[-1] or 1
            span = min(total, 520.0)                 # the bird is at most this long; the rest stays a plain stroke
            def body_r(l):
                t = l / span
                if t >= 1:
                    return R * 0.85
                belly = 0.75 if not SMALL else 0.25
                return R * (0.85 + belly * math.sin(min(1.0, t * 1.15) * math.pi) ** 0.8 + 0.25 * (1 - t))
            # more points so the belly is round
            fine = [s[0]]
            for k in range(len(s) - 1):
                n = max(1, int(math.hypot(s[k + 1][0] - s[k][0], s[k + 1][1] - s[k][1]) / 30))
                fine += [(s[k][0] + (s[k + 1][0] - s[k][0]) * j / n, s[k][1] + (s[k + 1][1] - s[k][1]) * j / n) for j in range(1, n + 1)]
            s = strokes[i] = fine
            lens = stroke_len(s)
            rad = [body_r(l) for l in lens]
        else:
            rad = [R] * len(s)
        for k in range(len(s) - 1):
            (x0, y0), (x1, y1) = s[k], s[k + 1]
            dx, dy = norm(x1 - x0, y1 - y0)
            fills.append([(x0 - dy * rad[k], y0 + dx * rad[k]), (x1 - dy * rad[k + 1], y1 + dx * rad[k + 1]),
                          (x1 + dy * rad[k + 1], y1 - dx * rad[k + 1]), (x0 + dy * rad[k], y0 - dx * rad[k])])
        for k, p in enumerate(s):
            fills.append(circle(p[0], p[1], rad[k], 20))
        for k in (0, len(s) - 1):
            if (i, k) in spread:
                fills += feathers(*end_of(s, 0 if k == 0 else -1))
    if not pose:
        return fills, holes, wings
    p, d = head
    beak = pose["beak"]
    if beak is None:
        beak = math.degrees(math.atan2(d[1], d[0]))
    hf, hh = bird_head(p, d, beak, pose["short"])
    fills += hf
    holes += hh
    # tails
    tails = pose["tail"]
    if tails == "auto":
        tails = [(body, -1)] if body is not None and is_free(strokes, body, -1) else []
    for k, e in tails:
        if k < len(strokes) and not is_dot(strokes[k]):
            fills += bird_tail(*end_of(strokes[k], e), 0.85)
    # a folded wing on the back of the body
    if pose["fold"] and capital and body is not None and not SMALL:
        s = strokes[body]
        total = stroke_len(s)[-1]
        if total > 300:
            a, b = point_at(s, total * 0.28), point_at(s, total * 0.28 + 20)
            bd = norm(b[0] - a[0], b[1] - a[1])         # along the body, away from the head
            side = (-bd[1], bd[0]) if -bd[1] * (a[0] - adv / 2) + bd[0] * 0 >= 0 else (bd[1], -bd[0])
            wd = norm(bd[0] * 0.55 + side[0], bd[1] * 0.55 + side[1])
            wings.append(wing(a, wd, 230))
    return fills, holes, wings


def ellipse(cx, cy, rx, ry, angle=0, n=48):
    pts = [(cx + rx * math.cos(2 * math.pi * i / n), cy + ry * math.sin(2 * math.pi * i / n)) for i in range(n)]
    return rotate(pts, math.radians(angle), cx, cy)


def taper(a, b, w0, w1):
    """A straight piece getting thinner from a (width w0) to b (width w1)."""
    dx, dy = norm(b[0] - a[0], b[1] - a[1])
    return [(a[0] - dy * w0 / 2, a[1] + dx * w0 / 2), (b[0] - dy * w1 / 2, b[1] + dx * w1 / 2),
            (b[0] + dy * w1 / 2, b[1] - dx * w1 / 2), (a[0] + dy * w0 / 2, a[1] - dx * w0 / 2)]


def spline(pts, n=10, closed=True):
    """Smooth curve through the points (Catmull-Rom)."""
    out = []
    m = len(pts)
    rng = range(m) if closed else range(m - 1)
    for i in rng:
        p0, p1 = pts[(i - 1) % m] if closed or i > 0 else pts[0], pts[i]
        p2 = pts[(i + 1) % m]
        p3 = pts[(i + 2) % m] if closed or i + 2 < m else pts[-1]
        for k in range(n):
            t = k / n
            out.append(tuple(0.5 * ((2 * p1[j]) + (-p0[j] + p2[j]) * t + (2 * p0[j] - 5 * p1[j] + 4 * p2[j] - p3[j]) * t * t
                                    + (-p0[j] + 3 * p1[j] - 3 * p2[j] + p3[j]) * t ** 3) for j in range(2)))
    if not closed:
        out.append(pts[-1])
    return out


def long_beak(head, r, angle, length, droop=14):
    """A hummingbird beak: long, thin, a little bent down at the tip."""
    bx, by = beak_dir(angle)
    px, py = -by, bx
    top, bottom = [], []
    for i in range(13):
        t = i / 12
        w = 17 * (1 - t) + 2.5
        bend = -droop * t * t
        cx, cy = head[0] + bx * (r * 0.7 + length * t), head[1] + by * (r * 0.7 + length * t)
        top.append((cx + px * (w + bend), cy + py * (w + bend)))
        bottom.append((cx - px * (w - bend), cy - py * (w - bend)))
    return top + bottom[::-1]


def special_bird():
    """U+E000: a hovering hummingbird, beak to the right (the Colibri logo)."""
    head, r = (655, 600), 80
    body = spline([(600, 665), (525, 600), (430, 505), (335, 390), (268, 300), (305, 255), (410, 280),
                   (530, 340), (635, 425), (700, 510), (718, 580)])
    fills = [body, circle(*head, r, 40), long_beak(head, r, 6, 300)]
    for ang, L in ((218, 190), (238, 175)):                    # forked tail
        d = beak_dir(ang)
        fills.append(taper((290, 285), (290 + d[0] * L, 285 + d[1] * L), 58, 6))
    # two narrow wings, raised up and back (as in hovering)
    wings = [spline([(575, 560), (565, 720), (500, 900), (455, 945), (430, 905), (445, 720), (490, 540)]),
             spline([(500, 520), (450, 690), (330, 860), (280, 885), (285, 830), (375, 660), (440, 500)])]
    holes = [circle(head[0] + 22, head[1] + 20, 16, 16)]
    return 1050, fills, holes, wings, []


def special_dead_bird():
    """U+E001: a dead hummingbird -- on its back, feet up, X eye, beak hanging."""
    head, r = (735, 250), 78
    body = spline([(250, 205), (330, 290), (450, 335), (580, 325), (680, 285), (700, 220),
                   (620, 160), (480, 140), (340, 155)])
    fills = [body, circle(*head, r, 40), long_beak(head, r, -24, 280, droop=-10)]
    for ang, L in ((168, 190), (192, 175)):                    # tail, lying flat
        d = beak_dir(ang)
        fills.append(taper((270, 200), (270 + d[0] * L, 200 + d[1] * L), 58, 6))
    for x0, x1 in ((430, 415), (530, 525)):                    # thin legs sticking up, tiny toes
        fills.append(taper((x0, 300), (x1, 455), 20, 16))
        fills.append(taper((x1, 452), (x1 - 40, 490), 13, 8))
        fills.append(taper((x1, 452), (x1 + 34, 492), 13, 8))
    wings = [spline([(640, 230), (520, 255), (380, 240), (290, 205), (400, 205), (540, 205)])]   # folded wing
    holes = [circle(head[0] + 16, head[1] + 18, 30, 20)]
    over = [taper((head[0] - 2, head[1] + 2), (head[0] + 34, head[1] + 34), 12, 12),
            taper((head[0] - 2, head[1] + 34), (head[0] + 34, head[1] + 2), 12, 12)]   # X eye
    return 1050, fills, holes, wings, over


def special_flower():
    fills = []
    for i in range(5):
        a = math.radians(90 + i * 72)
        fills.append(circle(350 + 150 * math.cos(a), 450 + 150 * math.sin(a), 110))
    fills.append(taper((350, 330), (350, 0), 60, 50))
    wings = [wing((350, 150), norm(1, 0.6), 220)]
    holes = [circle(350, 450, 70)]
    over = [circle(350, 450, 46)]
    return 700, fills, holes, wings, over


# --- turning the drawing into font outlines ------------------------------------------
# All parts are painted into a big picture (black = letter, white = holes and the
# thin gap around wings), and the outline of that picture is traced ("marching
# squares"). So parts can overlap freely, and holes really are holes.
X0, Y1, SS = -350, 1100, 2              # picture: font units from x = -350, y = 1100 down; 2x finer


def trace(img):
    """Outlines of the filled area of a grey picture (0..1) -> polygons in pixels."""
    import numpy as np
    a = np.pad(img, 1)
    t = 0.5
    tl, tr, bl, br = a[:-1, :-1], a[:-1, 1:], a[1:, :-1], a[1:, 1:]
    case = (tl > t) * 8 + (tr > t) * 4 + (br > t) * 2 + (bl > t) * 1
    table = {1: [("L", "B")], 2: [("B", "R")], 4: [("R", "T")], 8: [("T", "L")],
             14: [("B", "L")], 13: [("R", "B")], 11: [("T", "R")], 7: [("L", "T")],
             3: [("L", "R")], 12: [("R", "L")], 6: [("B", "T")], 9: [("T", "B")],
             5: [("L", "B"), ("R", "T")], 10: [("T", "L"), ("B", "R")]}

    def point(i, j, e):
        if e == "T":
            v0, v1 = a[i, j], a[i, j + 1]
            return ("h", i, j), (j + (t - v0) / (v1 - v0), i)
        if e == "B":
            v0, v1 = a[i + 1, j], a[i + 1, j + 1]
            return ("h", i + 1, j), (j + (t - v0) / (v1 - v0), i + 1)
        if e == "L":
            v0, v1 = a[i, j], a[i + 1, j]
            return ("v", i, j), (j, i + (t - v0) / (v1 - v0))
        v0, v1 = a[i, j + 1], a[i + 1, j + 1]
        return ("v", i, j + 1), (j + 1, i + (t - v0) / (v1 - v0))

    nxt, pos = {}, {}
    for i, j in zip(*np.nonzero((case > 0) & (case < 15))):
        for e0, e1 in table[int(case[i, j])]:
            k0, p0 = point(i, j, e0)
            k1, p1 = point(i, j, e1)
            nxt[k0] = k1
            pos[k0], pos[k1] = p0, p1
    loops = []
    while nxt:
        k, start = next(iter(nxt.items()))[0], None
        start = k
        loop = []
        while k in nxt:
            loop.append(pos[k])
            k = nxt.pop(k)
            if k == start:
                break
        if len(loop) > 2:
            loops.append(loop)
    return loops


def simplify(pts, tol):
    """Ramer-Douglas-Peucker on a closed polygon."""
    def rdp(seg):
        if len(seg) < 3:
            return seg
        (x0, y0), (x1, y1) = seg[0], seg[-1]
        dx, dy = x1 - x0, y1 - y0
        L = math.hypot(dx, dy) or 1e-9
        best, bi = -1, 0
        for i in range(1, len(seg) - 1):
            d = abs(dy * (seg[i][0] - x0) - dx * (seg[i][1] - y0)) / L
            if d > best:
                best, bi = d, i
        if best <= tol:
            return [seg[0], seg[-1]]
        return rdp(seg[:bi + 1])[:-1] + rdp(seg[bi:])
    far = max(range(len(pts)), key=lambda i: (pts[i][0] - pts[0][0]) ** 2 + (pts[i][1] - pts[0][1]) ** 2)
    a = rdp(pts[:far + 1])
    b = rdp(pts[far:] + [pts[0]])
    return a[:-1] + b[:-1]


def draw(fills, holes, wings=(), over=()):
    from PIL import Image, ImageDraw
    import numpy as np
    w, h = 1800 * SS, 1500 * SS
    img = Image.new("L", (w, h), 0)
    d = ImageDraw.Draw(img)

    def px(poly):
        return [((x - X0) * SS, (Y1 - y) * SS) for x, y in poly]
    for p in fills:
        if len(p) >= 3:
            d.polygon(px(p), fill=255)
    for p in wings:                                   # a thin gap, then the wing
        d.line(px(p) + px(p[:1]), fill=0, width=int(20 * SS), joint="curve")
        d.polygon(px(p), fill=255)
    for p in holes:
        d.polygon(px(p), fill=0)
    for p in over:
        d.polygon(px(p), fill=255)
    small = img.resize((w // SS, h // SS), Image.BOX)      # smooth edges for tracing
    loops = trace(np.asarray(small, dtype=np.float32) / 255.0)
    pen = TTGlyphPen(None)
    polys = []
    for loop in loops:
        poly = simplify([(x - 1 + X0, Y1 - (y - 1)) for x, y in loop], 0.9)
        if len(poly) >= 3 and abs(area(poly)) > 30:
            polys.append(poly)
    if polys:
        # the biggest outline must run clockwise (TrueType); all others follow the same rule
        flip = area(max(polys, key=lambda p: abs(area(p)))) > 0
        for poly in polys:
            pts = [(round(x), round(y)) for x, y in (poly[::-1] if flip else poly)]
            pen.moveTo(pts[0])
            for q in pts[1:]:
                pen.lineTo(q)
            pen.closePath()
    return pen.glyph()


def main():
    out = sys.argv[1]
    g = letters()
    glyphs, metrics, cmap = {".notdef": draw([], [])}, {".notdef": (500, 0)}, {}
    glyphs["space"] = draw([], [])
    metrics["space"] = (280, 0)
    cmap[32] = "space"

    def add(name, code, adv, fills, holes, wings=(), over=()):
        # every letter gets exactly the room it needs, so beaks never poke into the next one
        pts = [q for poly in list(fills) + list(wings) for q in poly]
        core = [q for poly in fills if len(poly) in (4, 20) for q in poly]     # stroke pieces only
        if pts and core and code < 0xE000:
            c0, c1 = min(q[0] for q in core), max(q[0] for q in core)
            x0, x1 = min(q[0] for q in pts), max(q[0] for q in pts)
            gap = 70 if SMALL else 60
            left = max(0, c0 - x0) * 0.55        # beaks and tails may stick out a little
            right = max(0, x1 - c1) * 0.55
            shift = gap + left - c0
            mv = lambda polys: [[(x + shift, y) for x, y in poly] for poly in polys]
            fills, holes, wings, over = mv(fills), mv(holes), mv(wings), mv(over)
            adv = int(c1 - c0 + left + right + 2 * gap)
        glyph = draw(fills, holes, wings, over)
        glyphs[name] = glyph
        metrics[name] = (adv, 0)
        cmap[code] = name

    for ch, (adv, strokes) in g.items():
        fills, holes, wings = build_glyph(ch, adv, strokes, ch.isupper() or ch.isdigit())
        add("g%04X" % ord(ch), ord(ch), adv, fills, holes, wings)
    for ch, base in GERMAN.items():
        adv, strokes = g[base]
        top = CAP if base.isupper() else XH
        cx = adv / 2
        extra = [[(cx - 110, top + 170), (cx - 110, top + 170.1)], [(cx + 110, top + 170), (cx + 110, top + 170.1)]]
        fills, holes, wings = build_glyph(base, adv, strokes, base.isupper())
        for e in extra:
            fills.append(circle(e[0][0], e[0][1], R * (1.1 if SMALL else 0.95)))
        add("g%04X" % ord(ch), ord(ch), adv, fills, holes, wings)
    add("bird", 0xE000, *special_bird())
    add("deadbird", 0xE001, *special_dead_bird())
    add("flower", 0xE002, *special_flower())

    order = list(glyphs)
    fb = FontBuilder(EM, isTTF=True)
    fb.setupGlyphOrder(order)
    fb.setupCharacterMap(cmap)
    fb.setupGlyf(glyphs)
    fb.setupHorizontalMetrics({n: (metrics[n][0], glyphs[n].xMin if hasattr(glyphs[n], "xMin") and glyphs[n].numberOfContours else 0) for n in order})
    fb.setupHorizontalHeader(ascent=ASC, descent=DESC)
    fb.setupNameTable({"familyName": "Colibri", "styleName": "Regular",
                       "copyright": "Colibri OS -- drawn by tools/colibri_font.py"})
    fb.setupOS2(sTypoAscender=ASC, sTypoDescender=DESC, usWinAscent=ASC, usWinDescent=-DESC)
    fb.setupPost()
    fb.save(out)
    print("  Font       %s, %d glyphs" % (out, len(order)))
    if len(sys.argv) > 2:
        from PIL import Image, ImageDraw, ImageFont
        f = ImageFont.truetype(out, 64)
        lines = ["ABCDEFGHIJKLM", "NOPQRSTUVWXYZ", "abcdefghijklm", "nopqrstuvwxyz",
                 "0123456789 ÄÖÜäöü", "Colibri OS  Hallo Welt!", "  "]
        img = Image.new("RGB", (1100, 90 * len(lines) + 40), (250, 250, 252))
        d = ImageDraw.Draw(img)
        for i, t in enumerate(lines):
            d.text((30, 20 + i * 90), t, font=f, fill=(24, 26, 32))
        img.save(sys.argv[2])


if __name__ == "__main__":
    main()
